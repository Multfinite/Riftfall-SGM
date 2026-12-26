#pragma once

// Sedimentation: flatten the TIN near river channels to the channel base level
// plus a small gradient (spec v2.0 Stage 10, §5 lines 435-439; milestone M9;
// W15).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. Depends only on core headers, the
// W8 TIN header and the W13 RiverNetwork header. All definitions are inline
// so the offline GLOB build compiles
// tests/test_streamlines_sedimentation.cpp as a standalone TU.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Params and defaults [G]. SedimentationParams:
//      influenceDistance     default influence half-width d in radians, used
//                            when a reach has no W15 floodplainWidth (or when
//                            useReachFloodplain == false); finite, > 0.
//                            Default 0.05 rad.
//      baseGradient          small rise of the floodplain target per radian of
//                            distance from the channel:
//                            target = riverBaseElevation + baseGradient * dist;
//                            finite, >= 0. Default 0.01 (elevation per rad).
//      strength              maximum blend weight at dist == 0; finite, in
//                            [0, 1]. Default 1.0. 0 is a no-op success.
//      distanceFalloff       exponent of the linear falloff:
//                            weight = strength * (1 - dist / d)^distanceFalloff;
//                            finite, > 0. Default 1.0 (pure linear falloff).
//      useReachFloodplain    true (default): if a reach carries
//                            floodplainWidth > 0 (filled by W15 M8
//                            streamlinesRefine, ~2-3 W), use it as d_effect
//                            for that reach; otherwise use influenceDistance.
//                            false: always use influenceDistance.
//    Validation (Result::failure): any parameter outside the rules above; a
//    reach with polyline.size() < 2, non-finite point coordinates, broken
//    input seam continuity (adjacent |dlon| >= pi), or non-finite/negative
//    channelWidth/floodplainWidth; any TIN vertex with non-finite lon/lat or
//    baseElevation. An empty TIN or an empty RiverNetwork (no reaches) is a
//    no-op success after validation.
//
// 2. Influence distance d_effect [G]. Per reach:
//      d_effect = (useReachFloodplain && reach.floodplainWidth > 0)
//                   ? reach.floodplainWidth : influenceDistance.
//    A reach contributes to a vertex only when that reach's nearest-channel
//    distance dist <= d_effect (strictly farther reaches are skipped and do
//    not modify the vertex).
//
// 3. Nearest point of each reach [G] (W25/F10 multi-reach). For every TIN
//    vertex (ascending vertex index == id, deterministic order) and for EVERY
//    reach independently the cylindrical distance to every polyline segment
//    is evaluated:
//      - each segment is projected in a seam-unwrapped local plane anchored
//        at the vertex longitude: ax = wrapDiffSigned(a.lon - p.lon),
//        bx = ax + wrapDiffSigned(b.lon - a.lon), x_v = 0; the closest point
//        is a + t*(b - a) with t = clamp(dot(p - a, b - a)/|b - a|^2, 0, 1)
//        (t = 0 for a zero-length segment);
//      - dist = sqrt(qx^2 + (qy - p.lat)^2) (same metric as
//        CylCoord::distanceTo, radial longitude metric);
//      - within one reach the segment scan is ascending with a STRICT
//        `dist < bestDist` update: ties are broken deterministically by the
//        earliest segment index [G]. A vertex near a seam sees a channel at
//        lon ~ 2*pi and a vertex at lon ~ 0 as close (wrap-aware projection),
//        so the seam is transparent and symmetric.
//
// 4. River base elevation at the closest point [G]. The closest point is
//    canonicalized (wrapLon lon, clampLat lat) and its height is sampled from
//    the TIN: locateFace + interpolateHeight (barycentric linear interpolation
//    of baseElevation, seam-aware). If the TIN has no faces or the closest
//    point lies outside every face, the fallback is the baseElevation of the
//    nearest TIN vertex (wrap-aware CylCoord::distanceTo, ascending id
//    tie-break) [G]. Applied per contributing reach.
//
// 5. Target, blend and falloff [G] (spec line 437; W25/F10 multi-reach):
//    For every contributing reach i:
//      dist_i   = distance to this reach's closest point
//      target_i = base_i + baseGradient * dist_i
//      ratio_i  = clamp(1 - dist_i / d_effect_i, 0, 1)
//      w_i      = clamp(strength * ratio_i^distanceFalloff, 0, 1)
//    Contributions with w_i <= 0 are skipped. Then:
//      0 contributions: vertex unchanged bit-for-bit;
//      1 contribution : new = old + (target_i - old) * w_i  (legacy W15
//                       single-reach behaviour, same arithmetic);
//      >1 contributions [G]: targetAvg = sum(w_i * target_i) / sum(w_i),
//                       alpha = clamp(sum(w_i), 0, 1),
//                       new = old + (targetAvg - old) * alpha
//                       (lerp to the weight-averaged target; overlapping
//                       floodplains merge, total strength saturates at 1).
//    Contributions are sorted by the canonical key (dist, lon, lat, weight)
//    before summation, so the result is independent of the order of reaches
//    in the network (up to bit-identical double summation) and of ties [G].
//    At dist == 0 the weight is `strength`; at dist == d_effect the weight is
//    0 (no contribution). Two overlapping reaches with the same target_i give
//    targetAvg == target_i; weights add (sum clamped to 1). The base level is
//    the local channel height, so the floodplain hugs the river bed and rises
//    gently away from it; the along-channel descent of the bed is inherited
//    by the target, keeping the floodplain monotonically descending
//    downstream wherever the river bed does.
//
// 6. Lowland alluvium [G] (spec line 438). No separate mountain mask is
//    invented: alluvial contrast comes from (a) the reach floodplain width
//    W15 sets from M8 (floodplainWidth ~ 2-3 W, W ~ A^0.5, so high-accumulation
//    downstream/lowland reaches flatten a wider band), (b) the distance
//    falloff that leaves steep terrain outside d_effect untouched, and
//    (c) the small baseGradient (flat floodplain vs sharp untouched slopes).
//
// 7. Mutation and determinism [G]. Only tin.vertices[i].baseElevation is
//    modified; faces/edges/neighbors, positions and kinds are untouched; the
//    RiverNetwork is const. All new elevations are computed into a temporary
//    buffer in double precision, checked finite, and committed only at the end:
//    a failure leaves the TIN untouched. Same TIN + network + params produce
//    bitwise identical results (no unordered containers / pointers / time).
//    A non-finite intermediate fails with Result::failure.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/river/river_network.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::erosion {

