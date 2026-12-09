#pragma once
#include "../utility/FixedDecimal.h"

#include <array>
#include <cstdint>
#include <cstddef>
#include <string>
#include <type_traits>
#include <vector>

namespace rota::core {

class Hasher {
public:
    void feed_bytes(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash_ ^= bytes[i];
            hash_ *= PRIME;
        }
    }

    template <typename T>
    void feed(T value) {
        static_assert(std::is_integral_v<T>, "hash integral types only");
        feed_bytes(&value, sizeof(value));
    }

    std::uint64_t value() const { return hash_; }
private:
    static constexpr std::uint64_t OFFSET = 14695981039346656037ULL;
    static constexpr std::uint64_t PRIME  = 1099511628211ULL;
    std::uint64_t hash_ = OFFSET;
};

// One element of a store's field, as fixed-width integers. Struct elements define their own beside them.
inline void feed_value(Hasher& h, rota::Fixed64 v) { h.feed(v.raw_value()); }

inline void feed_value(Hasher& h, const std::string& text) {
    h.feed(static_cast<std::uint32_t>(text.size()));
    h.feed_bytes(text.data(), text.size());
}

template <typename T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
void feed_value(Hasher& h, T v) { h.feed(v); }

template <typename T, std::size_t N>
void feed_value(Hasher& h, const std::array<T, N>& values) {
    for (const T& v : values) feed_value(h, v);
}

template <typename T>
void feed_values(Hasher& h, const std::vector<T>& values) {
    for (const T& v : values) feed_value(h, v);
}

}
