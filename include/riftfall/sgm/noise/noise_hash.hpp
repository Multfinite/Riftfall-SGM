#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace riftfall::sgm::noise {

// FNV-1a 64-bit. NOT cryptographic: change-detection / stable ids only
// (SGM_Vector_Arena NOISE_STACK_HASH, connect_id). Collision risk is
// negligible within a single planet project.
constexpr std::uint64_t kFnv1a64Offset = 14695981039346656037ULL;
constexpr std::uint64_t kFnv1a64Prime = 1099511628211ULL;

constexpr std::uint64_t fnv1a64(const char* data, std::size_t len,
                                std::uint64_t h = kFnv1a64Offset) noexcept {
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(data[i]));
        h *= kFnv1a64Prime;
    }
    return h;
}

inline std::uint64_t fnv1a64(std::string_view s) noexcept {
    return fnv1a64(s.data(), s.size());
}

} // namespace riftfall::sgm::noise
