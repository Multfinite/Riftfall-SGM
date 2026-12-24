#pragma once

// Layer seed resolution (spec v2.0 §6.5 / §6.7).
//
// Three mutually exclusive layer seed sources:
//   PassThrough (default)  -> generator_seed
//   ConstantSeed(value)    -> generator_seed XOR value
//   Mask(spec)             -> generator_seed <op> mask(p); <op> = xor | add | mul
//
// Sentinel: a mask value of NO_SEED_MASK (0xFFFFFFFFFFFFFFFF) means "no mask
// value" -> pass-through of the generator seed (§6.5, Appendix B invariant 12).
// Invariant: NO_SEED_MASK is reserved and mask providers must never return it
// as a real plate/chunk/field/region id or hash. An explicit optional/bool
// "has mask" channel is deferred (ABI unchanged in M1).
//
// Mask formulas (§6.5), salt always XOR-ed into the mask value:
//   default      -> sentinel (pass-through)
//   plate_id     -> plate_id(p) XOR salt
//   plate_motion -> hash(plate_motion(p)) XOR salt
//   chunk_coord  -> hash(chunk_coord(p)) XOR salt
//   field        -> quantize(field(p)) XOR salt
//   region       -> region_id(p) XOR salt
//
// The `chunk_coord` restriction (forbidden on `stage: bake`, §6.5 / §6.7 rule 6)
// is enforced by the compiler/validator (W4/W5), not by SeedResolver: resolve()
// is stage-agnostic.
//
// Unknown `op` values default to xor. Validating `op` is the responsibility of
// the YAML compiler/validator (W4/W5), not of runtime resolve().

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace riftfall::sgm::noise {

constexpr std::uint64_t NO_SEED_MASK = 0xFFFFFFFFFFFFFFFFull;

enum class SeedSourceKind : std::uint8_t { PassThrough, ConstantSeed, Mask };

enum class SeedMaskType : std::uint8_t {
    Default, PlateId, PlateMotion, ChunkCoord, Field, Region
};

struct SeedMaskSpec {
    SeedMaskType type = SeedMaskType::Default;
    std::string op = "xor";   // xor | add | mul (generator_seed <-> mask)
    std::uint64_t salt = 0;
    std::string field;        // for SeedMaskType::Field
};

struct SeedSource {
    SeedSourceKind kind = SeedSourceKind::PassThrough;
    std::uint64_t constant = 0;   // for ConstantSeed: generator_seed XOR constant
    SeedMaskSpec mask;            // for Mask
};

// Supplies mask values at a point. Defaults return the pass-through sentinel;
// the flecs/field-backed implementation is wired by the runtime adapter
// (slice 2+). Plate ids / chunk hashes / field quantisation live behind this
// interface so the resolver stays std-only and testable.
// Implementations must not return NO_SEED_MASK for a real id/hash.
struct MaskContext {
    virtual ~MaskContext() = default;
    virtual std::uint64_t plateIdAt(const core::CylCoord&) const { return NO_SEED_MASK; }
    virtual std::uint64_t plateMotionHashAt(const core::CylCoord&) const {
        return NO_SEED_MASK;
    }
    virtual std::uint64_t chunkCoordHashAt(const core::CylCoord&) const {
        return NO_SEED_MASK;
    }
    virtual std::uint64_t fieldHashAt(std::string_view /*field*/,
                                      const core::CylCoord&) const {
        return NO_SEED_MASK;
    }
    virtual std::uint64_t regionIdAt(const core::CylCoord&) const { return NO_SEED_MASK; }
};

class SeedResolver {
public:
    // `ctx` may be null: every mask then resolves to the pass-through sentinel.
    SeedResolver(std::uint64_t generatorSeed, const MaskContext* ctx)
        : genSeed_(generatorSeed), ctx_(ctx) {}

    std::uint64_t generatorSeed() const noexcept { return genSeed_; }

    std::uint64_t resolve(const SeedSource& src, const core::CylCoord& p) const {
        switch (src.kind) {
            case SeedSourceKind::ConstantSeed:
                // layer_seed = generator_seed XOR constant
                return genSeed_ ^ src.constant;
            case SeedSourceKind::Mask: {
                const std::uint64_t mv = maskValue(src.mask, p);
                if (mv == NO_SEED_MASK) return genSeed_;  // pass-through sentinel
                return combine(genSeed_, mv, src.mask.op);
            }
            case SeedSourceKind::PassThrough:
            default:
                return genSeed_;
        }
    }

private:
    // Pure unsigned arithmetic on string_view: formally non-throwing.
    // Unknown op defaults to xor; validating `op` is the responsibility of the
    // YAML compiler/validator (W4/W5), not of runtime resolve().
    std::uint64_t combine(std::uint64_t a, std::uint64_t b,
                          std::string_view op) const noexcept {
        if (op == "add") return a + b;
        if (op == "mul") return a * b;
        return a ^ b;  // xor default
    }

    std::uint64_t maskValue(const SeedMaskSpec& m,
                            const core::CylCoord& p) const {
        if (!ctx_) return NO_SEED_MASK;
        std::uint64_t v = NO_SEED_MASK;
        switch (m.type) {
            case SeedMaskType::Default:
                return NO_SEED_MASK;
            case SeedMaskType::PlateId:
                v = ctx_->plateIdAt(p);
                break;
            case SeedMaskType::PlateMotion:
                v = ctx_->plateMotionHashAt(p);
                break;
            case SeedMaskType::ChunkCoord:
                v = ctx_->chunkCoordHashAt(p);
                break;
            case SeedMaskType::Field:
                v = ctx_->fieldHashAt(m.field, p);
                break;
            case SeedMaskType::Region:
                v = ctx_->regionIdAt(p);
                break;
        }
        if (v == NO_SEED_MASK) return NO_SEED_MASK;
        // Type formulas: id/hash/quantized field XOR salt.
        return v ^ m.salt;
    }

    std::uint64_t genSeed_;
    const MaskContext* ctx_;
};

} // namespace riftfall::sgm::noise
