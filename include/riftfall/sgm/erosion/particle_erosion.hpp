#pragma once

// Particle hydraulic erosion on the TIN (Lagrangian droplets; spec v2.0
// Stage 8, §5 lines 417-425; milestone M7; W14).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. Depends only on core headers and
// the W8 tin/tin.hpp header. All definitions are inline so the offline GLOB
// build can compile tests/test_thermal_particle_erosion.cpp as a standalone
// TU.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Params and defaults [G]. ParticleErosionParams:
//      particleCount      explicit number of droplets spawned (spec
//                         1e5-1e6 offline; tests use small numbers; 0 =
//                         no-op)
//      iterations         maximum STEPS PER PARTICLE (spec "50-100
//                         iterations" is read as the per-particle
//                         trajectory length; total step budget is
//                         <= particleCount * iterations)
//      seed               PRNG seed (SplitMix64 streams, see [G] 4)
//      K_e                erosion rate constant (>= 0)
//      K_d                deposition rate constant (>= 0)
//      capacityFactor     capacity constant C in capacity = C * water * speed * slope
//      gravity            speed-growth constant g in v' = sqrt(v^2 + 2 g slope step)
//      evaporation        fraction of carried water lost after each completed
//                         step in [0, 1]: water *= (1 - evaporation). Water
//                         starts at 1.0 and scales the carrying capacity, so
//                         evaporation makes the droplet drop its sediment
//                         load downstream (deposition) [G].
//      maxStep            step length in radians (lon/lat space) per iteration
//      maxSpeed           clamp for particle speed
//      maxDeltaPerStep    clamp for |height delta| applied per step
//      minSlope           below this |grad h| the particle stops (flat terrain)
//      sparseThreshold    |delta| threshold used for sparseIndices
//      threadCount        std::uint32_t; explicit worker count. 0 = use
//                         std::thread::hardware_concurrency() (1 if
//                         unavailable); 1 = sequential path (bitwise
//                         compatible with the W14 sequential result).
//    Defaults: particleCount = 0, iterations = 0, seed = 0, K_e = 0.01,
//    K_d = 0.01, capacityFactor = 1.0, gravity = 1.0, evaporation = 0.01,
//    maxStep = 0.01, maxSpeed = 10.0, maxDeltaPerStep = 0.05,
//    minSlope = 1e-6, sparseThreshold = 1e-6, threadCount = 0.
//    The spec-signature overload particleErosion(tin, particleCount,
//    iters, seed) uses exactly those defaults (sets particleCount/iters/seed only).
//    particleCount == 0 or iterations == 0 is a no-op success (zero deltas).
//
// 2. Validation [G]. Result::failure when:
//      - iterations < 0 (particleCount is uint32_t, so it is >= 0 by
//        type; 0 is a no-op success, not a failure)
//      - K_e, K_d, capacityFactor, gravity, minSlope or sparseThreshold is
//        non-finite or < 0; evaporation is non-finite, < 0 or > 1;
//      - maxStep, maxSpeed or maxDeltaPerStep is non-finite or <= 0;
//      - any tin.vertices[i].pos.lon/lat or baseElevation is non-finite;
//      - any face index is out of range, has duplicate vertices, or is
//        degenerate (zero/non-finite area determinant in seam-unwrapped
//        lon/lat).
//    An empty vertex list or a TIN with no faces is a no-op success with zero
//    deltas and particlesSpawned == 0 (nothing to spawn on). Validation runs
//    BEFORE any mutation, so a rejected call leaves the TIN untouched.
//
// 3. Coordinates and gradient [G]. Everything is expressed in the
//    cylinder's lon/lat metric (radians; same metric as CylCoord::distanceTo
//    and W8 edge lengths). Each face is handled in a seam-unwrapped local
//    plane anchored at its first vertex (shortest signed lon arc, identical to
//    W8 tin/detail::wrapDiffSigned). The TIN height is linear per face, so
//    the gradient g = (dh/dlon, dh/dlat) is constant over the face:
//        g solves g . (b - a) = h1 - h0,  g . (c - a) = h2 - h0
//    slope = |g|, downhill unit direction = -g / slope. NaN/Inf intermediates
//    are guarded.
//
// 4. PRNG and spawning [G]. SplitMix64 (pure uint64 arithmetic, no rand/time/
//    pointers). Per-particle stream:
//      state0 = seed ^ splitmix64(particleIndex * 0xD6E8FEB86659FD93ULL
//                                 + 0x9E3779B97F4A7C15ULL)
//    Draw order: (1) face = next() % faceCount (uniform by face INDEX, not
//    area-weighted), (2) r1 = next() >> 11 scaled to [0,1), (3) r2 likewise.
//    Spawn point barycentric weights: s = sqrt(r1); w0 = 1-s;
//    w1 = s*(1-r2); w2 = s*r2 (uniform in the triangle), mapped through the
//    seam-unwrapped face frame, then lon wrapped into [0, 2*pi) and lat
//    clamped into [-pi/2, pi/2]. Initial speed = 1.0, sediment = 0.0,
//    water = 1.0 (decays by evaporation per step, see [G] 5g2). Identical seed + TIN + params => bitwise
//    identical result; different seeds => different sampled trajectories.
//
// 5. Step model [G] (spec line 421 formula refined; see rationale below).
//    For each particle, up to `iterations` steps; each step:
//      a) barycentric weights of the current point in the current face; for
//         editing, negative weights are clamped to 0 and the three weights
//         renormalized to sum 1. Only the 3 vertices of the current face are
//         ever modified.
//      b) g, slope from the CURRENT (live) vertex heights. If slope < minSlope
//         or slope <= 0 the particle stops.
//      c) speed = min(sqrt(max(0, speed^2 + 2*g*slope*maxStep)), maxSpeed).
//      d) capacity = capacityFactor * water * speed * slope (water starts at
//         1.0; see step g2 below).
//      e) sediment-aware erosion/deposition:
//           if capacity > sediment:
//             erode = min(K_e * (capacity - sediment), maxDeltaPerStep)
//             sediment += erode; height[v_i] -= erode * w_i
//           else if sediment > capacity:
//             deposit = min(K_d * (sediment - capacity), maxDeltaPerStep,
//                           sediment)
//             sediment -= deposit; height[v_i] += deposit * w_i
//         RATIONALE [G]: spec line 421 writes erosion = K_e*speed*slope*
//         (1 - capacity) and deposition = K_d*speed*capacity, which has no
//         sediment state and is ambiguous once capacity is not a [0,1]
//         fraction. We keep the spec K_e/K_d rate constants but use the
//         standard droplet capacity model (erode when the droplet carries
//         less sediment than its capacity, deposit the excess otherwise),
//         which conserves the eroded sediment along the particle's path and
//         lets deposition actually occur (capacity in this model is
//         C*speed*slope, not a fraction).
//      f) move: position += (-g/slope) * maxStep in the face-local unwrapped
//         plane (constant step, no inertia [G]); if the new lat leaves
//         [-pi/2, pi/2] the particle stops. Face crossing: recompute
//         barycentric weights in the current face; if outside, cross the edge
//         with the most negative weight via the topological face adjacency
//         (W8 TIN edges are topological, so a face across the cylinder seam
//         is an ordinary neighbor; the new point's local unwrap relative to
//         the neighbor's first vertex makes the seam transparent). If the
//         neighbor does not contain the point (vertex crossing / large step)
//         or the edge is a boundary edge, fall back to Tin::locateFace()
//         (wrap-aware, first face by index); no face -> particle stops.
//      g) non-finite guard [G]: any non-finite intermediate, erosion/deposit
//         amount, sediment update or next position stops that particle BEFORE
//         this step's height delta is applied (particlesStopped++). Other
//         particles continue; the call still succeeds with finite heights.
//      g2) after a completed step the droplet loses water:
//         water *= (1 - evaporation) (clamped >= 0). Lower water lowers the
//         capacity on subsequent steps, so sediment carried from upslope is
//         deposited downstream (this is what makes deposition occur on a
//         slope, not only when the terrain flattens).
//    In-place sequential [G]: live heights are updated immediately after each
//    erosion/deposition event and later particles/steps see the updated
//    terrain (deterministic order: particle index ascending, step ascending;
//    no parallelism).
//
// 6. Heights, sign and W11 compatibility [G]. Live heights are accumulated in
//    double; at the end (after all particles) the TIN is written once:
//      erosionDeltaByVertex[i] = float(finalHeight[i] - initialHeight[i])
//      tin.vertices[i].baseElevation = float(finalHeight[i])
//    delta > 0 = deposition/uplift, delta < 0 = erosion/cut. The vector is
//    parallel to tin.vertices (index = vertex id). Because the TIN's
//    baseElevation is the final eroded height, baseElevation == initial +
//    delta up to float rounding, and the delta vector can be passed directly
//    to W11 AotBake::erosionDeltaByVertex (which records it as the correction
//    applied on top of the analytic base height; runtime reconstructs
//    h = base + delta). Tin faces/edges/neighbors are never modified.
//    Mass note: sediment is per-particle and is NOT conserved over the whole
//    TIN (particles start with sediment 0, can stop on flat/boundary faces
//    while still carrying sediment, and are not re-spawned); the sum of
//    deltas therefore need not be zero - only finiteness/bounds are guaranteed.
//
// 7. Sparse output and B7 helper [G]. sparseIndices lists vertex indices
//    with |delta| > sparseThreshold (strict `>`, threshold >= 0, default
//    1e-6). ParticleErosionResult::countNonzero(threshold) and
//    sparseFraction(threshold) expose the same rule. The module does NOT
//    enforce B7 (count(erosionDelta != 0) < 0.1 * |V|); that is a bake-time
//    invariant (W11). Tests pick small particle budgets to stay under 10%.
//
// 8. Statistics [G]. particlesSpawned = particles actually started (0 on a
//    no-op); particlesStopped = particles that terminated before completing
//    all `iterations` steps (flat slope, boundary/outside TIN, relocation
//    failure, non-finite guard); totalSteps = step bodies attempted
//    (<= particlesSpawned * iterations).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::erosion {

