#pragma once

// Streamlines along river channels + meanders (spec v2.0 Stage 9, §5 lines
// 427-433; milestone M8; W15).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. Depends only on core headers, the
// W8 TIN / FlowGraph headers and the W13 RiverNetwork header. All definitions
// are inline so the offline GLOB build compiles
// tests/test_streamlines_sedimentation.cpp as a standalone TU.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Params and defaults [G]. StreamlineParams:
//      meanderBaseAmplitude  amplitude constant in
//                            amp = meanderBaseAmplitude * A^(-1/2) (radians);
//                            >= 0, 0 disables meander displacement. Default
//                            0.02 rad.
//      meanderWavelength     meander wavelength along the reach arc length s
//                            in radians (constant, independent of A) [G];
//                            > 0. Default 0.5 rad.
//      widthScale            channel width constant in W = widthScale *
//                            A^(0.5) (radians, lon/lat metric); > 0.
//                            Default 0.01.
//      floodplainFactor      floodplain width multiplier in
//                            floodplainWidth = floodplainFactor * W; spec
//                            "~2-3 W" -> validated to [2, 3]. Default 2.5.
//      stepLength            lateral gradient-descent micro-step length in
//                            radians; > 0. Default 0.01 rad.
//      minSlope              |lateral directional derivative| below which a
//                            streamline point stops refining; >= 0. Default
//                            1e-4 (elevation units per radian).
//      maxIterations         maximum gradient micro-steps per polyline point;
//                            >= 0, 0 disables gradient refinement (pure
//                            meander). Default 4.
//    Validation: all doubles/floats must be finite, the ranges above must
//    hold; otherwise Result::failure. The PRNG seed is the explicit function
//    argument `seed` (it is NOT duplicated in StreamlineParams) [G].
//
// 2. Accumulation A source [G].
//      - flow != nullptr: A = max(flow->nodes[reach.upstream].accumulation,
//        flow->nodes[reach.downstream].accumulation). Both ids must be <
//        flow->nodes.size() and both accumulation values must be finite;
//        otherwise failure. The FlowGraph is never mutated (its cached
//        adjacency / accumulation are read as-is; the caller runs
//        FlowGraph::accumulate() first, as in W13).
//      - flow == nullptr (overload / fallback): A = max(1.0, (double)
//        reach.strahler). Strahler <= 1 therefore gives A = 1.0 [G].
//      - A is clamped to A >= 1e-6 before the sqrt / inverse-sqrt powers.
//
// 3. Channel width, floodplain and meander amplitude [G] (spec lines 431-433):
//      W = widthScale * sqrt(A)                         (W ~ A^0.5)
//      floodplainWidth = floodplainFactor * W           (2-3 W)
//      amp = meanderBaseAmplitude * A^(-1/2)            (amp ~ A^(-1/2))
//    All three are written to the ADDITIVE RiverReach fields channelWidth,
//    floodplainWidth, meanderAmplitude (trailing fields with 0 defaults in W13
//    river_network.hpp). Larger A -> larger W/floodplain and smaller amp.
//
// 4. Geometry model and point count [G]. The reach polyline is already a
//    seam-unwrapped chain on the universal cover (first point canonical, later
//    points may leave [0, 2*pi), consecutive |dlon| < pi - W13 [G] 4/B6). The
//    function preserves the number of polyline points and their upstream ->
//    downstream order (no resampling, no skeletonization): each input
//    polyline vertex is a streamline sample. `stepLength` is the lateral
//    gradient-descent micro-step and `s` in the meander law is the cumulative
//    arc length along the reach.
//
// 5. Gradient refinement (streamline = lateral descent to the channel
//    thalweg) [G]. Spec line 429 says particles spawn along the found
//    polylines and roll down the analytic gradient of h = baseElevation; spec
//    line 430 says skeletonization is not needed. This implementation refines
//    each polyline point WITHOUT changing the point count:
//      a) the local unit tangent comes from the (unwrapped) polyline
//         neighbours: forward difference at the first point, backward
//         difference at the last, central difference in the interior;
//         degenerate zero-length tangent falls back to (1, 0). The unit
//         normal is N = (-T.lat, T.lon) (perpendicular in the (lon, lat)
//         plane; longitude difference is the unwrapped coordinate delta, i.e.
//         arc length in radians on the unit cylinder metric);
//      b) for each point up to maxIterations micro-steps are applied: sample
//         the TIN face containing the current point (Tin::locateFace with a
//         lon wrapped into [0, 2*pi), lat clamped), compute the analytic
//         face gradient g = (dh/dlon, dh/dlat) from the face's three
//         baseElevation values (linear per face), and take the lateral
//         directional derivative gLat = g . N. If |gLat| < minSlope or
//         gLat == 0 the point stops; otherwise the point moves by
//         +-stepLength along N in the downhill lateral direction
//         (sign(-gLat));
//      c) the lateral offset from the original point is clamped to the
//         corridor [-0.5*W, +0.5*W] (half the channel width), so a point
//         never leaves its channel corridor;
//      d) if the TIN has NO faces (or the point is outside every face /
//         gradient is degenerate) refinement is skipped and only meanders
//         are applied [G: "иначе только меандры"].
//    Only the lateral (perpendicular to the centerline) component of the
//    downhill direction is used; along-channel motion would reorder the
//    points, which is explicitly not done.
//
// 6. Meanders [G] (spec line 431). After refinement, arc lengths s_i and
//    tangents/normals N_i are recomputed on the refined polyline and each
//    point is displaced perpendicular to the local tangent:
//        w(s_i) = amp * sin(2*pi*s_i / meanderWavelength + phase)
//        P_i += N_i * w(s_i)            (in (lon, lat))
//    phase is deterministic per (seed, reach): a SplitMix64 hash of
//    seed ^ hash(upstream, downstream, strahler, kind) mapped into [0, 2*pi).
//    Identical seed + TIN + network + params produce bitwise identical
//    results; a different seed changes the phase of every reach.
//
// 7. Output normalization [G]. After displacement the first point longitude is
//    made canonical (core::wrapLon -> [0, 2*pi)); every next point longitude
//    is re-unwrapped from the previous output longitude by the shortest signed
//    arc, so the output stays seam-continuous (consecutive |dlon| < pi). If
//    the shortest arc is exactly pi (ambiguous antipodal jump) the call fails.
//    Latitude is clamped into [-pi/2, pi/2] (core::clampLat); every output
//    coordinate must be finite. Polyline point z is preserved unchanged.
//
// 8. Validation and atomicity [G]. Failure cases (Result::failure):
//      - any parameter out of the finite/range rules of [G] 1;
//      - any TIN vertex has non-finite lon/lat/baseElevation, or (when faces
//        exist) a face has out-of-range/duplicate indices or zero/non-finite
//        seam-unwrapped area;
//      - a reach has polyline.size() < 2, a non-finite lon/lat/z, a latitude
//        outside [-pi/2, pi/2], or adjacent input longitudes with
//        |dlon| >= pi (broken B6 seam continuity);
//      - flow != nullptr and a reach endpoint is out of flow->nodes range or
//        its accumulation is non-finite;
//      - a computed width/amplitude is non-finite, or output normalization
//        produces a non-finite value or an antipodal (|dlon| == pi) jump.
//    All reach results are computed into temporary storage and committed only
//    after every reach succeeds, so a failure leaves `net` untouched. The Tin
//    and FlowGraph are const and never modified. An empty RiverNetwork
//    (reaches.empty()) is a no-op success (after parameter validation).
//
// 9. Repeat calls are NOT idempotent [G]: streamlinesRefine works in place on
//    reach.polyline, so a second call applies gradient refinement and meander
//    displacement again on the already displaced polyline (with the same
//    phase, but a tangent/corridor computed from the refined line). Callers
//    that need both the centerline and the refined line keep a copy of the
//    RiverNetwork before calling; the function gives no hidden "original"
//    memory. Calling it twice is still deterministic and keeps the polyline
//    valid/finite.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/river/river_network.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::river {

