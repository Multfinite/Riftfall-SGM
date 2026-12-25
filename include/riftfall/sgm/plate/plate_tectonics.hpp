#pragma once

// Plate tectonics for Stage 0 (spec v2.0 5 "Стадия 0", lines 239-251):
// deterministic plate motions, boundary convergence classification,
// distance-to-boundary and h_tect ridge, plus an injectable warp hook.
//
// std-only, header-only, no flecs / yaml / SHM / noise/** dependency.
// Warp is a std::function hook; the runtime wires the W6 curl plugin into it
// later. W10 only owns the hook and tests it with a deterministic fake warp.
//
// Decisions [G]:
// - Seeding [G] (W22): all plate-structure randomness is keyed by the
//   explicit PlateTectonicsConfig::structureSeed: Voronoi sites (through
//   CylinderVoronoi), plate motions and baseElev (below), hence boundary
//   geometry, convergence classes and derived plate masks too. It is
//   independent from the noise stack's generator_seed (spec §9.2): same
//   explicit config => bitwise identical PlateMap; same structureSeed with
//   different noise generator_seed => same plate structure, different h1.
//   No hidden inputs (no global state / rand / time / pointer entropy).
// - Motion: direction = 2*pi*u1, magnitude = motionScale * (0.5 + 0.5*u2),
//   u1/u2 from SplitMix64 hash streams keyed by (structureSeed, plate id).
//   Magnitude is >= 0.5*motionScale > 0, finite; stored as float in Plate
//   (SHM PLATE.motionX/motionY are float).
// - baseElev: uniform in [baseElevMin, baseElevMax] from a hash stream,
//   stored as float.
// - Boundary records are PER COMPONENT [G]: boundaries() holds one
//   PlateBoundary per Voronoi edge arc between plateA < plateB (a
//   near-antipodal pair may have two). Each component computes its own
//   normal, convergence and h_tect contribution independently.
// - Boundary normal: unit vector from plateA to plateB on the universal
//   cover, evaluated at the mean of THIS component's polyline points; both
//   sites are lifted to the periodic image nearest to that midpoint.
//   plateA < plateB is canonical, so "from A to B" is unambiguous.
// - Convergence sign (spec line 247): dm = motion_A - motion_B;
//   proj = dot(dm, normal A->B); proj > +convergenceEps => Convergent,
//   proj < -convergenceEps => Divergent, otherwise Transform. A moving toward
//   B is convergence (synthetic: A=(+1,0), B=(-1,0), n=(+1,0) => proj=+2).
// - distToBoundary(p, boundary): minimum cylindrical (wrap-aware) distance
//   from p to the polyline segments. p.lon is wrapped into [0, 2*pi) and the
//   segment is tested against the three periodic images k in {-1, 0, +1}.
//   The stored polyline is one continuous lift: first point canonical in
//   [0, 2*pi), consecutive |dlon| < pi, and every sample lies inside the
//   cell of plateA (width 2*pi), so stored longitudes stay within
//   (-2*pi, 4*pi). With p.lon in [0, 2*pi) the images k in {-1, 0, +1} cover
//   every seam crossing (verified against a k in [-2, 2] oracle on the test
//   grid; observed stored range (-0.86*pi, 2.70*pi) over 2640 builds; W23
//   warped polylines use the same lift through 0/2*pi).
// - h_tect(p) (spec line 248; W23 p-space semantics):
//     pid = plateAt(p)  (voronoi nearest site of warpPoint(p))
//     h = baseElev(pid) + max over CONVERGENT boundary components incident
//           to pid of ridged(d) * |dm| * K_tect,
//           d = distToBoundary(canonical p, boundary in p-space),
//           ridged(d) = (1 - d/dMax)^2 when d < dMax else 0.
//   |dm| = hypot(motionA.x - motionB.x, motionA.y - motionB.y), bounded by
//   2 * motionScale (|motion| in [0.5, 1] * motionScale); a ridge peak adds
//   at most 2 * motionScale * K_tect (2 * K_tect at default scale, with
//   base elev in [-0.5, 0.5]) - balance to be revisited before h1_bake [G].
//   Multiple convergent components on one plate: MAX (not sum) [G] - a single
//   tallest ridge dominates and triple junctions are not double-counted.
//   This generalizes spec line 248's singular dist_to_convergent_boundary to
//   the nearest CONVERGENT component [G]. Divergent and Transform components
//   never contribute.
// - Warp hook: warp(point) is applied FIRST; its result is normalized with
//   CylCoord::wrap() (lon -> [0, 2*pi), lat clamped to [-pi/2, pi/2]) and all
//   Voronoi / plateAt evaluation happens in warped coordinates. A non-finite
//   warp result falls back to identity (the wrapped input) [G]. Default warp
//   is identity; clearWarp() restores identity.
// - Warped boundary geometry [G] W23 (errata #8 CLOSED): the query model is
//   plateAt(p) = Voronoi(warp(p)), so the true A/B boundary in p-space is the
//   PREIMAGE warp^{-1}(VoronoiEdge). With a warp active (config.warp non-empty
//   at build, or setWarp()) map_.boundaries stores that preimage in p-space:
//   each Voronoi sample q is mapped back by deterministic fixed-point
//   iteration p_{k+1} = wrap(p_k + wrapSigned(q - warp(p_k))) (wrap-aware lon,
//   lat clamp, up to 64 steps, residual <= 1e-11 rad; if a pathological warp
//   does not contract, the best iterate is used deterministically [G]).
//   Warped boundaries are resampled to max(boundarySamples, 17) samples [G];
//   first point canonical [0,2pi), following points lifted continuously
//   (|dlon| < pi), lat in [-pi/2, pi/2]. Without a warp the polylines are the
//   unwarped Voronoi edges (W10/W22 behaviour bit-identical).
// - Convergence normal with a warp active [G] W23: geometric normal of the
//   warped polyline at its midpoint (perpendicular to the local tangent),
//   oriented deterministically so that an offset toward B makes siteB closer.
//   classifyConvergence(dm, n) sign convention is unchanged (0/1/2).
// - distanceToBoundary(p, boundary) measures from canonical p to the stored
//   polyline (no query warp). hTect(p): pid = plateAt(p) (query warp), baseElev
//   of pid, plus max over incident CONVERGENT components of ridged(d)*|dm|*K
//   with d = distanceToBoundary(p, boundary) in p-space. For identity/no warp
//   this equals the W10/W22 behaviour; for a non-trivial warp hTect(p) is NOT
//   base.hTect(warp(p)) because the ridge follows the warped contours.
// - Return types: hTect returns float (elevations are float in SHM TIN_VERTEX);
//   distanceToBoundary / boundaryNormal return double.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/plate/cylinder_voronoi.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"

