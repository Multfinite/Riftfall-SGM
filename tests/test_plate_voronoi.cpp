#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/plate/cylinder_voronoi.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <utility>
#include <vector>

using namespace riftfall::sgm::core;
using namespace riftfall::sgm::plate;

namespace {

constexpr double kTol = 1e-9;

// Lift lon to the periodic image nearest to ref.
double liftNear(double lon, double ref) {
    return lon + kTwoPi * std::round((ref - lon) / kTwoPi);
}

// Cylindrical distance from (lon,lat) to a site (lift-invariant).
double distToSite(double lon, double lat, const PlateSite& s) {
    CylCoord p{lon, lat, 0.0};
    return p.distanceTo(CylCoord{s.lon, s.lat, 0.0});
}

bool hasEdge(const CylinderVoronoi& v, std::uint32_t a, std::uint32_t b) {
    if (a > b) std::swap(a, b);
    return std::binary_search(v.edges().begin(), v.edges().end(),
                              std::make_pair(a, b));
}

bool hasNeighbor(const CylinderVoronoi& v, std::uint32_t a, std::uint32_t b) {
    const auto& nb = v.neighbors(a);
    return std::find(nb.begin(), nb.end(), b) != nb.end();
}

bool samePolyline(const std::vector<CylCoord>& a, const std::vector<CylCoord>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].lon != b[i].lon || a[i].lat != b[i].lat) return false;
    }
    return true;
}

// Independent re-computation of the documented h_tect formula using only
// public queries (used to cross-check PlateTectonics::hTect).
double expectedHTect(const PlateTectonics& pt, const CylCoord& p) {
    const CylCoord w = pt.warpPoint(p);
    const std::uint32_t pid = pt.plateAt(p);
    const double base = static_cast<double>(pt.baseElev(pid));
    const double dMax = pt.config().dMax;
    const double kTect = pt.config().kTect;
    double best = 0.0;
    bool has = false;
    for (const auto& b : pt.boundaries()) {
        if (b.plateA != pid && b.plateB != pid) continue;
        if (b.convergence != Convergence::Convergent) continue;
        const double d = pt.distanceToBoundary(w, b);
        if (!(d < dMax)) continue;
        const double ridge = 1.0 - d / dMax;
        const Plate& a = pt.plates()[b.plateA];
        const Plate& c = pt.plates()[b.plateB];
        const double dmx = static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
        const double dmy = static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
        const double dm = std::sqrt(dmx * dmx + dmy * dmy);
        const double contrib = ridge * ridge * dm * kTect;
        if (!has || contrib > best) {
            best = contrib;
            has = true;
        }
    }
    return base + (has ? best : 0.0);
}

// Brute-force h_tect variant that lets ALL boundaries (wrongly) contribute,
// used to prove that non-convergent boundaries are excluded.
double allBoundariesHTect(const PlateTectonics& pt, const CylCoord& p) {
    const CylCoord w = pt.warpPoint(p);
    const std::uint32_t pid = pt.plateAt(p);
    const double base = static_cast<double>(pt.baseElev(pid));
    const double dMax = pt.config().dMax;
    const double kTect = pt.config().kTect;
    double best = 0.0;
    bool has = false;
    for (const auto& b : pt.boundaries()) {
        if (b.plateA != pid && b.plateB != pid) continue;
        const double d = pt.distanceToBoundary(w, b);
        if (!(d < dMax)) continue;
        const double ridge = 1.0 - d / dMax;
        const Plate& a = pt.plates()[b.plateA];
        const Plate& c = pt.plates()[b.plateB];
        const double dmx = static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
        const double dmy = static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
        const double dm = std::sqrt(dmx * dmx + dmy * dmy);
        const double contrib = ridge * ridge * dm * kTect;
        if (!has || contrib > best) {
            best = contrib;
            has = true;
        }
    }
    return base + (has ? best : 0.0);
}

} // namespace

// ---------------------------------------------------------------------------
// plate_types.hpp
// ---------------------------------------------------------------------------

TEST_CASE("plate_types: Convergence codes, names and parse") {
    CHECK(static_cast<int>(Convergence::Divergent) == 0);
    CHECK(static_cast<int>(Convergence::Convergent) == 1);
    CHECK(static_cast<int>(Convergence::Transform) == 2);
    CHECK(sizeof(Convergence) == 1);
    CHECK(to_string(Convergence::Divergent) == "Divergent");
    CHECK(to_string(Convergence::Convergent) == "Convergent");
    CHECK(to_string(Convergence::Transform) == "Transform");
    CHECK(to_string(static_cast<Convergence>(99)) == "Unknown");
    CHECK(parse_convergence("Divergent") == Convergence::Divergent);
    CHECK(parse_convergence("Convergent") == Convergence::Convergent);
    CHECK(parse_convergence("Transform") == Convergence::Transform);
    CHECK(!parse_convergence("divergent").has_value());
    CHECK(!parse_convergence("").has_value());
}

TEST_CASE("plate_types: config defaults and validation") {
    PlateTectonicsConfig cfg;
    CHECK(cfg.plateCount == 12);
    CHECK(cfg.generatorSeed == 0);
    CHECK(cfg.dMax == doctest::Approx(0.5));
    CHECK(cfg.kTect == doctest::Approx(1.0));
    CHECK(cfg.baseElevMin == doctest::Approx(-0.5f));
    CHECK(cfg.baseElevMax == doctest::Approx(0.5f));
    CHECK(cfg.motionScale == doctest::Approx(1.0f));
    CHECK(cfg.convergenceEps == doctest::Approx(1e-3));
    CHECK(cfg.boundarySamples == 9);
    CHECK(cfg.minSeparationFactor == doctest::Approx(0.25));
    CHECK(validatePlateTectonicsConfig(cfg).ok());

    SUBCASE("plateCount bounds") {
        cfg.plateCount = 2;
        auto r = validatePlateTectonicsConfig(cfg);
        CHECK(!r.ok());
        CHECK(!r.error().empty());
        cfg.plateCount = 25;
        auto r2 = validatePlateTectonicsConfig(cfg);
        CHECK(!r2.ok());
        CHECK(!r2.error().empty());
        cfg.plateCount = 0;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.plateCount = 3;
        CHECK(validatePlateTectonicsConfig(cfg).ok());
        cfg.plateCount = 24;
        CHECK(validatePlateTectonicsConfig(cfg).ok());
    }
    SUBCASE("dMax and kTect") {
        cfg.dMax = 0.0;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.dMax = -1.0;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.dMax = std::numeric_limits<double>::quiet_NaN();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.dMax = std::numeric_limits<double>::infinity();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.dMax = 0.5;
        cfg.kTect = std::numeric_limits<double>::quiet_NaN();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.kTect = std::numeric_limits<double>::infinity();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
    }
    SUBCASE("baseElev, motionScale, eps") {
        cfg.baseElevMin = 1.0f;
        cfg.baseElevMax = -1.0f;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.baseElevMin = std::numeric_limits<float>::quiet_NaN();
        cfg.baseElevMax = 0.5f;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.baseElevMin = -0.5f;
        cfg.motionScale = 0.0f;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.motionScale = -1.0f;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.motionScale = std::numeric_limits<float>::infinity();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.motionScale = 1.0f;
        cfg.convergenceEps = -1e-3;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.convergenceEps = std::numeric_limits<double>::quiet_NaN();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
    }
    SUBCASE("boundarySamples and minSeparationFactor") {
        cfg.boundarySamples = 4;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.boundarySamples = 130;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.boundarySamples = 5;
        CHECK(validatePlateTectonicsConfig(cfg).ok());
        cfg.boundarySamples = 129;
        CHECK(validatePlateTectonicsConfig(cfg).ok());
        cfg.boundarySamples = 9;
        cfg.minSeparationFactor = 0.0;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.minSeparationFactor = 0.95;
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
        cfg.minSeparationFactor = std::numeric_limits<double>::quiet_NaN();
        CHECK(!validatePlateTectonicsConfig(cfg).ok());
    }
}