struct StreamlineParams {
    float meanderBaseAmplitude = 0.02f;  // rad; amp = base * A^(-1/2)
    float meanderWavelength = 0.5f;      // rad of arc length per period
    float widthScale = 0.01f;            // W = widthScale * sqrt(A) [rad]
    float floodplainFactor = 2.5f;       // floodplainWidth = factor * W, in [2,3]
    float stepLength = 0.01f;            // rad per lateral gradient micro-step
    float minSlope = 1e-4f;              // stop when |g . N| < minSlope
    int maxIterations = 4;               // lateral micro-steps per point (>= 0)
};

namespace detail {

// Shortest signed angular difference in (-pi, pi] (same convention as
// W8 tin/detail::wrapDiffSigned; duplicated to keep this header self-contained).
inline double slWrapDiffSigned(double d) noexcept {
    d = std::fmod(d, core::kTwoPi);
    if (d <= -core::kPi) {
        d += core::kTwoPi;
    } else if (d > core::kPi) {
        d -= core::kTwoPi;
    }
    return d;
}

// Pure uint64 SplitMix64 (no platform state, no rand/time/pointers).
inline std::uint64_t slSplitMix64(std::uint64_t z) noexcept {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

// Deterministic meander phase in [0, 2*pi) for one reach and seed [G] 6.
inline double slReachPhase(std::uint64_t seed, const RiverReach& reach) noexcept {
    std::uint64_t k = (static_cast<std::uint64_t>(reach.upstream) << 32) ^
                      static_cast<std::uint64_t>(reach.downstream);
    k ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(reach.strahler)) *
         0x9E3779B97F4A7C15ULL;
    k ^= static_cast<std::uint64_t>(
             static_cast<std::uint8_t>(reach.kind)) *
         0xBF58476D1CE4E5B9ULL;
    const std::uint64_t h =
        slSplitMix64(seed ^ slSplitMix64(k + 0x9E3779B97F4A7C15ULL));
    const double u =
        static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
    return u * core::kTwoPi;
}

// Seam-unwrapped local frame of a face anchored at its first vertex.
struct SlFaceFrame {
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    double cx = 0.0;
    double cy = 0.0;
};

inline SlFaceFrame slFaceFrame(const tin::Tin& tin, const tin::TinFace& f) noexcept {
    const core::CylCoord& a = tin.vertices[f.v0].pos;
    const core::CylCoord& b = tin.vertices[f.v1].pos;
    const core::CylCoord& c = tin.vertices[f.v2].pos;
    SlFaceFrame fr;
    fr.ax = a.lon;
    fr.ay = a.lat;
    fr.bx = fr.ax + slWrapDiffSigned(b.lon - a.lon);
    fr.by = b.lat;
    fr.cx = fr.ax + slWrapDiffSigned(c.lon - a.lon);
    fr.cy = c.lat;
    return fr;
}

// Analytic linear face gradient (dh/dlon, dh/dlat). Same equations as W14
// particle_erosion: g . (b - a) = h1 - h0, g . (c - a) = h2 - h0.
inline bool slFaceGradient(const SlFaceFrame& fr, double h0, double h1,
                           double h2, double& gx, double& gy) noexcept {
    const double e1x = fr.bx - fr.ax;
    const double e1y = fr.by - fr.ay;
    const double e2x = fr.cx - fr.ax;
    const double e2y = fr.cy - fr.ay;
    const double det = e1x * e2y - e1y * e2x;
    if (det == 0.0 || !std::isfinite(det)) return false;
    const double dh1 = h1 - h0;
    const double dh2 = h2 - h0;
    gx = (dh1 * e2y - dh2 * e1y) / det;
    gy = (e1x * dh2 - e2x * dh1) / det;
    return std::isfinite(gx) && std::isfinite(gy);
}

// Face gradient at a point (lon may be wrapped or unwrapped). Returns false
// when the TIN has no faces, the point is outside every face, or the gradient
// is degenerate/non-finite.
inline bool slSampleGradient(const tin::Tin& tin, const core::CylCoord& p,
                             double& gx, double& gy) noexcept {
    if (tin.faces.empty()) return false;
    if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return false;
    if (p.lat < -core::kHalfPi || p.lat > core::kHalfPi) return false;
    const std::optional<std::uint32_t> loc = tin.locateFace(p);
    if (!loc.has_value()) return false;
    const std::uint32_t fi = *loc;
    if (fi >= tin.faces.size()) return false;
    const tin::TinFace& f = tin.faces[fi];
    const SlFaceFrame fr = slFaceFrame(tin, f);
    return slFaceGradient(fr,
                          static_cast<double>(tin.vertices[f.v0].baseElevation),
                          static_cast<double>(tin.vertices[f.v1].baseElevation),
                          static_cast<double>(tin.vertices[f.v2].baseElevation),
                          gx, gy);
}

// Parameter validation [G] 1. Never touches the network.
inline core::Result<void> slValidateParams(const StreamlineParams& p) {
    using Res = core::Result<void>;
    if (!std::isfinite(p.meanderBaseAmplitude) || p.meanderBaseAmplitude < 0.0f) {
        return Res::failure("streamlines: meanderBaseAmplitude must be finite and >= 0");
    }
    if (!std::isfinite(p.meanderWavelength) || !(p.meanderWavelength > 0.0f)) {
        return Res::failure("streamlines: meanderWavelength must be finite and > 0");
    }
    if (!std::isfinite(p.widthScale) || !(p.widthScale > 0.0f)) {
        return Res::failure("streamlines: widthScale must be finite and > 0");
    }
    if (!std::isfinite(p.floodplainFactor) || p.floodplainFactor < 2.0f ||
        p.floodplainFactor > 3.0f) {
        return Res::failure("streamlines: floodplainFactor must be finite and in [2, 3]");
    }
    if (!std::isfinite(p.stepLength) || !(p.stepLength > 0.0f)) {
        return Res::failure("streamlines: stepLength must be finite and > 0");
    }
    if (!std::isfinite(p.minSlope) || p.minSlope < 0.0f) {
        return Res::failure("streamlines: minSlope must be finite and >= 0");
    }
    if (p.maxIterations < 0) {
        return Res::failure("streamlines: maxIterations must be >= 0");
    }
    return Res::success();
}

// TIN validation [G] 8: vertices finite; faces (if any) in range, distinct
// and non-degenerate in the seam-unwrapped frame. An empty TIN / face-less TIN
// is accepted (gradient refinement is skipped, meanders still apply).
inline core::Result<void> slValidateTin(const tin::Tin& tin) {
    using Res = core::Result<void>;
    const std::size_t n = tin.vertices.size();
    for (std::size_t i = 0; i < n; ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat)) {
            return Res::failure("streamlines: tin vertex " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!std::isfinite(v.baseElevation)) {
            return Res::failure("streamlines: tin vertex " + std::to_string(i) +
                                " has non-finite baseElevation");
        }
    }
    for (std::size_t fi = 0; fi < tin.faces.size(); ++fi) {
        const tin::TinFace& f = tin.faces[fi];
        if (f.v0 >= n || f.v1 >= n || f.v2 >= n) {
            return Res::failure("streamlines: tin face " + std::to_string(fi) +
                                " index out of range");
        }
        if (f.v0 == f.v1 || f.v1 == f.v2 || f.v0 == f.v2) {
            return Res::failure("streamlines: tin face " + std::to_string(fi) +
                                " has duplicate vertices");
        }
        const SlFaceFrame fr = slFaceFrame(tin, f);
        const double det =
            (fr.bx - fr.ax) * (fr.cy - fr.ay) - (fr.by - fr.ay) * (fr.cx - fr.ax);
        if (!std::isfinite(det) || det == 0.0) {
            return Res::failure("streamlines: tin face " + std::to_string(fi) +
                                " is degenerate (zero/non-finite area)");
        }
    }
    return Res::success();
}

