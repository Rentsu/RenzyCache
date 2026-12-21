#include "renzy/client.hpp"
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>

void check(bool value) {
    if (!value) throw std::runtime_error("client integration failed");
}

int main(int argc, char** argv) {
    using namespace std::chrono_literals;
    if (argc != 2 && argc != 3) return 1;
    renzy::Client c(static_cast<std::uint16_t>(std::stoi(argv[1])));
    if (argc == 3) c.authenticate(argv[2]);
    c.ping();
    std::string key("bin\0key", 7), value("a\0b", 3);
    check(c.put(key, value));
    check(c.get(key) == value);
    check(c.erase(key));
    check(!c.get(key));
    check(!c.erase(key));
    check(c.put("ttl", "value", 10ms));
    std::this_thread::sleep_for(50ms);
    check(!c.get("ttl"));
    check(c.put("empty", ""));
    check(c.get("empty") == "");
    auto batch = c.mget({"empty", "missing", "empty"});
    check(batch.size() == 3 && batch[0] == "" && !batch[1] && batch[2] == "");
    check(c.stats().hits >= 2);
    check(!c.put("bad", "value", 0ms));
    check(!c.put("oversize", std::string(1024 * 1024, 'x')));
}