// ---------------------------------------------------------------------------
// Site generation
// ---------------------------------------------------------------------------

TEST_CASE("sites: deterministic for the same seed and N") {
    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.generatorSeed = 1234567ULL;
        auto a = CylinderVoronoi::build(cfg);
        auto b = CylinderVoronoi::build(cfg);
        REQUIRE(a.ok());
        REQUIRE(b.ok());
        CHECK(a.value().sites().size() == n);
        REQUIRE(b.value().sites().size() == n);
        for (std::size_t i = 0; i < n; ++i) {
            CHECK(a.value().sites()[i].id == b.value().sites()[i].id);
            CHECK(a.value().sites()[i].lon == b.value().sites()[i].lon);
            CHECK(a.value().sites()[i].lat == b.value().sites()[i].lat);
        }
        CHECK(a.value().edges() == b.value().edges());
        CHECK(a.value().boundaries().size() == b.value().boundaries().size());
        for (std::size_t i = 0; i < a.value().boundaries().size(); ++i) {
            const auto& pa = a.value().boundaries()[i].polyline;
            const auto& pb = b.value().boundaries()[i].polyline;
            REQUIRE(pa.size() == pb.size());
            for (std::size_t k = 0; k < pa.size(); ++k) {
                CHECK(pa[k].lon == pb[k].lon);
                CHECK(pa[k].lat == pb[k].lat);
            }
        }
    }
}

TEST_CASE("sites: different seeds produce different sites") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto a = CylinderVoronoi::build(cfg).value();
    cfg.generatorSeed = 1;
    auto b = CylinderVoronoi::build(cfg).value();
    cfg.generatorSeed = 42;
    auto c = CylinderVoronoi::build(cfg).value();
    bool diffAB = false;
    bool diffAC = false;
    for (std::size_t i = 0; i < a.sites().size(); ++i) {
        if (a.sites()[i].lon != b.sites()[i].lon) diffAB = true;
        if (a.sites()[i].lat != c.sites()[i].lat) diffAC = true;
    }
    CHECK(diffAB);
    CHECK(diffAC);
}

TEST_CASE("sites: ids, finite coordinates, canonical lon, safe lat band") {
    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 42ULL}) {
            PlateTectonicsConfig cfg;
            cfg.plateCount = n;
            cfg.generatorSeed = seed;
            auto r = CylinderVoronoi::build(cfg);
            REQUIRE(r.ok());
            const auto& sites = r.value().sites();
            REQUIRE(sites.size() == n);
            for (std::size_t i = 0; i < sites.size(); ++i) {
                CHECK(sites[i].id == static_cast<std::uint32_t>(i));
                CHECK(std::isfinite(sites[i].lon));
                CHECK(std::isfinite(sites[i].lat));
                CHECK(sites[i].lon >= 0.0);
                CHECK(sites[i].lon < kTwoPi);
                CHECK(std::abs(sites[i].lat) <= kSiteLatBand + 1e-12);
            }
        }
    }
}

TEST_CASE("sites: minimum separation enforced") {
    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.generatorSeed = 7;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const double expectedMin =
            cfg.minSeparationFactor *
            std::sqrt(kTwoPi * (2.0 * kSiteLatBand) / static_cast<double>(n));
        CHECK(v.minSeparation() == doctest::Approx(expectedMin));
        CHECK(v.minSeparation() > 0.0);
        for (std::size_t i = 0; i < v.sites().size(); ++i) {
            for (std::size_t j = i + 1; j < v.sites().size(); ++j) {
                const CylCoord a{v.sites()[i].lon, v.sites()[i].lat, 0.0};
                const CylCoord b{v.sites()[j].lon, v.sites()[j].lat, 0.0};
                CHECK(a.distanceTo(b) >= v.minSeparation() - 1e-12);
            }
        }
    }
}

TEST_CASE("sites: N outside 3..24 rejected") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 2;
    auto r2 = CylinderVoronoi::build(cfg);
    CHECK(!r2.ok());
    CHECK(!r2.error().empty());
    cfg.plateCount = 25;
    auto r25 = CylinderVoronoi::build(cfg);
    CHECK(!r25.ok());
    CHECK(!r25.error().empty());
    cfg.plateCount = 0;
    auto r0 = CylinderVoronoi::build(cfg);
    CHECK(!r0.ok());
}

TEST_CASE("sites: full N range 3..24 builds a connected graph") {
    for (std::uint32_t n = 3; n <= 24; ++n) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.generatorSeed = 99;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        CHECK(v.sites().size() == n);
        CHECK(v.edges().size() >= static_cast<std::size_t>(n));
        CHECK(v.edges().size() <= static_cast<std::size_t>(3 * n));
        CHECK(v.boundaries().size() == v.edges().size());
        for (std::uint32_t i = 0; i < n; ++i) {
            CHECK(!v.neighbors(i).empty());
        }
    }
}

// ---------------------------------------------------------------------------
// Cylindrical metric
// ---------------------------------------------------------------------------

TEST_CASE("metric: cylDistance matches CylCoord::distanceTo and closed form") {
    const std::vector<CylCoord> pts{
        {0.0, 0.0, 0.0},
        {0.1, 0.0, 0.0},
        {kTwoPi - 0.1, 0.0, 0.0},
        {1.2, 0.3, 0.0},
        {3.9, -0.7, 5.0},
        {kPi, 1.0, 0.0},
        {2.5, -1.2, 0.0},
    };
    for (std::size_t i = 0; i < pts.size(); ++i) {
        for (std::size_t j = 0; j < pts.size(); ++j) {
            const double d = CylinderVoronoi::cylDistance(pts[i], pts[j]);
            CHECK(d == doctest::Approx(pts[i].distanceTo(pts[j])));
            const double raw = std::fmod(std::abs(pts[i].lon - pts[j].lon), kTwoPi);
            const double dlon = raw > kPi ? kTwoPi - raw : raw;
            const double dlat = std::abs(pts[i].lat - pts[j].lat);
            CHECK(d == doctest::Approx(std::sqrt(dlon * dlon + dlat * dlat)));
            CHECK(d == doctest::Approx(CylinderVoronoi::cylDistance(pts[j], pts[i])));
        }
    }
}