namespace riftfall::sgm::plate {

namespace detail {

// Squared planar distance from (px,py) to segment (ax,ay)-(bx,by).
inline double pointSegmentDist2(double px, double py, double ax, double ay,
                                double bx, double by) noexcept {
    const double dx = bx - ax;
    const double dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    double t = 0.0;
    if (len2 > 0.0) {
        t = ((px - ax) * dx + (py - ay) * dy) / len2;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
    }
    const double qx = ax + t * dx;
    const double qy = ay + t * dy;
    const double ex = px - qx;
    const double ey = py - qy;
    return ex * ex + ey * ey;
}

// Signed shortest angular difference in (-pi, pi].
inline double wrapSigned(double d) noexcept {
    d = std::fmod(d, core::kTwoPi);
    if (d > core::kPi) {
        d -= core::kTwoPi;
    } else if (d <= -core::kPi) {
        d += core::kTwoPi;
    }
    return d;
}

// Resample a straight Voronoi-edge polyline (uniformly sampled in lon/lat on
// the universal cover) to `count` points by linear interpolation on the
// continuous lifted coordinates [G] W23. If count <= src.size() or src has
// fewer than 2 points, src is returned unchanged.
inline std::vector<core::CylCoord>
resampleStraightPolyline(const std::vector<core::CylCoord>& src,
                         std::uint32_t count) {
    if (src.size() < 2 || count <= src.size() || count < 2) return src;
    std::vector<core::CylCoord> out(count);
    const double last = static_cast<double>(src.size() - 1);
    const double inv = 1.0 / static_cast<double>(count - 1);
    for (std::uint32_t j = 0; j < count; ++j) {
        const double u = last * static_cast<double>(j) * inv;
        std::size_t i = static_cast<std::size_t>(u);
        if (i >= src.size() - 1) {
            out[j] = src.back();
            continue;
        }
        const double f = u - static_cast<double>(i);
        out[j].lon = src[i].lon + f * (src[i + 1].lon - src[i].lon);
        out[j].lat = src[i].lat + f * (src[i + 1].lat - src[i].lat);
        out[j].z = 0.0;
    }
    return out;
}

} // namespace detail

class PlateTectonics {
public:
    using WarpFn = std::function<core::CylCoord(const core::CylCoord&)>;