struct ParticleErosionParams {
    std::uint32_t particleCount = 0;
    int iterations = 0;
    std::uint64_t seed = 0;
    float K_e = 0.01f;
    float K_d = 0.01f;
    float capacityFactor = 1.0f;
    float gravity = 1.0f;
    float evaporation = 0.01f;
    float maxStep = 0.01f;
    float maxSpeed = 10.0f;
    float maxDeltaPerStep = 0.05f;
    float minSlope = 1e-6f;
    float sparseThreshold = 1e-6f;
    std::uint32_t threadCount = 0;  // 0 = hardware_concurrency; 1 = sequential
};

struct ParticleErosionResult {
    // Parallel to tin.vertices; final - initial (positive = deposition/uplift,
    // negative = erosion/cut). See header [G] 6.
    std::vector<float> erosionDeltaByVertex;
    // Indices i with |erosionDeltaByVertex[i]| > sparseThreshold, ascending.
    std::vector<std::uint32_t> sparseIndices;
    std::uint64_t particlesSpawned = 0;
    std::uint64_t particlesStopped = 0;
    std::uint64_t totalSteps = 0;

    // B7/sparse helpers [G] 7: count of |delta| > threshold.
    std::size_t countNonzero(float threshold = 1e-6f) const noexcept {
        std::size_t n = 0;
        for (float d : erosionDeltaByVertex) {
            if (std::fabs(d) > threshold) ++n;
        }
        return n;
    }