TEST_CASE("metric: seam wrap, lat difference, z ignored") {
    const CylCoord a{0.1, 0.25, 0.0};
    const CylCoord b{kTwoPi - 0.1, 0.25, 0.0};
    CHECK(CylinderVoronoi::cylDistance(a, b) == doctest::Approx(0.2).epsilon(1e-12));

    const CylCoord c{1.0, 0.5, 0.0};
    const CylCoord d{1.0, -0.5, 0.0};
    CHECK(CylinderVoronoi::cylDistance(c, d) == doctest::Approx(1.0));

    const CylCoord e{1.0, 0.5, 100.0};
    CHECK(CylinderVoronoi::cylDistance(c, e) == doctest::Approx(0.0));

    // Invariance to adding any multiple of 2*pi to either longitude.
    const CylCoord f{1.2, 0.3, 0.0};
    const CylCoord g{5.9, -0.4, 0.0};
    const double base = CylinderVoronoi::cylDistance(f, g);
    for (int k = -2; k <= 2; ++k) {
        CylCoord fs{f.lon + k * kTwoPi, f.lat, 0.0};
        CylCoord gs{g.lon - k * kTwoPi, g.lat, 0.0};
        CHECK(CylinderVoronoi::cylDistance(fs, gs) == doctest::Approx(base));
    }

    // Antipodal longitude: dlon is capped at pi.
    const CylCoord h{0.0, 0.0, 0.0};
    const CylCoord i{kPi, 0.0, 0.0};
    CHECK(CylinderVoronoi::cylDistance(h, i) == doctest::Approx(kPi));
}

// ---------------------------------------------------------------------------
// Delaunay edges
// ---------------------------------------------------------------------------

TEST_CASE("Delaunay: canonical edges, unique, sorted, adjacency consistent") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = CylinderVoronoi::build(cfg);
    REQUIRE(r.ok());
    const auto& v = r.value();
    CHECK(v.edges().size() == v.boundaries().size());
    CHECK(v.edges().size() > 0);
    for (std::size_t k = 0; k < v.edges().size(); ++k) {
        const auto [a, b] = v.edges()[k];
        CHECK(a < b);
        CHECK(a < v.plateCount());
        CHECK(b < v.plateCount());
        if (k > 0) {
            CHECK(v.edges()[k - 1] < v.edges()[k]);
        }
        CHECK(v.boundaries()[k].plateA == a);
        CHECK(v.boundaries()[k].plateB == b);
        CHECK(hasNeighbor(v, a, b));
        CHECK(hasNeighbor(v, b, a));
    }
    for (std::uint32_t p = 0; p < v.plateCount(); ++p) {
        const auto& nb = v.neighbors(p);
        CHECK(std::is_sorted(nb.begin(), nb.end()));
        CHECK(std::adjacent_find(nb.begin(), nb.end()) == nb.end());
        for (std::uint32_t q : nb) {
            CHECK(p != q);
            CHECK(hasEdge(v, p, q));
        }
    }
    // Out-of-range plate has no neighbours.
    CHECK(v.neighbors(100).empty());
}

TEST_CASE("Delaunay: graph is connected for several N and seeds") {
    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 1ULL, 42ULL}) {
            PlateTectonicsConfig cfg;
            cfg.plateCount = n;
            cfg.generatorSeed = seed;
            auto r = CylinderVoronoi::build(cfg);
            REQUIRE(r.ok());
            const auto& v = r.value();
            // BFS from plate 0.
            std::vector<bool> seen(n, false);
            std::vector<std::uint32_t> stack{0};
            seen[0] = true;
            std::size_t count = 0;
            while (!stack.empty()) {
                const std::uint32_t cur = stack.back();
                stack.pop_back();
                ++count;
                for (std::uint32_t nb : v.neighbors(cur)) {
                    if (!seen[nb]) {
                        seen[nb] = true;
                        stack.push_back(nb);
                    }
                }
            }
            CHECK(count == n);
            CHECK(v.edges().size() >= static_cast<std::size_t>(n));
            CHECK(v.edges().size() <= static_cast<std::size_t>(3 * n));
        }
    }
}

TEST_CASE("Delaunay: every edge has an empty circumcircle over all periodic copies") {
    for (std::uint32_t n : {6u, 12u}) {
        for (std::uint64_t seed : {0ULL, 1ULL}) {
            PlateTectonicsConfig cfg;
            cfg.plateCount = n;
            cfg.generatorSeed = seed;
            auto r = CylinderVoronoi::build(cfg);
            REQUIRE(r.ok());
            const auto& v = r.value();
            const auto& sites = v.sites();
            REQUIRE(!v.boundaries().empty());
            for (const auto& b : v.boundaries()) {
                // Center of an empty circle: interior midpoint of the
                // Voronoi edge (middle polyline sample).
                const CylCoord center = b.polyline[b.polyline.size() / 2];
                const double radius = distToSite(center.lon, center.lat, sites[b.plateA]);
                const double rB = distToSite(center.lon, center.lat, sites[b.plateB]);
                CHECK(std::abs(radius - rB) < 1e-8);
                for (std::uint32_t c = 0; c < n; ++c) {
                    const double d = distToSite(center.lon, center.lat, sites[c]);
                    CHECK(d >= radius - 1e-7);
                }
                // Same check explicitly over lifted copies m in [-3, 3].
                for (std::uint32_t c = 0; c < n; ++c) {
                    for (int m = -3; m <= 3; ++m) {
                        const double cx = sites[c].lon + m * kTwoPi;
                        const double d = std::hypot(center.lon - cx, center.lat - sites[c].lat);
                        CHECK(d >= radius - 1e-7);
                    }
                }
            }
        }
    }
}

TEST_CASE("Delaunay: edge set matches dense Voronoi sampling oracle") {
    // Independent completeness/soundness oracle: a dense lon/lat grid is
    // labelled with plateAt; 4-neighbour cell transitions must be exactly the
    // Delaunay edges (no missing edge, no spurious edge).
    for (std::uint64_t seed : {0ULL, 42ULL}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const int nLon = 160;
        const int nLat = 60;
        auto at = [&](int i, int j) {
            const CylCoord p{kTwoPi * (static_cast<double>(i) + 0.5) / nLon,
                             -kHalfPi + kPi * (static_cast<double>(j) + 0.5) / nLat,
                             0.0};
            return v.plateAt(p);
        };
        std::set<std::pair<std::uint32_t, std::uint32_t>> sampled;
        for (int i = 0; i < nLon; ++i) {
            for (int j = 0; j < nLat; ++j) {
                const std::uint32_t a = at(i, j);
                const std::uint32_t b = at((i + 1) % nLon, j);
                if (a != b) sampled.emplace(std::min(a, b), std::max(a, b));
                if (j + 1 < nLat) {
                    const std::uint32_t c = at(i, j + 1);
                    if (a != c) sampled.emplace(std::min(a, c), std::max(a, c));
                }
            }
        }
        std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
        for (const auto& e : v.edges()) edges.insert(e);
        CHECK(sampled.size() == edges.size());
        CHECK(sampled == edges);
    }
}

