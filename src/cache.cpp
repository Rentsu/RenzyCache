#include "renzy/cache.hpp"

#include <limits>
#include <stdexcept>
#include <utility>

namespace renzy {
namespace {
std::uint64_t wall_ms() {
    const auto ms = std::chrono::duration_cast<Cache::Duration>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return ms > 0 ? static_cast<std::uint64_t>(ms) : 0;
}
} // namespace

Cache::Cache() : Cache(Limits{}) {}

Cache::Cache(Limits limits) : limits_(limits) {
    if (limits.entries == 0 || limits.payload_bytes == 0) {
        throw std::invalid_argument("cache limits must be positive");
    }
}

bool Cache::expired(const Entry& entry, Clock::time_point now) const {
    return entry.expires && now >= *entry.expires;
}

void Cache::remove(Map::iterator it) {
    stats_.payload_bytes -= it->first.size() + it->second.value.size();
    order_.erase(it->second.order);
    entries_.erase(it);
}

void Cache::remember_expiry(std::optional<Clock::time_point> deadline) {
    if (deadline && (!earliest_expiry_ || *deadline < *earliest_expiry_)) {
        earliest_expiry_ = deadline;
    }
}

std::size_t Cache::purge_locked(Clock::time_point now, Delta* delta) {
    if (!earliest_expiry_ || now < *earliest_expiry_) return 0;

    earliest_expiry_.reset();
    std::size_t count = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (expired(it->second, now)) {
            auto victim = it++;
            if (delta) delta->removed.push_back(victim->first);
            remove(victim);
            ++count;
        } else {
            remember_expiry(it->second.expires);
            ++it;
        }
    }
    stats_.expirations += count;
    return count;
}

void Cache::touch(Entry& entry) {
    order_.splice(order_.begin(), order_, entry.order);
    if (entry.frequency != std::numeric_limits<std::uint64_t>::max()) {
        ++entry.frequency;
    }
}

void Cache::evict_one(Delta* delta) {
    auto victim = entries_.find(order_.back());
    if (limits_.policy == Policy::LFU) {
        // Oldest wins ties. The newly written MRU entry is protected.
        for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
            auto candidate = entries_.find(*it);
            if (candidate->second.order == order_.begin()) {
                continue;
            }
            if (candidate->second.frequency < victim->second.frequency) {
                victim = candidate;
            }
        }
    }
    if (delta) delta->removed.push_back(victim->first);
    remove(victim);
    ++stats_.evictions;
}

bool Cache::put(std::string key, std::string value,
                std::optional<Duration> ttl) {
    return put(std::move(key), std::move(value), ttl, nullptr);
}

bool Cache::put(std::string key, std::string value,
                std::optional<Duration> ttl, Delta* delta) {
    if (key.empty() || key.size() > limits_.payload_bytes ||
        value.size() > limits_.payload_bytes - key.size() ||
        (ttl && *ttl <= Duration::zero())) {
        return false;
    }

    const auto bytes = key.size() + value.size();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    std::optional<Clock::time_point> deadline;
    if (ttl) {
        const auto remaining = std::chrono::duration_cast<Duration>(
            Clock::time_point::max() - now);
        if (*ttl >= remaining) {
            return false;
        }
        deadline = now + *ttl;
    }

    if (delta) {
        *delta = Delta{};
        delta->key = key;
        delta->value = value;
        if (ttl) delta->expires_at_ms = wall_ms() + static_cast<std::uint64_t>(ttl->count());
    }

    auto existing = entries_.find(key);
    if (existing != entries_.end() && expired(existing->second, now)) {
        remove(existing);
        ++stats_.expirations;
        existing = entries_.end();
    }
    const bool replacing = existing != entries_.end();
    if (replacing) {
        stats_.payload_bytes -= existing->first.size() + existing->second.value.size();
        existing->second.value = std::move(value);
        existing->second.expires = deadline;
        touch(existing->second);
    } else {
        order_.push_front(key);
        try {
            entries_.emplace(std::move(key),
                             Entry{std::move(value), deadline, order_.begin()});
        } catch (...) {
            order_.pop_front();
            throw;
        }
    }

    remember_expiry(deadline);

    // Use subtraction instead of addition until the byte budget is available.
    // The new entry is always MRU, so other entries are removed first.
    if (entries_.size() > limits_.entries ||
        stats_.payload_bytes > limits_.payload_bytes - bytes) {
        // The MRU write has a future deadline (or none), so it cannot be purged
        // at this same timestamp before its payload is accounted for.
        purge_locked(now, delta);
        while (entries_.size() > limits_.entries ||
               stats_.payload_bytes > limits_.payload_bytes - bytes) {
            evict_one(delta);
        }
    }

    stats_.payload_bytes += bytes;
    if (delta) delta->frequency = entries_.at(order_.front()).frequency;
    return true;
}

bool Cache::replay(const Delta& delta) {
    if (delta.key.empty() || delta.key.size() > limits_.payload_bytes ||
        delta.value.size() > limits_.payload_bytes - delta.key.size() ||
        delta.removed.size() > limits_.entries ||
        (!delta.frequency && (!delta.value.empty() || delta.expires_at_ms || !delta.removed.empty()))) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    const auto wall = wall_ms();
    std::optional<Clock::time_point> deadline;
    if (delta.expires_at_ms > wall) {
        const auto remaining = delta.expires_at_ms - wall;
        const auto max = std::chrono::duration_cast<Duration>(Clock::time_point::max() - now).count();
        if (remaining >= static_cast<std::uint64_t>(max)) return false;
        deadline = now + Duration(static_cast<Duration::rep>(remaining));
    }
    purge_locked(now);
    // Replay records are validated at startup; no replacement eviction is permitted.
    for (const auto& key : delta.removed) {
        if (key.empty() || key == delta.key) return false;
        auto it = entries_.find(key);
        if (it != entries_.end()) remove(it);
    }
    auto existing = entries_.find(delta.key);
    if (existing != entries_.end()) remove(existing);
    if (!delta.frequency || (delta.expires_at_ms && !deadline)) return true;

    const auto bytes = delta.key.size() + delta.value.size();
    if (entries_.size() >= limits_.entries ||
        bytes > limits_.payload_bytes - stats_.payload_bytes) return false;
    order_.push_front(delta.key);
    try {
        entries_.emplace(delta.key, Entry{delta.value, deadline, order_.begin(), delta.frequency});
    } catch (...) {
        order_.pop_front();
        throw;
    }
    remember_expiry(deadline);
    stats_.payload_bytes += bytes;
    return true;
}

std::optional<std::string> Cache::get(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        ++stats_.misses;
        return std::nullopt;
    }
    if (expired(it->second, Clock::now())) {
        remove(it);
        ++stats_.expirations;
        ++stats_.misses;
        return std::nullopt;
    }
    auto result = it->second.value;
    touch(it->second);
    ++stats_.hits;
    return result;
}

bool Cache::erase(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    const bool live = !expired(it->second, Clock::now());
    if (!live) {
        ++stats_.expirations;
    }
    remove(it);
    return live;
}

std::size_t Cache::purge_expired() {
    std::lock_guard<std::mutex> lock(mutex_);
    return purge_locked(Clock::now());
}

void Cache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    order_.clear();
    earliest_expiry_.reset();
    stats_.payload_bytes = 0;
}

Cache::Stats Cache::stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    purge_locked(Clock::now());
    auto result = stats_;
    result.entries = entries_.size();
    return result;
}

} // namespace renzy
