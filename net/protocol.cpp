#include "protocol.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace renzy::wire {
namespace {
using Clock = std::chrono::steady_clock;

bool ready(int fd, short events, Clock::time_point deadline) {
    while (Clock::now() < deadline) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - Clock::now()).count();
        pollfd p{fd, events, 0};
        int rc = ::poll(&p, 1, static_cast<int>(std::max<std::int64_t>(0, remaining)));
        if (rc > 0) return (p.revents & (events | POLLHUP | POLLERR)) != 0;
        if (rc == 0 || errno != EINTR) return false;
    }
    return false;
}

bool transfer(int fd, char* p, std::size_t n, bool writing, Clock::time_point deadline) {
    while (n) {
        if (!ready(fd, writing ? POLLOUT : POLLIN, deadline)) return false;
        auto count = writing
            ? ::send(fd, p, n, MSG_NOSIGNAL | MSG_DONTWAIT)
            : ::recv(fd, p, n, MSG_DONTWAIT);
        if (count == 0) return false;
        if (count < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
        p += count;
        n -= static_cast<std::size_t>(count);
    }
    return true;
}
} // namespace

void append32(std::string& out, std::uint32_t n) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>(n & 0xff));
        n >>= 8;
    }
}

void append64(std::string& out, std::uint64_t n) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>(n & 0xff));
        n >>= 8;
    }
}

std::uint32_t read32(const char* p) {
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i) {
        n |= static_cast<std::uint32_t>(static_cast<unsigned char>(p[i])) << (8 * i);
    }
    return n;
}

std::uint64_t read64(const char* p) {
    std::uint64_t n = 0;
    for (unsigned i = 0; i < 8; ++i) {
        n |= static_cast<std::uint64_t>(static_cast<unsigned char>(p[i])) << (8 * i);
    }
    return n;
}

bool receive(int fd, Frame& frame) {
    auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    char header[12]{};
    if (!transfer(fd, header, sizeof(header), false, deadline) ||
        std::memcmp(header, "RZC1", 4) || header[5] || header[6] || header[7]) {
        return false;
    }
    const auto size = read32(header + 8);
    if (size > max_body) return false;
    frame.code = static_cast<std::uint8_t>(header[4]);
    frame.body.resize(size);
    return transfer(fd, frame.body.data(), size, false, deadline);
}

bool send(int fd, std::uint8_t code, const std::string& body) {
    if (body.size() > max_body) return false;
    std::string frame("RZC1");
    frame.push_back(static_cast<char>(code));
    frame.append(3, '\0');
    append32(frame, static_cast<std::uint32_t>(body.size()));
    frame.append(body);
    auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    return transfer(fd, frame.data(), frame.size(), true, deadline);
}

int connect_local(std::uint16_t port) {
    if (port == 0) return -1;
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc < 0) {
        int error = 0;
        socklen_t size = sizeof(error);
        if (errno != EINPROGRESS ||
            !ready(fd, POLLOUT, Clock::now() + std::chrono::milliseconds(timeout_ms)) ||
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error != 0) {
            ::close(fd);
            return -1;
        }
    }
    return fd;
}

} // namespace renzy::wire