TEST_CASE("Delaunay: seam-straddling pairs are edges and handled across the seam") {
    int seamMaps = 0;
    for (std::uint64_t seed = 0; seed < 16; ++seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        bool anySeam = false;
        for (const auto& e : v.edges()) {
            const auto& sa = v.sites()[e.first];
            const auto& sb = v.sites()[e.second];
            if (std::abs(sa.lon - sb.lon) > kPi) {
                anySeam = true;
                CHECK(hasNeighbor(v, e.first, e.second));
                CHECK(hasNeighbor(v, e.second, e.first));
                // Its boundary polyline is continuous (|dlon| < pi).
                const auto& b = v.boundaries()[&e - v.edges().data()];
                CHECK(b.plateA == e.first);
                CHECK(b.plateB == e.second);
                for (std::size_t k = 1; k < b.polyline.size(); ++k) {
                    CHECK(std::abs(b.polyline[k].lon - b.polyline[k - 1].lon) < kPi);
                }
            }
        }
        if (anySeam) ++seamMaps;
    }
    CHECK(seamMaps > 0);
}

// ---------------------------------------------------------------------------
// Voronoi query
// ---------------------------------------------------------------------------

TEST_CASE("plateAt: matches brute-force nearest site on a grid") {
    for (std::uint64_t seed : {0ULL, 3ULL}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const auto& sites = v.sites();
        for (int a = 0; a < 37; ++a) {
            for (int b = 0; b < 15; ++b) {
                const CylCoord p{
                    kTwoPi * (static_cast<double>(a) + 0.37) / 37.0,
                    -kHalfPi + kPi * (static_cast<double>(b) + 0.21) / 15.0,
                    0.0};
                const std::uint32_t got = v.plateAt(p);
                std::uint32_t want = 0;
                double best = std::numeric_limits<double>::infinity();
                for (std::size_t c = 0; c < sites.size(); ++c) {
                    const double d = distToSite(p.lon, p.lat, sites[c]);
                    if (d < best) {
                        best = d;
                        want = static_cast<std::uint32_t>(c);
                    }
                }
                CHECK(got == want);
            }
        }
    }
}

TEST_CASE("plateAt: returns own plate at each seed site and is periodic in lon") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 5;
    auto r = CylinderVoronoi::build(cfg);
    REQUIRE(r.ok());
    const auto& v = r.value();
    for (std::uint32_t i = 0; i < v.plateCount(); ++i) {
        const auto& s = v.sites()[i];
        CHECK(v.plateAt(CylCoord{s.lon, s.lat, 0.0}) == i);
        const CylCoord p{1.234, -0.456, 0.0};
        CHECK(v.plateAt(p) == v.plateAt(CylCoord{p.lon + kTwoPi, p.lat, 0.0}));
        CHECK(v.plateAt(p) == v.plateAt(CylCoord{p.lon - 2.0 * kTwoPi, p.lat, 0.0}));
        CHECK(v.plateAt(p) == v.plateAt(CylCoord{p.lon + 5.0 * kTwoPi, p.lat, 0.0}));
    }
}

// ---------------------------------------------------------------------------
// Boundaries (geometry)
// ---------------------------------------------------------------------------

TEST_CASE("boundaries: size, canonical first point, finite, continuous, in strip") {
    for (std::uint64_t seed : {0ULL, 5ULL}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        REQUIRE(!v.boundaries().empty());
        for (const auto& b : v.boundaries()) {
            CHECK(b.plateA < b.plateB);
            REQUIRE(b.polyline.size() == cfg.boundarySamples);
            CHECK(b.polyline.size() >= 2);
            for (std::size_t k = 0; k < b.polyline.size(); ++k) {
                const auto& p = b.polyline[k];
                CHECK(std::isfinite(p.lon));
                CHECK(std::isfinite(p.lat));
                CHECK(std::abs(p.lat) <= kHalfPi + 1e-9);
                if (k == 0) {
                    CHECK(p.lon >= 0.0);
                    CHECK(p.lon < kTwoPi);
                } else {
                    CHECK(std::abs(p.lon - b.polyline[k - 1].lon) < kPi);
                }
            }
        }
    }
}

TEST_CASE("boundaries: points are equidistant to A/B and no other site is closer") {
    for (std::uint32_t n : {6u, 12u}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.generatorSeed = 0;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const auto& sites = v.sites();
        for (const auto& b : v.boundaries()) {
            for (const auto& p : b.polyline) {
                const double dA = distToSite(p.lon, p.lat, sites[b.plateA]);
                const double dB = distToSite(p.lon, p.lat, sites[b.plateB]);
                CHECK(std::abs(dA - dB) < 1e-8);
                for (std::uint32_t c = 0; c < n; ++c) {
                    const double dC = distToSite(p.lon, p.lat, sites[c]);
                    CHECK(dC >= dA - 1e-7);
                }
            }
        }
    }
}

TEST_CASE("boundaries: seam-crossing polyline stays continuous (B6)") {
    int found = 0;
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        for (const auto& b : v.boundaries()) {
            bool leavesRange = false;
            for (const auto& p : b.polyline) {
                if (p.lon < 0.0 || p.lon >= kTwoPi) leavesRange = true;
            }
            if (!leavesRange) continue;
            ++found;
            // Stored longitudes are unwrapped: consecutive delta < pi.
            for (std::size_t k = 1; k < b.polyline.size(); ++k) {
                const double d = b.polyline[k].lon - b.polyline[k - 1].lon;
                CHECK(std::abs(d) < kPi);
            }
            // Rendering wrap recovers the canonical position: equidistance
            // holds for the wrapped longitude too.
            const auto& sites = v.sites();
            for (const auto& p : b.polyline) {
                const double wl = wrapLon(p.lon);
                CHECK(wl >= 0.0);
                CHECK(wl < kTwoPi);
                const double dA = distToSite(wl, p.lat, sites[b.plateA]);
                const double dB = distToSite(wl, p.lat, sites[b.plateB]);
                CHECK(std::abs(dA - dB) < 1e-8);
            }
            // And the wrapped seam crossing is visible: at least one point
            // maps to the other side of the seam.
            CHECK(found > 0);
        }
    }
    CHECK(found > 0);
}

TEST_CASE("boundaries: custom boundarySamples keeps endpoints and shape") {
    auto buildWith = [](std::uint32_t samples) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = 2;
        cfg.boundarySamples = samples;
        return CylinderVoronoi::build(cfg).value();
    };
    auto a = buildWith(5);
    auto b = buildWith(17);
    auto c = buildWith(9);
    REQUIRE(a.boundaries().size() == b.boundaries().size());
    REQUIRE(a.boundaries().size() == c.boundaries().size());
    for (std::size_t i = 0; i < a.boundaries().size(); ++i) {
        CHECK(a.boundaries()[i].polyline.size() == 5);
        CHECK(b.boundaries()[i].polyline.size() == 17);
        CHECK(c.boundaries()[i].polyline.size() == 9);
        CHECK(a.boundaries()[i].polyline.front().lon ==
              doctest::Approx(c.boundaries()[i].polyline.front().lon).epsilon(1e-9));
        CHECK(a.boundaries()[i].polyline.back().lon ==
              doctest::Approx(b.boundaries()[i].polyline.back().lon).epsilon(1e-9));
    }
}

// ---------------------------------------------------------------------------
// Convergence and plate properties
// ---------------------------------------------------------------------------

