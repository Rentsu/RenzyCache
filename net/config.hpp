#pragma once

#include "renzy/cache.hpp"

#include <string>

namespace renzy::server {

struct Config {
    unsigned port = 6380;
    unsigned workers = 16;
    unsigned snapshot_interval = 30;
    Cache::Limits limits{};
    bool wal = false;
    unsigned wal_max_mb = 64;
    std::string snapshot;
    std::string token_file;
    std::string token;
};

Config read_config(int argc, char** argv);

} // namespace renzy::server
