#pragma once

// Bake/runtime stage model (spec v2.0 §6.2, §6.7 rules 8-9).
//
// Self-contained core definitions. The existing noise_plugin.hpp carries its
// own NoiseStage enum for the current noise core; this header does not include
// or change noise/** (W2 aligns the plugin interface with StageMask).
//
// StageMask is a capability bitmask:
//   bit 0 (Bake)       - usable as a layer in evaluate_bake
//   bit 1 (Runtime)    - usable as a layer in evaluate_runtime
//   bit 2 (DomainWarp) - usable as a domain_warp entry
//
// Per §6.2 builtins:
//   gabor                          -> BakeOnly
//   simplex/value/ridged_simplex/perlin -> Both
//   curl                           -> DomainWarpOnly
//
// contains_warp() semantics (§6.7 rule 9): true only when the plugin declares
// the domain-warp capability bit. Domain-warp plugins are accepted in
// `domain_warp` iff allowed_stages().contains_warp(), and are NOT valid as
// layers: DomainWarpOnly has no Bake/Runtime bits, so §6.7 rule 8
// (allowed_stages().contains(stage)) rejects it in `layers`. `Both` has
// contains_warp() == false (it is a layer-stage mask only).

#include <cstdint>

namespace riftfall::sgm::core {

enum class Stage : std::uint8_t { Bake = 0, Runtime = 1 };

class StageMask {
public:
    static constexpr std::uint8_t kBakeBit = 0x01;
    static constexpr std::uint8_t kRuntimeBit = 0x02;
    static constexpr std::uint8_t kDomainWarpBit = 0x04;

    constexpr StageMask() noexcept = default;
    explicit constexpr StageMask(std::uint8_t bits) noexcept : bits_(bits) {}

    constexpr std::uint8_t bits() const noexcept { return bits_; }
    constexpr bool empty() const noexcept { return bits_ == 0; }

    constexpr bool contains(Stage stage) const noexcept {
        switch (stage) {
            case Stage::Bake:
                return (bits_ & kBakeBit) != 0;
            case Stage::Runtime:
                return (bits_ & kRuntimeBit) != 0;
        }
        return false;
    }

    // Domain-warp capability ("plugin may be used in domain_warp").
    constexpr bool contains_warp() const noexcept {
        return (bits_ & kDomainWarpBit) != 0;
    }

    friend constexpr bool operator==(StageMask a, StageMask b) noexcept {
        return a.bits_ == b.bits_;
    }
    friend constexpr bool operator!=(StageMask a, StageMask b) noexcept {
        return a.bits_ != b.bits_;
    }
    friend constexpr StageMask operator|(StageMask a, StageMask b) noexcept {
        return StageMask(static_cast<std::uint8_t>(a.bits_ | b.bits_));
    }
    friend constexpr StageMask operator&(StageMask a, StageMask b) noexcept {
        return StageMask(static_cast<std::uint8_t>(a.bits_ & b.bits_));
    }

    static const StageMask None;
    static const StageMask BakeOnly;
    static const StageMask RuntimeOnly;
    static const StageMask Both;
    static const StageMask DomainWarpOnly;

private:
    std::uint8_t bits_ = 0;
};

// Out-of-class definitions (the class is incomplete inside its own body).
inline constexpr StageMask StageMask::None{0};
inline constexpr StageMask StageMask::BakeOnly{StageMask::kBakeBit};
inline constexpr StageMask StageMask::RuntimeOnly{StageMask::kRuntimeBit};
inline constexpr StageMask StageMask::Both{
    static_cast<std::uint8_t>(StageMask::kBakeBit | StageMask::kRuntimeBit)};
inline constexpr StageMask StageMask::DomainWarpOnly{StageMask::kDomainWarpBit};

} // namespace riftfall::sgm::core