TEST_CASE("convergence: synthetic motions fix the sign convention") {
    const double eps = 1e-3;
    // A moves toward B: A=(+1,0), B=(-1,0), normal A->B=(+1,0): dm=(2,0).
    CHECK(PlateTectonics::classifyConvergence(2.0, 0.0, 1.0, 0.0, eps) ==
          Convergence::Convergent);
    // Plates separate.
    CHECK(PlateTectonics::classifyConvergence(-2.0, 0.0, 1.0, 0.0, eps) ==
          Convergence::Divergent);
    // Parallel sliding along the boundary (normal is x, motion is y).
    CHECK(PlateTectonics::classifyConvergence(0.0, 3.0, 1.0, 0.0, eps) ==
          Convergence::Transform);
    // Equal velocities -> no relative motion.
    CHECK(PlateTectonics::classifyConvergence(0.0, 0.0, 1.0, 0.0, eps) ==
          Convergence::Transform);
    // General diagonal normal.
    CHECK(PlateTectonics::classifyConvergence(1.0, 1.0, 0.7071067811865475,
                                              0.7071067811865475, eps) ==
          Convergence::Convergent);
    CHECK(PlateTectonics::classifyConvergence(-1.0, -1.0, 0.7071067811865475,
                                              0.7071067811865475, eps) ==
          Convergence::Divergent);
    // Eps band.
    CHECK(PlateTectonics::classifyConvergence(0.0005, 0.0, 1.0, 0.0, eps) ==
          Convergence::Transform);
    CHECK(PlateTectonics::classifyConvergence(-0.0005, 0.0, 1.0, 0.0, eps) ==
          Convergence::Transform);
    CHECK(PlateTectonics::classifyConvergence(0.002, 0.0, 1.0, 0.0, eps) ==
          Convergence::Convergent);
    CHECK(PlateTectonics::classifyConvergence(-0.002, 0.0, 1.0, 0.0, eps) ==
          Convergence::Divergent);
    // Zero eps: any positive/negative projection decides.
    CHECK(PlateTectonics::classifyConvergence(1e-12, 0.0, 1.0, 0.0, 0.0) ==
          Convergence::Convergent);
    CHECK(PlateTectonics::classifyConvergence(0.0, 0.0, 1.0, 0.0, 0.0) ==
          Convergence::Transform);
}

TEST_CASE("plates: motions nonzero/finite in scale range, baseElev in range, deterministic") {
    for (std::uint32_t n : {6u, 12u, 24u}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.generatorSeed = 77;
        auto r1 = PlateTectonics::build(cfg);
        auto r2 = PlateTectonics::build(cfg);
        REQUIRE(r1.ok());
        REQUIRE(r2.ok());
        const auto& p1 = r1.value().plates();
        const auto& p2 = r2.value().plates();
        REQUIRE(p1.size() == n);
        REQUIRE(p2.size() == n);
        for (std::uint32_t i = 0; i < n; ++i) {
            CHECK(p1[i].id == i);
            CHECK(std::isfinite(p1[i].motionX));
            CHECK(std::isfinite(p1[i].motionY));
            CHECK(std::isfinite(p1[i].baseElev));
            const double mag = std::hypot(static_cast<double>(p1[i].motionX),
                                          static_cast<double>(p1[i].motionY));
            CHECK(mag >= 0.5 * static_cast<double>(cfg.motionScale) - 1e-6);
            CHECK(mag <= static_cast<double>(cfg.motionScale) + 1e-6);
            CHECK(mag > 0.0);
            CHECK(p1[i].baseElev >= cfg.baseElevMin - 1e-6f);
            CHECK(p1[i].baseElev <= cfg.baseElevMax + 1e-6f);
            CHECK(p1[i].seedLon == p2[i].seedLon);
            CHECK(p1[i].seedLat == p2[i].seedLat);
            CHECK(p1[i].motionX == p2[i].motionX);
            CHECK(p1[i].motionY == p2[i].motionY);
            CHECK(p1[i].baseElev == p2[i].baseElev);
            CHECK(p1[i].seedLon >= 0.0);
            CHECK(p1[i].seedLon < kTwoPi);
        }
    }
}

TEST_CASE("plates: custom baseElev range and motionScale are respected") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 8;
    cfg.generatorSeed = 4;
    cfg.baseElevMin = -10.0f;
    cfg.baseElevMax = 20.0f;
    cfg.motionScale = 2.0f;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    for (const auto& p : r.value().plates()) {
        CHECK(p.baseElev >= -10.0f);
        CHECK(p.baseElev <= 20.0f);
        const double mag = std::hypot(static_cast<double>(p.motionX),
                                      static_cast<double>(p.motionY));
        CHECK(mag >= 1.0 - 1e-6);
        CHECK(mag <= 2.0 + 1e-6);
    }
}

TEST_CASE("convergence: boundary classification matches motions and normal") {
    for (std::uint32_t n : {12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 1ULL}) {
            PlateTectonicsConfig cfg;
            cfg.plateCount = n;
            cfg.generatorSeed = seed;
            auto r = PlateTectonics::build(cfg);
            REQUIRE(r.ok());
            const auto& pt = r.value();
            CHECK(pt.boundaries().size() == pt.voronoi().boundaries().size());
            for (std::size_t k = 0; k < pt.boundaries().size(); ++k) {
                const auto& b = pt.boundaries()[k];
                CHECK(b.plateA < b.plateB);
                CHECK(b.plateA == pt.voronoi().boundaries()[k].plateA);
                CHECK(b.plateB == pt.voronoi().boundaries()[k].plateB);
                CHECK(samePolyline(b.polyline, pt.voronoi().boundaries()[k].polyline));
                const auto nrm = pt.boundaryNormal(b);
                CHECK(std::abs(std::hypot(nrm.first, nrm.second) - 1.0) < 1e-12);
                const Plate& a = pt.plates()[b.plateA];
                const Plate& c = pt.plates()[b.plateB];
                const double dmx = static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
                const double dmy = static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
                const Convergence expected = PlateTectonics::classifyConvergence(
                    dmx, dmy, nrm.first, nrm.second, cfg.convergenceEps);
                CHECK(b.convergence == expected);
                const auto code = static_cast<std::uint8_t>(b.convergence);
                CHECK(code <= 2);
            }
        }
    }
}

TEST_CASE("convergence: seeded map has all three classes (N=24, seed=1)") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 24;
    cfg.generatorSeed = 1;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    int conv = 0;
    int div = 0;
    int trans = 0;
    for (const auto& b : r.value().boundaries()) {
        switch (b.convergence) {
            case Convergence::Convergent: ++conv; break;
            case Convergence::Divergent: ++div; break;
            case Convergence::Transform: ++trans; break;
        }
    }
    CHECK(conv > 0);
    CHECK(div > 0);
    CHECK(trans > 0);
    CHECK(conv + div + trans == static_cast<int>(r.value().boundaries().size()));
}

TEST_CASE("boundaryNormal: unit vector from A to B on the universal cover") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    const auto& sites = pt.voronoi().sites();
    for (const auto& b : pt.boundaries()) {
        const auto nrm = pt.boundaryNormal(b);
        double mx = 0.0;
        double my = 0.0;
        for (const auto& p : b.polyline) {
            mx += p.lon;
            my += p.lat;
        }
        mx /= static_cast<double>(b.polyline.size());
        my /= static_cast<double>(b.polyline.size());
        const double ax = liftNear(sites[b.plateA].lon, mx);
        const double bx = liftNear(sites[b.plateB].lon, mx);
        const double dx = bx - ax;
        const double dy = sites[b.plateB].lat - sites[b.plateA].lat;
        const double len = std::hypot(dx, dy);
        CHECK(nrm.first == doctest::Approx(dx / len).epsilon(1e-9));
        CHECK(nrm.second == doctest::Approx(dy / len).epsilon(1e-9));
        // A->B direction: dot with (B-A) is positive.
        CHECK(nrm.first * dx + nrm.second * dy > 0.0);
        (void)my;
    }
}

