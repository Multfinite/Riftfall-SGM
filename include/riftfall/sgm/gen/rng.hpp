#pragma once

// [G] Порт planetgen/rng.py: детерминированный потоковый RNG (std-only, header-only).
// Namespace: riftfall::sgm::gen. C++20.

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::gen {

constexpr std::uint64_t MASK64 = ~std::uint64_t(0);
constexpr std::uint64_t MASK32 = (1ULL << 32) - 1;
constexpr double TWO32 = 4294967296.0;

inline std::uint64_t splitmix64(std::uint64_t x) {
    x = (x + 0x9E3779B97F4A7C15ULL) & MASK64;
    std::uint64_t z = x;
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL) & MASK64;
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EBULL) & MASK64;
    return z ^ (z >> 31);
}

inline std::uint64_t stream_seed(std::uint64_t seed, const std::string& stage) {
    std::uint64_t h = seed & MASK64;
    for (unsigned char byte : stage) {
        h = splitmix64(h ^ byte);
    }
    return splitmix64(h);
}

class Stream {
public:
    virtual ~Stream() = default;
    virtual std::uint32_t _next_u32() { throw std::runtime_error("Stream::_next_u32 not implemented"); }

    std::uint32_t next_u32() { return _next_u32(); }
    std::uint32_t nextU32() { return next_u32(); }

    double uniform() { return static_cast<double>(_next_u32()) / TWO32; }

    double uniform_range(double lo, double hi) { return lo + (hi - lo) * uniform(); }
    double uniformRange(double lo, double hi) { return uniform_range(lo, hi); }

    std::int64_t randint(std::int64_t lo, std::int64_t hi) {
        std::int64_t span = hi - lo + 1;
        if (span <= 0) throw std::invalid_argument("randint: invalid span");
        const std::uint64_t limit = 4294967296ULL - (4294967296ULL % static_cast<std::uint64_t>(span));
        while (true) {
            std::uint32_t value = _next_u32();
            if (static_cast<std::uint64_t>(value) < limit) {
                return lo + static_cast<std::int64_t>(value % static_cast<std::uint64_t>(span));
            }
        }
    }
    std::int64_t randInt(std::int64_t lo, std::int64_t hi) { return randint(lo, hi); }

    template <class Container>
    auto choice(const Container& items) {
        if (items.empty()) throw std::invalid_argument("choice: empty items");
        return items[static_cast<std::size_t>(randint(1, static_cast<std::int64_t>(items.size())) - 1)];
    }

    template <class Container>
    Container shuffled(const Container& items) {
        Container result = items;
        if (result.empty()) return result;
        for (std::size_t i = result.size() - 1; i > 0; --i) {
            std::int64_t j = randint(1, static_cast<std::int64_t>(i + 1)) - 1;
            std::swap(result[i], result[static_cast<std::size_t>(j)]);
        }
        return result;
    }
};

class Pcg32 : public Stream {
public:
    static constexpr const char* name = "pcg32";
    static constexpr std::uint64_t MULT = 6364136223846793005ULL;
    std::uint64_t state = 0;
    std::uint64_t inc = 0;

    Pcg32(std::uint64_t seed, const std::string& stage) {
        std::uint64_t base = stream_seed(seed, stage);
        state = 0;
        inc = ((splitmix64(base ^ 0x9E3779B97F4A7C15ULL) << 1) | 1) & MASK64;
        _next_u32();
        state = (state + base) & MASK64;
        _next_u32();
    }

    std::uint32_t _next_u32() override {
        std::uint64_t old = state;
        state = (old * MULT + inc) & MASK64;
        std::uint32_t xorshifted = static_cast<std::uint32_t>(((old >> 18) ^ old) >> 27) & MASK32;
        std::uint64_t rot = old >> 59;
        return static_cast<std::uint32_t>(((xorshifted >> rot) | (xorshifted << ((0u - rot) & 31))) & MASK32);
    }
};

class SplitMix64Stream : public Stream {
public:
    static constexpr const char* name = "splitmix64";
    std::uint64_t state = 0;

    SplitMix64Stream(std::uint64_t seed, const std::string& stage)
        : state(stream_seed(seed, stage)) {}

    std::uint32_t _next_u32() override {
        state = (state + 0x9E3779B97F4A7C15ULL) & MASK64;
        return static_cast<std::uint32_t>(splitmix64(state) >> 32);
    }
};

inline std::vector<std::string> algorithms() {
    return {"pcg32", "splitmix64"};
}

constexpr const char* DEFAULT_ALGORITHM = "pcg32";

inline std::unique_ptr<Stream> create(std::uint64_t seed,
                                     const std::string& stage,
                                     const std::string& algorithm = DEFAULT_ALGORITHM) {
    if (algorithm == "pcg32") return std::make_unique<Pcg32>(seed, stage);
    if (algorithm == "splitmix64") return std::make_unique<SplitMix64Stream>(seed, stage);
    throw std::invalid_argument("unknown algorithm '" + algorithm +
                                "'; available: pcg32, splitmix64");
}

// camelCase alias (already same name) for consistency
// (create is the canonical factory).

} // namespace riftfall::sgm::gen