    double sparseFraction(float threshold = 1e-6f) const noexcept {
        if (erosionDeltaByVertex.empty()) return 0.0;
        return static_cast<double>(countNonzero(threshold)) /
               static_cast<double>(erosionDeltaByVertex.size());
    }
};

namespace detail {

// Shortest signed angular difference in (-pi, pi] (same convention as W8
// tin/detail::wrapDiffSigned; duplicated here to keep this header
// self-contained and independent of tin's detail namespace).
inline double peWrapDiffSigned(double d) noexcept {
    d = std::fmod(d, core::kTwoPi);
    if (d <= -core::kPi) {
        d += core::kTwoPi;
    } else if (d > core::kPi) {
        d -= core::kTwoPi;
    }
    return d;
}

// Seam-unwrapped local frame of a face relative to its first vertex.
struct PeFaceFrame {
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    double cx = 0.0;
    double cy = 0.0;
};

inline PeFaceFrame peFaceFrame(const tin::Tin& tin, const tin::TinFace& f) noexcept {
    const core::CylCoord& a = tin.vertices[f.v0].pos;
    const core::CylCoord& b = tin.vertices[f.v1].pos;
    const core::CylCoord& c = tin.vertices[f.v2].pos;
    PeFaceFrame fr;
    fr.ax = a.lon;
    fr.ay = a.lat;
    fr.bx = fr.ax + peWrapDiffSigned(b.lon - a.lon);
    fr.by = b.lat;
    fr.cx = fr.ax + peWrapDiffSigned(c.lon - a.lon);
    fr.cy = c.lat;
    return fr;
}

// Barycentric weights of local point (px, py) in the frame's triangle.
// Returns false for a degenerate determinant or non-finite weights.
inline bool peBarycentricLocal(const PeFaceFrame& fr, double px, double py,
                               double& w0, double& w1, double& w2) noexcept {
    if (!std::isfinite(px) || !std::isfinite(py)) return false;
    const double det =
        (fr.by - fr.cy) * (fr.ax - fr.cx) + (fr.cx - fr.bx) * (fr.ay - fr.cy);
    if (det == 0.0 || !std::isfinite(det)) return false;
    w0 = ((fr.by - fr.cy) * (px - fr.cx) + (fr.cx - fr.bx) * (py - fr.cy)) / det;
    w1 = ((fr.cy - fr.ay) * (px - fr.cx) + (fr.ax - fr.cx) * (py - fr.cy)) / det;
    w2 = 1.0 - w0 - w1;
    return std::isfinite(w0) && std::isfinite(w1) && std::isfinite(w2);
}

// Local frame + local point coordinates + barycentric weights for a point in
// a face. p.lon may be canonical or unwrapped; only finite values allowed.
inline bool peLocateInFace(const tin::Tin& tin, std::uint32_t face,
                           const core::CylCoord& p, PeFaceFrame& fr, double& px,
                           double& py, double& w0, double& w1, double& w2) noexcept {
    if (face >= tin.faces.size()) return false;
    fr = peFaceFrame(tin, tin.faces[face]);
    px = fr.ax + peWrapDiffSigned(p.lon - fr.ax);
    py = p.lat;
    return peBarycentricLocal(fr, px, py, w0, w1, w2);
}

// Linear height gradient over a face in lon/lat radians: g solves
// g.(b-a) = h1-h0 and g.(c-a) = h2-h0. Returns false if non-finite.
inline bool peFaceGradient(const PeFaceFrame& fr, double h0, double h1, double h2,
                           double& gx, double& gy, double& slope) noexcept {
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
    slope = std::sqrt(gx * gx + gy * gy);
    return std::isfinite(gx) && std::isfinite(gy) && std::isfinite(slope);
}

inline constexpr std::uint32_t kPeNoFace = 0xFFFFFFFFu;

struct PeFaceTopology {
    // neighbors[fi][k]: adjacent face across the edge opposite vertex k of
    // face fi (k=0 -> edge v1-v2, k=1 -> edge v2-v0, k=2 -> edge v0-v1);
    // kPeNoFace for a boundary edge.
    std::vector<std::array<std::uint32_t, 3>> neighbors;
};

// Builds face adjacency from W8 tin.edges() (canonical u<v, sorted). Edges
// shared by more than two faces (not produced by ordinary TIN surfaces) keep
// only the first two faces [G].
inline PeFaceTopology peBuildTopology(const tin::Tin& tin) {
    PeFaceTopology topo;
    const std::size_t faceCount = tin.faces.size();
    topo.neighbors.assign(faceCount,
                          std::array<std::uint32_t, 3>{kPeNoFace, kPeNoFace, kPeNoFace});
    if (faceCount == 0) return topo;
    const std::vector<tin::TinEdge>& edges = tin.edges();
    if (edges.empty()) return topo;

    std::vector<std::array<std::uint32_t, 2>> edgeFaces(
        edges.size(), std::array<std::uint32_t, 2>{kPeNoFace, kPeNoFace});
    std::vector<std::uint8_t> edgeFaceCount(edges.size(), 0);

    auto findEdge = [&](std::uint32_t a, std::uint32_t b) -> std::size_t {
        const std::uint32_t u = std::min(a, b);
        const std::uint32_t v = std::max(a, b);
        std::size_t lo = 0;
        std::size_t hi = edges.size();
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            const tin::TinEdge& e = edges[mid];
            if (e.u < u || (e.u == u && e.v < v)) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < edges.size() && edges[lo].u == u && edges[lo].v == v) return lo;
        return edges.size();
    };
    auto edgeEndpoints = [](const tin::TinFace& f, std::size_t k, std::uint32_t& a,
                            std::uint32_t& b) {
        if (k == 0) {
            a = f.v1;
            b = f.v2;
        } else if (k == 1) {
            a = f.v2;
            b = f.v0;
        } else {
            a = f.v0;
            b = f.v1;
        }
    };