// ---------------------------------------------------------------------------
// Distance to boundary
// ---------------------------------------------------------------------------

TEST_CASE("distanceToBoundary: zero on polyline, wrap-aware, matches explicit oracle") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    REQUIRE(!pt.boundaries().empty());
    for (const auto& b : pt.boundaries()) {
        for (const auto& p : b.polyline) {
            CHECK(pt.distanceToBoundary(CylCoord{p.lon, p.lat, 0.0}, b) <= 1e-12);
            CHECK(pt.distanceToBoundary(CylCoord{wrapLon(p.lon), p.lat, 0.0}, b) < 1e-9);
            CHECK(pt.distanceToBoundary(CylCoord{p.lon + kTwoPi, p.lat, 0.0}, b) < 1e-9);
            CHECK(pt.distanceToBoundary(CylCoord{p.lon - kTwoPi, p.lat, 0.0}, b) < 1e-9);
        }
    }
    // Brute force comparison over a grid: min point-segment distance over
    // periodic images k in [-2, 2].
    for (int a = 0; a < 11; ++a) {
        for (int bIdx = 0; bIdx < 7; ++bIdx) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.3) / 11.0,
                             -kHalfPi + kPi * (static_cast<double>(bIdx) + 0.4) / 7.0,
                             0.0};
            for (const auto& b : pt.boundaries()) {
                double best2 = std::numeric_limits<double>::infinity();
                for (std::size_t s = 0; s + 1 < b.polyline.size(); ++s) {
                    const auto& q0 = b.polyline[s];
                    const auto& q1 = b.polyline[s + 1];
                    for (int k = -2; k <= 2; ++k) {
                        const double px = wrapLon(p.lon) + k * kTwoPi;
                        const double dx = q1.lon - q0.lon;
                        const double dy = q1.lat - q0.lat;
                        const double len2 = dx * dx + dy * dy;
                        double t = 0.0;
                        if (len2 > 0.0) {
                            t = ((px - q0.lon) * dx + (p.lat - q0.lat) * dy) / len2;
                            t = std::max(0.0, std::min(1.0, t));
                        }
                        const double ex = px - (q0.lon + t * dx);
                        const double ey = p.lat - (q0.lat + t * dy);
                        best2 = std::min(best2, ex * ex + ey * ey);
                    }
                }
                const double got = pt.distanceToBoundary(p, b);
                CHECK(got == doctest::Approx(std::sqrt(best2)).epsilon(1e-9));
                CHECK(got >= 0.0);
            }
        }
    }
}

TEST_CASE("distanceToBoundary: seam wrap gives short distance across lon=0") {
    // Find a seam-crossing boundary and check a point just across the seam.
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = PlateTectonics::build(cfg);
        REQUIRE(r.ok());
        const auto& pt = r.value();
        for (const auto& b : pt.boundaries()) {
            bool leaves = false;
            for (const auto& q : b.polyline) {
                if (q.lon < 0.0 || q.lon >= kTwoPi) leaves = true;
            }
            if (!leaves) continue;
            // Take a point on the polyline near the seam in unwrapped form
            // and query its wrapped longitude; distance must stay ~0.
            for (const auto& q : b.polyline) {
                const CylCoord wrapped{wrapLon(q.lon), q.lat, 0.0};
                CHECK(pt.distanceToBoundary(wrapped, b) < 1e-9);
            }
            // Shift a point by +2*pi: distance unchanged.
            const auto& q = b.polyline[b.polyline.size() / 2];
            const double d1 = pt.distanceToBoundary(CylCoord{q.lon, q.lat, 0.0}, b);
            const double d2 = pt.distanceToBoundary(CylCoord{q.lon + kTwoPi, q.lat, 0.0}, b);
            const double d3 = pt.distanceToBoundary(CylCoord{q.lon - kTwoPi, q.lat, 0.0}, b);
            CHECK(d1 < 1e-9);
            CHECK(d2 == doctest::Approx(d1).epsilon(1e-9));
            CHECK(d3 == doctest::Approx(d1).epsilon(1e-9));
            return;
        }
    }
    FAIL("no seam-crossing boundary found in seeds 0..7");
}

// ---------------------------------------------------------------------------
// h_tect
// ---------------------------------------------------------------------------

TEST_CASE("h_tect: kTect=0 gives pure base elevation of plateAt") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    cfg.kTect = 0.0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    for (int a = 0; a < 13; ++a) {
        for (int b = 0; b < 7; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.17) / 13.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.29) / 7.0,
                             0.0};
            const std::uint32_t pid = pt.plateAt(p);
            CHECK(pt.hTect(p) == doctest::Approx(pt.baseElev(pid)).epsilon(1e-6));
        }
    }
    for (std::uint32_t i = 0; i < pt.plates().size(); ++i) {
        const auto& s = pt.voronoi().sites()[i];
        CHECK(pt.hTect(CylCoord{s.lon, s.lat, 0.0}) ==
              doctest::Approx(pt.plates()[i].baseElev).epsilon(1e-6));
    }
}

TEST_CASE("h_tect: matches documented max-over-convergent formula on a grid") {
    for (std::uint64_t seed : {0ULL, 1ULL}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        auto r = PlateTectonics::build(cfg);
        REQUIRE(r.ok());
        const auto& pt = r.value();
        for (int a = 0; a < 21; ++a) {
            for (int b = 0; b < 11; ++b) {
                const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.13) / 21.0,
                                 -kHalfPi + kPi * (static_cast<double>(b) + 0.41) / 11.0,
                                 0.0};
                const double want = expectedHTect(pt, p);
                const double got = static_cast<double>(pt.hTect(p));
                CHECK(got == doctest::Approx(want).epsilon(1e-6));
            }
        }
    }
}

TEST_CASE("h_tect: on a convergent boundary d=0 contributes |dm|*K_tect") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    cfg.kTect = 1.5;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    int tested = 0;
    for (const auto& b : pt.boundaries()) {
        if (b.convergence != Convergence::Convergent) continue;
        ++tested;
        const auto& m = b.polyline[b.polyline.size() / 2];
        const std::uint32_t pid = pt.plateAt(CylCoord{m.lon, m.lat, 0.0});
        REQUIRE((pid == b.plateA || pid == b.plateB));
        const double d = pt.distanceToBoundary(CylCoord{m.lon, m.lat, 0.0}, b);
        CHECK(d < 1e-9);
        const Plate& pa = pt.plates()[b.plateA];
        const Plate& pb = pt.plates()[b.plateB];
        const double dm = std::hypot(static_cast<double>(pa.motionX) - static_cast<double>(pb.motionX),
                                     static_cast<double>(pa.motionY) - static_cast<double>(pb.motionY));
        const double base = static_cast<double>(pt.baseElev(pid));
        const double got = static_cast<double>(pt.hTect(CylCoord{m.lon, m.lat, 0.0}));
        // The boundary itself contributes ridge(0)*|dm|*K = |dm|*K; the
        // maximum over all convergent boundaries of the plate can only be
        // larger or equal.
        CHECK(got >= base + dm * cfg.kTect - 1e-4);
        CHECK(got == doctest::Approx(expectedHTect(pt, CylCoord{m.lon, m.lat, 0.0})).epsilon(1e-6));
    }
    CHECK(tested > 0);
}

