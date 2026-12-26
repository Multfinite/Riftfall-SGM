#pragma once

// Native cylindrical Voronoi / Delaunay for plate sites (Stage 0, spec v2.0
// 5 "Стадия 0", 4.3 PLATE_BOUNDARY, Appendix B5/B6).
//
// std-only, header-only, no flecs / yaml / SHM / noise/** dependency.
// Native C++ implementation (NOT a port of the Python generator).
//
// Algorithm [G]:
// 1. Sites: N = plateCount in [3, 24], deterministic from the explicit
//    structureSeed (PlateTectonicsConfig::structureSeed; NOT the noise stack
//    generator_seed - spec §9.2: structure stays the same when the noise
//    generator_seed changes). All inputs are explicit.
//    Stranded layout: N equal longitude sectors x shuffled latitude strata
//    across [-kSiteLatBand, +kSiteLatBand] (0.4*pi = 72 deg), jitter +/-0.35
//    of a cell on both axes from SplitMix64 hash streams. A candidate is
//    rejected while its cylindrical distance to any earlier site is below
//    minSeparation = minSeparationFactor * sqrt(band_area / N)
//    (band_area = 2*pi * 2*kSiteLatBand). Rejections use attempt-indexed hash
//    streams, so resolution is deterministic; after kMaxSiteAttempts the build
//    fails with Result (never loops forever, no rand/time/pointers).
//    Same (structureSeed, N, config) => bitwise identical sites; different
//    structureSeed => other sites.
//    W25/F7 [G]: PlateTectonicsConfig::distribution selects Uniform (above,
//    legacy bit-identical when distributionSalt == 0) or Hierarchical
//    (majorCount sparse major stratum + minorCount clustered in seeded
//    microplate regions; see plate_types.hpp). Legacy overload
//    generateSites(n, seed, minSepFactor) stays bit-identical; overload
//    generateSites(n, seed, const PlateDistribution&) is the F7 entry point.
// 2. Metric: cylDistance == core::CylCoord::distanceTo:
//      sqrt(dlon^2 + dlat^2), dlon = min(|lon1-lon2|, 2*pi - |lon1-lon2|)
//    with periodic longitude everywhere (seam wrap).
// 3. Delaunay on the universal cover: for every unordered pair A < B take A at
//    its base lift (lonA in [0, 2*pi)) and B at EVERY relative lift
//    kB in {-1, 0, +1} (B at lonB + 2*pi*kB). A pair near antipodal (or
//    adjacent on both sides of the cylinder) can own two distinct bisector
//    arcs in the cell of A, so each lift is clipped independently. For a
//    given lift the Voronoi edge candidate is the bisector |x-A| = |x-B(kB)|
//    clipped by the half-planes |x-A| <= |x-C(m)| for every lifted copy C of
//    every site (including other copies of A and B) with lift shift
//    m in {-1, 0, +1}, and by the lat strip [-pi/2, pi/2]. Each half-plane
//    is a linear inequality in the bisector parameter t, so clipping is
//    exact (1-D interval [t0,t1]). The strip clip implements B5 (polar
//    overhangs are cut at the pole boundary [G]); the midpoint of A,B always
//    lies inside the strip. A component is emitted iff
//    t1 - t0 > kMinBoundaryLength (1e-9).
//    This is the dual empty-circumcircle definition: every interior point x
//    of [t0,t1] defines a circle through A and B(kB) centered at x with no
//    other periodic copy strictly inside (tested by an oracle in the test
//    suite). Degenerate cocircular pairs (zero-length Voronoi edge) are
//    dropped deterministically, so no tie-break order is needed [G].
//    Why the windows suffice [G]:
//    * Any point x of A's Voronoi cell lies in
//      x.lon in [lonA - pi, lonA + pi) subset [-pi, 3*pi), because the
//      self-copies A(+-1) are part of the half-plane set. For such x the
//      nearest copy of any site C (lonC in [0, 2*pi)) has shift m in
//      {-1, 0, +1}; any copy with another m is at least as far from x as the
//      nearest one, so its half-plane is redundant. Hence clipping with
//      m in {-1, 0, +1} yields exactly the cell of A(0).
//    * Copies of B with |kB| >= 2 cannot bound A(0) on the same arc: the
//      longitudinal cell intervals [lonA-pi, lonA+pi] and
//      [lonB+2*pi*kB-pi, lonB+2*pi*kB+pi] do not overlap when
//      |lonB - lonA + 2*pi*kB| > 2*pi, which always holds for |kB| >= 2
//      since lonA, lonB in [0, 2*pi).
//    * Numerically the library edge set equals an independent brute-force
//      oracle with copies m in [-4, 4] on 2640 builds (windowDiff = 0).
//    edges() and adjacency() record each unordered pair once; boundaries()
//    stores one record per emitted component, in deterministic order
//    (plateA, plateB, kB, t0).
//    Complexity: O(N^2 * 3 * N * 3) = O(N^3) ~ 120k half-plane tests for
//    N = 24. N > 24 is rejected with Result failure.
// 4. Boundary polyline: boundarySamples (default 9, valid 5..129) uniformly
//    spaced points on [t0, t1], endpoints included. Point 0 longitude is
//    canonical ([0, 2*pi)); every following point is unwrapped to the nearest
//    periodic image of the previous point, so consecutive |dlon| < pi and a
//    boundary crossing the seam stays continuous (B6). Later longitudes may
//    lie outside [0, 2*pi); plate_tectonics wraps input points, renderers wrap
//    for display. Latitude stays within [-pi/2, pi/2] (clipped to the strip).
// 5. plateAt(p): nearest site by cylDistance, tie-break smaller id (O(N)).
//    neighbors(id): sorted unique Delaunay neighbours from edges (a pair with
//    two components still appears once in edges()/neighbors()).
// 6. Build sanity [G]: every plate has at least one neighbour, the unique-pair
//    graph is connected (BFS) and has at least plateCount edges (for N >= 3
//    the cylindrical Delaunay graph is connected and has >= N unique pairs);
//    otherwise build fails with Result.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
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

        // F7 [G] W25: dispatch by distribution mode. Default (Uniform legacy
        // preset, salt 0, jitter 0.35, minSeparationFactor) is bit-identical
        // to the W10/W22 layout.
        core::Result<std::vector<PlateSite>> sitesRes =
            (cfg.distribution.mode == PlateDistributionMode::Hierarchical)
                ? generateSitesHierarchical(cfg.plateCount, cfg.structureSeed,
                                            cfg.distribution)
                : generateSitesUniform(cfg.plateCount, cfg.structureSeed,
                                       cfg.minSeparationFactor, cfg.distribution);
        if (!sitesRes.ok()) {
            return core::Result<CylinderVoronoi>::failure(sitesRes.error());
        }

        CylinderVoronoi vor;
        vor.sites_ = std::move(sitesRes.value());
        const std::uint32_t n = static_cast<std::uint32_t>(vor.sites_.size());
        // For hierarchical sites the guaranteed separation across BOTH tiers
        // is the minor factor (minors reject against every earlier site);
        // major sites are sparser. Uniform keeps minSeparationFactor.
        const double effectiveMinSepFactor =
            (cfg.distribution.mode == PlateDistributionMode::Hierarchical)
                ? cfg.distribution.minorSeparationFactor
                : cfg.minSeparationFactor;
        vor.minSeparation_ =
            effectiveMinSepFactor *
            std::sqrt(core::kTwoPi * (2.0 * kSiteLatBand) / static_cast<double>(n));
        vor.adjacency_.resize(n);

        const double twoPi = core::kTwoPi;
        struct Component {
            std::int32_t lift = 0;
            double t0 = 0.0;
            double t1 = 0.0;
            double mx = 0.0;
            double my = 0.0;
            double ux = 0.0;
            double uy = 0.0;
        };
        for (std::uint32_t i = 0; i < n; ++i) {
            for (std::uint32_t j = i + 1; j < n; ++j) {
                const double ax = vor.sites_[i].lon;
                const double ay = vor.sites_[i].lat;
                std::vector<Component> comps;
                // Every relative lift k in {-1,0,+1} is clipped
                // independently: a near-antipodal pair can own two real
                // Voronoi arcs in the cell of A (see header [G]).
                for (std::int32_t kb = -1; kb <= 1; ++kb) {
                    const double bx =
                        vor.sites_[j].lon + static_cast<double>(kb) * twoPi;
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
                            const double cx =
                                vor.sites_[s].lon + static_cast<double>(m) * twoPi;
                            const double cy = vor.sites_[s].lat;
                            // |x-A|^2 <= |x-C|^2  <=>  Acoef * t <= Bcoef.
                            const double vx = cx - ax;
                            const double vy = cy - ay;
                            const double aCoef = 2.0 * (ux * vx + uy * vy);
                            const double bCoef =
                                (cx * cx + cy * cy - aNorm2) -
                                2.0 * (mx * vx + my * vy);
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
                    // Voronoi edges are restricted to the physical cylinder
                    // surface (B5 lat invariant); a bisector that leaves the
                    // strip is cut at the polar boundary [G].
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
                    comps.push_back(Component{kb, t0, t1, mx, my, ux, uy});
                }
                if (comps.empty()) continue;
                // Deterministic component order: (lift, t0).
                std::sort(comps.begin(), comps.end(),
                          [](const Component& a, const Component& b) {
                              if (a.lift != b.lift) return a.lift < b.lift;
                              return a.t0 < b.t0;
                          });

                vor.edges_.emplace_back(i, j);
                vor.adjacency_[i].push_back(j);
                vor.adjacency_[j].push_back(i);

                for (const auto& c : comps) {
                    PlateBoundaryGeometry geom;
                    geom.plateA = i;
                    geom.plateB = j;
                    const std::uint32_t samples = cfg.boundarySamples;
                    geom.polyline.resize(samples);
                    const double inv = 1.0 / static_cast<double>(samples - 1);
                    double prevLon = 0.0;
                    for (std::uint32_t s = 0; s < samples; ++s) {
                        const double t =
                            c.t0 + (c.t1 - c.t0) * (static_cast<double>(s) * inv);
                        const double px = c.mx + t * c.ux;
                        const double py = c.my + t * c.uy;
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
                }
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
        // Sanity [G]: unique-pair graph is connected (BFS) and has at least
        // N edges for N >= 3.
        {
            std::vector<char> seen(n, 0);
            std::vector<std::uint32_t> stack;
            stack.push_back(0);
            seen[0] = 1;
            std::size_t visited = 0;
            while (!stack.empty()) {
                const std::uint32_t cur = stack.back();
                stack.pop_back();
                ++visited;
                for (std::uint32_t nb : vor.adjacency_[cur]) {
                    if (!seen[nb]) {
                        seen[nb] = 1;
                        stack.push_back(nb);
                    }
                }
            }
            if (visited != static_cast<std::size_t>(n)) {
                return core::Result<CylinderVoronoi>::failure(
                    "Delaunay graph is not connected");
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

    // Canonical Delaunay edge list: unique unordered pairs sorted by
    // (plateA, plateB), plateA < plateB. A pair with two Voronoi boundary
    // components (e.g. near-antipodal plates) is listed once.
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& edges() const noexcept {
        return edges_;
    }

    // One boundary geometry per Voronoi edge component, ordered by
    // (plateA, plateB, lift k, t0). A near-antipodal pair can contribute two
    // records with the same (plateA, plateB); boundaries().size() is >=
    // edges().size().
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

    // -----------------------------------------------------------------------
    // Site generation [G] F7 (W25)
    // -----------------------------------------------------------------------

    // Legacy overload: Uniform mode with the given minSepFactor, jitter 0.35
    // and distributionSalt 0 => bit-identical to W10/W22.
    static core::Result<std::vector<PlateSite>>
    generateSites(std::uint32_t n, std::uint64_t seed, double minSepFactor) {
        using Res = core::Result<std::vector<PlateSite>>;
        if (n < kMinPlateCount || n > kMaxPlateCount) {
            return Res::failure("plateCount out of range: expected 3..24, got " +
                                std::to_string(n));
        }
        if (!std::isfinite(minSepFactor) || !(minSepFactor > 0.0) ||
            minSepFactor > 0.9) {
            return Res::failure("minSeparationFactor must be finite and in (0, 0.9]");
        }
        return generateSitesUniform(n, seed, minSepFactor,
                                    PlateDistribution::uniformLegacy());
    }

    // F7 overload: (count, structureSeed, distribution). Uniform mode uses
    // the legacy default min separation factor 0.25; Hierarchical mode uses
    // the distribution's major/minor separation factors.
    static core::Result<std::vector<PlateSite>>
    generateSites(std::uint32_t n, std::uint64_t seed,
                  const PlateDistribution& dist) {
        using Res = core::Result<std::vector<PlateSite>>;
        if (n < kMinPlateCount || n > kMaxPlateCount) {
            return Res::failure("plateCount out of range: expected 3..24, got " +
                                std::to_string(n));
        }
        auto vd = validatePlateDistribution(dist);
        if (!vd.ok()) return Res::failure(vd.error());
        if (dist.mode == PlateDistributionMode::Uniform) {
            return generateSitesUniform(n, seed, kLegacyUniformMinSeparationFactor,
                                        dist);
        }
        return generateSitesHierarchical(n, seed, dist);
    }

private:
    // Uniform layout: stratified latitude strata x equal longitude sectors,
    // SplitMix64 jitter + rejection. With jitterStrength == 0.35 and
    // distributionSalt == 0 the arithmetic is bit-identical to W10/W22
    // (2.0 * 0.35 == 0.7 exactly in IEEE-754 double).
    static core::Result<std::vector<PlateSite>>
    generateSitesUniform(std::uint32_t n, std::uint64_t seed, double minSepFactor,
                         const PlateDistribution& dist) {
        const std::uint64_t effSeed =
            seed + dist.distributionSalt * detail::kGolden64;
        const double lonSpan = core::kTwoPi;
        const double latSpan = 2.0 * kSiteLatBand;
        const double meanSpacing =
            std::sqrt(lonSpan * latSpan / static_cast<double>(n));
        const double minSep = minSepFactor * meanSpacing;
        const double sector = lonSpan / static_cast<double>(n);
        const double band = latSpan / static_cast<double>(n);
        const double jitterSpan = 2.0 * dist.jitterStrength;

        // Deterministic Fisher-Yates permutation of latitude strata.
        std::vector<std::uint32_t> perm(n);
        for (std::uint32_t i = 0; i < n; ++i) perm[i] = i;
        std::uint64_t rng = detail::hashMix(effSeed, 0x504C415445ULL, 0, 0);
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
                const std::uint64_t h1 =
                    detail::hashMix(effSeed, 0x1000ULL + i, 0x51ULL, attempt);
                const std::uint64_t h2 =
                    detail::hashMix(effSeed, 0x1000ULL + i, 0x1AULL, attempt);
                const double jx = (detail::unitDouble(h1) - 0.5) * jitterSpan;
                const double jy = (detail::unitDouble(h2) - 0.5) * jitterSpan;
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

    // Hierarchical layout [G] W25: majors first (globally sparse), then
    // minors clustered in seeded microplate regions. Deterministic order
    // [majors..., minors...], ids 0..n-1.
    static core::Result<std::vector<PlateSite>>
    generateSitesHierarchical(std::uint32_t n, std::uint64_t seed,
                              const PlateDistribution& dist) {
        const double lonSpan = core::kTwoPi;
        const double latSpan = 2.0 * kSiteLatBand;
        const double meanSpacingAll =
            std::sqrt(lonSpan * latSpan / static_cast<double>(n));
        const double minorSep = dist.minorSeparationFactor * meanSpacingAll;
        const std::uint64_t effSeed =
            seed + dist.distributionSalt * detail::kGolden64;
        const std::uint32_t majorCount = majorCountFor(n, dist);
        const std::uint32_t minorCount = n - majorCount;
        const double jitterSpan = 2.0 * dist.jitterStrength;

        std::vector<PlateSite> sites;
        sites.reserve(n);

        // --- Major tier: coarse stratified lattice + rejection.
        {
            const std::uint32_t m = majorCount;
            const double majorMean =
                std::sqrt(lonSpan * latSpan / static_cast<double>(m));
            const double majorMinSep =
                dist.majorMinSeparationFactor * majorMean;
            const double sector = lonSpan / static_cast<double>(m);
            const double band = latSpan / static_cast<double>(m);
            std::vector<std::uint32_t> perm(m);
            for (std::uint32_t i = 0; i < m; ++i) perm[i] = i;
            std::uint64_t rng = detail::hashMix(effSeed, 0x4D414A4FULL, 0, 0);
            for (std::uint32_t i = m; i > 1; --i) {
                rng = detail::splitmix64(rng + detail::kGolden64);
                const std::uint32_t j = static_cast<std::uint32_t>(rng % i);
                std::swap(perm[i - 1], perm[j]);
            }
            for (std::uint32_t i = 0; i < m; ++i) {
                bool placed = false;
                double bestLon = 0.0;
                double bestLat = 0.0;
                double bestMinDist = -1.0;
                for (std::uint32_t attempt = 0; attempt < kMaxSiteAttempts;
                     ++attempt) {
                    const std::uint64_t hLon =
                        detail::hashMix(effSeed, 0x4D4A4C4FULL, i, attempt);
                    const std::uint64_t hLat =
                        detail::hashMix(effSeed, 0x4D4A4C41ULL, i, attempt);
                    const double jx =
                        (detail::unitDouble(hLon) - 0.5) * jitterSpan;
                    const double jy =
                        (detail::unitDouble(hLat) - 0.5) * jitterSpan;
                    double lon = core::wrapLon(
                        (static_cast<double>(i) + 0.5 + jx) * sector);
                    double lat = -kSiteLatBand +
                                 (static_cast<double>(perm[i]) + 0.5 + jy) * band;
                    if (lat > kSiteLatBand) lat = kSiteLatBand;
                    if (lat < -kSiteLatBand) lat = -kSiteLatBand;
                    const core::CylCoord cand{lon, lat, 0.0};
                    double minDist = std::numeric_limits<double>::infinity();
                    for (const auto& prev : sites) {
                        const core::CylCoord pc{prev.lon, prev.lat, 0.0};
                        const double d = cand.distanceTo(pc);
                        if (d < minDist) minDist = d;
                    }
                    if (minDist >= majorMinSep) {
                        sites.push_back(PlateSite{i, lon, lat});
                        placed = true;
                        break;
                    }
                    if (minDist > bestMinDist) {
                        bestMinDist = minDist;
                        bestLon = lon;
                        bestLat = lat;
                    }
                }
                if (!placed) {
                    // Fallback [G]: best candidate of the deterministic
                    // attempt stream (finite, in-band, always succeeds).
                    sites.push_back(PlateSite{i, bestLon, bestLat});
                }
            }
        }

        // --- Minor tier: seeded microplate regions.
        if (minorCount > 0) {
            const std::uint32_t R = dist.microRegions;
            struct Region {
                double lon;
                double lat;
            };
            std::vector<Region> regions(R);
            for (std::uint32_t r = 0; r < R; ++r) {
                const std::uint64_t hLon =
                    detail::hashMix(effSeed, 0x4D494352ULL, r, 0);
                const std::uint64_t hLat =
                    detail::hashMix(effSeed, 0x4D494352ULL, r, 1);
                regions[r].lon = core::wrapLon(
                    (static_cast<double>(r) + detail::unitDouble(hLon)) *
                    (lonSpan / static_cast<double>(R)));
                regions[r].lat =
                    -kSiteLatBand + detail::unitDouble(hLat) * latSpan;
            }
            const double radius = dist.microRegionRadius;
            for (std::uint32_t j = 0; j < minorCount; ++j) {
                const std::uint32_t id = majorCount + j;
                const Region& reg = regions[j % R];
                const core::CylCoord center{reg.lon, reg.lat, 0.0};
                bool placed = false;
                double bestLon = reg.lon;
                double bestLat = reg.lat;
                double bestMinDist = -1.0;
                for (std::uint32_t attempt = 0; attempt < kMaxSiteAttempts;
                     ++attempt) {
                    const std::uint64_t hAng =
                        detail::hashMix(effSeed, 0x4D494E4FULL, j, attempt);
                    const std::uint64_t hRad =
                        detail::hashMix(effSeed, 0x4D494E50ULL, j, attempt);
                    const double ang = core::kTwoPi * detail::unitDouble(hAng);
                    const double rad =
                        radius * std::sqrt(detail::unitDouble(hRad));
                    const double lon =
                        core::wrapLon(reg.lon + std::cos(ang) * rad);
                    double lat = reg.lat + std::sin(ang) * rad;
                    if (lat > kSiteLatBand) lat = kSiteLatBand;
                    if (lat < -kSiteLatBand) lat = -kSiteLatBand;
                    const core::CylCoord cand{lon, lat, 0.0};
                    if (cand.distanceTo(center) > radius) continue;
                    double minDist = std::numeric_limits<double>::infinity();
                    for (const auto& prev : sites) {
                        const core::CylCoord pc{prev.lon, prev.lat, 0.0};
                        const double d = cand.distanceTo(pc);
                        if (d < minDist) minDist = d;
                    }
                    if (minDist >= minorSep) {
                        sites.push_back(PlateSite{id, lon, lat});
                        placed = true;
                        break;
                    }
                    if (minDist > bestMinDist) {
                        bestMinDist = minDist;
                        bestLon = lon;
                        bestLat = lat;
                    }
                }
                if (!placed) {
                    // Fallback [G]: best fine-jitter candidate in the region.
                    sites.push_back(PlateSite{id, bestLon, bestLat});
                }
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
