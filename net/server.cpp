#include "renzy/cache.hpp"
#include "protocol.hpp"
#include "config.hpp"
#include "persistence.hpp"

#include <atomic>
#include <csignal>
#include <pthread.h>
#include <poll.h>
#include <stdexcept>

#include <cerrno>
#include <charconv>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <sstream>
#include <netinet/in.h>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
using namespace renzy;
using namespace renzy::wire;

Frame handle(Cache& cache, const Frame& frame,
             renzy::server::Persistence& persistence, Cache::Clock::time_point started,
             Cache::Delta* delta) {
    const auto& body = frame.body;
    switch (frame.code) {
        case Ping:
            return body.empty() ? Frame{Ok, "PONG"} : Frame{Invalid, ""};
        case Get: {
            if (body.empty()) return {Invalid, ""};
            auto result = cache.get(body);
            return result ? Frame{Ok, *result} : Frame{Missing, ""};
        }
        case Set: {
            if (body.size() < 12) return {Invalid, ""};
            const auto key_length = read32(body.data());
            const auto ttl_ms = read64(body.data() + 4);
            if (!key_length || key_length > body.size() - 12 ||
                ttl_ms > static_cast<std::uint64_t>(
                    std::numeric_limits<Cache::Duration::rep>::max())) return {Rejected, ""};
            std::optional<Cache::Duration> ttl;
            if (ttl_ms) ttl = Cache::Duration(static_cast<Cache::Duration::rep>(ttl_ms));
            return {cache.put(body.substr(12, key_length),
                              body.substr(12 + key_length), ttl, delta) ? Ok : Rejected, ""};
        }
        case Del:
            if (body.empty()) return {Invalid, ""};
            if (delta) delta->key = body;
            return {cache.erase(body) ? Ok : Missing, ""};
        case Stats: {
            if (!body.empty()) return {Invalid, ""};
            const auto s = cache.stats();
            std::string result;
            for (auto n : {static_cast<std::uint64_t>(s.entries),
                           static_cast<std::uint64_t>(s.payload_bytes),
                           s.hits, s.misses, s.evictions, s.expirations}) append64(result, n);
            return {Ok, result};
        }
        case MGet: {
            if (body.size() < 4) return {Invalid, ""};
            const auto count = read32(body.data());
            if (!count || count > 64) return {Rejected, ""};
            std::size_t offset = 4;
            std::vector<std::string> keys;
            keys.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (body.size() - offset < 4) return {Invalid, ""};
                const auto size = read32(body.data() + offset);
                offset += 4;
                if (!size || size > body.size() - offset) return {Invalid, ""};
                keys.push_back(body.substr(offset, size));
                offset += size;
            }
            if (offset != body.size()) return {Invalid, ""};
            std::string result;
            append32(result, count);
            for (const auto& key : keys) {
                auto value = cache.get(key);
                const auto size = value ? value->size() : 0;
                if (result.size() > max_body - 5 || size > max_body - 5 - result.size()) {
                    return {Rejected, ""};
                }
                result.push_back(value ? Ok : Missing);
                append32(result, static_cast<std::uint32_t>(size));
                if (value) result += *value;
            }
            return {Ok, result};
        }
        case Metrics: {
            if (!body.empty()) return {Invalid, ""};
            const auto s = cache.stats();
            std::ostringstream out;
            out << "{\"version\":\"0.7.0\",\"entries\":" << s.entries
                << ",\"payload_bytes\":" << s.payload_bytes << ",\"hits\":" << s.hits
                << ",\"misses\":" << s.misses << ",\"evictions\":" << s.evictions
                << ",\"expirations\":" << s.expirations
                << ",\"uptime_seconds\":" << std::chrono::duration_cast<std::chrono::seconds>(
                    Cache::Clock::now() - started).count()
                << ",\"wal_enabled\":" << (persistence.journal_enabled() ? "true" : "false")
                << ",\"wal_bytes\":" << persistence.journal_bytes() << "}";
            return {Ok, out.str()};
        }
        default:
            return {Invalid, ""};
    }
}

bool matches(const std::string& expected, const std::string& supplied) {
    if (supplied.size() != expected.size()) return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        difference |= static_cast<unsigned char>(expected[i] ^ supplied[i]);
    }
    return difference == 0;
}

