#pragma once

#include <cstddef>
#include <cstdint>

namespace rota::physical {

// Integer hashes for world-anchored placement. Everything decorative derives its randomness from
// a hash of where it is (and a stream salt), never from a running RNG, so regenerating any part of
// the world in any order reproduces the same objects. Shaders use the same functions.
inline std::uint32_t hash_u32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

inline std::uint32_t hash2(std::int32_t x, std::int32_t y, std::uint32_t salt) {
    return hash_u32(static_cast<std::uint32_t>(x) * 0x8da6b343U ^ hash_u32(static_cast<std::uint32_t>(y) * 0xd8163841U ^ salt));
}

inline std::uint32_t hash3(std::int32_t x, std::int32_t y, std::int32_t z, std::uint32_t salt) {
    return hash2(x, y, hash_u32(static_cast<std::uint32_t>(z) * 0xcb1ab31fU ^ salt));
}

// Uniform in [0, 1) from the top 24 bits.
inline float unit(std::uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }

// A second independent draw from the same hash.
inline std::uint32_t rehash(std::uint32_t h, std::uint32_t salt) { return hash_u32(h ^ (salt * 0x9e3779b9U)); }

inline int popcount64(std::uint64_t v) {
    v -= (v >> 1) & 0x5555555555555555ULL;
    v = (v & 0x3333333333333333ULL) + ((v >> 2) & 0x3333333333333333ULL);
    v = (v + (v >> 4)) & 0x0f0f0f0f0f0f0f0fULL;
    return static_cast<int>((v * 0x0101010101010101ULL) >> 56);
}

// FNV-1a over raw bytes, for content keys and change detection.
inline std::uint64_t fnv1a(std::uint64_t h, const void* data, std::size_t n) {
    const auto* b = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ULL;
    return h;
}
constexpr std::uint64_t FNV_BASIS = 14695981039346656037ULL;

// Stream salts: one per kind of decision, so two decisions at one place never share a draw.
enum Salt : std::uint32_t {
    SALT_ROCK = 0x1004,
    SALT_PLOT = 0x3001,
    SALT_STREET = 0x3002,
    SALT_BUILDING = 0x3003,
    SALT_VILLAGE = 0x3004,
    SALT_ROUTE = 0x4001,
    SALT_TRAFFIC = 0x4002,
    SALT_TERRAIN = 0x5001,
    SALT_WANDER = 0x5002,
    SALT_MINE = 0x6001,
};

}