    static core::Result<PlateTectonics> build(const PlateTectonicsConfig& cfg) {
        auto vorRes = CylinderVoronoi::build(cfg);
        if (!vorRes.ok()) {
            return core::Result<PlateTectonics>::failure(vorRes.error());
        }
        PlateTectonics pt;
        pt.config_ = cfg;
        pt.voronoi_ = std::move(vorRes.value());

        const auto& sites = pt.voronoi_.sites();
        const std::uint32_t n = static_cast<std::uint32_t>(sites.size());
        pt.map_.plates.resize(n);
        const double elevMin = static_cast<double>(cfg.baseElevMin);
        const double elevSpan =
            static_cast<double>(cfg.baseElevMax) - static_cast<double>(cfg.baseElevMin);
        for (std::uint32_t i = 0; i < n; ++i) {
            Plate& p = pt.map_.plates[i];
            p.id = i;
            p.seedLon = sites[i].lon;
            p.seedLat = sites[i].lat;
            const std::uint64_t hAng =
                detail::hashMix(cfg.structureSeed, 0x4D4F54494FULL, i, 0);
            const std::uint64_t hMag =
                detail::hashMix(cfg.structureSeed, 0x4D4F54494FULL, i, 1);
            const double ang = core::kTwoPi * detail::unitDouble(hAng);
            const double mag =
                static_cast<double>(cfg.motionScale) *
                (0.5 + 0.5 * detail::unitDouble(hMag));
            p.motionX = static_cast<float>(mag * std::cos(ang));
            p.motionY = static_cast<float>(mag * std::sin(ang));
            const std::uint64_t hElev =
                detail::hashMix(cfg.structureSeed, 0x42415345ULL, i, 0);
            p.baseElev =
                static_cast<float>(elevMin + elevSpan * detail::unitDouble(hElev));
        }

        // Explicit warp hook from config [G] W23: empty => identity/unwarped.
        pt.warp_ = cfg.warp;
        pt.recomputeBoundaries();
        return core::Result<PlateTectonics>::success(std::move(pt));
    }

    // Physical classification (see header): proj = dot(dm, normal A->B).
    static Convergence classifyConvergence(double dmx, double dmy, double nx,
                                           double ny, double eps) noexcept {
        const double proj = dmx * nx + dmy * ny;
        if (proj > eps) return Convergence::Convergent;
        if (proj < -eps) return Convergence::Divergent;
        return Convergence::Transform;
    }

    const PlateTectonicsConfig& config() const noexcept { return config_; }
    const CylinderVoronoi& voronoi() const noexcept { return voronoi_; }
    const PlateMap& map() const noexcept { return map_; }
    const std::vector<Plate>& plates() const noexcept { return map_.plates; }
    const std::vector<PlateBoundary>& boundaries() const noexcept { return map_.boundaries; }

    const std::vector<std::uint32_t>& neighbors(std::uint32_t plateId) const noexcept {
        return voronoi_.neighbors(plateId);
    }

    // --- Warp hook [G] ----------------------------------------------------