// Unit tangent at point i of an unwrapped polyline [G] 5a.
inline void slPolylineTangent(const std::vector<core::CylCoord>& pl,
                              std::size_t i, double& tx, double& ty) noexcept {
    const std::size_t n = pl.size();
    double dx = 0.0;
    double dy = 0.0;
    if (n >= 2) {
        if (i == 0) {
            dx = pl[1].lon - pl[0].lon;
            dy = pl[1].lat - pl[0].lat;
        } else if (i + 1 == n) {
            dx = pl[n - 1].lon - pl[n - 2].lon;
            dy = pl[n - 1].lat - pl[n - 2].lat;
        } else {
            dx = pl[i + 1].lon - pl[i - 1].lon;
            dy = pl[i + 1].lat - pl[i - 1].lat;
        }
    }
    const double len = std::sqrt(dx * dx + dy * dy);
    if (!(len > 0.0) || !std::isfinite(len)) {
        tx = 1.0;
        ty = 0.0;
        return;
    }
    tx = dx / len;
    ty = dy / len;
}

// Per-reach working result (computed before commit for atomicity).
struct SlReachOut {
    std::vector<core::CylCoord> polyline;
    float channelWidth = 0.0f;
    float floodplainWidth = 0.0f;
    float meanderAmplitude = 0.0f;
};

