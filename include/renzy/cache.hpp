#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace renzy {

class Cache final {
public:
    using Clock = std::chrono::steady_clock;
    using Duration = std::chrono::milliseconds;

    enum class Policy { LRU, LFU };

    struct Limits {
        std::size_t entries = 1024;
        std::size_t payload_bytes = 16 * 1024 * 1024;
        Policy policy = Policy::LRU;
    };

    struct Stats {
        std::size_t entries = 0;
        std::size_t payload_bytes = 0;
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::uint64_t evictions = 0;
        std::uint64_t expirations = 0;
    };

    struct Delta {
        std::string key;
        std::string value;
        std::vector<std::string> removed;
        std::uint64_t expires_at_ms = 0; // 0 = permanent
        std::uint64_t frequency = 0; // 0 = deletion
    };

    Cache();
    explicit Cache(Limits limits);

    // TTL must be positive when provided. Rejected writes leave old values intact.
    bool put(std::string key, std::string value,
             std::optional<Duration> ttl = std::nullopt);
    bool put(std::string key, std::string value,
             std::optional<Duration> ttl, Delta* delta);
    // Recovery-only: restore exact recorded data, without choosing new victims.
    bool replay(const Delta& delta);
    std::optional<std::string> get(const std::string& key);
    bool erase(const std::string& key);
    std::size_t purge_expired();
    void clear();
    Stats stats();

    // Binary snapshot with timestamped TTLs; restores atomically in memory.
    bool save(std::ostream& output);
    bool load(std::istream& input);

private:
    struct Entry {
        std::string value;
        std::optional<Clock::time_point> expires;
        std::list<std::string>::iterator order;
        std::uint64_t frequency = 1;
    };

    using Map = std::unordered_map<std::string, Entry>;

    bool expired(const Entry& entry, Clock::time_point now) const;
    void remove(Map::iterator it);
    std::size_t purge_locked(Clock::time_point now, Delta* delta = nullptr);
    void remember_expiry(std::optional<Clock::time_point> deadline);
    void evict_one(Delta* delta);
    void touch(Entry& entry);

    Limits limits_;
    Stats stats_;
    std::mutex mutex_;
    std::list<std::string> order_; // most recently used first
    Map entries_;
    // Conservative lower bound: stale earlier deadlines only trigger an extra sweep.
    std::optional<Clock::time_point> earliest_expiry_;
};

} // namespace renzy