    // Empty function => identity. Post-build setWarp/clearWarp recompute the
    // stored boundary polylines and convergence classes [G] W23.
    void setWarp(WarpFn warp) {
        warp_ = std::move(warp);
        recomputeBoundaries();
    }
    void clearWarp() {
        warp_ = nullptr;
        recomputeBoundaries();
    }

    // Apply warp (if any), fall back to input on non-finite result, then
    // normalize into canonical cylinder coordinates (lon [0, 2*pi), lat
    // clamped to [-pi/2, pi/2]).
    core::CylCoord warpPoint(const core::CylCoord& p) const {
        core::CylCoord w = p;
        if (warp_) {
            const core::CylCoord q = warp_(p);
            if (std::isfinite(q.lon) && std::isfinite(q.lat)) {
                w = q;
            }
        }
        w.wrap();
        return w;
    }

    // Plate at p in warped coordinates.
    std::uint32_t plateAt(const core::CylCoord& p) const {
        return voronoi_.plateAt(warpPoint(p));
    }

    float baseElev(std::uint32_t plateId) const noexcept {
        if (plateId >= map_.plates.size()) return 0.0f;
        return map_.plates[plateId].baseElev;
    }

    // Minimum wrap-aware cylindrical distance from p to the boundary polyline.
    double distanceToBoundary(const core::CylCoord& p,
                              const PlateBoundary& boundary) const noexcept {
        const auto& poly = boundary.polyline;
        if (poly.empty()) {
            return std::numeric_limits<double>::infinity();
        }
        if (poly.size() == 1) {
            return p.distanceTo(poly[0]);
        }
        const double pLon = core::wrapLon(p.lon);
        const double pLat = p.lat;
        double best2 = std::numeric_limits<double>::infinity();
        for (std::size_t s = 0; s + 1 < poly.size(); ++s) {
            const auto& a = poly[s];
            const auto& b = poly[s + 1];
            for (int k = -1; k <= 1; ++k) {
                const double px = pLon + static_cast<double>(k) * core::kTwoPi;
                const double d2 = detail::pointSegmentDist2(
                    px, pLat, a.lon, a.lat, b.lon, b.lat);
                if (d2 < best2) best2 = d2;
            }
        }
        return std::sqrt(best2);
    }

    // Unit normal of a boundary pointing from plateA to plateB on the
    // universal cover, evaluated at the polyline midpoint (mean point).
    std::pair<double, double>
    boundaryNormal(const PlateBoundary& boundary) const noexcept {
        return computeNormal(boundary.plateA, boundary.plateB, boundary.polyline);
    }

    // Base elevation of plateAt(p) plus the tallest convergent ridge in
    // p-space against the (possibly warped) stored boundary polylines [G] W23.
    float hTect(const core::CylCoord& p) const {
        const std::uint32_t pid = plateAt(p);
        const double base = static_cast<double>(map_.plates[pid].baseElev);
        core::CylCoord pc = p;
        pc.wrap();
        double best = 0.0;
        bool has = false;
        for (const auto& b : map_.boundaries) {
            if (b.plateA != pid && b.plateB != pid) continue;
            if (b.convergence != Convergence::Convergent) continue;
            const double d = distanceToBoundary(pc, b);
            if (!(d < config_.dMax)) continue;
            const double ridge = 1.0 - d / config_.dMax;
            const Plate& a = map_.plates[b.plateA];
            const Plate& c = map_.plates[b.plateB];
            const double dmx =
                static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
            const double dmy =
                static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
            const double dmMag = std::sqrt(dmx * dmx + dmy * dmy);
            const double contrib = ridge * ridge * dmMag * config_.kTect;
            if (!has || contrib > best) {
                best = contrib;
                has = true;
            }
        }
        return static_cast<float>(base + (has ? best : 0.0));
    }

private:
    // Deterministic inverse warp [G] W23: solve warp(p) == qTarget (canonical)
    // by fixed-point iteration p_{k+1} = wrap(p_k + wrapSigned(q - warp(p_k))).
    // Residual on lon (wrap-aware) and lat; stops at <= 1e-11 rad or 64
    // iterations; returns the iterate with the smallest observed residual so a
    // non-contracting pathological warp still yields a finite deterministic
    // point (best-iterate fallback).
    core::CylCoord inverseWarp(const core::CylCoord& qTarget) const noexcept {
        core::CylCoord p;
        p.lon = core::wrapLon(qTarget.lon);
        p.lat = core::clampLat(qTarget.lat);
        p.z = qTarget.z;
        if (!warp_) return p;
        constexpr int kMaxInverseIterations = 64;
        constexpr double kInverseTol = 1.0e-11;
        core::CylCoord best = p;
        double bestRes = std::numeric_limits<double>::infinity();
        for (int iter = 0; iter < kMaxInverseIterations; ++iter) {
            const core::CylCoord w = warpPoint(p);
            const double rlon = detail::wrapSigned(qTarget.lon - w.lon);
            const double rlat = qTarget.lat - w.lat;
            const double res = std::max(std::fabs(rlon), std::fabs(rlat));
            if (res < bestRes) {
                bestRes = res;
                best = p;
            }
            if (res <= kInverseTol) return p;
            p.lon = core::wrapLon(p.lon + rlon);
            p.lat = core::clampLat(p.lat + rlat);
        }
        return best;
    }

