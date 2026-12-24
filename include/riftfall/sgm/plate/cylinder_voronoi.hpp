#pragma once

// Native cylindrical Voronoi / Delaunay for plate sites (Stage 0, spec v2.0
// 5 "Стадия 0", 4.3 PLATE_BOUNDARY, Appendix B5/B6).
//
// std-only, header-only, no flecs / yaml / SHM / noise/** dependency.
// Native C++ implementation (NOT a port of the Python generator).
//
// Algorithm [G]:
// 1. Sites: N = plateCount in [3, 24], deterministic from generator_seed.
//    Stranded layout: N equal longitude sectors x shuffled latitude strata
//    across [-kSiteLatBand, +kSiteLatBand] (0.4*pi = 72 deg), jitter +/-0.35
//    of a cell on both axes from SplitMix64 hash streams. A candidate is
//    rejected while its cylindrical distance to any earlier site is below
//    minSeparation = minSeparationFactor * sqrt(band_area / N)
//    (band_area = 2*pi * 2*kSiteLatBand). Rejections use attempt-indexed hash
//    streams, so resolution is deterministic; after kMaxSiteAttempts the build
//    fails with Result (never loops forever, no rand/time/pointers).
//    Same (seed, N, config) => identical sites; different seed => other sites.
// 2. Metric: cylDistance == core::CylCoord::distanceTo:
//      sqrt(dlon^2 + dlat^2), dlon = min(|lon1-lon2|, 2*pi - |lon1-lon2|)
//    with periodic longitude everywhere (seam wrap).
// 3. Delaunay on the universal cover: for every unordered pair A < B take A at
//    its base lift (lonA in [0, 2*pi)) and B at the longitudinally nearest
//    lift (shift kB in {-1, 0, +1}, |dx| <= pi). The Voronoi edge is the
//    bisector |x-A| = |x-B| clipped by the half-planes |x-A| <= |x-C| for
//    every lifted copy C of every site (including other copies of A and B)
//    with lift shift m in {-1, 0, +1}. Each half-plane is a linear inequality
//    in the bisector parameter t, so clipping is exact (1-D interval [t0,t1]).
//    The interval is additionally clipped to the physical cylinder surface
//    strip lat in [-pi/2, pi/2] (B5), so polar overhangs are cut at the pole
//    boundary [G]; the midpoint of A,B always lies inside the strip.
//    The pair is a Delaunay edge iff t1 - t0 > kMinBoundaryLength (1e-9).
//    This is the dual empty-circumcircle definition: every interior point x
//    of [t0,t1] defines a circle through A and B centered at x with no other
//    periodic copy strictly inside (tested by an oracle in the test suite).
//    Degenerate cocircular pairs (zero-length Voronoi edge) are dropped
//    deterministically, so no tie-break order is needed [G].
//    Why lift window {-1,0,+1} suffices [G]: sites lie in |lat| <= 0.4*pi and
//    N >= 3, so for every site the nearest neighbour is at cylindrical
//    distance <= sqrt((pi/3)^2 + (0.8*pi)^2) ~= 2.72 < 2*pi - 2.72; any
//    Voronoi cell point is within the nearest-neighbour distance of its site,
//    and lifted copies with |m| >= 2 are at planar distance >= 2*pi > 2*2.72
//    from the central copy, so their half-planes can never cut the segment.
//    Complexity: O(N^2 * N * 3) = O(N^3) ~ 40k half-plane tests for N = 24.
//    N > 24 is rejected with Result failure.
// 4. Boundary polyline: boundarySamples (default 9, valid 5..129) uniformly
//    spaced points on [t0, t1], endpoints included. Point 0 longitude is
//    canonical ([0, 2*pi)); every following point is unwrapped to the nearest
//    periodic image of the previous point, so consecutive |dlon| < pi and a
//    boundary crossing the seam stays continuous (B6). Later longitudes may
//    lie outside [0, 2*pi); plate_tectonics wraps input points, renderers wrap
//    for display. Latitude stays within [-pi/2, pi/2] (clipped to the strip).
// 5. plateAt(p): nearest site by cylDistance, tie-break smaller id (O(N)).
//    neighbors(id): sorted unique Delaunay neighbours from edges.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"

namespace riftfall::sgm::plate {

class CylinderVoronoi {
public:
    // Cylindrical metric, identical to core::CylCoord::distanceTo (seam wrap).
    static double cylDistance(const core::CylCoord& a, const core::CylCoord& b) noexcept {
        return a.distanceTo(b);
    }

