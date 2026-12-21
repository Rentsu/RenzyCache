#pragma once

#include "renzy/cache.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace renzy {

class Client final {
public:
    // Connects only to IPv4 loopback. Throws on transport/protocol errors.
    explicit Client(std::uint16_t port);
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void authenticate(const std::string& token);
    void ping();
    bool put(const std::string& key, const std::string& value,
             std::optional<Cache::Duration> ttl = std::nullopt);
    std::optional<std::string> get(const std::string& key);
    bool erase(const std::string& key);
    Cache::Stats stats();
    std::string metrics();
    std::vector<std::optional<std::string>> mget(const std::vector<std::string>& keys);

private:
    struct Reply {
        std::uint8_t status;
        std::string body;
    };

    Reply request(std::uint8_t command, const std::string& body);
    int fd_ = -1;
};

} // namespace renzy
