#include "renzy/cache.hpp"
#include <chrono>
#include <iostream>

int main() {
    renzy::Cache cache;
    cache.put("weather:manila", "sunny", std::chrono::seconds(60));

    if (auto value = cache.get("weather:manila")) {
        std::cout << *value << '\n';
    }
}