    for (std::size_t fi = 0; fi < faceCount; ++fi) {
        for (std::size_t k = 0; k < 3; ++k) {
            std::uint32_t a = 0;
            std::uint32_t b = 0;
            edgeEndpoints(tin.faces[fi], k, a, b);
            const std::size_t ei = findEdge(a, b);
            if (ei == edges.size()) continue;
            const std::uint8_t cnt = edgeFaceCount[ei];
            if (cnt < 2) {
                edgeFaces[ei][static_cast<std::size_t>(cnt)] =
                    static_cast<std::uint32_t>(fi);
                edgeFaceCount[ei] = static_cast<std::uint8_t>(cnt + 1);
            }
        }
    }
    for (std::size_t fi = 0; fi < faceCount; ++fi) {
        for (std::size_t k = 0; k < 3; ++k) {
            std::uint32_t a = 0;
            std::uint32_t b = 0;
            edgeEndpoints(tin.faces[fi], k, a, b);
            const std::size_t ei = findEdge(a, b);
            if (ei == edges.size()) continue;
            if (edgeFaceCount[ei] != 2) continue;  // boundary edge
            const std::uint32_t f0 = edgeFaces[ei][0];
            const std::uint32_t f1 = edgeFaces[ei][1];
            topo.neighbors[fi][k] = (f0 == fi) ? f1 : f0;
        }
    }
    return topo;
}

// True when p has all barycentric weights >= -tol in the given face.
inline bool pePointInsideFace(const tin::Tin& tin, std::uint32_t face,
                              const core::CylCoord& p) noexcept {
    PeFaceFrame fr;
    double px = 0.0;
    double py = 0.0;
    double w0 = 0.0;
    double w1 = 0.0;
    double w2 = 0.0;
    if (!peLocateInFace(tin, face, p, fr, px, py, w0, w1, w2)) return false;
    return w0 >= -1e-7 && w1 >= -1e-7 && w2 >= -1e-7;
}

// Relocates `face` to the face containing newP. Tries the current face, then
// the topological neighbor across the edge with the most negative weight,
// then the wrap-aware global Tin::locateFace() fallback. Returns false when
// newP is outside every face (boundary edge / outside the TIN).
inline bool peRelocate(const tin::Tin& tin, const PeFaceTopology& topo,
                       const core::CylCoord& newP, std::uint32_t& face) noexcept {
    if (face >= tin.faces.size()) return false;
    PeFaceFrame fr;
    double px = 0.0;
    double py = 0.0;
    double w0 = 0.0;
    double w1 = 0.0;
    double w2 = 0.0;
    if (peLocateInFace(tin, face, newP, fr, px, py, w0, w1, w2)) {
        if (w0 >= -1e-9 && w1 >= -1e-9 && w2 >= -1e-9) return true;
        int k = 0;
        double minW = w0;
        if (w1 < minW) {
            minW = w1;
            k = 1;
        }
        if (w2 < minW) {
            minW = w2;
            k = 2;
        }
        const std::uint32_t nb = topo.neighbors[face][static_cast<std::size_t>(k)];
        if (nb != kPeNoFace && pePointInsideFace(tin, nb, newP)) {
            face = nb;
            return true;
        }
    }
    const std::optional<std::uint32_t> loc = tin.locateFace(newP);
    if (!loc.has_value()) return false;
    face = *loc;
    return true;
}