    // Geometric A->B normal of a WARPED boundary polyline [G] W23: local
    // tangent at the middle sample, perpendicular candidate, sign chosen so
    // that a small offset toward +n makes siteB closer than siteA in warped
    // space (equivalently plateAt == B away from triple points). Deterministic.
    std::pair<double, double>
    computeWarpedNormal(std::uint32_t plateA, std::uint32_t plateB,
                        const std::vector<core::CylCoord>& polyline) const noexcept {
        if (polyline.size() < 2) return computeSiteNormal(plateA, plateB, polyline);
        const std::size_t m = polyline.size() / 2;
        const std::size_t i0 = (m > 0) ? m - 1 : 0;
        const std::size_t i1 = (m + 1 < polyline.size()) ? m + 1 : polyline.size() - 1;
        double tx = polyline[i1].lon - polyline[i0].lon;
        double ty = polyline[i1].lat - polyline[i0].lat;
        double len = std::sqrt(tx * tx + ty * ty);
        if (!(len > 1e-14) || !std::isfinite(len)) {
            tx = polyline.back().lon - polyline.front().lon;
            ty = polyline.back().lat - polyline.front().lat;
            len = std::sqrt(tx * tx + ty * ty);
        }
        if (!(len > 1e-14) || !std::isfinite(len)) {
            return computeSiteNormal(plateA, plateB, polyline);
        }
        double nx = -ty / len;
        double ny = tx / len;
        const auto& sites = voronoi_.sites();
        if (plateA >= sites.size() || plateB >= sites.size()) return {nx, ny};
        const core::CylCoord sa{sites[plateA].lon, sites[plateA].lat, 0.0};
        const core::CylCoord sb{sites[plateB].lon, sites[plateB].lat, 0.0};
        core::CylCoord pm = polyline[m];
        pm.z = 0.0;
        auto closerToB = [&](double sgn) -> bool {
            core::CylCoord q;
            q.lon = core::wrapLon(pm.lon + sgn * 1e-3 * nx);
            q.lat = core::clampLat(pm.lat + sgn * 1e-3 * ny);
            q.z = 0.0;
            const core::CylCoord w = warpPoint(q);
            return w.distanceTo(sb) < w.distanceTo(sa);
        };
        const bool plusB = closerToB(1.0);
        const bool minusB = closerToB(-1.0);
        if (plusB && !minusB) return {nx, ny};
        if (minusB && !plusB) return {-nx, -ny};
        // Deterministic fallback: align with the lifted site vector A->B.
        const auto siteN = computeSiteNormal(plateA, plateB, polyline);
        const double dot = siteN.first * nx + siteN.second * ny;
        if (dot < 0.0) return {-nx, -ny};
        return {nx, ny};
    }

