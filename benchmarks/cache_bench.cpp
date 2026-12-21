#include "renzy/cache.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

int main() {
    using Clock = std::chrono::steady_clock;
    constexpr int count = 100000;
    renzy::Cache cache({count, 64 * 1024 * 1024});
    std::vector<std::string> keys;
    keys.reserve(count);
    for (int i = 0; i < count; ++i) {
        keys.emplace_back("key-" + std::to_string(i));
    }

    auto start = Clock::now();
    for (const auto& key : keys) {
        if (!cache.put(key, "benchmark-value")) return 1;
    }
    auto inserted = Clock::now();
    for (const auto& key : keys) {
        if (!cache.get(key)) return 2;
    }
    auto finished = Clock::now();
    const std::chrono::duration<double> write_time = inserted - start;
    const std::chrono::duration<double> read_time = finished - inserted;
    std::cout << "SET/s: " << count / write_time.count() << '\n'
              << "GET/s: " << count / read_time.count() << '\n'
              << "Entries: " << cache.stats().entries << '\n';
}
