#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

constexpr uint32_t FNV_OFFSET = 2166136261u;
constexpr uint32_t FNV_PRIME  = 16777619u;

constexpr uint32_t fnv1a_32(const char* str, size_t len) {
    uint32_t hash = FNV_OFFSET;
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint8_t>(str[i]);
        hash *= FNV_PRIME;
    }
    return hash;
}

inline uint32_t fnv1a_32(const char* str) {
    return fnv1a_32(str, std::strlen(str));
}

struct BlendHashEntry {
    uint32_t hash;
    uint8_t  index;
};

inline const BlendHashEntry* bsearch_hash(
    uint32_t hash, const BlendHashEntry* arr, size_t count
) {
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (arr[mid].hash < hash) lo = mid + 1;
        else hi = mid;
    }
    if (lo < count && arr[lo].hash == hash) return &arr[lo];
    return nullptr;
}
