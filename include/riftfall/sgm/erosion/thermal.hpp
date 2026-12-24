#pragma once

// Thermal erosion (talus relaxation) on the TIN (spec v2.0 Stage 7, §5 lines
// 397-415; milestone M6; W14).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. Depends only on core/result.hpp
// and the W8 tin/tin.hpp header. All definitions are inline so the offline
// GLOB build can compile tests/test_thermal_particle_erosion.cpp as a
// standalone TU.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Params and defaults [G]. ThermalParams mirrors the spec call
//    `thermalErosion(Tin&, float criticalTan, int iters, float rate)`:
//      criticalTan = 0.0, iters = 0, rate = 0.0.
//    Defaults are a valid no-op. `iters == 0` or `rate == 0` returns success
//    without touching any vertex (identity, bitwise unchanged elevations).
//
// 2. Elevation field [G]. The spec pseudocode (lines 400-411) reads/writes
//    `tin.vertices[i].elevation`; W8 TinVertex has no `elevation` field, so
//    the TIN height is `baseElevation` (same convention as W13 stream_power).
//    The auxiliary `pos.z` is never modified.
//
// 3. Validation [G]. Result::failure when:
//      - criticalTan is non-finite or < 0;
//      - rate is non-finite or < 0 (rate > 1 is ALLOWED: spec literal math can
//        overshoot the critical slope and oscillate; not clamped);
//      - iters < 0;
//      - any tin.vertices[i].pos.lon/lat or baseElevation is non-finite;
//      - any tin.edges()[e].u/v is out of range or its length is non-finite.
//    An empty edges() list is OK: the run is a no-op success. Validation runs
//    BEFORE any mutation, so a rejected call leaves the TIN untouched.
//
// 4. Algorithm [G]: literal spec pseudocode lines 400-411.
//    for it in [0, iters):
//      for each edge in tin.edges()   (sorted by (u, v), deterministic):
//        if edge.length <= 1e-9: skip  (zero-length / degenerate guard [G])
//        dz = elev[u] - elev[v]         (computed in double from float fields)
//        if |dz| / len > criticalTan:
//          move = rate * (|dz| - criticalTan * len)
//          sign = dz > 0 ? -1 : +1
//          elev[u] += sign * move * 0.5
//          elev[v] -= sign * move * 0.5
//    In-place SEQUENTIAL per edge (spec literal, no double-buffering): a later
//    edge in the same sweep sees the heights already updated by earlier edges.
//    Arithmetic is done in double and stored back as float; len is
//    TinEdge::length (CylCoord::distanceTo, wrap-aware, so edges across the
//    cylinder seam use the wrapped short arc automatically).
//
// 5. Mass conservation [G]. Every applied move adds the same magnitude
//    d = sign * move * 0.5 to one endpoint and subtracts it from the other,
//    so the sum of elevations is preserved up to float rounding only (no
//    mass is created or lost; tests check the sum with a tolerance).
//
// 6. Non-finite guard [G]. `move`, the new elevations and the resulting sum
//    must be finite; if not, the call returns failure at that edge. There is
//    NO rollback: vertices already updated earlier in this run keep their
//    updated heights (same documented failure semantics as W13 stream_power).
//    Validation of non-finite INPUT elevations happens before any mutation.
//
// 7. Determinism [G]. tin.edges() is sorted by (u, v) (W8 [G] 4); vertices
//    are updated in that order. Two identical runs on identical TINs produce
//    bitwise identical baseElevation values. faces/edges/neighbors are never
//    modified.

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::erosion {

struct ThermalParams {
    float criticalTan = 0.0f;
    int iters = 0;
    float rate = 0.0f;
};

namespace detail {

inline bool thermalFinite(float v) noexcept { return std::isfinite(v); }

// Validates parameters and the TIN state read by thermalErosion(). Never
// mutates the TIN. See header [G] 3.
inline core::Result<void> validateThermalInput(const tin::Tin& tin,
                                                const ThermalParams& p) {
    using Res = core::Result<void>;
    if (!thermalFinite(p.criticalTan) || p.criticalTan < 0.0f) {
        return Res::failure("thermal_erosion: criticalTan must be finite and >= 0");
    }
    if (!thermalFinite(p.rate) || p.rate < 0.0f) {
        return Res::failure("thermal_erosion: rate must be finite and >= 0");
    }
    if (p.iters < 0) {
        return Res::failure("thermal_erosion: iters must be >= 0");
    }
    const std::size_t n = tin.vertices.size();
    for (std::size_t i = 0; i < n; ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat)) {
            return Res::failure("thermal_erosion: vertex " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!std::isfinite(v.baseElevation)) {
            return Res::failure("thermal_erosion: vertex " + std::to_string(i) +
                                " has non-finite elevation");
        }
    }
    const std::vector<tin::TinEdge>& edges = tin.edges();
    for (std::size_t ei = 0; ei < edges.size(); ++ei) {
        const tin::TinEdge& e = edges[ei];
        if (e.u >= n || e.v >= n) {
            return Res::failure("thermal_erosion: edge " + std::to_string(ei) +
                                " endpoint out of range (u=" + std::to_string(e.u) +
                                ", v=" + std::to_string(e.v) + ", vertices=" +
                                std::to_string(n) + ")");
        }
        if (!std::isfinite(e.length)) {
            return Res::failure("thermal_erosion: edge " + std::to_string(ei) +
                                " has non-finite length");
        }
    }
    return Res::success();
}

}  // namespace detail

