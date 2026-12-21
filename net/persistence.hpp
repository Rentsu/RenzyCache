#pragma once

#include "renzy/cache.hpp"

#include <string>

namespace renzy::server {

class Persistence final {
public:
    explicit Persistence(std::string path, bool wal = false,
                         std::uint64_t wal_limit = 64 * 1024 * 1024,
                         Cache::Limits limits = {});
    ~Persistence();
    Persistence(const Persistence&) = delete;
    Persistence& operator=(const Persistence&) = delete;

    bool restore(Cache& cache);
    bool store(Cache& cache);
    bool commit(Cache& cache, const Cache::Delta& delta);
    bool journal_enabled() const { return wal_; }
    std::uint64_t journal_bytes() const { return wal_bytes_; }

private:
    bool replay(Cache& cache);
    bool compact(const std::string& image);

    std::string path_;
    std::string wal_path_;
    bool wal_;
    std::uint64_t wal_limit_;
    std::uint64_t max_image_;
    std::uint64_t max_delta_;
    std::uint64_t max_entries_;
    std::uint64_t wal_bytes_ = 0;
    int lock_ = -1;
};

} // namespace renzy::server