TEST_CASE("h_tect: ridge decays monotonically and vanishes at d >= dMax") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    cfg.dMax = 0.2;
    cfg.kTect = 1.0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    // Pick a convergent boundary whose normal offsets stay inside A/B.
    const PlateBoundary* chosen = nullptr;
    std::pair<double, double> chosenNormal{0.0, 0.0};
    for (const auto& b : pt.boundaries()) {
        if (b.convergence != Convergence::Convergent) continue;
        const auto nrm = pt.boundaryNormal(b);
        const auto& m = b.polyline[b.polyline.size() / 2];
        bool ok = true;
        for (double s : {0.0, 0.05, 0.1, 0.15, 0.25}) {
            const CylCoord p{m.lon - nrm.first * s, m.lat - nrm.second * s, 0.0};
            const std::uint32_t pid = pt.plateAt(p);
            if (pid != b.plateA && pid != b.plateB) {
                ok = false;
                break;
            }
        }
        if (ok) {
            chosen = &b;
            chosenNormal = nrm;
            break;
        }
    }
    REQUIRE(chosen != nullptr);
    const auto& m = chosen->polyline[chosen->polyline.size() / 2];
    const double sVals[5] = {0.0, 0.05, 0.10, 0.15, 0.25};
    const double hVals[5] = {
        static_cast<double>(pt.hTect(CylCoord{m.lon, m.lat, 0.0})),
        static_cast<double>(pt.hTect(CylCoord{m.lon - chosenNormal.first * 0.05,
                                              m.lat - chosenNormal.second * 0.05, 0.0})),
        static_cast<double>(pt.hTect(CylCoord{m.lon - chosenNormal.first * 0.10,
                                              m.lat - chosenNormal.second * 0.10, 0.0})),
        static_cast<double>(pt.hTect(CylCoord{m.lon - chosenNormal.first * 0.15,
                                              m.lat - chosenNormal.second * 0.15, 0.0})),
        static_cast<double>(pt.hTect(CylCoord{m.lon - chosenNormal.first * 0.25,
                                              m.lat - chosenNormal.second * 0.25, 0.0})),
    };
    (void)sVals;
    for (int k = 1; k < 4; ++k) {
        CHECK(hVals[k] <= hVals[k - 1] + 1e-6);
        CHECK(hVals[k] < hVals[k - 1]);  // strictly decreasing inside dMax
    }
    // At s = 0.25 > dMax (0.2) the ridge contribution is gone.
    const CylCoord far{m.lon - chosenNormal.first * 0.25,
                       m.lat - chosenNormal.second * 0.25, 0.0};
    CHECK(hVals[4] == doctest::Approx(static_cast<double>(pt.baseElev(pt.plateAt(far))))
                           .epsilon(1e-6));
    // At s = 0.15 the expected ridge is (1 - 0.15/0.2)^2 * |dm| * K = 0.0625*|dm|.
    const CylCoord nearP{m.lon - chosenNormal.first * 0.15,
                         m.lat - chosenNormal.second * 0.15, 0.0};
    CHECK(pt.distanceToBoundary(nearP, *chosen) == doctest::Approx(0.15).epsilon(1e-9));
    CHECK(hVals[3] == doctest::Approx(expectedHTect(pt, nearP)).epsilon(1e-6));
}

TEST_CASE("h_tect: only convergent boundaries contribute, not divergent/transform") {
    int differingPoints = 0;
    for (std::uint64_t seed : {0ULL, 1ULL, 3ULL, 5ULL}) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.generatorSeed = seed;
        cfg.dMax = 0.5;
        cfg.kTect = 1.0;
        auto r = PlateTectonics::build(cfg);
        REQUIRE(r.ok());
        const auto& pt = r.value();
        for (int a = 0; a < 23; ++a) {
            for (int b = 0; b < 13; ++b) {
                const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.07) / 23.0,
                                 -kHalfPi + kPi * (static_cast<double>(b) + 0.19) / 13.0,
                                 0.0};
                const double got = static_cast<double>(pt.hTect(p));
                CHECK(got == doctest::Approx(expectedHTect(pt, p)).epsilon(1e-6));
                const double all = allBoundariesHTect(pt, p);
                if (all > expectedHTect(pt, p) + 1e-4) {
                    // The wrong (all-boundary) formula would overstate here,
                    // and hTect follows the convergent-only value.
                    CHECK(got < all - 5e-5);
                    ++differingPoints;
                }
            }
        }
    }
    CHECK(differingPoints > 0);
}

TEST_CASE("h_tect: points near divergent boundaries get no ridge from them") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    cfg.dMax = 0.4;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    int tested = 0;
    for (const auto& b : pt.boundaries()) {
        if (b.convergence != Convergence::Divergent &&
            b.convergence != Convergence::Transform) {
            continue;
        }
        const auto& m = b.polyline[b.polyline.size() / 2];
        const std::uint32_t pid = pt.plateAt(CylCoord{m.lon, m.lat, 0.0});
        if (pid != b.plateA && pid != b.plateB) continue;
        ++tested;
        const double base = static_cast<double>(pt.baseElev(pid));
        const double got = static_cast<double>(pt.hTect(CylCoord{m.lon, m.lat, 0.0}));
        const double expected =
            expectedHTect(pt, CylCoord{m.lon, m.lat, 0.0});
        CHECK(got == doctest::Approx(expected).epsilon(1e-6));
        // This boundary itself has d=0; if it were counted, the result would
        // include |dm|*K above the base (+ any genuine convergent ridge).
        // Convergent-only result is exactly the base plus genuine ridges.
        const Plate& pa = pt.plates()[b.plateA];
        const Plate& pb = pt.plates()[b.plateB];
        const double dm = std::hypot(static_cast<double>(pa.motionX) - static_cast<double>(pb.motionX),
                                     static_cast<double>(pa.motionY) - static_cast<double>(pb.motionY));
        CHECK(dm > 0.0);
        CHECK(got >= base - 1e-4);
        (void)base;
    }
    CHECK(tested > 0);
}

// ---------------------------------------------------------------------------
// Warp hook and canonical coordinates
// ---------------------------------------------------------------------------

TEST_CASE("warp: default is identity and explicit identity warp changes nothing") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    auto pt = r.value();
    const CylCoord p{1.234, -0.567, 0.0};
    const std::uint32_t pidBefore = pt.plateAt(p);
    const float hBefore = pt.hTect(p);
    const CylCoord w0 = pt.warpPoint(p);
    CHECK(w0.lon == doctest::Approx(p.lon));
    CHECK(w0.lat == doctest::Approx(p.lat));

    pt.setWarp([](const CylCoord& q) { return q; });
    CHECK(pt.plateAt(p) == pidBefore);
    CHECK(pt.hTect(p) == doctest::Approx(hBefore));
    const CylCoord w1 = pt.warpPoint(p);
    CHECK(w1.lon == doctest::Approx(p.lon));
    CHECK(w1.lat == doctest::Approx(p.lat));

    pt.clearWarp();
    CHECK(pt.plateAt(p) == pidBefore);
    CHECK(pt.hTect(p) == doctest::Approx(hBefore));
}