// Thermal erosion (talus relaxation). See header [G] 1-7.
inline core::Result<void> thermalErosion(tin::Tin& tin, const ThermalParams& p) {
    using Res = core::Result<void>;
    {
        Res vr = detail::validateThermalInput(tin, p);
        if (!vr.ok()) return vr;
    }

    // [G] 1: zero iterations or zero rate is an exact identity (no writes).
    if (p.iters == 0 || p.rate == 0.0f) {
        return Res::success();
    }

    const double criticalTan = static_cast<double>(p.criticalTan);
    const double rate = static_cast<double>(p.rate);
    const std::vector<tin::TinEdge>& edges = tin.edges();
    if (edges.empty()) {
        return Res::success();  // [G] 3: degenerate TIN with no edges -> no-op
    }

    for (int it = 0; it < p.iters; ++it) {
        for (const tin::TinEdge& edge : edges) {
            const double len = edge.length;
            if (!(len > 1e-9)) continue;  // [G] 4: zero-length guard

            const double eu = static_cast<double>(tin.vertices[edge.u].baseElevation);
            const double ev = static_cast<double>(tin.vertices[edge.v].baseElevation);
            const double dz = eu - ev;
            const double absDz = std::abs(dz);
            if (!(absDz / len > criticalTan)) continue;

            const double move = rate * (absDz - criticalTan * len);
            if (!std::isfinite(move)) {
                return Res::failure("thermal_erosion: non-finite move at edge (" +
                                    std::to_string(edge.u) + "," +
                                    std::to_string(edge.v) + ")");
            }
            const double sign = dz > 0.0 ? -1.0 : 1.0;
            const double d = sign * move * 0.5;
            const double nuD = eu + d;
            const double nvD = ev - d;
            if (!std::isfinite(nuD) || !std::isfinite(nvD)) {
                return Res::failure("thermal_erosion: non-finite elevation at edge (" +
                                    std::to_string(edge.u) + "," +
                                    std::to_string(edge.v) + ")");
            }
            const float nu = static_cast<float>(nuD);
            const float nv = static_cast<float>(nvD);
            if (!std::isfinite(nu) || !std::isfinite(nv)) {
                return Res::failure("thermal_erosion: non-finite elevation at edge (" +
                                    std::to_string(edge.u) + "," +
                                    std::to_string(edge.v) + ")");
            }
            tin.vertices[edge.u].baseElevation = nu;
            tin.vertices[edge.v].baseElevation = nv;
        }
    }
    return Res::success();
}

// Spec-signature overload (spec Stage 7 line 400 / Appendix A line 919).
inline core::Result<void> thermalErosion(tin::Tin& tin, float criticalTan, int iters,
                                         float rate) {
    ThermalParams p;
    p.criticalTan = criticalTan;
    p.iters = iters;
    p.rate = rate;
    return thermalErosion(tin, p);
}

}  // namespace riftfall::sgm::erosion
