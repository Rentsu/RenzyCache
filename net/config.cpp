#include "config.hpp"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unordered_set>

namespace renzy::server {
namespace {

std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

unsigned number(std::string_view value, unsigned min, unsigned max) {
    unsigned result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
        result < min || result > max) {
        throw std::runtime_error("Invalid numeric configuration value");
    }
    return result;
}

void assign(Config& config, const std::string& key, const std::string& value) {
    if (key == "port") config.port = number(value, 0, 65535);
    else if (key == "workers") config.workers = number(value, 1, 64);
    else if (key == "snapshot_interval") config.snapshot_interval = number(value, 0, 86400);
    else if (key == "max_entries") config.limits.entries = number(value, 1, 1000000);
    else if (key == "max_payload_mb") {
        config.limits.payload_bytes = static_cast<std::size_t>(number(value, 1, 1024)) * 1024 * 1024;
    } else if (key == "policy") {
        if (value == "lru") config.limits.policy = Cache::Policy::LRU;
        else if (value == "lfu") config.limits.policy = Cache::Policy::LFU;
        else throw std::runtime_error("Invalid policy");
    } else if (key == "wal") {
        if (value == "true") config.wal = true;
        else if (value == "false") config.wal = false;
        else throw std::runtime_error("Invalid WAL flag");
    } else if (key == "wal_max_mb") config.wal_max_mb = number(value, 1, 4096);
    else if (key == "snapshot") config.snapshot = value;
    else if (key == "token_file") config.token_file = value;
    else throw std::runtime_error("Unknown configuration key");
}

} // namespace

Config read_config(int argc, char** argv) {
    Config config;
    if (argc == 2) {
        config.port = number(argv[1], 0, 65535);
    } else if (argc == 3 && std::string_view(argv[1]) == "--config") {
        std::ifstream file(argv[2]);
        if (!file) throw std::runtime_error("Cannot read config");
        std::unordered_set<std::string> seen;
        std::string line;
        while (std::getline(file, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            const auto equals = line.find('=');
            if (equals == std::string::npos) throw std::runtime_error("Malformed config");
            auto key = trim(line.substr(0, equals));
            if (!seen.insert(key).second) throw std::runtime_error("Duplicate config key");
            assign(config, key, trim(line.substr(equals + 1)));
        }
        if (file.bad()) throw std::runtime_error("Config read failed");
    } else if (argc != 1) {
        throw std::runtime_error("Usage: renzycache_server [port | --config file]");
    }

    if (config.wal && config.snapshot.empty()) throw std::runtime_error("WAL requires snapshot path");
    if (!config.token_file.empty()) {
        struct stat st{};
        if (::stat(config.token_file.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
            (st.st_mode & 0077) != 0 || st.st_size < 16 || st.st_size > 258) {
            throw std::runtime_error("Token file must be a private regular file (0600 or stricter)");
        }
        std::ifstream file(config.token_file, std::ios::binary);
        char bytes[259]{};
        file.read(bytes, sizeof(bytes));
        if (file.bad() || !file.eof() || file.gcount() > 258) {
            throw std::runtime_error("Cannot read token file");
        }
        config.token.assign(bytes, static_cast<std::size_t>(file.gcount()));
        if (!config.token.empty() && config.token.back() == '\n') config.token.pop_back();
        if (!config.token.empty() && config.token.back() == '\r') config.token.pop_back();
        if (config.token.size() < 16 || config.token.size() > 256 ||
            config.token.find_first_of("\r\n") != std::string::npos ||
            config.token.find('\0') != std::string::npos) {
            throw std::runtime_error("Token length or format invalid");
        }
    }
    return config;
}

} // namespace renzy::server
