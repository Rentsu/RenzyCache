#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace renzy::wire {

constexpr std::size_t max_body = 1024 * 1024;
constexpr int timeout_ms = 5000;
enum Command : std::uint8_t { Ping = 1, Get, Set, Del, Stats, Auth, Metrics, MGet };
enum Status : std::uint8_t { Ok = 0, Missing, Rejected, Invalid, Unauthorized };

struct Frame {
    std::uint8_t code = 0;
    std::string body;
};

void append32(std::string& out, std::uint32_t n);
void append64(std::string& out, std::uint64_t n);
std::uint32_t read32(const char* p);
std::uint64_t read64(const char* p);
bool receive(int fd, Frame& frame);
bool send(int fd, std::uint8_t code, const std::string& body);
int connect_local(std::uint16_t port);

} // namespace renzy::wire