    // Unwarped A->B normal: unit site vector (B - A) on the universal cover
    // lifted nearest to the polyline mean (W10/W22 definition).
    std::pair<double, double>
    computeSiteNormal(std::uint32_t plateA, std::uint32_t plateB,
                      const std::vector<core::CylCoord>& polyline) const noexcept {
        if (polyline.empty()) return {1.0, 0.0};
        double mx = 0.0;
        for (const auto& pt : polyline) mx += pt.lon;
        mx /= static_cast<double>(polyline.size());
        const auto& sites = voronoi_.sites();
        if (plateA >= sites.size() || plateB >= sites.size()) return {1.0, 0.0};
        const double la = sites[plateA].lon;
        const double lb = sites[plateB].lon;
        const double ax = la + core::kTwoPi * std::round((mx - la) / core::kTwoPi);
        const double bx = lb + core::kTwoPi * std::round((mx - lb) / core::kTwoPi);
        const double nx = bx - ax;
        const double ny = sites[plateB].lat - sites[plateA].lat;
        const double len = std::sqrt(nx * nx + ny * ny);
        if (!(len > 0.0) || !std::isfinite(len)) return {1.0, 0.0};
        return {nx / len, ny / len};
    }

    std::pair<double, double>
    computeNormal(std::uint32_t plateA, std::uint32_t plateB,
                  const std::vector<core::CylCoord>& polyline) const noexcept {
        if (warp_) return computeWarpedNormal(plateA, plateB, polyline);
        return computeSiteNormal(plateA, plateB, polyline);
    }

    // Rebuild map_.boundaries from voronoi_.boundaries() using the current
    // warp_ [G] W23: unwarped copy when no warp, inverse-warped resampled
    // polylines in p-space otherwise; convergence recomputed per component.
    void recomputeBoundaries() {
        map_.boundaries.clear();
        map_.boundaries.reserve(voronoi_.boundaries().size());
        const bool warped = static_cast<bool>(warp_);
        const std::uint32_t targetSamples =
            warped ? std::max(config_.boundarySamples, kMinWarpedBoundarySamples)
                   : config_.boundarySamples;
        for (const auto& geom : voronoi_.boundaries()) {
            PlateBoundary b;
            b.plateA = geom.plateA;
            b.plateB = geom.plateB;
            if (!warped) {
                b.polyline = geom.polyline;
            } else {
                const auto qPts =
                    detail::resampleStraightPolyline(geom.polyline, targetSamples);
                b.polyline.reserve(qPts.size());
                core::CylCoord prev;
                for (std::size_t k = 0; k < qPts.size(); ++k) {
                    core::CylCoord qc = qPts[k];
                    qc.lon = core::wrapLon(qc.lon);
                    qc.lat = core::clampLat(qc.lat);
                    qc.z = 0.0;
                    core::CylCoord p = inverseWarp(qc);
                    p.lat = core::clampLat(p.lat);
                    if (k == 0) {
                        p.lon = core::wrapLon(p.lon);
                    } else {
                        double lon =
                            p.lon + core::kTwoPi *
                                        std::round((prev.lon - p.lon) /
                                                   core::kTwoPi);
                        double d = lon - prev.lon;
                        if (d > core::kPi) {
                            lon -= core::kTwoPi;
                        } else if (d < -core::kPi) {
                            lon += core::kTwoPi;
                        }
                        p.lon = lon;
                    }
                    p.z = 0.0;
                    prev = p;
                    b.polyline.push_back(p);
                }
                if (b.polyline.size() < 2) b.polyline = geom.polyline;
            }
            const auto nrm = computeNormal(b.plateA, b.plateB, b.polyline);
            const Plate& a = map_.plates[b.plateA];
            const Plate& c = map_.plates[b.plateB];
            const double dmx =
                static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
            const double dmy =
                static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
            b.convergence = classifyConvergence(
                dmx, dmy, nrm.first, nrm.second, config_.convergenceEps);
            map_.boundaries.push_back(std::move(b));
        }
    }

    PlateTectonicsConfig config_;
    CylinderVoronoi voronoi_;
    PlateMap map_;
    WarpFn warp_;
};

} // namespace riftfall::sgm::plate
