#include "renzy/cache.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <sstream>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

#define CHECK(expression) do { if (!(expression)) { \
    std::cerr << "Failed at line " << __LINE__ << ": " << #expression << '\n'; \
    std::exit(1); } } while (false)

int main() {
    {
        renzy::Cache c({2, 100});
        CHECK(c.put("a", "one"));
        CHECK(c.put("b", "two"));
        CHECK(c.get("a") == "one");
        CHECK(c.put("c", "three"));
        CHECK(!c.get("b"));
        CHECK(c.get("a") == "one");
        CHECK(c.get("c") == "three");
        CHECK(c.stats().evictions == 1);
        CHECK(c.stats().payload_bytes == 10);
        CHECK(c.put("a", ""));
        CHECK(c.get("a") == "");
        CHECK(c.stats().payload_bytes == 7);
        CHECK(c.erase("a"));
        CHECK(!c.erase("a"));
        c.clear();
        CHECK(c.stats().entries == 0);
        CHECK(c.stats().payload_bytes == 0);
    }
    {
        renzy::Cache c({10, 8});
        CHECK(c.put("a", "123"));
        CHECK(c.put("b", "456"));
        CHECK(!c.put("a", "12345678"));
        CHECK(c.get("a") == "123");
        CHECK(c.put("a", "1234567"));
        CHECK(!c.get("b"));
        CHECK(c.stats().payload_bytes == 8);
        CHECK(!c.put("", "v"));
        CHECK(!c.put("a", "x", 0ms));
        CHECK(!c.put("a", "x", -1ms));
        CHECK(!c.put("a", "x", renzy::Cache::Duration::max()));
        CHECK(c.get("a") == "1234567");
    }
    {
        renzy::Cache c({2, 100});
        CHECK(c.put("live", "yes"));
        CHECK(c.put("ttl", "temporary", 5ms));
        std::this_thread::sleep_for(25ms);
        CHECK(c.put("new", "yes"));
        CHECK(!c.get("ttl"));
        CHECK(c.get("live") == "yes");
        CHECK(c.stats().expirations == 1);
        CHECK(c.stats().evictions == 0);
        CHECK(c.put("new", "temporary", 5ms));
        std::this_thread::sleep_for(25ms);
        CHECK(!c.get("new"));
        CHECK(c.stats().expirations == 2);
        CHECK(c.put("x", "y", 5ms));
        std::this_thread::sleep_for(25ms);
        CHECK(c.purge_expired() == 1);
    }
    {
        renzy::Cache c({10000, 1024 * 1024});
        std::atomic<bool> ok{true};
        std::vector<std::thread> workers;
        for (int worker = 0; worker < 8; ++worker) {
            workers.emplace_back([&, worker] {
                for (int i = 0; i < 1000; ++i) {
                    auto key = std::to_string(worker) + ":" + std::to_string(i);
                    if (!c.put(key, key) || c.get(key) != key) {
                        ok = false;
                    }
                }
            });
        }
        for (auto& worker : workers) {
            worker.join();
        }
        CHECK(ok);
        CHECK(c.stats().entries == 8000);
        CHECK(c.stats().hits == 8000);
        CHECK(c.stats().misses == 0);
    }
    {
        renzy::Cache c({20, 200});
        std::mt19937 random(42);
        for (int i = 0; i < 10000; ++i) {
            const auto key = std::to_string(random() % 50);
            const auto op = random() % 3;
            if (op == 0) {
                CHECK(c.put(key, std::string(random() % 30, 'x')));
            } else if (op == 1) {
                c.get(key);
            } else {
                c.erase(key);
            }
            auto s = c.stats();
            CHECK(s.entries <= 20);
            CHECK(s.payload_bytes <= 200);
        }
    }
    {
        bool rejected = false;
        try {
            renzy::Cache invalid({0, 10});
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);
    }
    {
        renzy::Cache c({3, 100, renzy::Cache::Policy::LFU});
        CHECK(c.put("a", "a"));
        CHECK(c.put("b", "b"));
        CHECK(c.put("c", "c"));
        CHECK(c.get("a"));
        CHECK(c.get("a"));
        CHECK(c.get("b"));
        CHECK(c.put("d", "d"));
        CHECK(!c.get("c"));
        CHECK(c.get("a"));
        CHECK(c.get("b"));
        CHECK(c.stats().evictions == 1);
    }
    {
        renzy::Cache c({3, 100, renzy::Cache::Policy::LFU});
        CHECK(c.put("oldest", "v"));
        CHECK(c.put("middle", "v"));
        CHECK(c.put("latest", "v"));
        CHECK(c.put("new", "v"));
        CHECK(!c.get("oldest"));
    }
    {
        renzy::Cache source({4, 256, renzy::Cache::Policy::LFU});
        CHECK(source.put("hot", std::string("a\0b", 3)));
        CHECK(source.put("cold", "v"));
        CHECK(source.get("hot"));
        CHECK(source.get("hot"));
        CHECK(source.put("ttl", "temporary", 1s));
        std::stringstream encoded;
        CHECK(source.save(encoded));
        const auto bytes = encoded.str();

        renzy::Cache target({4, 256, renzy::Cache::Policy::LFU});
        CHECK(target.put("old", "gone"));
        CHECK(target.load(encoded));
        CHECK(!target.get("old"));
        CHECK(target.get("hot") == std::string("a\0b", 3));
        CHECK(target.get("ttl") == "temporary");
        CHECK(target.put("next", "x"));
        CHECK(target.put("other", "y"));
        CHECK(!target.get("cold"));
        CHECK(target.get("hot"));

        for (std::size_t n = 0; n < bytes.size(); ++n) {
            std::istringstream partial(bytes.substr(0, n));
            CHECK(!target.load(partial));
        }
        auto corrupted = bytes;
        corrupted[corrupted.size() - 9] ^= 1;
        std::istringstream bad(corrupted);
        CHECK(!target.load(bad));
        std::istringstream trailing(bytes + "x");
        CHECK(!target.load(trailing));
        CHECK(target.get("hot"));
        renzy::Cache small({1, 2});
        std::istringstream too_large(bytes);
        CHECK(!small.load(too_large));
    }
    {
        renzy::Cache c({2, 100});
        CHECK(c.put("a", "v"));
        CHECK(c.put("b", "v"));
        CHECK(c.get("a"));
        std::stringstream snapshot;
        CHECK(c.save(snapshot));
        renzy::Cache restored({2, 100});
        CHECK(restored.load(snapshot));
        CHECK(restored.put("c", "v"));
        CHECK(!restored.get("b"));
        CHECK(restored.get("a"));
    }
    {
        renzy::Cache c;
        CHECK(c.put("legacy", "value"));
        std::stringstream snapshot;
        CHECK(c.save(snapshot));
        auto bytes = snapshot.str();
        bytes[7] = '2';
        bytes.erase(8, 8);
        bytes.resize(bytes.size() - 8);
        std::uint64_t hash = 14695981039346656037ULL;
        for (unsigned char b : bytes) {
            hash ^= b;
            hash *= 1099511628211ULL;
        }
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<char>(hash & 255));
            hash >>= 8;
        }
        std::istringstream legacy(bytes);
        renzy::Cache restored;
        CHECK(restored.load(legacy));
        CHECK(restored.get("legacy") == "value");
    }
    {
        renzy::Cache c;
        CHECK(c.put("temporary", "value", 20ms));
        std::stringstream snapshot;
        CHECK(c.save(snapshot));
        std::this_thread::sleep_for(50ms);
        renzy::Cache restored;
        CHECK(restored.load(snapshot));
        CHECK(!restored.get("temporary"));
    }
    {
        renzy::Cache c({5, 1000});
        CHECK(c.put("old", "v", 5ms));
        CHECK(c.put("old", "permanent"));
        CHECK(c.put("late", "v", 100ms));
        std::this_thread::sleep_for(20ms);
        CHECK(c.purge_expired() == 0);
        CHECK(c.get("old") == "permanent");
        CHECK(c.put("early", "v", 5ms));
        std::this_thread::sleep_for(20ms);
        CHECK(c.purge_expired() == 1);
        CHECK(c.get("late") == "v");
        CHECK(c.erase("late"));
        c.clear();
        CHECK(c.put("fresh", "v", 5ms));
        std::this_thread::sleep_for(20ms);
        CHECK(c.stats().entries == 0);
    }
    {
        renzy::Cache c;
        CHECK(c.put("saved", "v", 75ms));
        std::stringstream snapshot;
        CHECK(c.save(snapshot));
        renzy::Cache restored;
        CHECK(restored.put("existing", "v"));
        CHECK(restored.load(snapshot));
        std::this_thread::sleep_for(100ms);
        CHECK(restored.purge_expired() == 1);
        CHECK(restored.stats().entries == 0);
    }
    {
        renzy::Cache source;
        renzy::Cache::Delta delta;
        CHECK(source.put("delta", "v", 50ms, &delta));
        renzy::Cache restored;
        CHECK(restored.replay(delta));
        std::this_thread::sleep_for(75ms);
        CHECK(restored.stats().entries == 0);
    }
    std::cout << "All cache tests passed.\n";
}