// SplitMix64 [G] 4: pure uint64 arithmetic, no platform state.
inline std::uint64_t peSplitMix64(std::uint64_t z) noexcept {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

class PeRng {
public:
    explicit PeRng(std::uint64_t state) noexcept : state_(state) {}
    std::uint64_t next() noexcept {
        state_ += 0x9E3779B97F4A7C15ULL;
        return peSplitMix64(state_);
    }
    double nextUnit() noexcept {  // [0, 1)
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

private:
    std::uint64_t state_;
};

// Validates parameters and TIN state read by particleErosion(). Never
// mutates the TIN. See header [G] 2.
inline core::Result<void> validateParticleInput(const tin::Tin& tin,
                                                 const ParticleErosionParams& p) {
    using Res = core::Result<void>;
    if (p.iterations < 0) {
        return Res::failure("particle_erosion: iterations must be >= 0");
    }
    if (!std::isfinite(p.K_e) || p.K_e < 0.0f) {
        return Res::failure("particle_erosion: K_e must be finite and >= 0");
    }
    if (!std::isfinite(p.K_d) || p.K_d < 0.0f) {
        return Res::failure("particle_erosion: K_d must be finite and >= 0");
    }
    if (!std::isfinite(p.capacityFactor) || p.capacityFactor < 0.0f) {
        return Res::failure("particle_erosion: capacityFactor must be finite and >= 0");
    }
    if (!std::isfinite(p.gravity) || p.gravity < 0.0f) {
        return Res::failure("particle_erosion: gravity must be finite and >= 0");
    }
    if (!std::isfinite(p.evaporation) || p.evaporation < 0.0f || p.evaporation > 1.0f) {
        return Res::failure("particle_erosion: evaporation must be finite and in [0, 1]");
    }
    if (!std::isfinite(p.maxStep) || !(p.maxStep > 0.0f)) {
        return Res::failure("particle_erosion: maxStep must be finite and > 0");
    }
    if (!std::isfinite(p.maxSpeed) || !(p.maxSpeed > 0.0f)) {
        return Res::failure("particle_erosion: maxSpeed must be finite and > 0");
    }
    if (!std::isfinite(p.maxDeltaPerStep) || !(p.maxDeltaPerStep > 0.0f)) {
        return Res::failure("particle_erosion: maxDeltaPerStep must be finite and > 0");
    }
    if (!std::isfinite(p.minSlope) || p.minSlope < 0.0f) {
        return Res::failure("particle_erosion: minSlope must be finite and >= 0");
    }
    if (!std::isfinite(p.sparseThreshold) || p.sparseThreshold < 0.0f) {
        return Res::failure("particle_erosion: sparseThreshold must be finite and >= 0");
    }
    const std::size_t n = tin.vertices.size();
    for (std::size_t i = 0; i < n; ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat)) {
            return Res::failure("particle_erosion: vertex " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!std::isfinite(v.baseElevation)) {
            return Res::failure("particle_erosion: vertex " + std::to_string(i) +
                                " has non-finite elevation");
        }
    }
    for (std::size_t fi = 0; fi < tin.faces.size(); ++fi) {
        const tin::TinFace& f = tin.faces[fi];
        if (f.v0 >= n || f.v1 >= n || f.v2 >= n) {
            return Res::failure("particle_erosion: face " + std::to_string(fi) +
                                " index out of range");
        }
        if (f.v0 == f.v1 || f.v1 == f.v2 || f.v0 == f.v2) {
            return Res::failure("particle_erosion: face " + std::to_string(fi) +
                                " has duplicate vertices");
        }
        const PeFaceFrame fr = peFaceFrame(tin, f);
        const double det =
            (fr.bx - fr.ax) * (fr.cy - fr.ay) - (fr.by - fr.ay) * (fr.cx - fr.ax);
        if (!std::isfinite(det) || det == 0.0) {
            return Res::failure("particle_erosion: face " + std::to_string(fi) +
                                " is degenerate (zero/non-finite area)");
        }
    }
    return Res::success();
}

}  // namespace detail

// Particle hydraulic erosion (Lagrangian droplets on the TIN).
// See header [G] 1-9.
//
// Execution model [G] (W26):
//   * threadCount <= 1: sequential path. Particles run in ascending
//     index; each particle simulates against the current live
//     heights (base = initial, shared delta vector). W14 sequential
//     semantics are preserved bitwise.
//   * threadCount > 1: fixed batches over particle index. batchSize =
//     max(1, particleCount / (threadCount * 4)). All particles of a
//     batch simulate against the immutable batch snapshot of the
//     live heights (read-only); per-particle edits are thread-local
//     scratch deltas; after the batch, deltas are reduced in particle
//     index order (then ascending vertex order). For fixed
//     (particleCount, iterations, seed, threadCount) results are
//     bit-identical across runs.

// Read/write view of vertex heights for one particle simulation.
// base: heights the particle starts from (initial for the sequential
// path, the batch snapshot for the parallel path).
// delta: this simulation's accumulated edits (starts zeroed; for
// the sequential path it is the shared delta vector).
struct PeHeightsView {
    const std::vector<double>& base;
    std::vector<double>& delta;
    PeHeightsView(const std::vector<double>& b, std::vector<double>& d)
        : base(b), delta(d) {}
    double height(std::uint32_t v) const noexcept {
        return base[v] + delta[v];
    }
    void addDelta(std::uint32_t v, double d) noexcept {
        delta[v] += d;
    }
};

