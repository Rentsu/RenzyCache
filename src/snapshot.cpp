#include "renzy/cache.hpp"

#include <array>
#include <cstring>
#include <istream>
#include <iterator>
#include <limits>
#include <ostream>

namespace renzy {
namespace {

constexpr char magic[] = "RZCACHE3";
constexpr char legacy_magic[] = "RZCACHE2";

std::uint64_t wall_ms() {
    auto ms = std::chrono::duration_cast<Cache::Duration>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return ms > 0 ? static_cast<std::uint64_t>(ms) : 0;
}
constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

void hash_bytes(std::uint64_t& hash, const char* bytes, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= static_cast<unsigned char>(bytes[i]);
        hash *= fnv_prime;
    }
}

struct Writer {
    std::ostream& out;
    std::uint64_t hash = fnv_offset;

    bool bytes(const char* p, std::size_t n, bool hashed = true) {
        if (n > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
            return false;
        }
        if (!out.write(p, static_cast<std::streamsize>(n))) {
            return false;
        }
        if (hashed) {
            hash_bytes(hash, p, n);
        }
        return true;
    }

    bool number(std::uint64_t n, bool hashed = true) {
        std::array<char, 8> buffer{};
        for (auto& byte : buffer) {
            byte = static_cast<char>(n & 0xff);
            n >>= 8;
        }
        return bytes(buffer.data(), buffer.size(), hashed);
    }
};

struct Reader {
    std::istream& in;
    std::uint64_t hash = fnv_offset;

    bool bytes(char* p, std::size_t n, bool hashed = true) {
        if (n > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
            return false;
        }
        if (!in.read(p, static_cast<std::streamsize>(n))) {
            return false;
        }
        if (hashed) {
            hash_bytes(hash, p, n);
        }
        return true;
    }

    bool number(std::uint64_t& n, bool hashed = true) {
        std::array<char, 8> buffer{};
        if (!bytes(buffer.data(), buffer.size(), hashed)) {
            return false;
        }
        n = 0;
        for (std::size_t i = 0; i < buffer.size(); ++i) {
            n |= static_cast<std::uint64_t>(
                static_cast<unsigned char>(buffer[i])) << (i * 8);
        }
        return true;
    }
};

} // namespace

bool Cache::save(std::ostream& output) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    purge_locked(now);
    Writer writer{output};

    if (!writer.bytes(magic, sizeof(magic) - 1) ||
        !writer.number(wall_ms()) || !writer.number(entries_.size())) {
        return false;
    }

    // Snapshot order is MRU to LRU. Zero TTL denotes a non-expiring entry.
    for (const auto& key : order_) {
        const auto& entry = entries_.at(key);
        const auto ttl = entry.expires
            ? static_cast<std::uint64_t>(std::chrono::ceil<Duration>(*entry.expires - now).count())
            : 0;
        if (!writer.number(key.size()) || !writer.number(entry.value.size()) ||
            !writer.number(ttl) || !writer.number(entry.frequency) ||
            !writer.bytes(key.data(), key.size()) ||
            !writer.bytes(entry.value.data(), entry.value.size())) {
            return false;
        }
    }
    return writer.number(writer.hash, false);
}

bool Cache::load(std::istream& input) {
    // Parse into a temporary cache. Never change live entries on invalid input.
    Cache restored(limits_);
    Reader reader{input};
    std::array<char, sizeof(magic) - 1> header{};
    std::uint64_t count = 0;
    if (!reader.bytes(header.data(), header.size())) return false;
    const bool legacy = std::memcmp(header.data(), legacy_magic, header.size()) == 0;
    if (!legacy && std::memcmp(header.data(), magic, header.size()) != 0) return false;
    std::uint64_t saved_at = 0;
    if (!legacy && !reader.number(saved_at)) return false;
    if (!reader.number(count) || count > limits_.entries) return false;
    const auto wall = wall_ms();
    const auto elapsed = !legacy && wall > saved_at ? wall - saved_at : 0;

    const auto now = Clock::now();
    const auto max_ttl = std::chrono::duration_cast<Duration>(
        Clock::time_point::max() - now).count();

    for (std::uint64_t i = 0; i < count; ++i) {
        std::uint64_t key_size = 0, value_size = 0, ttl = 0, frequency = 0;
        if (!reader.number(key_size) || !reader.number(value_size) ||
            !reader.number(ttl) || !reader.number(frequency) || !key_size ||
            !frequency || ttl >= static_cast<std::uint64_t>(max_ttl)) {
            return false;
        }

        const auto free = limits_.payload_bytes - restored.stats_.payload_bytes;
        if (key_size > free || value_size > free - key_size ||
            key_size > std::string{}.max_size() || value_size > std::string{}.max_size()) {
            return false;
        }

        std::string key(static_cast<std::size_t>(key_size), '\0');
        std::string value(static_cast<std::size_t>(value_size), '\0');
        if (!reader.bytes(key.data(), key.size()) ||
            !reader.bytes(value.data(), value.size()) ||
            restored.entries_.find(key) != restored.entries_.end()) {
            return false;
        }

        std::optional<Clock::time_point> deadline;
        if (ttl) {
            const auto remaining = ttl > elapsed ? ttl - elapsed : 0;
            deadline = now + Duration(static_cast<Duration::rep>(remaining));
        }
        restored.order_.push_back(key);
        auto order = std::prev(restored.order_.end());
        restored.entries_.emplace(
            std::move(key), Entry{std::move(value), deadline, order, frequency});
        restored.remember_expiry(deadline);
        restored.stats_.payload_bytes += static_cast<std::size_t>(key_size + value_size);
    }

    std::uint64_t checksum = 0;
    if (!reader.number(checksum, false) || checksum != reader.hash ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        return false;
    }

    restored.purge_locked(Clock::now());

    // Swapping lists preserves iterators into their elements.
    std::lock_guard<std::mutex> lock(mutex_);
    order_.swap(restored.order_);
    entries_.swap(restored.entries_);
    stats_.payload_bytes = restored.stats_.payload_bytes;
    earliest_expiry_ = restored.earliest_expiry_;
    return true;
}

} // namespace renzy
