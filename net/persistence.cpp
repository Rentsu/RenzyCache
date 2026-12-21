#include "persistence.hpp"
#include "protocol.hpp"
#include "delta.hpp"

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace renzy::server {
namespace {

bool write_all(int fd, const std::string& data) {
    std::size_t offset = 0;
    while (offset < data.size()) {
        const auto n = ::write(fd, data.data() + offset, data.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

bool atomic_replace(const std::string& path, const std::string& data) {
    auto temporary = path + ".tmp.XXXXXX";
    int fd = ::mkstemp(temporary.data());
    if (fd < 0) return false;
    bool ok = write_all(fd, data) && ::fsync(fd) == 0;
    if (::close(fd) != 0) ok = false;
    if (!ok || ::rename(temporary.c_str(), path.c_str()) != 0) {
        ::unlink(temporary.c_str());
        return false;
    }
    auto parent = std::filesystem::path(path).parent_path();
    if (parent.empty()) parent = ".";
    const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) return false;
    ok = ::fsync(directory) == 0;
    ::close(directory);
    return ok;
}

std::string record(const std::string& image, const char* magic = "RZW1") {
    std::string data(magic);
    const auto size = static_cast<std::uint64_t>(image.size());
    wire::append64(data, size);
    wire::append64(data, ~size);
    data += image;
    return data;
}

bool encode(Cache& cache, std::string& image) {
    std::ostringstream output(std::ios::binary);
    if (!cache.save(output)) return false;
    image = output.str();
    return true;
}

} // namespace

Persistence::Persistence(std::string path, bool wal, std::uint64_t wal_limit,
                         Cache::Limits limits)
    : path_(std::move(path)), wal_path_(path_ + ".wal"), wal_(wal),
      wal_limit_(wal_limit),
      max_image_(static_cast<std::uint64_t>(limits.payload_bytes) +
                 32ULL * limits.entries + 32),
      max_delta_(2ULL * limits.payload_bytes + 8ULL * limits.entries + 48),
      max_entries_(limits.entries) {
    if (path_.empty()) return;
    const auto lock_path = path_ + ".lock";
    lock_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock_ < 0 || ::flock(lock_, LOCK_EX | LOCK_NB) < 0) {
        if (lock_ >= 0) ::close(lock_);
        throw std::runtime_error("Cannot lock snapshot");
    }
}

Persistence::~Persistence() {
    if (lock_ >= 0) ::close(lock_);
}

bool Persistence::replay(Cache& cache) {
    std::ifstream in(wal_path_, std::ios::binary);
    if (!in) return false;
    bool found = false;
    while (true) {
        char header[20]{};
        in.read(header, sizeof(header));
        if (in.gcount() != sizeof(header)) {
            if (in.bad() || !in.eof()) return false;
            break; // Partial final header or clean EOF.
        }
        const auto size = wire::read64(header + 4);
        const auto inverse = wire::read64(header + 12);
        const auto magic = std::string(header, 4);
        const bool full = magic == "RZW1";
        if ((!full && magic != "RZD1") || inverse != ~size ||
            size < (full ? 24 : 48) || size > (full ? max_image_ : max_delta_)) return false;
        std::string image(static_cast<std::size_t>(size), '\0');
        in.read(image.data(), static_cast<std::streamsize>(size));
        if (static_cast<std::uint64_t>(in.gcount()) != size) {
            if (in.bad() || !in.eof()) return false;
            break; // Torn final image.
        }
        if (full) {
            std::istringstream snapshot(image, std::ios::binary);
            if (!cache.load(snapshot)) return false;
            found = true;
        } else {
            Cache::Delta delta;
            if (!found || !decode_delta(image, delta, max_entries_) || !cache.replay(delta)) return false;
        }
    }
    // Rewrite the last complete image to remove any torn tail before accepting writes.
    std::string image;
    return found && encode(cache, image) && compact(image);
}

bool Persistence::restore(Cache& cache) {
    if (path_.empty()) return !wal_;
    std::error_code error;
    const auto has_wal = std::filesystem::exists(wal_path_, error);
    if (error) return false;
    if (has_wal) {
        if (!wal_ || !std::filesystem::is_regular_file(wal_path_, error) || error) return false;
        return replay(cache);
    }
    const auto exists = std::filesystem::exists(path_, error);
    if (error) return false;
    if (exists) {
        if (!std::filesystem::is_regular_file(path_, error) || error) return false;
        std::ifstream in(path_, std::ios::binary);
        if (!in || !cache.load(in)) return false;
    }
    if (!wal_) return true;
    std::string image;
    return encode(cache, image) && compact(image);
}

bool Persistence::compact(const std::string& image) {
    const auto data = record(image);
    if (!atomic_replace(wal_path_, data)) return false;
    wal_bytes_ = data.size();
    return true;
}

bool Persistence::commit(Cache& cache, const Cache::Delta& delta) {
    if (!wal_) return true;
    const auto data = record(encode_delta(delta), "RZD1");
    if (wal_bytes_ > wal_limit_ || data.size() > wal_limit_ - wal_bytes_) {
        std::string image;
        return encode(cache, image) && compact(image);
    }
    int fd = ::open(wal_path_.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    bool ok = write_all(fd, data) && ::fsync(fd) == 0;
    if (::close(fd) != 0) ok = false;
    if (ok) wal_bytes_ += data.size();
    return ok;
}

bool Persistence::store(Cache& cache) {
    if (path_.empty()) return true;
    std::string image;
    if (!encode(cache, image) || !atomic_replace(path_, image)) return false;
    return !wal_ || compact(image);
}

} // namespace renzy::server