struct SedimentationParams {
    float influenceDistance = 0.05f;  // rad; used if reach has no floodplainWidth
    float baseGradient = 0.01f;       // elevation rise per radian from channel
    float strength = 1.0f;            // max blend weight in [0, 1]
    float distanceFalloff = 1.0f;     // exponent of (1 - dist/d), > 0
    bool useReachFloodplain = true;   // use W15 reach.floodplainWidth if > 0
};

namespace detail {

// Shortest signed angular difference in (-pi, pi] (same convention as W8
// tin/detail::wrapDiffSigned; duplicated to keep this header self-contained).
inline double sdWrapDiffSigned(double d) noexcept {
    d = std::fmod(d, core::kTwoPi);
    if (d <= -core::kPi) {
        d += core::kTwoPi;
    } else if (d > core::kPi) {
        d -= core::kTwoPi;
    }
    return d;
}

inline core::Result<void> sdValidateParams(const SedimentationParams& p) {
    using Res = core::Result<void>;
    if (!std::isfinite(p.influenceDistance) || !(p.influenceDistance > 0.0f)) {
        return Res::failure("sedimentation: influenceDistance must be finite and > 0");
    }
    if (!std::isfinite(p.baseGradient) || p.baseGradient < 0.0f) {
        return Res::failure("sedimentation: baseGradient must be finite and >= 0");
    }
    if (!std::isfinite(p.strength) || p.strength < 0.0f || p.strength > 1.0f) {
        return Res::failure("sedimentation: strength must be finite and in [0, 1]");
    }
    if (!std::isfinite(p.distanceFalloff) || !(p.distanceFalloff > 0.0f)) {
        return Res::failure("sedimentation: distanceFalloff must be finite and > 0");
    }
    return Res::success();
}

inline core::Result<void> sdValidateTin(const tin::Tin& tin) {
    using Res = core::Result<void>;
    for (std::size_t i = 0; i < tin.vertices.size(); ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat)) {
            return Res::failure("sedimentation: tin vertex " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!std::isfinite(v.baseElevation)) {
            return Res::failure("sedimentation: tin vertex " + std::to_string(i) +
                                " has non-finite baseElevation");
        }
    }
    return Res::success();
}

inline core::Result<void> sdValidateNetwork(const river::RiverNetwork& net) {
    using Res = core::Result<void>;
    for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
        const river::RiverReach& r = net.reaches[ri];
        if (r.polyline.size() < 2) {
            return Res::failure("sedimentation: reach " + std::to_string(ri) +
                                " polyline must have >= 2 points");
        }
        if (!std::isfinite(r.channelWidth) || r.channelWidth < 0.0f ||
            !std::isfinite(r.floodplainWidth) || r.floodplainWidth < 0.0f) {
            return Res::failure("sedimentation: reach " + std::to_string(ri) +
                                " has invalid width metadata");
        }
        for (std::size_t i = 0; i < r.polyline.size(); ++i) {
            const core::CylCoord& q = r.polyline[i];
            if (!std::isfinite(q.lon) || !std::isfinite(q.lat)) {
                return Res::failure("sedimentation: reach " + std::to_string(ri) +
                                    " point " + std::to_string(i) +
                                    " has non-finite coordinates");
            }
            if (i > 0) {
                const double dlon = q.lon - r.polyline[i - 1].lon;
                if (!(std::abs(dlon) < core::kPi)) {
                    return Res::failure("sedimentation: reach " + std::to_string(ri) +
                                        " breaks seam continuity at point " +
                                        std::to_string(i));
                }
            }
        }
    }
    return Res::success();
}

}  // namespace detail

