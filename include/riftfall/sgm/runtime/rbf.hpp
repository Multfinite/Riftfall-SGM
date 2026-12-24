#pragma once

// Sparse erosion RBF for runtime chunk generation (spec v2.0 §7 lines 759-784,
// W12 M10-prep).
//
// HEADER-ONLY / std-only (N03): no flecs, no .cpp, no OS calls. Everything is
// inline so the offline GLOB build can compile this header in a TU without
// the flecs include path.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec §7 says "Shepard/гауссово ядро/multiquadric
// по EROSION_POINT[]" and leaves the kernel/parameters to the implementation)
// ---------------------------------------------------------------------------
//
// 1. Kernel: SHEPARD INVERSE-DISTANCE WEIGHTING (IDW). [G]
//    For query p and samples i = 1..n:
//        d_i(p) = CylCoord::distanceTo(sample_i)        (cylindrical metric)
//        w_i(p) = 1 / (d_i(p)^2 + eps^2)
//        RBF(p) = (sum_i w_i(p) * deltaZ_i) / (sum_i w_i(p))
//    eps > 0 (radians) keeps the weight finite at d = 0 and controls the
//    sharpness of the peak around each sample. Gaussian / multiquadric were
//    allowed by §7; IDW is chosen because it is bounded (no overshoot between
//    samples), exact for a single sample, needs only one scalar parameter and
//    is stable for sparse (few EROSION_POINT[]) inputs.
//
// 2. Metric: core::CylCoord::distanceTo — sqrt(dlon^2 + dlat^2) with dlon
//    reduced modulo 2*pi (seam wrap) and lat NOT periodic. z is ignored (it is
//    auxiliary, see cyl_coord.hpp). A sample near lon ~ 2*pi therefore
//    influences a query near lon ~ 0 with the same weight as one near 0.
//
// 3. Parameters (RbfOptions):
//      - epsilon: finite > 0, default 1.0e-3 radians. Invalid -> build failure.
//        [G] Accepted range is [kRbfEpsilonMin, kRbfEpsilonMax] =
//        [1.0e-150, 1.0e150]: the bounds keep both eps^2 (stored as eps2_)
//        and 1/eps^2 finite normal doubles. eps = 1e-200 underflows eps^2 to
//        0 (every weight becomes +inf and is skipped, so a query at a sample
//        point would return 0 instead of deltaZ); eps = 1e200 overflows
//        eps^2 to +inf (finite weights underflow to 0: RBF always 0).
//        build() rejects out-of-range eps with an error naming epsilon, and
//        also double-checks isfinite(eps2) && eps2 > 0 && isfinite(1/eps2).
//      - supportRadius: finite >= 0, default 0.0 = UNBOUNDED (all samples
//        contribute). If > 0, samples with d_i > supportRadius are skipped; a
//        query with no sample inside the radius evaluates to 0.0f.
//        [G] The radius is never squared: evaluate() compares d > radius
//        directly against a finite cylindrical distance d (max sqrt(2)*pi),
//        so any finite radius >= 0 is safe (no square overflow/underflow
//        guard needed beyond finiteness); 0 stays the unbounded sentinel.
//
// 4. Build-time normalization/validation: every point's lon/lat/deltaZ must
//    be finite (non-finite -> build failure with the offending index). Point
//    coordinates are normalized with CylCoord::wrap() (lon in [0, 2*pi), lat
//    clamped) so the stored samples are canonical (B5). deltaZ is kept as
//    double (from float record) and returned as float.
//
// 5. Determinism / order independence [G]: build() sorts samples canonically
//    by (lon, lat, deltaZ) ascending and evaluate() accumulates weights in
//    that fixed order. The result is therefore independent of the input order
//    of EROSION_POINT records (bitwise for any permutation) and of the
//    caller's evaluation order. evaluate() is const and does not mutate state.
//
// 6. Degenerate / edge cases:
//      - zero samples      -> 0.0f at every finite query;
//      - one sample        -> deltaZ (single weight cancels) at every finite
//                             query within the support radius (constant field);
//      - non-finite query  -> 0.0f (NaN/Inf guard, no exception channel);
//      - non-finite weight/accumulator or non-positive weight sum -> 0.0f;
//      - result always finite (cast to float guarded by an isfinite check).
//
// 7. Overflow-safe normalization [G, W19 F12]: at the documented epsilon
//    boundary eps = 1e-150 a weight is w = 1/(d^2+eps^2) ~ 1e300. Multiplying
//    such a weight by an extreme deltaZ (e.g. 1e30..1e38) overflows double to
//    +inf -> inf/inf = NaN -> 0.0f (a single sample would return 0 instead of
//    deltaZ). evaluate() therefore computes maxWeight over the accepted
//    samples and accumulates the DIMENSIONLESS scaled weights w_i/maxWeight
//    (in (0, 1]) instead of raw w_i:
//        RBF(p) = sum_i (w_i/maxW)*deltaZ_i / sum_i (w_i/maxW)
//    Scaling by a common positive factor does not change the normalized IDW
//    result; it keeps sumW <= n and |sumWz| <= n*max|deltaZ| finite for any
//    finite float deltaZ and any epsilon in [1e-150, 1e150]. The result is
//    still convex in the samples' deltaZ, deterministic (canonical order) and
//    bitwise unchanged for ordinary inputs (exact same ratios up to rounding;
//    the existing tests pin the ordinary values).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"