TEST_CASE("warp: fake shift warp evaluates plate/h_tect in warped space") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto ra = PlateTectonics::build(cfg);
    auto rb = PlateTectonics::build(cfg);
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    auto base = ra.value();
    auto warped = rb.value();
    // Deterministic fake warp (stands in for the W6 directed curl plugin):
    // shift lon by +0.4, lat by -0.1.
    warped.setWarp([](const CylCoord& q) {
        return CylCoord{q.lon + 0.4, q.lat - 0.1, 0.0};
    });
    for (int a = 0; a < 17; ++a) {
        for (int b = 0; b < 9; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.11) / 17.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.23) / 9.0,
                             0.0};
            CylCoord w{p.lon + 0.4, p.lat - 0.1, 0.0};
            w.wrap();
            CHECK(warped.plateAt(p) == base.plateAt(w));
            CHECK(warped.hTect(p) ==
                  doctest::Approx(static_cast<double>(base.hTect(w))).epsilon(1e-6));
        }
    }
    // Large shift wraps periodically.
    warped.setWarp([](const CylCoord& q) {
        return CylCoord{q.lon + 4.0 * kTwoPi + 0.4, q.lat - 0.1, 0.0};
    });
    const CylCoord p{1.0, 0.2, 0.0};
    CylCoord w{p.lon + 0.4, p.lat - 0.1, 0.0};
    w.wrap();
    CHECK(warped.plateAt(p) == base.plateAt(w));
    CHECK(warped.hTect(p) ==
          doctest::Approx(static_cast<double>(base.hTect(w))).epsilon(1e-6));
}

TEST_CASE("warp: non-finite warp result falls back to identity") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    auto pt = r.value();
    const CylCoord p{1.0, 0.2, 0.0};
    const std::uint32_t pid = pt.plateAt(p);
    const float h = pt.hTect(p);
    pt.setWarp([](const CylCoord& q) {
        return CylCoord{std::numeric_limits<double>::quiet_NaN(), q.lat, 0.0};
    });
    CHECK(pt.plateAt(p) == pid);
    CHECK(pt.hTect(p) == doctest::Approx(h));
    pt.setWarp([](const CylCoord& q) {
        return CylCoord{q.lon, std::numeric_limits<double>::infinity(), 0.0};
    });
    CHECK(pt.plateAt(p) == pid);
    CHECK(pt.hTect(p) == doctest::Approx(h));
}

TEST_CASE("canonical coordinates: warpPoint wraps lon and clamps lat (B5)") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    auto pt = r.value();
    for (double lon : {-5.0, -1e-12, 0.0, 3.0, kTwoPi, 7.5, 100.0}) {
        for (double lat : {-3.0, -kHalfPi, 0.0, kHalfPi, 3.0}) {
            const CylCoord w = pt.warpPoint(CylCoord{lon, lat, 0.0});
            CHECK(std::isfinite(w.lon));
            CHECK(w.lon >= 0.0);
            CHECK(w.lon < kTwoPi);
            CHECK(w.lat >= -kHalfPi);
            CHECK(w.lat <= kHalfPi);
        }
    }
    pt.setWarp([](const CylCoord&) {
        return CylCoord{100.0, 100.0, 0.0};
    });
    const CylCoord w = pt.warpPoint(CylCoord{0.0, 0.0, 0.0});
    CHECK(w.lon >= 0.0);
    CHECK(w.lon < kTwoPi);
    CHECK(w.lon == doctest::Approx(wrapLon(100.0)));
    CHECK(w.lat == doctest::Approx(kHalfPi));
}

TEST_CASE("periodicity: plateAt and hTect are invariant under lon +/- 2*pi") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 0;
    auto r = PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    const auto& pt = r.value();
    for (int a = 0; a < 11; ++a) {
        for (int b = 0; b < 5; ++b) {
            const double lon = kTwoPi * (static_cast<double>(a) + 0.31) / 11.0;
            const double lat = -kHalfPi + kPi * (static_cast<double>(b) + 0.27) / 5.0;
            const CylCoord p{lon, lat, 0.0};
            const CylCoord pPlus{lon + kTwoPi, lat, 0.0};
            const CylCoord pMinus{lon - 3.0 * kTwoPi, lat, 0.0};
            CHECK(pt.plateAt(p) == pt.plateAt(pPlus));
            CHECK(pt.plateAt(p) == pt.plateAt(pMinus));
            CHECK(pt.hTect(p) == doctest::Approx(pt.hTect(pPlus)));
            CHECK(pt.hTect(p) == doctest::Approx(pt.hTect(pMinus)));
        }
    }
}

// ---------------------------------------------------------------------------
// Determinism / integration
// ---------------------------------------------------------------------------

TEST_CASE("PlateTectonics: two builds are bit-identical and build rejects bad config") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.generatorSeed = 314159;
    auto r1 = PlateTectonics::build(cfg);
    auto r2 = PlateTectonics::build(cfg);
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    const auto& p1 = r1.value();
    const auto& p2 = r2.value();
    REQUIRE(p1.boundaries().size() == p2.boundaries().size());
    for (std::size_t k = 0; k < p1.boundaries().size(); ++k) {
        const auto& a = p1.boundaries()[k];
        const auto& b = p2.boundaries()[k];
        CHECK(a.plateA == b.plateA);
        CHECK(a.plateB == b.plateB);
        CHECK(a.convergence == b.convergence);
        CHECK(samePolyline(a.polyline, b.polyline));
    }
    for (int a = 0; a < 9; ++a) {
        for (int b = 0; b < 5; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.43) / 9.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.37) / 5.0,
                             0.0};
            CHECK(p1.plateAt(p) == p2.plateAt(p));
            CHECK(p1.hTect(p) == doctest::Approx(p2.hTect(p)));
        }
    }

    PlateTectonicsConfig bad;
    bad.plateCount = 2;
    auto rb1 = PlateTectonics::build(bad);
    CHECK(!rb1.ok());
    CHECK(!rb1.error().empty());
    bad.plateCount = 12;
    bad.dMax = -0.1;
    auto rb2 = PlateTectonics::build(bad);
    CHECK(!rb2.ok());
    CHECK(!rb2.error().empty());
    bad.dMax = 0.5;
    bad.boundarySamples = 3;
    auto rb3 = PlateTectonics::build(bad);
    CHECK(!rb3.ok());
    bad.boundarySamples = 9;
    bad.motionScale = 0.0f;
    auto rb4 = PlateTectonics::build(bad);
    CHECK(!rb4.ok());
    // CylinderVoronoi applies the same validation.
    bad.motionScale = 1.0f;
    bad.plateCount = 25;
    auto rb5 = CylinderVoronoi::build(bad);
    CHECK(!rb5.ok());
    CHECK(!rb5.error().empty());
}
