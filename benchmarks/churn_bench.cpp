#include "renzy/cache.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

int main() {
    constexpr int capacity = 4096;
    constexpr int operations = 50000;
    std::vector<std::string> keys;
    keys.reserve(capacity + operations);
    for (int i = 0; i < capacity + operations; ++i) {
        keys.emplace_back("key-" + std::to_string(i));
    }

    for (bool with_ttl : {false, true}) {
        renzy::Cache cache({capacity, 8 * 1024 * 1024});
        const std::optional<renzy::Cache::Duration> ttl = with_ttl
            ? std::optional<renzy::Cache::Duration>(std::chrono::minutes(5))
            : std::nullopt;
        for (int i = 0; i < capacity; ++i) {
            if (!cache.put(keys[i], "data", ttl)) return 1;
        }
        const auto start = renzy::Cache::Clock::now();
        for (int i = capacity; i < capacity + operations; ++i) {
            if (!cache.put(keys[i], "data", ttl)) return 2;
        }
        const std::chrono::duration<double> elapsed = renzy::Cache::Clock::now() - start;
        if (cache.stats().evictions != operations || cache.stats().entries != capacity) return 3;
        std::cout << (with_ttl ? "TTL" : "Permanent")
                  << " churn SET/s: " << static_cast<long long>(operations / elapsed.count())
                  << '\n';
    }
}