// Flatten the TIN within d_effect of the river network to the channel base
// level + small gradient. See header [G] 1-7.
inline core::Result<void> sedimentation(tin::Tin& tin,
                                        const river::RiverNetwork& net,
                                        const SedimentationParams& p = {}) {
    using Res = core::Result<void>;
    {
        core::Result<void> vr = detail::sdValidateParams(p);
        if (!vr.ok()) return Res::failure(vr.error());
        vr = detail::sdValidateTin(tin);
        if (!vr.ok()) return Res::failure(vr.error());
        vr = detail::sdValidateNetwork(net);
        if (!vr.ok()) return Res::failure(vr.error());
    }

    const std::size_t nVerts = tin.vertices.size();
    if (nVerts == 0 || net.reaches.empty() || p.strength == 0.0f) {
        return Res::success();
    }

    const double strength = static_cast<double>(p.strength);
    const double baseGradient = static_cast<double>(p.baseGradient);
    const double falloffExp = static_cast<double>(p.distanceFalloff);
    const double defaultDist = static_cast<double>(p.influenceDistance);

    std::vector<double> newElev(nVerts);
    for (std::size_t i = 0; i < nVerts; ++i) {
        newElev[i] = static_cast<double>(tin.vertices[i].baseElevation);
    }

    struct Contribution {
        double dist = 0.0;
        double lon = 0.0;
        double lat = 0.0;
        double weight = 0.0;
    };
    std::vector<Contribution> contribs;
    contribs.reserve(net.reaches.size());

    for (std::size_t vi = 0; vi < nVerts; ++vi) {
        const core::CylCoord& pv = tin.vertices[vi].pos;
        if (!std::isfinite(pv.lon) || !std::isfinite(pv.lat)) {
            return Res::failure("sedimentation: non-finite vertex coordinate");
        }
        const double pLon = pv.lon;
        const double pLat = pv.lat;

        contribs.clear();
        // Per reach: nearest segment (strict '<' => earliest segment wins
        // ties within the reach) and its own d_effect [G] 3.
        for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
            const river::RiverReach& reach = net.reaches[ri];
            const std::vector<core::CylCoord>& pl = reach.polyline;
            double bestDist = std::numeric_limits<double>::infinity();
            double bestLon = 0.0;
            double bestLat = 0.0;
            bool found = false;
            for (std::size_t k = 0; k + 1 < pl.size(); ++k) {
                const core::CylCoord& a = pl[k];
                const core::CylCoord& b = pl[k + 1];
                const double ax = detail::sdWrapDiffSigned(a.lon - pLon);
                const double bx = ax + detail::sdWrapDiffSigned(b.lon - a.lon);
                const double ay = a.lat;
                const double by = b.lat;
                const double ex = bx - ax;
                const double ey = by - ay;
                const double len2 = ex * ex + ey * ey;
                double t = 0.0;
                if (len2 > 0.0 && std::isfinite(len2)) {
                    t = (-ax * ex + (pLat - ay) * ey) / len2;
                    if (t < 0.0) t = 0.0;
                    if (t > 1.0) t = 1.0;
                }
                const double qx = ax + t * ex;
                const double qy = ay + t * ey;
                const double dx = qx;  // point longitude offset from vertex (0)
                const double dy = qy - pLat;
                const double dist = std::sqrt(dx * dx + dy * dy);
                if (!std::isfinite(dist)) continue;
                if (dist < bestDist) {
                    bestDist = dist;
                    bestLon = core::wrapLon(pLon + qx);
                    bestLat = core::clampLat(qy);
                    found = true;
                }
            }
            if (!found) continue;

            double dEffect = defaultDist;
            if (p.useReachFloodplain && reach.floodplainWidth > 0.0f) {
                dEffect = static_cast<double>(reach.floodplainWidth);
            }
            if (!(dEffect > 0.0) || !std::isfinite(dEffect)) continue;
            if (!(bestDist <= dEffect)) continue;

            double ratio = 1.0 - bestDist / dEffect;
            if (ratio <= 0.0) continue;  // weight 0 at/beyond the boundary
            if (ratio > 1.0) ratio = 1.0;
            double weight = strength * std::pow(ratio, falloffExp);
            if (!std::isfinite(weight)) {
                return Res::failure("sedimentation: non-finite blend weight at vertex " +
                                    std::to_string(vi));
            }
            if (weight > 1.0) weight = 1.0;
            if (weight < 0.0) weight = 0.0;
            if (!(weight > 0.0)) continue;
            contribs.push_back(Contribution{bestDist, bestLon, bestLat, weight});
        }
        if (contribs.empty()) continue;  // 0 contributions: unchanged

        // Canonical order independent of the reach order in the network [G] 5.
        std::sort(contribs.begin(), contribs.end(),
                  [](const Contribution& a, const Contribution& b) {
                      if (a.dist != b.dist) return a.dist < b.dist;
                      if (a.lon != b.lon) return a.lon < b.lon;
                      if (a.lat != b.lat) return a.lat < b.lat;
                      return a.weight < b.weight;
                  });

        double sumW = 0.0;
        double sumWT = 0.0;
        double singleTarget = 0.0;
        double singleWeight = 0.0;
        for (std::size_t ci = 0; ci < contribs.size(); ++ci) {
            const Contribution& c = contribs[ci];
            // Base river elevation at the closest point [G] 4.
            bool haveBase = false;
            double base = 0.0;
            if (!tin.faces.empty()) {
                core::CylCoord cp;
                cp.lon = c.lon;
                cp.lat = c.lat;
                cp.z = 0.0;
                const std::optional<std::uint32_t> face = tin.locateFace(cp);
                if (face.has_value()) {
                    const float h = tin.interpolateHeight(*face, cp);
                    if (std::isfinite(h)) {
                        base = static_cast<double>(h);
                        haveBase = true;
                    }
                }
            }
            if (!haveBase) {
                // Fallback: nearest TIN vertex elevation (ascending id tie-break).
                double nearestDist = std::numeric_limits<double>::infinity();
                std::size_t nearestIdx = std::numeric_limits<std::size_t>::max();
                core::CylCoord cp;
                cp.lon = c.lon;
                cp.lat = c.lat;
                cp.z = 0.0;
                for (std::size_t k = 0; k < nVerts; ++k) {
                    const double d = tin.vertices[k].pos.distanceTo(cp);
                    if (!std::isfinite(d)) continue;
                    if (d < nearestDist) {
                        nearestDist = d;
                        nearestIdx = k;
                    }
                }
                if (nearestIdx == std::numeric_limits<std::size_t>::max()) {
                    return Res::failure(
                        "sedimentation: non-finite river base elevation at vertex " +
                        std::to_string(vi));
                }
                base = static_cast<double>(tin.vertices[nearestIdx].baseElevation);
            }
            if (!std::isfinite(base)) {
                return Res::failure("sedimentation: non-finite river base elevation at vertex " +
                                    std::to_string(vi));
            }

            const double target = base + baseGradient * c.dist;
            if (!std::isfinite(target)) {
                return Res::failure("sedimentation: non-finite target elevation at vertex " +
                                    std::to_string(vi));
            }
            sumW += c.weight;
            sumWT += c.weight * target;
            if (ci == 0) {
                singleTarget = target;
                singleWeight = c.weight;
            }
        }
        if (!(sumW > 0.0) || !std::isfinite(sumW) || !std::isfinite(sumWT)) {
            return Res::failure("sedimentation: non-finite blended elevation at vertex " +
                                std::to_string(vi));
        }

        const double old = static_cast<double>(tin.vertices[vi].baseElevation);
        double next = old;
        if (contribs.size() == 1) {
            // Legacy single-reach arithmetic (bit-preserved).
            next = old + (singleTarget - old) * singleWeight;
        } else {
            const double targetAvg = sumWT / sumW;
            double alpha = sumW;
            if (alpha > 1.0) alpha = 1.0;
            if (alpha < 0.0) alpha = 0.0;
            next = old + (targetAvg - old) * alpha;
        }
        if (!std::isfinite(next)) {
            return Res::failure("sedimentation: non-finite blended elevation at vertex " +
                                std::to_string(vi));
        }
        newElev[vi] = next;
    }

    // Commit only after all vertices succeeded [G] 7.
    for (std::size_t i = 0; i < nVerts; ++i) {
        if (!std::isfinite(newElev[i])) {
            return Res::failure("sedimentation: non-finite final elevation at vertex " +
                                std::to_string(i));
        }
    }
    for (std::size_t i = 0; i < nVerts; ++i) {
        tin.vertices[i].baseElevation = static_cast<float>(newElev[i]);
    }
    return Res::success();
}

}  // namespace riftfall::sgm::erosion