void worker(int listener, Cache& cache, const std::string& token,
            std::atomic<bool>& stopping, std::atomic<bool>& healthy,
            std::mutex& transaction, renzy::server::Persistence& persistence,
            Cache::Clock::time_point started) {
    while (!stopping.load()) {
        pollfd p{listener, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        int fd = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) continue;
        bool authenticated = token.empty();
        try {
            Frame frame;
            while (!stopping.load() && receive(fd, frame)) {
                if (stopping.load()) break;
                if (frame.code == Auth) {
                    authenticated = token.empty() || matches(token, frame.body);
                    if (!send(fd, authenticated ? Ok : Unauthorized, "") || !authenticated) break;
                } else if (!authenticated) {
                    (void)send(fd, Unauthorized, "");
                    break;
                } else {
                    Frame reply;
                    {
                        // WAL operations and checkpointing are serialized, not socket writes.
                        std::unique_lock<std::mutex> lock(transaction, std::defer_lock);
                        if (persistence.journal_enabled()) lock.lock();
                        if (stopping.load()) break;
                        try {
                            Cache::Delta delta;
                            reply = handle(cache, frame, persistence, started,
                                           persistence.journal_enabled() ? &delta : nullptr);
                            if ((frame.code == Set || frame.code == Del) && reply.code == Ok &&
                                !persistence.commit(cache, delta)) {
                                throw std::runtime_error("Journal commit failed");
                            }
                        } catch (...) {
                            if (persistence.journal_enabled()) {
                                healthy = false;
                                stopping = true;
                            }
                            throw;
                        }
                    }
                    if (!send(fd, reply.code, reply.body)) break;
                }
            }
        } catch (...) {
            // Drop only the affected connection.
        }
        ::close(fd);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        auto config = renzy::server::read_config(argc, argv);
        Cache cache(config.limits);
        renzy::server::Persistence persistence(config.snapshot, config.wal,
            static_cast<std::uint64_t>(config.wal_max_mb) * 1024 * 1024, config.limits);
        if (!persistence.restore(cache)) throw std::runtime_error("Snapshot or journal recovery failed; files preserved");

        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGINT);
        sigaddset(&signals, SIGTERM);
        if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0) {
            throw std::runtime_error("Cannot block termination signals");
        }

        int listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (listener < 0) throw std::runtime_error("Cannot create socket");
        int reuse = 1;
        (void)::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<std::uint16_t>(config.port));
        socklen_t size = sizeof(addr);
        if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), size) < 0 ||
            ::listen(listener, static_cast<int>(config.workers)) < 0 ||
            ::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &size) < 0) {
            ::close(listener);
            throw std::runtime_error("Cannot bind loopback listener");
        }

        std::atomic<bool> stopping{false};
        std::atomic<bool> healthy{true};
        std::mutex transaction;
        const auto started = Cache::Clock::now();
        std::vector<std::thread> pool;
        try {
            for (unsigned i = 0; i < config.workers; ++i) {
                pool.emplace_back(worker, listener, std::ref(cache),
                                  std::cref(config.token), std::ref(stopping), std::ref(healthy),
                                  std::ref(transaction), std::ref(persistence), started);
            }
        } catch (...) {
            stopping = true;
            for (auto& t : pool) t.join();
            ::close(listener);
            throw;
        }

        std::cout << "READY " << ntohs(addr.sin_port) << std::endl;
        auto interval = std::chrono::seconds(config.snapshot_interval);
        auto next_save = Cache::Clock::now() + interval;
        while (!stopping.load()) {
            timespec wait{0, 200000000};
            const int signal = sigtimedwait(&signals, nullptr, &wait);
            if (signal == SIGINT || signal == SIGTERM) stopping = true;
            else if (signal < 0 && errno != EAGAIN && errno != EINTR) stopping = true;
            if (!stopping.load() && !config.snapshot.empty() && interval.count() &&
                Cache::Clock::now() >= next_save) {
                bool saved = false;
                {
                    std::lock_guard<std::mutex> lock(transaction);
                    try {
                        if (healthy.load()) saved = persistence.store(cache);
                    } catch (...) {}
                    if (!saved && config.wal) { healthy = false; stopping = true; }
                }
                if (!saved) std::cerr << "Periodic snapshot failed\n";
                next_save = Cache::Clock::now() + interval;
            }
        }
        for (auto& thread : pool) thread.join();
        ::close(listener);
        if (!healthy.load()) throw std::runtime_error("Journal failed; server stopped without checkpoint");
        if (!persistence.store(cache)) throw std::runtime_error("Final snapshot failed");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