    static core::Result<CylinderVoronoi> build(const PlateTectonicsConfig& cfg) {
        auto valid = validatePlateTectonicsConfig(cfg);
        if (!valid.ok()) return core::Result<CylinderVoronoi>::failure(valid.error());

        auto sitesRes = generateSites(cfg.plateCount, cfg.generatorSeed,
                                      cfg.minSeparationFactor);
        if (!sitesRes.ok()) {
            return core::Result<CylinderVoronoi>::failure(sitesRes.error());
        }

        CylinderVoronoi vor;
        vor.sites_ = std::move(sitesRes.value());
        const std::uint32_t n = static_cast<std::uint32_t>(vor.sites_.size());
        vor.minSeparation_ =
            cfg.minSeparationFactor *
            std::sqrt(core::kTwoPi * (2.0 * kSiteLatBand) / static_cast<double>(n));
        vor.adjacency_.resize(n);

        const double twoPi = core::kTwoPi;
        for (std::uint32_t i = 0; i < n; ++i) {
            for (std::uint32_t j = i + 1; j < n; ++j) {
                const double ax = vor.sites_[i].lon;
                const double ay = vor.sites_[i].lat;
                const double rawDx = vor.sites_[j].lon - ax;
                std::int32_t kb = 0;
                if (rawDx > core::kPi) {
                    kb = -1;
                } else if (rawDx < -core::kPi) {
                    kb = 1;
                }
                const double bx = vor.sites_[j].lon + static_cast<double>(kb) * twoPi;
                const double by = vor.sites_[j].lat;

                const double ddx = bx - ax;
                const double ddy = by - ay;
                const double dlen = std::sqrt(ddx * ddx + ddy * ddy);
                if (!(dlen > 0.0) || !std::isfinite(dlen)) continue;

                const double mx = 0.5 * (ax + bx);
                const double my = 0.5 * (ay + by);
                // Unit direction along the perpendicular bisector of A,B.
                const double ux = -ddy / dlen;
                const double uy = ddx / dlen;

                const double aNorm2 = ax * ax + ay * ay;
                double t0 = -std::numeric_limits<double>::infinity();
                double t1 = std::numeric_limits<double>::infinity();
                bool feasible = true;

                for (std::uint32_t s = 0; s < n && feasible; ++s) {
                    for (std::int32_t m = -1; m <= 1; ++m) {
                        if (s == i && m == 0) continue;
                        if (s == j && m == kb) continue;
                        const double cx = vor.sites_[s].lon + static_cast<double>(m) * twoPi;
                        const double cy = vor.sites_[s].lat;
                        // |x-A|^2 <= |x-C|^2  <=>  Acoef * t <= Bcoef.
                        const double vx = cx - ax;
                        const double vy = cy - ay;
                        const double aCoef = 2.0 * (ux * vx + uy * vy);
                        const double bCoef =
                            (cx * cx + cy * cy - aNorm2) - 2.0 * (mx * vx + my * vy);
                        if (std::abs(aCoef) < 1e-14) {
                            if (bCoef < 0.0) {
                                feasible = false;
                                break;
                            }
                        } else if (aCoef > 0.0) {
                            const double tb = bCoef / aCoef;
                            if (tb < t1) t1 = tb;
                        } else {
                            const double tb = bCoef / aCoef;
                            if (tb > t0) t0 = tb;
                        }
                    }
                }
                if (!feasible) continue;
                // Cylinder domain strip: lat(t) = my + t*uy in [-pi/2, pi/2].
                // Voronoi edges are restricted to the physical cylinder surface
                // (B5 lat invariant); a bisector that leaves the strip is cut
                // at the polar boundary [G].
                if (std::abs(uy) < 1e-14) {
                    if (my < -core::kHalfPi || my > core::kHalfPi) continue;
                } else {
                    double ta = (-core::kHalfPi - my) / uy;
                    double tb = (core::kHalfPi - my) / uy;
                    if (ta > tb) std::swap(ta, tb);
                    if (ta > t0) t0 = ta;
                    if (tb < t1) t1 = tb;
                }
                if (!(t1 > t0)) continue;
                if (!std::isfinite(t0) || !std::isfinite(t1)) continue;
                if (!(t1 - t0 > kMinBoundaryLength)) continue;

                PlateBoundaryGeometry geom;
                geom.plateA = i;
                geom.plateB = j;
                const std::uint32_t samples = cfg.boundarySamples;
                geom.polyline.resize(samples);
                const double inv = 1.0 / static_cast<double>(samples - 1);
                double prevLon = 0.0;
                for (std::uint32_t s = 0; s < samples; ++s) {
                    const double t = t0 + (t1 - t0) * (static_cast<double>(s) * inv);
                    const double px = mx + t * ux;
                    const double py = my + t * uy;
                    double lon = px;
                    if (s == 0) {
                        lon = core::wrapLon(lon);
                    } else {
                        const double shift =
                            std::round((prevLon - lon) / twoPi);
                        lon += shift * twoPi;
                        double d = lon - prevLon;
                        if (d > core::kPi) {
                            lon -= twoPi;
                        } else if (d < -core::kPi) {
                            lon += twoPi;
                        }
                    }
                    prevLon = lon;
                    geom.polyline[s] = core::CylCoord{lon, py, 0.0};
                }

                vor.boundaries_.push_back(std::move(geom));
                vor.edges_.emplace_back(i, j);
                vor.adjacency_[i].push_back(j);
                vor.adjacency_[j].push_back(i);
            }
        }

        for (std::uint32_t i = 0; i < n; ++i) {
            auto& adj = vor.adjacency_[i];
            std::sort(adj.begin(), adj.end());
            adj.erase(std::unique(adj.begin(), adj.end()), adj.end());
            if (adj.empty()) {
                return core::Result<CylinderVoronoi>::failure(
                    "Delaunay graph is not connected: plate has no neighbours");
            }
        }
        if (vor.edges_.size() < static_cast<std::size_t>(n)) {
            return core::Result<CylinderVoronoi>::failure(
                "Delaunay graph has fewer edges than vertices");
        }
        return core::Result<CylinderVoronoi>::success(std::move(vor));
    }

