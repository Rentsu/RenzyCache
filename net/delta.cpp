#include "delta.hpp"
#include "protocol.hpp"

#include <limits>

namespace renzy::server {
namespace {
std::uint64_t checksum(const char* data, std::size_t size) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= static_cast<unsigned char>(data[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

void field(std::string& data, const std::string& value) {
    wire::append64(data, value.size());
    data += value;
}
} // namespace

std::string encode_delta(const Cache::Delta& delta) {
    std::string data;
    wire::append64(data, delta.expires_at_ms);
    wire::append64(data, delta.frequency);
    wire::append64(data, delta.removed.size());
    field(data, delta.key);
    field(data, delta.value);
    for (const auto& key : delta.removed) field(data, key);
    wire::append64(data, checksum(data.data(), data.size()));
    return data;
}

bool decode_delta(const std::string& data, Cache::Delta& delta,
                  std::uint64_t max_entries) {
    if (data.size() < 48) return false;
    const auto end = data.size() - 8;
    if (wire::read64(data.data() + end) != checksum(data.data(), end)) return false;
    delta = {};
    delta.expires_at_ms = wire::read64(data.data());
    delta.frequency = wire::read64(data.data() + 8);
    const auto count = wire::read64(data.data() + 16);
    if (count > max_entries || count > (end - 24) / 8) return false;
    std::size_t offset = 24;
    auto read_field = [&](std::string& output) {
        if (end - offset < 8) return false;
        const auto size = wire::read64(data.data() + offset);
        offset += 8;
        if (size > end - offset) return false;
        output.assign(data.data() + offset, static_cast<std::size_t>(size));
        offset += static_cast<std::size_t>(size);
        return true;
    };
    if (!read_field(delta.key) || !read_field(delta.value)) return false;
    for (std::uint64_t i = 0; i < count; ++i) {
        delta.removed.emplace_back();
        if (!read_field(delta.removed.back()) || delta.removed.back().empty()) return false;
    }
    return offset == end;
}

} // namespace renzy::server