// Value-only simulation parameters for one particle.
struct PeSimInput {
    std::uint64_t pi = 0;
    int iterations = 0;
    std::uint64_t seed = 0;
    double kE = 0.0;
    double kD = 0.0;
    double capFactor = 0.0;
    double gravity = 0.0;
    double evaporation = 0.0;
    double maxStep = 0.0;
    double maxSpeed = 0.0;
    double maxDelta = 0.0;
    double minSlope = 0.0;
};

struct PeSimOutput {
    std::uint64_t steps = 0;
    bool stoppedEarly = false;
};

// Simulates a single particle (Lagrangian droplet) for particle index
// `in.pi` against the immutable `base` heights plus this particle's
// own scratch deltas (`delta`). All reads of the current height go
// through view.height(v) = base[v] + delta[v]; all writes go
// through view.addDelta(v, d) (delta[v] += d).
inline PeSimOutput peSimulateOne(const PeSimInput& in,
                                 const tin::Tin& tin,
                                 const detail::PeFaceTopology& topo,
                                 const std::vector<double>& base,
                                 std::vector<double>& delta) {
    PeSimOutput out;
    const std::uint64_t pi = in.pi;
    detail::PeRng rng(in.seed ^ detail::peSplitMix64(
                                    pi * 0xD6E8FEB86659FD93ULL +
                                    0x9E3779B97F4A7C15ULL));
    const std::uint64_t faceCountU =
        static_cast<std::uint64_t>(tin.faces.size());

    // Spawn [G] 4.
    const std::uint32_t face0 =
        static_cast<std::uint32_t>(rng.next() % faceCountU);
    const double r1 = rng.nextUnit();
    const double r2 = rng.nextUnit();
    const double s = std::sqrt(r1);
    const double sw0 = 1.0 - s;
    const double sw1 = s * (1.0 - r2);
    const double sw2 = s * r2;
    const detail::PeFaceFrame sf = detail::peFaceFrame(tin, tin.faces[face0]);
    const double sx = sw0 * sf.ax + sw1 * sf.bx + sw2 * sf.cx;
    const double sy = sw0 * sf.ay + sw1 * sf.by + sw2 * sf.cy;
    if (!std::isfinite(sx) || !std::isfinite(sy)) {
        out.stoppedEarly = true;
        return out;
    }
    core::CylCoord pos;
    pos.lon = core::wrapLon(sx);
    pos.lat = std::min(core::kHalfPi, std::max(-core::kHalfPi, sy));
    pos.z = 0.0;

    std::uint32_t face = face0;
    double speed = 1.0;
    double sediment = 0.0;
    double water = 1.0;
    bool stoppedEarly = false;
    PeHeightsView view(base, delta);

    for (int stepIndex = 0; stepIndex < in.iterations; ++stepIndex) {
        ++out.steps;

        // (a) current face weights in the seam-unwrapped local frame.
        detail::PeFaceFrame fr;
        double px = 0.0;
        double py = 0.0;
        double w0 = 0.0;
        double w1 = 0.0;
        double w2 = 0.0;
        bool inside = detail::peLocateInFace(tin, face, pos, fr, px, py, w0, w1,
                                             w2) &&
                      w0 >= -1e-6 && w1 >= -1e-6 && w2 >= -1e-6;
        if (!inside) {
            // Should be rare (relocate already ran after the last move).
            if (!detail::peRelocate(tin, topo, pos, face)) {
                stoppedEarly = true;
                break;
            }
            inside = detail::peLocateInFace(tin, face, pos, fr, px, py, w0, w1,
                                            w2) &&
                     w0 >= -1e-6 && w1 >= -1e-6 && w2 >= -1e-6;
            if (!inside) {
                stoppedEarly = true;
                break;
            }
        }
        const tin::TinFace& f = tin.faces[face];

        double cw0 = std::max(0.0, w0);
        double cw1 = std::max(0.0, w1);
        double cw2 = std::max(0.0, w2);
        const double wsum = cw0 + cw1 + cw2;
        if (!(wsum > 0.0) || !std::isfinite(wsum)) {
            stoppedEarly = true;
            break;
        }
        cw0 /= wsum;
        cw1 /= wsum;
        cw2 /= wsum;

        // (b) face gradient, slope, downhill direction.
        double gx = 0.0;
        double gy = 0.0;
        double slope = 0.0;
        if (!detail::peFaceGradient(fr,
                                     view.height(f.v0),
                                     view.height(f.v1),
                                     view.height(f.v2),
                                     gx, gy, slope)) {
            stoppedEarly = true;
            break;
        }
        if (!(slope > 0.0) || !(slope >= in.minSlope)) {
            stoppedEarly = true;  // flat terrain -> stop [G] 5b
            break;
        }

        // (c) speed update.
        double v2 = speed * speed + 2.0 * in.gravity * slope * in.maxStep;
        if (!(v2 >= 0.0)) v2 = 0.0;
        const double maxSpeed2 = in.maxSpeed * in.maxSpeed;
        if (v2 > maxSpeed2) v2 = maxSpeed2;
        speed = std::sqrt(v2);
        if (!std::isfinite(speed)) {
            stoppedEarly = true;
            break;
        }

        // (d) capacity (water starts 1 and evaporates per completed step).
        const double capacity = in.capFactor * water * speed * slope;
        if (!std::isfinite(capacity)) {
            stoppedEarly = true;
            break;
        }

        // (e) sediment-aware erosion / deposition; only the current
        // face's 3 vertices are touched, weights sum to 1.
        const std::uint32_t fids[3] = {f.v0, f.v1, f.v2};
        const double fws[3] = {cw0, cw1, cw2};
        auto applySignedDelta = [&](double signedAmount) {
            for (std::size_t j = 0; j < 3; ++j) {
                const std::uint32_t vid = fids[j];
                view.addDelta(vid, signedAmount * fws[j]);
            }
        };

        if (capacity > sediment) {
            double erode = in.kE * (capacity - sediment);
            if (!std::isfinite(erode)) {
                stoppedEarly = true;
                break;
            }
            if (erode > in.maxDelta) erode = in.maxDelta;
            if (erode > 0.0) {
                const double nextSed = sediment + erode;
                if (!std::isfinite(nextSed)) {
                    stoppedEarly = true;
                    break;
                }
                for (double w : fws) {
                    if (!std::isfinite(w)) {
                        stoppedEarly = true;
                        break;
                    }
                }
                if (stoppedEarly) break;
                applySignedDelta(-erode);
                sediment = nextSed;
            }
        } else if (sediment > capacity) {
            double deposit = in.kD * (sediment - capacity);
            if (!std::isfinite(deposit)) {
                stoppedEarly = true;
                break;
            }
            if (deposit > in.maxDelta) deposit = in.maxDelta;
            if (deposit > sediment) deposit = sediment;
            if (deposit > 0.0) {
                const double nextSed = sediment - deposit;
                if (!std::isfinite(nextSed)) {
                    stoppedEarly = true;
                    break;
                }
                applySignedDelta(deposit);
                sediment = nextSed;
            }
        }

        // (f) move downhill by maxStep in the local unwrapped plane.
        const double dirX = -gx / slope;
        const double dirY = -gy / slope;
        const double npx = px + dirX * in.maxStep;
        const double npy = py + dirY * in.maxStep;
        if (!std::isfinite(npx) || !std::isfinite(npy)) {
            stoppedEarly = true;
            break;
        }
        if (npy < -core::kHalfPi || npy > core::kHalfPi) {
            stoppedEarly = true;  // left the latitude range -> stop [G] 5f
            break;
        }
        core::CylCoord nextPos;
        nextPos.lon = core::wrapLon(npx);
        nextPos.lat = npy;
        nextPos.z = 0.0;
        if (!detail::peRelocate(tin, topo, nextPos, face)) {
            stoppedEarly = true;  // boundary edge / outside TIN -> stop
            break;
        }
        pos = nextPos;

        // (g2) evaporation of carried water after a completed step.
        water *= (1.0 - in.evaporation);
        if (!(water >= 0.0)) water = 0.0;  // guard tiny negatives / NaN
        if (!std::isfinite(water)) {
            stoppedEarly = true;
            break;
        }
    }
    out.stoppedEarly = stoppedEarly;
    return out;
}