namespace riftfall::sgm::runtime {

// [G] 3: accepted epsilon range; eps^2 and 1/eps^2 stay finite normal doubles.
inline constexpr double kRbfEpsilonMin = 1.0e-150;
inline constexpr double kRbfEpsilonMax = 1.0e150;

struct RbfOptions {
    // Shepard IDW smoothing parameter (radians); finite > 0.
    double epsilon = 1.0e-3;
    // 0.0 = unbounded (all samples); > 0 = samples farther than this radius
    // (CylCoord metric) are ignored.
    double supportRadius = 0.0;
};

class SparseRBF {
public:
    using BuildResult = core::Result<SparseRBF>;

    // Build a SparseRBF from the SHM EROSION_POINT[] records. See header [G].
    static BuildResult build(const std::vector<bake::ErosionPointRecord>& points,
                             const RbfOptions& options = {}) {
        using Res = BuildResult;
        if (!std::isfinite(options.epsilon) || !(options.epsilon > 0.0) ||
            options.epsilon < kRbfEpsilonMin || options.epsilon > kRbfEpsilonMax) {
            return Res::failure(
                "SparseRBF.build: epsilon must be finite and in [1e-150, 1e150] "
                "(eps^2 and 1/eps^2 finite; got " +
                std::to_string(options.epsilon) + ")");
        }
        if (!std::isfinite(options.supportRadius) || options.supportRadius < 0.0) {
            return Res::failure(
                "SparseRBF.build: supportRadius must be finite and >= 0 (0 = unbounded; got " +
                std::to_string(options.supportRadius) + ")");
        }

        SparseRBF rbf;
        rbf.options_ = options;
        rbf.eps2_ = options.epsilon * options.epsilon;
        // Belt-and-braces guard for the documented range [G] 3: eps^2 and its
        // reciprocal must both be finite positive doubles, otherwise the
        // weight 1/(d^2 + eps^2) degenerates to 0/inf and evaluation breaks.
        if (!std::isfinite(rbf.eps2_) || !(rbf.eps2_ > 0.0) ||
            !std::isfinite(1.0 / rbf.eps2_) || !(1.0 / rbf.eps2_ > 0.0)) {
            return Res::failure(
                "SparseRBF.build: epsilon^2 (and 1/epsilon^2) must be finite and > 0 "
                "(got epsilon=" +
                std::to_string(options.epsilon) + ")");
        }
        rbf.samples_.reserve(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            const bake::ErosionPointRecord& rec = points[i];
            if (!std::isfinite(rec.lon) || !std::isfinite(rec.lat) ||
                !std::isfinite(static_cast<double>(rec.deltaZ))) {
                return Res::failure(
                    "SparseRBF.build: EROSION_POINT " + std::to_string(i) +
                    " has non-finite lon/lat/deltaZ");
            }
            core::CylCoord pos;
            pos.lon = rec.lon;
            pos.lat = rec.lat;
            pos.z = 0.0;
            pos.wrap();
            Sample s;
            s.pos = pos;
            s.deltaZ = static_cast<double>(rec.deltaZ);
            rbf.samples_.push_back(s);
        }
        // Canonical order: makes the sum independent of the input order [G] 5.
        std::sort(rbf.samples_.begin(), rbf.samples_.end(),
                  [](const Sample& a, const Sample& b) {
                      if (a.pos.lon != b.pos.lon) return a.pos.lon < b.pos.lon;
                      if (a.pos.lat != b.pos.lat) return a.pos.lat < b.pos.lat;
                      return a.deltaZ < b.deltaZ;
                  });
        return Res::success(std::move(rbf));
    }

    // Evaluate the eroded height correction at p. Finite for any input.
    float evaluate(const core::CylCoord& p) const noexcept {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return 0.0f;
        if (samples_.empty()) return 0.0f;

        core::CylCoord q;
        q.lon = p.lon;
        q.lat = p.lat;
        q.z = 0.0;
        q.wrap();

        const double radius = options_.supportRadius;
        // Pass 1: largest accepted raw weight (overflow-safe scale [G] 7).
        double maxW = 0.0;
        for (const Sample& s : samples_) {
            const double d = q.distanceTo(s.pos);
            if (!std::isfinite(d)) continue;
            if (radius > 0.0 && d > radius) continue;
            const double w = 1.0 / (d * d + eps2_);
            if (!std::isfinite(w) || !(w > 0.0)) continue;
            if (w > maxW) maxW = w;
        }
        if (!(maxW > 0.0) || !std::isfinite(maxW)) return 0.0f;
        // Pass 2: accumulate dimensionless w/maxW (in (0, 1]) so extreme
        // epsilon/deltaZ can never overflow sumWz [G] 7.
        double sumW = 0.0;
        double sumWz = 0.0;
        for (const Sample& s : samples_) {
            const double d = q.distanceTo(s.pos);
            if (!std::isfinite(d)) continue;
            if (radius > 0.0 && d > radius) continue;
            const double w = 1.0 / (d * d + eps2_);
            if (!std::isfinite(w) || !(w > 0.0)) continue;
            const double scaled = w / maxW;
            sumW += scaled;
            sumWz += scaled * s.deltaZ;
        }
        if (!(sumW > 0.0) || !std::isfinite(sumW) || !std::isfinite(sumWz)) return 0.0f;
        const double value = sumWz / sumW;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(value);
    }

    std::size_t pointCount() const noexcept { return samples_.size(); }
    bool empty() const noexcept { return samples_.empty(); }
    const RbfOptions& options() const noexcept { return options_; }

private:
    struct Sample {
        core::CylCoord pos;
        double deltaZ = 0.0;
    };

    std::vector<Sample> samples_;
    RbfOptions options_{};
    double eps2_ = 0.0;
};

}  // namespace riftfall::sgm::runtime