inline core::Result<SlReachOut> slRefineReach(const RiverReach& reach,
                                              const tin::Tin& tin,
                                              const tin::FlowGraph* flow,
                                              std::uint64_t seed,
                                              const StreamlineParams& p) {
    using Res = core::Result<SlReachOut>;

    // --- input polyline validation [G] 8 ---
    const std::vector<core::CylCoord>& in = reach.polyline;
    if (in.size() < 2) {
        return Res::failure("streamlines: reach polyline must have >= 2 points");
    }
    for (std::size_t i = 0; i < in.size(); ++i) {
        const core::CylCoord& q = in[i];
        if (!std::isfinite(q.lon) || !std::isfinite(q.lat) || !std::isfinite(q.z)) {
            return Res::failure("streamlines: reach polyline point " +
                                std::to_string(i) + " is non-finite");
        }
        if (q.lat < -core::kHalfPi || q.lat > core::kHalfPi) {
            return Res::failure("streamlines: reach polyline point " +
                                std::to_string(i) + " latitude out of range");
        }
        if (i > 0) {
            const double dlon = q.lon - in[i - 1].lon;
            if (!(std::abs(dlon) < core::kPi)) {
                return Res::failure("streamlines: reach polyline breaks seam continuity at point " +
                                    std::to_string(i));
            }
        }
    }

    // --- accumulation A [G] 2 ---
    double A = 1.0;
    if (flow != nullptr) {
        const std::size_t nodeCount = flow->nodes.size();
        if (reach.upstream >= nodeCount || reach.downstream >= nodeCount) {
            return Res::failure("streamlines: reach endpoint out of flow graph node range");
        }
        const double aUp =
            static_cast<double>(flow->nodes[reach.upstream].accumulation);
        const double aDown =
            static_cast<double>(flow->nodes[reach.downstream].accumulation);
        if (!std::isfinite(aUp) || !std::isfinite(aDown)) {
            return Res::failure("streamlines: reach accumulation is non-finite");
        }
        A = std::max(aUp, aDown);
    } else {
        A = std::max(1.0, static_cast<double>(reach.strahler));
    }
    if (!std::isfinite(A)) {
        return Res::failure("streamlines: non-finite accumulation");
    }
    if (A < 1e-6) A = 1e-6;  // clamp A >= eps [G] 2

    // --- widths and amplitude [G] 3 ---
    const double W = static_cast<double>(p.widthScale) * std::sqrt(A);
    const double fp = static_cast<double>(p.floodplainFactor) * W;
    const double amp =
        static_cast<double>(p.meanderBaseAmplitude) / std::sqrt(A);
    if (!std::isfinite(W) || !std::isfinite(fp) || !std::isfinite(amp)) {
        return Res::failure("streamlines: non-finite width or amplitude");
    }

    const std::size_t n = in.size();

    // --- [G] 5: lateral gradient refinement (point count preserved) ---
    std::vector<core::CylCoord> refined = in;
    if (p.maxIterations > 0 && !tin.faces.empty()) {
        const double corridor = 0.5 * W;
        const double step = static_cast<double>(p.stepLength);
        const double minSlope = static_cast<double>(p.minSlope);
        for (std::size_t i = 0; i < n; ++i) {
            double tx = 0.0;
            double ty = 0.0;
            slPolylineTangent(in, i, tx, ty);
            const double nx = -ty;
            const double ny = tx;
            const double ox = in[i].lon;
            const double oy = in[i].lat;

            double offset = 0.0;
            for (int iter = 0; iter < p.maxIterations; ++iter) {
                core::CylCoord probe;
                probe.lon = core::wrapLon(ox + nx * offset);
                probe.lat = core::clampLat(oy + ny * offset);
                probe.z = 0.0;
                double gx = 0.0;
                double gy = 0.0;
                if (!slSampleGradient(tin, probe, gx, gy)) break;
                const double gLat = gx * nx + gy * ny;
                if (!std::isfinite(gLat)) break;
                if (std::fabs(gLat) < minSlope) break;
                if (gLat == 0.0) break;
                const double delta = (gLat > 0.0) ? -step : step;
                double next = offset + delta;
                if (next > corridor) next = corridor;
                if (next < -corridor) next = -corridor;
                if (next == offset) break;
                offset = next;
            }
            if (offset != 0.0) {
                const double nlon = ox + nx * offset;
                const double nlat = core::clampLat(oy + ny * offset);
                if (!std::isfinite(nlon) || !std::isfinite(nlat)) {
                    return Res::failure("streamlines: non-finite refined coordinate");
                }
                refined[i].lon = nlon;
                refined[i].lat = nlat;
            }
        }
    }

    // --- [G] 6: meanders ---
    std::vector<core::CylCoord> displaced = refined;
    if (p.meanderBaseAmplitude > 0.0f && amp > 0.0) {
        const double wavelength = static_cast<double>(p.meanderWavelength);
        const double phase = slReachPhase(seed, reach);
        std::vector<double> s(n, 0.0);
        for (std::size_t i = 1; i < n; ++i) {
            const double dx = refined[i].lon - refined[i - 1].lon;
            const double dy = refined[i].lat - refined[i - 1].lat;
            s[i] = s[i - 1] + std::sqrt(dx * dx + dy * dy);
        }
        for (std::size_t i = 0; i < n; ++i) {
            double tx = 0.0;
            double ty = 0.0;
            slPolylineTangent(refined, i, tx, ty);
            const double nx = -ty;
            const double ny = tx;
            const double w =
                amp * std::sin(core::kTwoPi * s[i] / wavelength + phase);
            const double nlon = refined[i].lon + nx * w;
            const double nlat = refined[i].lat + ny * w;
            if (!std::isfinite(nlon) || !std::isfinite(nlat)) {
                return Res::failure("streamlines: non-finite meander displacement");
            }
            displaced[i].lon = nlon;
            displaced[i].lat = nlat;
        }
    }

    // --- [G] 7: output normalization (canonical first lon, re-unwrap, lat clamp) ---
    SlReachOut out;
    out.polyline.resize(n);
    out.polyline[0] = displaced[0];
    out.polyline[0].lon = core::wrapLon(displaced[0].lon);
    out.polyline[0].lat = core::clampLat(displaced[0].lat);
    if (!std::isfinite(out.polyline[0].lon) ||
        !std::isfinite(out.polyline[0].lat)) {
        return Res::failure("streamlines: non-finite output coordinate at point 0");
    }
    for (std::size_t i = 1; i < n; ++i) {
        const double d = slWrapDiffSigned(displaced[i].lon -
                                          displaced[i - 1].lon);
        if (!(std::abs(d) < core::kPi)) {
            return Res::failure("streamlines: output seam discontinuity at point " +
                                std::to_string(i));
        }
        const double lon = out.polyline[i - 1].lon + d;
        const double lat = core::clampLat(displaced[i].lat);
        if (!std::isfinite(lon) || !std::isfinite(lat)) {
            return Res::failure("streamlines: non-finite output coordinate at point " +
                                std::to_string(i));
        }
        core::CylCoord q = displaced[i];
        q.lon = lon;
        q.lat = lat;
        out.polyline[i] = q;
    }
    out.channelWidth = static_cast<float>(W);
    out.floodplainWidth = static_cast<float>(fp);
    out.meanderAmplitude = static_cast<float>(amp);
    if (!std::isfinite(out.channelWidth) || !std::isfinite(out.floodplainWidth) ||
        !std::isfinite(out.meanderAmplitude)) {
        return Res::failure("streamlines: non-finite reach metadata");
    }
    return Res::success(std::move(out));
}

}  // namespace detail