// Particle hydraulic erosion (Lagrangian droplets on the TIN).
// See header [G] 1-9.
inline core::Result<ParticleErosionResult> particleErosion(
    tin::Tin& tin, const ParticleErosionParams& p) {
    using Res = core::Result<ParticleErosionResult>;
    {
        core::Result<void> vr = detail::validateParticleInput(tin, p);
        if (!vr.ok()) return Res::failure(vr.error());
    }

    const std::size_t nVerts = tin.vertices.size();
    ParticleErosionResult result;
    result.erosionDeltaByVertex.assign(nVerts, 0.0f);

    // [G] 1/2: no-op cases (zero deltas, no particles spawned).
    if (p.particleCount == 0 || p.iterations == 0 || nVerts == 0 || tin.faces.empty()) {
        return Res::success(std::move(result));
    }

    const detail::PeFaceTopology topo = detail::peBuildTopology(tin);

    std::vector<double> initial(nVerts);
    for (std::size_t i = 0; i < nVerts; ++i) {
        initial[i] = static_cast<double>(tin.vertices[i].baseElevation);
    }

    const double kE = static_cast<double>(p.K_e);
    const double kD = static_cast<double>(p.K_d);
    const double capFactor = static_cast<double>(p.capacityFactor);
    const double gravity = static_cast<double>(p.gravity);
    const double evaporation = static_cast<double>(p.evaporation);
    const double maxStep = static_cast<double>(p.maxStep);
    const double maxSpeed = static_cast<double>(p.maxSpeed);
    const double maxDelta = static_cast<double>(p.maxDeltaPerStep);
    const double minSlope = static_cast<double>(p.minSlope);

    // Effective thread count: threadCount == 0 -> hardware_concurrency
    // (1 if unavailable); never more than particleCount.
    std::uint32_t threadCount = p.threadCount;
    if (threadCount == 0) {
        unsigned hw = std::thread::hardware_concurrency();
        threadCount = (hw == 0) ? 1u : static_cast<std::uint32_t>(hw);
    }
    if (threadCount == 0) threadCount = 1;
    if (threadCount > p.particleCount) threadCount = p.particleCount;

    // Value-only simulation parameters for particle pi.
    const auto makeSimInput = [&](std::uint64_t pi) {
        PeSimInput in;
        in.pi = pi;
        in.iterations = p.iterations;
        in.seed = p.seed;
        in.kE = kE;
        in.kD = kD;
        in.capFactor = capFactor;
        in.gravity = gravity;
        in.evaporation = evaporation;
        in.maxStep = maxStep;
        in.maxSpeed = maxSpeed;
        in.maxDelta = maxDelta;
        in.minSlope = minSlope;
        return in;
    };

    // delta accumulates the cumulative edits (relative to initial).
    std::vector<double> delta(nVerts, 0.0);
    std::uint64_t totalSteps = 0;
    std::uint64_t particlesStopped = 0;

    if (threadCount <= 1) {
        // Sequential path (W14 semantics): base = initial, shared delta.
        for (std::uint64_t pi = 0; pi < static_cast<std::uint64_t>(p.particleCount); ++pi) {
            const PeSimOutput sim =
                peSimulateOne(makeSimInput(pi), tin, topo, initial, delta);
            totalSteps += sim.steps;
            if (sim.stoppedEarly) ++particlesStopped;
        }
    } else {
        // Parallel path: fixed batches over particle index.
        const std::uint64_t particleCount = static_cast<std::uint64_t>(p.particleCount);
        std::uint64_t batchSize = particleCount /
            (static_cast<std::uint64_t>(threadCount) * 4u);
        if (batchSize < 1) batchSize = 1;
        for (std::uint64_t start = 0; start < particleCount; start += batchSize) {
            std::uint64_t end = start + batchSize;
            if (end > particleCount || end < start) end = particleCount;
            const std::uint64_t count = end - start;
            // Immutable batch snapshot of the current live heights.
            std::vector<double> base(nVerts);
            for (std::size_t i = 0; i < nVerts; ++i) base[i] = initial[i] + delta[i];
            // Per-particle thread-local scratch deltas.
            std::vector<std::vector<double>> scratch(
                static_cast<std::size_t>(count),
                std::vector<double>(nVerts, 0.0));
            std::vector<PeSimOutput> sims(static_cast<std::size_t>(count));
            // Deterministic chunking of the batch's particle indices.
            const std::size_t nthreads = std::min<std::size_t>(
                static_cast<std::size_t>(threadCount),
                static_cast<std::size_t>(count));
            std::vector<std::thread> pool;
            for (std::size_t t = 0; t < nthreads; ++t) {
                const std::size_t c0 = (static_cast<std::size_t>(count) * t) / nthreads;
                const std::size_t c1 = (static_cast<std::size_t>(count) * (t + 1)) / nthreads;
                pool.emplace_back([start, c0, c1,
                                    &base, &scratch, &sims,
                                    &tin, &topo, &makeSimInput] {
                    for (std::size_t idx = c0; idx < c1; ++idx) {
                        sims[idx] = peSimulateOne(
                            makeSimInput(start + idx), tin, topo, base, scratch[idx]);
                    }
                });
            }
            for (auto& th : pool) th.join();
            // Reduce batch deltas in deterministic order:
            // particle index ascending, then vertex ascending.
            for (std::uint64_t i = 0; i < count; ++i) {
                for (std::size_t v = 0; v < nVerts; ++v) {
                    if (scratch[static_cast<std::size_t>(i)][v] != 0.0) {
                        delta[v] += scratch[static_cast<std::size_t>(i)][v];
                    }
                }
            }
            for (std::uint64_t i = 0; i < count; ++i) {
                totalSteps += sims[static_cast<std::size_t>(i)].steps;
                if (sims[static_cast<std::size_t>(i)].stoppedEarly) {
                    ++particlesStopped;
                }
            }
        }
    }

    result.particlesSpawned = static_cast<std::uint64_t>(p.particleCount);
    result.totalSteps = totalSteps;
    result.particlesStopped = particlesStopped;

    // [G] 6: finite check before any write, then commit heights + deltas.
    std::vector<double> live(nVerts);
    for (std::size_t i = 0; i < nVerts; ++i) {
        live[i] = initial[i] + delta[i];
        const double d = live[i] - initial[i];
        if (!std::isfinite(live[i]) || !std::isfinite(d)) {
            return Res::failure("particle_erosion: non-finite final elevation at vertex " +
                                std::to_string(i));
        }
    }
    for (std::size_t i = 0; i < nVerts; ++i) {
        tin.vertices[i].baseElevation = static_cast<float>(live[i]);
        result.erosionDeltaByVertex[i] = static_cast<float>(live[i] - initial[i]);
    }
    for (std::size_t i = 0; i < nVerts; ++i) {
        if (std::fabs(result.erosionDeltaByVertex[i]) > p.sparseThreshold) {
            result.sparseIndices.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return Res::success(std::move(result));
}

// Spec-signature overload (spec Stage 8 line 420 / Appendix A line 920).
// Uses the ParticleErosionParams defaults [G] 1.
inline core::Result<ParticleErosionResult> particleErosion(tin::Tin& tin,
                                                           int particleCount,
                                                           int iters,
                                                           std::uint64_t seed) {
    if (particleCount < 0 || iters < 0) {
        using Res = core::Result<ParticleErosionResult>;
        return Res::failure(
            "particle_erosion: particleCount and iterations must be >= 0");
    }
    ParticleErosionParams p;
    p.particleCount = static_cast<std::uint32_t>(particleCount);
    p.iterations = iters;
    p.seed = seed;
    return particleErosion(tin, p);
}

}  // namespace riftfall::sgm::erosion
