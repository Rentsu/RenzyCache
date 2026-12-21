#pragma once

#include "renzy/cache.hpp"

#include <string>

namespace renzy::server {
std::string encode_delta(const Cache::Delta& delta);
bool decode_delta(const std::string& data, Cache::Delta& delta,
                  std::uint64_t max_entries);
} // namespace renzy::server