// Refine river reaches along the TIN gradient and apply meanders + channel /
// floodplain width metadata. See header [G] 1-9. `tin` and `flow` are read
// only; `net.reaches` is mutated atomically on success.
inline core::Result<void> streamlinesRefine(RiverNetwork& net, const tin::Tin& tin,
                                            const tin::FlowGraph* flow,
                                            std::uint64_t seed,
                                            const StreamlineParams& p = {}) {
    using Res = core::Result<void>;
    {
        core::Result<void> vr = detail::slValidateParams(p);
        if (!vr.ok()) return Res::failure(vr.error());
        vr = detail::slValidateTin(tin);
        if (!vr.ok()) return Res::failure(vr.error());
    }
    if (net.reaches.empty()) return Res::success();

    // Validate flow endpoints/accumulations and compute every reach before
    // committing anything [G] 8. (Accumulation is also re-checked inside
    // slRefineReach; the pre-pass makes an invalid flow fail with a clear
    // message even before geometric work.)
    if (flow != nullptr) {
        const std::size_t nodeCount = flow->nodes.size();
        for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
            const RiverReach& r = net.reaches[ri];
            if (r.upstream >= nodeCount || r.downstream >= nodeCount) {
                return Res::failure("streamlines: reach " + std::to_string(ri) +
                                    " endpoint out of flow graph node range");
            }
            if (!std::isfinite(flow->nodes[r.upstream].accumulation) ||
                !std::isfinite(flow->nodes[r.downstream].accumulation)) {
                return Res::failure("streamlines: reach " + std::to_string(ri) +
                                    " accumulation is non-finite");
            }
        }
    }

    std::vector<detail::SlReachOut> outs;
    outs.reserve(net.reaches.size());
    for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
        core::Result<detail::SlReachOut> r =
            detail::slRefineReach(net.reaches[ri], tin, flow, seed, p);
        if (!r.ok()) {
            return Res::failure("streamlines: reach " + std::to_string(ri) + ": " +
                                r.error());
        }
        outs.push_back(std::move(r.value()));
    }

    for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
        RiverReach& r = net.reaches[ri];
        r.polyline = std::move(outs[ri].polyline);
        r.channelWidth = outs[ri].channelWidth;
        r.floodplainWidth = outs[ri].floodplainWidth;
        r.meanderAmplitude = outs[ri].meanderAmplitude;
    }
    return Res::success();
}

// Fallback overload without a FlowGraph: A is strahler-based ([G] 2).
inline core::Result<void> streamlinesRefine(RiverNetwork& net, const tin::Tin& tin,
                                            std::uint64_t seed,
                                            const StreamlineParams& p = {}) {
    return streamlinesRefine(net, tin, nullptr, seed, p);
}

}  // namespace riftfall::sgm::river
