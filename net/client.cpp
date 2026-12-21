#include "renzy/client.hpp"
#include "protocol.hpp"

#include <limits>
#include <stdexcept>
#include <utility>
#include <unistd.h>

namespace renzy {
namespace {
void require(bool condition) {
    if (!condition) throw std::runtime_error("RenzyCache protocol error");
}
} // namespace

Client::Client(std::uint16_t port) : fd_(wire::connect_local(port)) {
    if (fd_ < 0) throw std::runtime_error("RenzyCache connection failed");
}

Client::~Client() {
    if (fd_ >= 0) ::close(fd_);
}

Client::Reply Client::request(std::uint8_t command, const std::string& body) {
    if (fd_ < 0) throw std::runtime_error("RenzyCache connection closed");
    if (body.size() > wire::max_body) throw std::length_error("request too large");
    wire::Frame frame;
    try {
        if (wire::send(fd_, command, body) && wire::receive(fd_, frame) &&
            frame.code <= wire::Unauthorized) {
            return {frame.code, std::move(frame.body)};
        }
    } catch (...) {
        ::close(fd_);
        fd_ = -1;
        throw;
    }
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error("RenzyCache transport failure");
}

void Client::authenticate(const std::string& token) {
    auto r = request(wire::Auth, token);
    require(r.status == wire::Ok && r.body.empty());
}

void Client::ping() {
    auto r = request(wire::Ping, "");
    require(r.status == wire::Ok && r.body == "PONG");
}

bool Client::put(const std::string& key, const std::string& value,
                 std::optional<Cache::Duration> ttl) {
    if (key.empty() || key.size() > wire::max_body - 12 ||
        value.size() > wire::max_body - 12 - key.size() ||
        (ttl && ttl->count() <= 0)) return false;
    std::string body;
    wire::append32(body, static_cast<std::uint32_t>(key.size()));
    wire::append64(body, ttl ? static_cast<std::uint64_t>(ttl->count()) : 0);
    body += key;
    body += value;
    auto r = request(wire::Set, body);
    require(r.body.empty() && (r.status == wire::Ok || r.status == wire::Rejected));
    return r.status == wire::Ok;
}

std::optional<std::string> Client::get(const std::string& key) {
    auto r = request(wire::Get, key);
    require(r.status == wire::Ok || (r.status == wire::Missing && r.body.empty()));
    if (r.status == wire::Missing) return std::nullopt;
    return std::move(r.body);
}

bool Client::erase(const std::string& key) {
    auto r = request(wire::Del, key);
    require(r.body.empty() && (r.status == wire::Ok || r.status == wire::Missing));
    return r.status == wire::Ok;
}

std::vector<std::optional<std::string>> Client::mget(const std::vector<std::string>& keys) {
    if (keys.empty() || keys.size() > 64) throw std::invalid_argument("MGET key count");
    std::string body;
    wire::append32(body, static_cast<std::uint32_t>(keys.size()));
    for (const auto& key : keys) {
        if (key.empty() || body.size() > wire::max_body - 4 ||
            key.size() > wire::max_body - 4 - body.size()) {
            throw std::length_error("MGET request too large or empty key");
        }
        wire::append32(body, static_cast<std::uint32_t>(key.size()));
        body += key;
    }
    auto r = request(wire::MGet, body);
    require(r.status == wire::Ok && r.body.size() >= 4 &&
            wire::read32(r.body.data()) == keys.size());
    std::vector<std::optional<std::string>> result;
    std::size_t offset = 4;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        require(r.body.size() - offset >= 5);
        const auto status = static_cast<std::uint8_t>(r.body[offset]);
        const auto length = wire::read32(r.body.data() + offset + 1);
        offset += 5;
        require(length <= r.body.size() - offset);
        if (status == wire::Missing) {
            require(length == 0);
            result.emplace_back(std::nullopt);
        } else {
            require(status == wire::Ok);
            result.emplace_back(r.body.substr(offset, length));
        }
        offset += length;
    }
    require(offset == r.body.size());
    return result;
}

std::string Client::metrics() {
    auto r = request(wire::Metrics, "");
    require(r.status == wire::Ok);
    return std::move(r.body);
}

Cache::Stats Client::stats() {
    auto r = request(wire::Stats, "");
    require(r.status == wire::Ok && r.body.size() == 48);
    auto size = wire::read64(r.body.data());
    auto bytes = wire::read64(r.body.data() + 8);
    require(size <= std::numeric_limits<std::size_t>::max() &&
            bytes <= std::numeric_limits<std::size_t>::max());
    return {static_cast<std::size_t>(size), static_cast<std::size_t>(bytes),
            wire::read64(r.body.data() + 16), wire::read64(r.body.data() + 24),
            wire::read64(r.body.data() + 32), wire::read64(r.body.data() + 40)};
}

} // namespace renzy