    std::uint32_t plateCount() const noexcept {
        return static_cast<std::uint32_t>(sites_.size());
    }

    const std::vector<PlateSite>& sites() const noexcept { return sites_; }

    double minSeparation() const noexcept { return minSeparation_; }

    // Canonical Delaunay edge list, sorted by (plateA, plateB), plateA < plateB.
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& edges() const noexcept {
        return edges_;
    }

    // One boundary geometry per edge, same order as edges().
    const std::vector<PlateBoundaryGeometry>& boundaries() const noexcept {
        return boundaries_;
    }

    const std::vector<std::vector<std::uint32_t>>& adjacency() const noexcept {
        return adjacency_;
    }

    // Sorted, unique neighbours of plateId; empty for an out-of-range id.
    const std::vector<std::uint32_t>& neighbors(std::uint32_t plateId) const noexcept {
        static const std::vector<std::uint32_t> kEmpty;
        if (plateId >= adjacency_.size()) return kEmpty;
        return adjacency_[plateId];
    }

    // Nearest site by cylindrical distance, tie-break smaller id. O(N).
    std::uint32_t plateAt(const core::CylCoord& p) const noexcept {
        std::uint32_t bestId = 0;
        double bestD = std::numeric_limits<double>::infinity();
        for (const auto& s : sites_) {
            const core::CylCoord c{s.lon, s.lat, 0.0};
            const double d = p.distanceTo(c);
            if (d < bestD) {
                bestD = d;
                bestId = s.id;
            }
        }
        return bestId;
    }

private:
    static core::Result<std::vector<PlateSite>>
    generateSites(std::uint32_t n, std::uint64_t seed, double minSepFactor) {
        const double lonSpan = core::kTwoPi;
        const double latSpan = 2.0 * kSiteLatBand;
        const double meanSpacing =
            std::sqrt(lonSpan * latSpan / static_cast<double>(n));
        const double minSep = minSepFactor * meanSpacing;
        const double sector = lonSpan / static_cast<double>(n);
        const double band = latSpan / static_cast<double>(n);

        // Deterministic Fisher-Yates permutation of latitude strata.
        std::vector<std::uint32_t> perm(n);
        for (std::uint32_t i = 0; i < n; ++i) perm[i] = i;
        std::uint64_t rng = detail::hashMix(seed, 0x504C415445ULL, 0, 0);
        for (std::uint32_t i = n; i > 1; --i) {
            rng = detail::splitmix64(rng + detail::kGolden64);
            const std::uint32_t j = static_cast<std::uint32_t>(rng % i);
            std::swap(perm[i - 1], perm[j]);
        }

        std::vector<PlateSite> sites;
        sites.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            bool placed = false;
            for (std::uint32_t attempt = 0; attempt < kMaxSiteAttempts; ++attempt) {
                const std::uint64_t h1 = detail::hashMix(seed, 0x1000ULL + i, 0x51ULL, attempt);
                const std::uint64_t h2 = detail::hashMix(seed, 0x1000ULL + i, 0x1AULL, attempt);
                const double jx = (detail::unitDouble(h1) - 0.5) * 0.7;
                const double jy = (detail::unitDouble(h2) - 0.5) * 0.7;
                double lon = (static_cast<double>(i) + 0.5 + jx) * sector;
                double lat = -kSiteLatBand +
                             (static_cast<double>(perm[i]) + 0.5 + jy) * band;
                lon = core::wrapLon(lon);
                if (lat > kSiteLatBand) lat = kSiteLatBand;
                if (lat < -kSiteLatBand) lat = -kSiteLatBand;
                const core::CylCoord cand{lon, lat, 0.0};
                bool separated = true;
                for (const auto& prev : sites) {
                    const core::CylCoord pc{prev.lon, prev.lat, 0.0};
                    if (cand.distanceTo(pc) < minSep) {
                        separated = false;
                        break;
                    }
                }
                if (separated) {
                    sites.push_back(PlateSite{i, lon, lat});
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                return core::Result<std::vector<PlateSite>>::failure(
                    "site generation failed to satisfy min separation");
            }
        }
        return core::Result<std::vector<PlateSite>>::success(std::move(sites));
    }

    std::vector<PlateSite> sites_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges_;
    std::vector<PlateBoundaryGeometry> boundaries_;
    std::vector<std::vector<std::uint32_t>> adjacency_;
    double minSeparation_ = 0.0;
};

} // namespace riftfall::sgm::plate
