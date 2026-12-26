#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/pipeline/h1.hpp"
#include "riftfall/sgm/plate/cylinder_voronoi.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

using namespace riftfall::sgm::core;
using namespace riftfall::sgm::plate;

namespace noise = riftfall::sgm::noise;
namespace pipeline = riftfall::sgm::pipeline;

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

// W22: bitwise equality of two PlateMaps - every plate field (id, site
// coords, motions, baseElev) and every boundary field (plateA/B, polyline,
// convergence). Used to pin "same explicit params => bitwise identical".
bool samePlateMapBitwise(const PlateMap& a, const PlateMap& b) {
    if (a.plates.size() != b.plates.size()) return false;
    if (a.boundaries.size() != b.boundaries.size()) return false;
    for (std::size_t i = 0; i < a.plates.size(); ++i) {
        const Plate& x = a.plates[i];
        const Plate& y = b.plates[i];
        if (x.id != y.id || x.seedLon != y.seedLon || x.seedLat != y.seedLat ||
            x.motionX != y.motionX || x.motionY != y.motionY ||
            x.baseElev != y.baseElev) {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.boundaries.size(); ++i) {
        const PlateBoundary& x = a.boundaries[i];
        const PlateBoundary& y = b.boundaries[i];
        if (x.plateA != y.plateA || x.plateB != y.plateB ||
            x.convergence != y.convergence ||
            !samePolyline(x.polyline, y.polyline)) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Independent wide-lift oracle (B1):
// for every unordered pair and every relative lift k in {-2, -1, 0, 1, 2}
// (wider than the library's {-1, 0, 1}), clip the bisector against ALL lifted
// copies of all sites with shift m in [-window, window] (window = 5, wider
// than the library's {-1, 0, 1}), clip to the lat strip, and keep every
// component with length > 1e-9.
// ---------------------------------------------------------------------------

struct OracleComponent {
    std::uint32_t plateA = 0;
    std::uint32_t plateB = 0;
    int lift = 0;
    CylCoord p0;
    CylCoord p1;
    CylCoord mid;
    double length = 0.0;
};

std::vector<OracleComponent> wideLiftComponents(const CylinderVoronoi& v,
                                                int window = 5) {
    const auto& sites = v.sites();
    const std::uint32_t n = static_cast<std::uint32_t>(sites.size());
    std::vector<OracleComponent> out;
    for (std::uint32_t i = 0; i < n; ++i) {
        for (std::uint32_t j = i + 1; j < n; ++j) {
            const double ax = sites[i].lon;
            const double ay = sites[i].lat;
            for (int kb = -2; kb <= 2; ++kb) {
                const double bx = sites[j].lon + static_cast<double>(kb) * kTwoPi;
                const double by = sites[j].lat;
                const double ddx = bx - ax;
                const double ddy = by - ay;
                const double dlen = std::sqrt(ddx * ddx + ddy * ddy);
                if (!(dlen > 0.0) || !std::isfinite(dlen)) continue;
                const double mx = 0.5 * (ax + bx);
                const double my = 0.5 * (ay + by);
                const double ux = -ddy / dlen;
                const double uy = ddx / dlen;
                const double aNorm2 = ax * ax + ay * ay;
                double t0 = -std::numeric_limits<double>::infinity();
                double t1 = std::numeric_limits<double>::infinity();
                bool feasible = true;
                for (std::uint32_t s = 0; s < n && feasible; ++s) {
                    for (int m = -window; m <= window; ++m) {
                        if (s == i && m == 0) continue;
                        if (s == j && m == kb) continue;
                        const double cx =
                            sites[s].lon + static_cast<double>(m) * kTwoPi;
                        const double cy = sites[s].lat;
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
                if (std::abs(uy) < 1e-14) {
                    if (my < -kHalfPi || my > kHalfPi) continue;
                } else {
                    double ta = (-kHalfPi - my) / uy;
                    double tb = (kHalfPi - my) / uy;
                    if (ta > tb) std::swap(ta, tb);
                    if (ta > t0) t0 = ta;
                    if (tb < t1) t1 = tb;
                }
                if (!std::isfinite(t0) || !std::isfinite(t1)) continue;
                if (!(t1 - t0 > kMinBoundaryLength)) continue;
                const double tm = 0.5 * (t0 + t1);
                OracleComponent c;
                c.plateA = i;
                c.plateB = j;
                c.lift = kb;
                c.p0 = CylCoord{mx + t0 * ux, my + t0 * uy, 0.0};
                c.p1 = CylCoord{mx + t1 * ux, my + t1 * uy, 0.0};
                c.mid = CylCoord{mx + tm * ux, my + tm * uy, 0.0};
                c.length = t1 - t0;
                out.push_back(c);
            }
        }
    }
    return out;
}

// Dense lon/lat sampling oracle: set of unordered plate pairs that touch
// across 4-neighbour grid cells.
std::set<std::pair<std::uint32_t, std::uint32_t>>
sampledEdges(const CylinderVoronoi& v, int nLon, int nLat) {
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
    return sampled;
}

// Independent re-computation of the documented h_tect formula using only
// public queries (used to cross-check PlateTectonics::hTect). W23 semantics:
// plateAt(p) uses the query warp; the ridge distance is measured in p-space
// from canonical p to the stored boundaries (which are warped when a warp is
// set).
double expectedHTect(const PlateTectonics& pt, const CylCoord& p) {
    CylCoord pc = p;
    pc.wrap();
    const std::uint32_t pid = pt.plateAt(p);
    const double base = static_cast<double>(pt.baseElev(pid));
    const double dMax = pt.config().dMax;
    const double kTect = pt.config().kTect;
    double best = 0.0;
    bool has = false;
    for (const auto& b : pt.boundaries()) {
        if (b.plateA != pid && b.plateB != pid) continue;
        if (b.convergence != Convergence::Convergent) continue;
        const double d = pt.distanceToBoundary(pc, b);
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
    CylCoord pc = p;
    pc.wrap();
    const std::uint32_t pid = pt.plateAt(p);
    const double base = static_cast<double>(pt.baseElev(pid));
    const double dMax = pt.config().dMax;
    const double kTect = pt.config().kTect;
    double best = 0.0;
    bool has = false;
    for (const auto& b : pt.boundaries()) {
        if (b.plateA != pid && b.plateB != pid) continue;
        const double d = pt.distanceToBoundary(pc, b);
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

// W23 test helper: deterministic curl plate warp (fixture curl params:
// frequency 0.005, amplitude 50) with an explicit seed.
std::function<CylCoord(const CylCoord&)> makeCurlWarp(std::uint64_t seed) {
    const noise::NoisePlugin* curlPlugin =
        noise::NoisePluginRegistry::instance().find("curl");
    REQUIRE(curlPlugin != nullptr);
    noise::CurlParams params;
    params.frequency = 0.005;
    params.amplitude = 50.0;
    return pipeline::makeCurlPlateWarp(*curlPlugin, params, params.amplitude, seed);
}

// W23 test helper: wrap-aware distance from q to the unwarped Voronoi edge
// samples of component `geom` (min over point-segment distance with periodic
// lon images; lat linear).
double distanceToUnwarpedEdge(const PlateBoundaryGeometry& geom,
                              const CylCoord& q) {
    double best = std::numeric_limits<double>::infinity();
    const auto& poly = geom.polyline;
    for (std::size_t k = 0; k + 1 < poly.size(); ++k) {
        const auto& a = poly[k];
        const auto& b = poly[k + 1];
        for (int img = -1; img <= 1; ++img) {
            const double qx = wrapLon(q.lon) + img * kTwoPi;
            const double dx = b.lon - a.lon;
            const double dy = b.lat - a.lat;
            const double len2 = dx * dx + dy * dy;
            double t = 0.0;
            if (len2 > 0.0) {
                t = ((qx - a.lon) * dx + (q.lat - a.lat) * dy) / len2;
                t = std::max(0.0, std::min(1.0, t));
            }
            const double ex = qx - (a.lon + t * dx);
            const double ey = q.lat - (a.lat + t * dy);
            best = std::min(best, std::sqrt(ex * ex + ey * ey));
        }
    }
    return best;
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
    CHECK(cfg.structureSeed == 0);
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
        cfg.structureSeed = 1234567ULL;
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
    cfg.structureSeed = 0;
    auto a = CylinderVoronoi::build(cfg).value();
    cfg.structureSeed = 1;
    auto b = CylinderVoronoi::build(cfg).value();
    cfg.structureSeed = 42;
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
            cfg.structureSeed = seed;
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
        cfg.structureSeed = 7;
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
        cfg.structureSeed = 99;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        CHECK(v.sites().size() == n);
        CHECK(v.edges().size() >= static_cast<std::size_t>(n));
        CHECK(v.edges().size() <= static_cast<std::size_t>(3 * n));
        // One boundary record per Voronoi component: a near-antipodal pair
        // may contribute two records, so boundaries >= unique edges.
        CHECK(v.boundaries().size() >= v.edges().size());
        for (std::uint32_t i = 0; i < n; ++i) {
            CHECK(!v.neighbors(i).empty());
        }
    }
}

// ---------------------------------------------------------------------------
// F7 (W25): plate site distribution - presets, validation, hierarchical layout
// ---------------------------------------------------------------------------

TEST_CASE("F7: PlateDistribution presets, config factories and validation") {
    const PlateDistribution d;
    CHECK(d.mode == PlateDistributionMode::Uniform);
    CHECK(d.jitterStrength == doctest::Approx(0.35));
    CHECK(d.majorFraction == doctest::Approx(0.35));
    CHECK(d.majorMinSeparationFactor == doctest::Approx(0.45));
    CHECK(d.minorSeparationFactor == doctest::Approx(0.10));
    CHECK(d.microRegions == 6);
    CHECK(d.microRegionRadius == doctest::Approx(0.35));
    CHECK(d.majorAreaWeight == doctest::Approx(0.7));
    CHECK(d.distributionSalt == 0);
    CHECK(validatePlateDistribution(d).ok());

    const PlateDistribution legacy = PlateDistribution::uniformLegacy();
    CHECK(legacy.mode == PlateDistributionMode::Uniform);
    CHECK(legacy.jitterStrength == d.jitterStrength);
    CHECK(legacy.majorFraction == d.majorFraction);
    CHECK(legacy.majorMinSeparationFactor == d.majorMinSeparationFactor);
    CHECK(legacy.minorSeparationFactor == d.minorSeparationFactor);
    CHECK(legacy.microRegions == d.microRegions);
    CHECK(legacy.microRegionRadius == d.microRegionRadius);
    CHECK(legacy.majorAreaWeight == d.majorAreaWeight);
    CHECK(legacy.distributionSalt == 0);
    CHECK(validatePlateDistribution(legacy).ok());

    // Default config carries the legacy uniform distribution.
    const PlateTectonicsConfig def;
    CHECK(def.distribution.mode == PlateDistributionMode::Uniform);
    CHECK(def.distribution.jitterStrength == doctest::Approx(0.35));
    CHECK(def.distribution.distributionSalt == 0);
    CHECK(validatePlateTectonicsConfig(def).ok());

    // realistic() preset shape for N-dependent microRegions.
    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        const PlateDistribution r = PlateDistribution::realistic(n);
        CHECK(r.mode == PlateDistributionMode::Hierarchical);
        CHECK(r.majorFraction == doctest::Approx(0.35));
        CHECK(r.majorMinSeparationFactor == doctest::Approx(0.5));
        CHECK(r.minorSeparationFactor == doctest::Approx(0.08));
        CHECK(r.jitterStrength >= 0.4);
        CHECK(r.jitterStrength <= 0.6);
        CHECK(r.microRegionRadius >= 0.3);
        CHECK(r.microRegionRadius <= 0.4);
        CHECK(r.majorAreaWeight == doctest::Approx(0.7));
        CHECK(r.distributionSalt == 0);
        long long want = static_cast<long long>(std::lround(static_cast<double>(n) * 0.5));
        if (want < 3) want = 3;
        CHECK(r.microRegions == static_cast<std::uint32_t>(want));
        CHECK(validatePlateDistribution(r).ok());
    }

    // Config factories: (structureSeed, plateCount).
    {
        const PlateTectonicsConfig u = PlateTectonicsConfig::uniform(987654321ULL, 12);
        CHECK(u.structureSeed == 987654321ULL);
        CHECK(u.plateCount == 12);
        CHECK(u.distribution.mode == PlateDistributionMode::Uniform);
        CHECK(validatePlateTectonicsConfig(u).ok());
        auto ur = CylinderVoronoi::build(u);
        REQUIRE(ur.ok());
        CHECK(ur.value().sites().size() == 12);

        const PlateTectonicsConfig r = PlateTectonicsConfig::realistic(1234567ULL, 12);
        CHECK(r.structureSeed == 1234567ULL);
        CHECK(r.plateCount == 12);
        CHECK(r.distribution.mode == PlateDistributionMode::Hierarchical);
        CHECK(r.distribution.microRegions == 6);
        CHECK(validatePlateTectonicsConfig(r).ok());
        auto rr = CylinderVoronoi::build(r);
        REQUIRE(rr.ok());
        CHECK(rr.value().sites().size() == 12);
    }

    SUBCASE("bad distribution parameters are rejected") {
        auto bad = [](auto mutate) {
            PlateDistribution x = PlateDistribution::uniformLegacy();
            mutate(x);
            auto r = validatePlateDistribution(x);
            CHECK(!r.ok());
            CHECK(!r.error().empty());
            PlateTectonicsConfig c;
            c.distribution = x;
            CHECK(!validatePlateTectonicsConfig(c).ok());
        };
        bad([](PlateDistribution& x) {
            x.mode = static_cast<PlateDistributionMode>(2);
        });
        bad([](PlateDistribution& x) { x.jitterStrength = -0.01; });
        bad([](PlateDistribution& x) { x.jitterStrength = 1.01; });
        bad([](PlateDistribution& x) {
            x.jitterStrength = std::numeric_limits<double>::quiet_NaN();
        });
        bad([](PlateDistribution& x) { x.majorFraction = 0.0; });
        bad([](PlateDistribution& x) { x.majorFraction = -0.1; });
        bad([](PlateDistribution& x) { x.majorFraction = 1.01; });
        bad([](PlateDistribution& x) {
            x.majorFraction = std::numeric_limits<double>::quiet_NaN();
        });
        bad([](PlateDistribution& x) { x.majorMinSeparationFactor = 0.0; });
        bad([](PlateDistribution& x) { x.majorMinSeparationFactor = 0.95; });
        bad([](PlateDistribution& x) {
            x.majorMinSeparationFactor =
                std::numeric_limits<double>::infinity();
        });
        bad([](PlateDistribution& x) { x.minorSeparationFactor = 0.0; });
        bad([](PlateDistribution& x) { x.minorSeparationFactor = 0.95; });
        bad([](PlateDistribution& x) {
            x.minorSeparationFactor = std::numeric_limits<double>::quiet_NaN();
        });
        bad([](PlateDistribution& x) { x.microRegions = 0; });
        bad([](PlateDistribution& x) { x.microRegions = 65; });
        bad([](PlateDistribution& x) { x.microRegionRadius = 0.0; });
        bad([](PlateDistribution& x) { x.microRegionRadius = -0.1; });
        bad([](PlateDistribution& x) { x.microRegionRadius = kPi + 0.01; });
        bad([](PlateDistribution& x) {
            x.microRegionRadius = std::numeric_limits<double>::quiet_NaN();
        });
        bad([](PlateDistribution& x) { x.majorAreaWeight = -0.01; });
        bad([](PlateDistribution& x) { x.majorAreaWeight = 1.01; });
        bad([](PlateDistribution& x) {
            x.majorAreaWeight = std::numeric_limits<double>::quiet_NaN();
        });
    }

    SUBCASE("boundary values of distribution ranges are valid") {
        PlateDistribution x = PlateDistribution::uniformLegacy();
        x.jitterStrength = 0.0;
        CHECK(validatePlateDistribution(x).ok());
        x.jitterStrength = 1.0;
        CHECK(validatePlateDistribution(x).ok());
        x = PlateDistribution::uniformLegacy();
        x.majorFraction = 1.0;
        CHECK(validatePlateDistribution(x).ok());
        x = PlateDistribution::uniformLegacy();
        x.majorMinSeparationFactor = 0.9;
        x.minorSeparationFactor = 0.9;
        CHECK(validatePlateDistribution(x).ok());
        x = PlateDistribution::uniformLegacy();
        x.microRegions = 1;
        CHECK(validatePlateDistribution(x).ok());
        x.microRegions = 64;
        CHECK(validatePlateDistribution(x).ok());
        x = PlateDistribution::uniformLegacy();
        x.microRegionRadius = kPi;
        CHECK(validatePlateDistribution(x).ok());
        x = PlateDistribution::uniformLegacy();
        x.majorAreaWeight = 0.0;
        CHECK(validatePlateDistribution(x).ok());
        x.majorAreaWeight = 1.0;
        CHECK(validatePlateDistribution(x).ok());
    }
}

TEST_CASE("F7: generateSites legacy/uniform overloads are bit-identical") {
    auto sameSites = [](const std::vector<PlateSite>& a,
                        const std::vector<PlateSite>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].id != b[i].id || a[i].lon != b[i].lon ||
                a[i].lat != b[i].lat) {
                return false;
            }
        }
        return true;
    };

    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 7ULL, 42ULL}) {
            PlateTectonicsConfig cfg;
            cfg.plateCount = n;
            cfg.structureSeed = seed;

            auto legacyRes = CylinderVoronoi::generateSites(n, seed, 0.25);
            REQUIRE(legacyRes.ok());
            const auto& legacy = legacyRes.value();

            auto buildRes = CylinderVoronoi::build(cfg);
            REQUIRE(buildRes.ok());
            CHECK(sameSites(legacy, buildRes.value().sites()));

            auto uniRes = CylinderVoronoi::generateSites(
                n, seed, PlateDistribution::uniformLegacy());
            REQUIRE(uniRes.ok());
            CHECK(sameSites(legacy, uniRes.value()));

            auto facRes = CylinderVoronoi::build(PlateTectonicsConfig::uniform(seed, n));
            REQUIRE(facRes.ok());
            CHECK(sameSites(legacy, facRes.value().sites()));
        }
    }

    // Salt and jitter change the uniform layout deterministically.
    {
        const std::uint32_t n = 12;
        const std::uint64_t seed = 99;
        auto legacy = CylinderVoronoi::generateSites(
            n, seed, PlateDistribution::uniformLegacy()).value();

        PlateDistribution salted = PlateDistribution::uniformLegacy();
        salted.distributionSalt = 1;
        auto s1 = CylinderVoronoi::generateSites(n, seed, salted);
        auto s2 = CylinderVoronoi::generateSites(n, seed, salted);
        REQUIRE(s1.ok());
        REQUIRE(s2.ok());
        CHECK(s1.value()[0].lon == s2.value()[0].lon);
        CHECK(s1.value()[0].lat == s2.value()[0].lat);
        bool diff = false;
        for (std::size_t i = 0; i < legacy.size(); ++i) {
            if (legacy[i].lon != s1.value()[i].lon ||
                legacy[i].lat != s1.value()[i].lat) {
                diff = true;
            }
        }
        CHECK(diff);

        PlateDistribution zeroJit = PlateDistribution::uniformLegacy();
        zeroJit.jitterStrength = 0.0;
        auto z1 = CylinderVoronoi::generateSites(n, seed, zeroJit);
        auto z2 = CylinderVoronoi::generateSites(n, seed, zeroJit);
        REQUIRE(z1.ok());
        REQUIRE(z2.ok());
        CHECK(z1.value()[0].lon == z2.value()[0].lon);
        CHECK(z1.value()[0].lat == z2.value()[0].lat);
        bool diffJ = false;
        for (std::size_t i = 0; i < legacy.size(); ++i) {
            if (legacy[i].lon != z1.value()[i].lon ||
                legacy[i].lat != z1.value()[i].lat) {
                diffJ = true;
            }
        }
        CHECK(diffJ);

        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.structureSeed = seed;
        cfg.distribution = salted;
        auto bs = CylinderVoronoi::build(cfg);
        REQUIRE(bs.ok());
        CHECK(sameSites(s1.value(), bs.value().sites()));
    }

    // Direct generateSites validation failures.
    {
        auto r1 = CylinderVoronoi::generateSites(2, 0, 0.25);
        CHECK(!r1.ok());
        CHECK(!r1.error().empty());
        auto r2 = CylinderVoronoi::generateSites(25, 0, 0.25);
        CHECK(!r2.ok());
        auto r3 = CylinderVoronoi::generateSites(12, 0, 0.0);
        CHECK(!r3.ok());
        PlateDistribution bad = PlateDistribution::uniformLegacy();
        bad.jitterStrength = 2.0;
        auto r4 = CylinderVoronoi::generateSites(12, 0, bad);
        CHECK(!r4.ok());
        bad = PlateDistribution::uniformLegacy();
        bad.mode = static_cast<PlateDistributionMode>(9);
        auto r5 = CylinderVoronoi::generateSites(12, 0, bad);
        CHECK(!r5.ok());
    }
}

TEST_CASE("F7: hierarchical realistic sites deterministic, finite, seed/salt sensitive") {
    auto sameSites = [](const std::vector<PlateSite>& a,
                        const std::vector<PlateSite>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].id != b[i].id || a[i].lon != b[i].lon ||
                a[i].lat != b[i].lat) {
                return false;
            }
        }
        return true;
    };

    for (std::uint32_t n : {3u, 6u, 12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 1ULL, 42ULL}) {
            const PlateTectonicsConfig cfg =
                PlateTectonicsConfig::realistic(seed, n);
            auto aRes = CylinderVoronoi::build(cfg);
            auto bRes = CylinderVoronoi::build(cfg);
            REQUIRE(aRes.ok());
            REQUIRE(bRes.ok());
            const auto& va = aRes.value();
            const auto& vb = bRes.value();
            REQUIRE(va.sites().size() == n);
            CHECK(sameSites(va.sites(), vb.sites()));
            CHECK(va.edges() == vb.edges());
            REQUIRE(va.boundaries().size() == vb.boundaries().size());
            for (std::size_t i = 0; i < va.boundaries().size(); ++i) {
                CHECK(samePolyline(va.boundaries()[i].polyline,
                                   vb.boundaries()[i].polyline));
            }
            for (std::size_t i = 0; i < va.sites().size(); ++i) {
                const PlateSite& s = va.sites()[i];
                CHECK(s.id == static_cast<std::uint32_t>(i));
                CHECK(std::isfinite(s.lon));
                CHECK(std::isfinite(s.lat));
                CHECK(s.lon >= 0.0);
                CHECK(s.lon < kTwoPi);
                CHECK(std::abs(s.lat) <= kSiteLatBand + 1e-12);
            }
            // Connected Delaunay graph sanity (same contract as uniform).
            CHECK(va.edges().size() >= static_cast<std::size_t>(n));

            // Different structureSeed -> different layout.
            const PlateTectonicsConfig cfgOther =
                PlateTectonicsConfig::realistic(seed + 1000ULL, n);
            auto oRes = CylinderVoronoi::build(cfgOther);
            REQUIRE(oRes.ok());
            CHECK(!sameSites(va.sites(), oRes.value().sites()));

            // distributionSalt changes the layout deterministically.
            PlateTectonicsConfig cfgSalt = cfg;
            cfgSalt.distribution.distributionSalt = 7;
            auto s1 = CylinderVoronoi::build(cfgSalt);
            auto s2 = CylinderVoronoi::build(cfgSalt);
            REQUIRE(s1.ok());
            REQUIRE(s2.ok());
            CHECK(sameSites(s1.value().sites(), s2.value().sites()));
            CHECK(!sameSites(va.sites(), s1.value().sites()));

            // Uniform and hierarchical layouts differ for the same seed/N.
            const PlateTectonicsConfig cfgU =
                PlateTectonicsConfig::uniform(seed, n);
            auto uRes = CylinderVoronoi::build(cfgU);
            REQUIRE(uRes.ok());
            CHECK(!sameSites(va.sites(), uRes.value().sites()));
        }
    }

    // Full N range 3..24 builds with the hierarchical preset.
    for (std::uint32_t n = 3; n <= 24; ++n) {
        const PlateTectonicsConfig cfg =
            PlateTectonicsConfig::realistic(0xC0FFEEULL, n);
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        CHECK(r.value().sites().size() == n);
        for (const PlateSite& s : r.value().sites()) {
            CHECK(std::isfinite(s.lon));
            CHECK(std::isfinite(s.lat));
            CHECK(s.lon >= 0.0);
            CHECK(s.lon < kTwoPi);
            CHECK(std::abs(s.lat) <= kSiteLatBand + 1e-12);
        }
    }
}

TEST_CASE("F7: hierarchical majors sparser than minors (NN/CV)") {
    auto nnDistances = [](const std::vector<PlateSite>& sites, std::size_t begin,
                          std::size_t end) {
        std::vector<double> out;
        for (std::size_t i = begin; i < end; ++i) {
            double best = std::numeric_limits<double>::infinity();
            for (std::size_t j = begin; j < end; ++j) {
                if (i == j) continue;
                const CylCoord a{sites[i].lon, sites[i].lat, 0.0};
                const CylCoord b{sites[j].lon, sites[j].lat, 0.0};
                const double d = a.distanceTo(b);
                if (d < best) best = d;
            }
            if (std::isfinite(best)) out.push_back(best);
        }
        return out;
    };
    auto meanOf = [](const std::vector<double>& v) {
        double s = 0.0;
        for (double x : v) s += x;
        return v.empty() ? 0.0 : s / static_cast<double>(v.size());
    };
    auto cvOf = [&](const std::vector<double>& v) {
        if (v.empty()) return 0.0;
        const double m = meanOf(v);
        if (!(m > 0.0)) return 0.0;
        double var = 0.0;
        for (double x : v) var += (x - m) * (x - m);
        var /= static_cast<double>(v.size());
        return std::sqrt(var) / m;
    };

    for (std::uint32_t n : {12u, 24u}) {
        for (std::uint64_t seed : {0ULL, 1ULL, 42ULL, 1234567ULL}) {
            const PlateTectonicsConfig cfg =
                PlateTectonicsConfig::realistic(seed, n);
            auto r = CylinderVoronoi::build(cfg);
            auto u = CylinderVoronoi::build(
                PlateTectonicsConfig::uniform(seed, n));
            REQUIRE(r.ok());
            REQUIRE(u.ok());
            const std::uint32_t majorCount =
                majorCountFor(n, cfg.distribution);
            REQUIRE(majorCount >= 1);
            REQUIRE(majorCount < n);  // realistic(): 0 < f < 1 for N >= 3
            const auto& sites = r.value().sites();
            const auto majorNN = nnDistances(sites, 0, majorCount);
            const auto minorNN = nnDistances(sites, majorCount, n);
            REQUIRE(!majorNN.empty());
            REQUIRE(!minorNN.empty());
            // Major plates are globally sparse; minor plates cluster in seeded
            // microplate regions => their nearest-neighbour distance is
            // smaller on average.
            CHECK(meanOf(majorNN) > meanOf(minorNN));
            // Clustered layout has a higher coefficient of variation of NN
            // distances than the evenly stratified uniform layout.
            const auto allNN = nnDistances(sites, 0, n);
            const auto uNN = nnDistances(u.value().sites(), 0, n);
            CHECK(cvOf(allNN) > cvOf(uNN));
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
    cfg.structureSeed = 0;
    auto r = CylinderVoronoi::build(cfg);
    REQUIRE(r.ok());
    const auto& v = r.value();
    // Unique edges; boundaries() is per component (>= edges, one per arc).
    CHECK(v.boundaries().size() >= v.edges().size());
    CHECK(v.edges().size() > 0);
    for (std::size_t k = 0; k < v.edges().size(); ++k) {
        const auto [a, b] = v.edges()[k];
        CHECK(a < b);
        CHECK(a < v.plateCount());
        CHECK(b < v.plateCount());
        if (k > 0) {
            CHECK(v.edges()[k - 1] < v.edges()[k]);
        }
        bool hasBoundary = false;
        for (const auto& g : v.boundaries()) {
            if (g.plateA == a && g.plateB == b) hasBoundary = true;
        }
        CHECK(hasBoundary);
        CHECK(hasNeighbor(v, a, b));
        CHECK(hasNeighbor(v, b, a));
    }
    // Every boundary component belongs to a unique edge; component records
    // are ordered by (plateA, plateB) non-decreasing.
    for (std::size_t k = 0; k < v.boundaries().size(); ++k) {
        const auto& g = v.boundaries()[k];
        CHECK(g.plateA < g.plateB);
        CHECK(hasEdge(v, g.plateA, g.plateB));
        if (k > 0) {
            const auto& prev = v.boundaries()[k - 1];
            CHECK(std::make_pair(prev.plateA, prev.plateB) <=
                  std::make_pair(g.plateA, g.plateB));
        }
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
            cfg.structureSeed = seed;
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
            cfg.structureSeed = seed;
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
        cfg.structureSeed = seed;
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

TEST_CASE("Delaunay: B1 near-antipodal seeds build connected graphs (N=3, N=12)") {
    auto checkBuild = [](std::uint32_t n, std::uint64_t seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.structureSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        CHECK(v.sites().size() == n);
        CHECK(v.edges().size() >= static_cast<std::size_t>(n));
        CHECK(v.boundaries().size() >= v.edges().size());
        CHECK(!v.boundaries().empty());
        // BFS connectivity over unique neighbours.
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
        // PlateTectonics uses the same Delaunay build and must succeed too.
        auto pt = PlateTectonics::build(cfg);
        CHECK(pt.ok());
    };
    // Seeds where the old single-lift code returned "fewer edges than
    // vertices" for N=3 (reproduced by rev-p0-r8).
    for (std::uint64_t seed :
         {18ULL, 23ULL, 64ULL, 70ULL, 83ULL, 97ULL, 106ULL}) {
        checkBuild(3, seed);
    }
    // Dense-grid / near-antipodal regression seeds for N=12.
    for (std::uint64_t seed : {7ULL, 20ULL, 72ULL, 106ULL}) {
        checkBuild(12, seed);
    }
}

TEST_CASE("Delaunay: B1 wide-lift oracle matches unique pairs and components 1:1") {
    auto verify = [](std::uint32_t n, std::uint64_t seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.structureSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const auto comps = wideLiftComponents(v, 5);

        std::set<std::pair<std::uint32_t, std::uint32_t>> oraclePairs;
        for (const auto& c : comps) oraclePairs.emplace(c.plateA, c.plateB);
        std::set<std::pair<std::uint32_t, std::uint32_t>> libPairs(
            v.edges().begin(), v.edges().end());
        CHECK(oraclePairs == libPairs);
        CHECK(v.boundaries().size() == comps.size());

        std::map<std::pair<std::uint32_t, std::uint32_t>,
                 std::vector<OracleComponent>>
            oracleByPair;
        for (const auto& c : comps) {
            oracleByPair[{c.plateA, c.plateB}].push_back(c);
        }
        std::map<std::pair<std::uint32_t, std::uint32_t>,
                 std::vector<const PlateBoundaryGeometry*>>
            libByPair;
        for (const auto& g : v.boundaries()) {
            libByPair[{g.plateA, g.plateB}].push_back(&g);
        }
        CHECK(oracleByPair.size() == libByPair.size());
        for (const auto& entry : oracleByPair) {
            const auto& key = entry.first;
            const auto& olist = entry.second;
            auto it = libByPair.find(key);
            REQUIRE(it != libByPair.end());
            const auto& llist = it->second;
            REQUIRE(llist.size() == olist.size());
            std::vector<bool> used(llist.size(), false);
            for (const auto& oc : olist) {
                bool matched = false;
                for (std::size_t li = 0; li < llist.size(); ++li) {
                    if (used[li]) continue;
                    const auto& poly = llist[li]->polyline;
                    if (poly.size() < 2) continue;
                    const CylCoord& l0 = poly.front();
                    const CylCoord& l1 = poly.back();
                    const CylCoord& lm = poly[poly.size() / 2];
                    if (lm.distanceTo(oc.mid) > 1e-6) continue;
                    const bool fwd =
                        l0.distanceTo(oc.p0) < 1e-6 && l1.distanceTo(oc.p1) < 1e-6;
                    const bool rev =
                        l0.distanceTo(oc.p1) < 1e-6 && l1.distanceTo(oc.p0) < 1e-6;
                    if (!fwd && !rev) continue;
                    used[li] = true;
                    matched = true;
                    break;
                }
                CHECK(matched);
            }
        }
    };

    for (std::uint32_t n = 3; n <= 8; ++n) {
        for (std::uint64_t seed = 0; seed < 10; ++seed) verify(n, seed);
    }
    for (std::uint64_t seed = 0; seed < 10; ++seed) verify(10, seed);
    for (std::uint64_t seed = 0; seed < 10; ++seed) verify(12, seed);
    // Upper N range (O2): N = 13..24 representative sizes, moderate sweep
    // (full 2640-build sweep stays out of the suite for runtime budget).
    for (std::uint32_t n : {13u, 16u, 20u, 24u}) {
        for (std::uint64_t seed : {0ULL, 1ULL}) verify(n, seed);
    }
    // Reviewer-reproduced failing seeds.
    for (std::uint64_t seed :
         {18ULL, 23ULL, 64ULL, 70ULL, 83ULL, 97ULL, 106ULL}) {
        verify(3, seed);
    }
    for (std::uint64_t seed : {20ULL, 72ULL, 106ULL}) verify(12, seed);
}

TEST_CASE("Delaunay: B1 dense-grid transitions match edges (N=3..6, N=12 seeds)") {
    auto check = [](std::uint32_t n, std::uint64_t seed, int nLon, int nLat) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = n;
        cfg.structureSeed = seed;
        auto r = CylinderVoronoi::build(cfg);
        REQUIRE(r.ok());
        const auto& v = r.value();
        const auto sampled = sampledEdges(v, nLon, nLat);
        std::set<std::pair<std::uint32_t, std::uint32_t>> edges(
            v.edges().begin(), v.edges().end());
        CHECK(sampled == edges);
    };
    for (std::uint32_t n = 3; n <= 6; ++n) {
        for (std::uint64_t seed : {0ULL, 1ULL, 2ULL}) {
            check(n, seed, 120, 60);
        }
    }
    for (std::uint64_t seed : {0ULL, 42ULL, 7ULL, 20ULL, 72ULL, 106ULL}) {
        check(12, seed, 160, 60);
    }
}

TEST_CASE("Delaunay: B1 multi-component pair - two arcs, unique edge, per-component tectonics") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 3;
    cfg.structureSeed = 0;
    auto rb = PlateTectonics::build(cfg);
    REQUIRE(rb.ok());
    const auto& pt = rb.value();
    const auto& v = pt.voronoi();
    const auto& sites = v.sites();

    // N=3 seed 0 pair (1,2) has two real bisector arcs, one convergent and
    // one divergent. Locate it by property (deterministic fixture).
    std::pair<std::uint32_t, std::uint32_t> pairAB{0, 0};
    bool found = false;
    for (const auto& e : v.edges()) {
        std::vector<const PlateBoundary*> recs;
        for (const auto& r : pt.boundaries()) {
            if (r.plateA == e.first && r.plateB == e.second) recs.push_back(&r);
        }
        if (recs.size() == 2) {
            bool conv = false;
            bool nonConv = false;
            for (auto* r : recs) {
                if (r->convergence == Convergence::Convergent) conv = true;
                else nonConv = true;
            }
            if (conv && nonConv) {
                pairAB = e;
                found = true;
                break;
            }
        }
    }
    REQUIRE(found);
    const std::uint32_t a = pairAB.first;
    const std::uint32_t b = pairAB.second;

    // Unique edge and neighbors: the pair appears exactly once.
    int edgeCount = 0;
    for (const auto& e : v.edges()) {
        if (e.first == a && e.second == b) ++edgeCount;
    }
    CHECK(edgeCount == 1);
    CHECK(static_cast<int>(std::count(v.neighbors(a).begin(),
                                      v.neighbors(a).end(), b)) == 1);
    CHECK(static_cast<int>(std::count(v.neighbors(b).begin(),
                                      v.neighbors(b).end(), a)) == 1);
    CHECK(std::is_sorted(v.neighbors(a).begin(), v.neighbors(a).end()));
    CHECK(std::adjacent_find(v.neighbors(a).begin(), v.neighbors(a).end()) ==
          v.neighbors(a).end());

    // Two geometry components and two PlateBoundary records, same order.
    std::vector<const PlateBoundaryGeometry*> geoms;
    std::vector<const PlateBoundary*> recs;
    for (const auto& g : v.boundaries()) {
        if (g.plateA == a && g.plateB == b) geoms.push_back(&g);
    }
    for (const auto& r : pt.boundaries()) {
        if (r.plateA == a && r.plateB == b) recs.push_back(&r);
    }
    REQUIRE(geoms.size() == 2);
    REQUIRE(recs.size() == 2);

    CylCoord mids[2];
    for (std::size_t c = 0; c < 2; ++c) {
        const auto& g = *geoms[c];
        const auto& r = *recs[c];
        CHECK(samePolyline(g.polyline, r.polyline));
        CHECK(r.plateA == a);
        CHECK(r.plateB == b);
        REQUIRE(g.polyline.size() == cfg.boundarySamples);
        for (std::size_t k = 0; k < g.polyline.size(); ++k) {
            const auto& p = g.polyline[k];
            CHECK(std::isfinite(p.lon));
            CHECK(std::isfinite(p.lat));
            CHECK(std::abs(p.lat) <= kHalfPi + 1e-9);
            if (k == 0) {
                CHECK(p.lon >= 0.0);
                CHECK(p.lon < kTwoPi);
            } else {
                CHECK(std::abs(p.lon - g.polyline[k - 1].lon) < kPi);
            }
            // Equidistant to A and B; no other site closer.
            const double dA = distToSite(p.lon, p.lat, sites[a]);
            const double dB = distToSite(p.lon, p.lat, sites[b]);
            CHECK(std::abs(dA - dB) < 1e-8);
            for (std::uint32_t s = 0; s < v.plateCount(); ++s) {
                CHECK(distToSite(p.lon, p.lat, sites[s]) >= dA - 1e-7);
            }
        }
        mids[c] = g.polyline[g.polyline.size() / 2];
        // Per-component classification uses this component's normal.
        const auto nrm = pt.boundaryNormal(r);
        CHECK(std::abs(std::hypot(nrm.first, nrm.second) - 1.0) < 1e-12);
        const Plate& pa = pt.plates()[r.plateA];
        const Plate& pb = pt.plates()[r.plateB];
        const double dmx =
            static_cast<double>(pa.motionX) - static_cast<double>(pb.motionX);
        const double dmy =
            static_cast<double>(pa.motionY) - static_cast<double>(pb.motionY);
        CHECK(r.convergence == PlateTectonics::classifyConvergence(
                                   dmx, dmy, nrm.first, nrm.second,
                                   cfg.convergenceEps));
    }
    // The two arcs are distinct polygonals on the cylinder.
    CHECK(mids[0].distanceTo(mids[1]) > 1e-3);
    CHECK(mids[0].lon != mids[1].lon);
    int convCount = 0;
    int divCount = 0;
    for (auto* r : recs) {
        if (r->convergence == Convergence::Convergent) ++convCount;
        if (r->convergence == Convergence::Divergent) ++divCount;
    }
    CHECK(convCount == 1);
    CHECK(divCount == 1);

    // h_tect accounts for the CONVERGENT component even though the divergent
    // arc shares the same unordered pair.
    const PlateBoundary* convRec = nullptr;
    for (auto* r : recs) {
        if (r->convergence == Convergence::Convergent) convRec = r;
    }
    REQUIRE(convRec != nullptr);
    const auto& cm = convRec->polyline[convRec->polyline.size() / 2];
    const CylCoord cp{cm.lon, cm.lat, 0.0};
    const std::uint32_t pid = pt.plateAt(cp);
    REQUIRE((pid == a || pid == b));
    const Plate& pa = pt.plates()[a];
    const Plate& pb = pt.plates()[b];
    const double dm =
        std::hypot(static_cast<double>(pa.motionX) - static_cast<double>(pb.motionX),
                   static_cast<double>(pa.motionY) - static_cast<double>(pb.motionY));
    CHECK(dm > 0.0);
    CHECK(pt.distanceToBoundary(cp, *convRec) < 1e-9);
    const double base = static_cast<double>(pt.baseElev(pid));
    const double got = static_cast<double>(pt.hTect(cp));
    CHECK(got >= base + dm * cfg.kTect - 1e-4);
    CHECK(got == doctest::Approx(expectedHTect(pt, cp)).epsilon(1e-6));

    // Grid cross-check of h_tect against max-over-convergent-components.
    for (int i = 0; i < 17; ++i) {
        for (int j = 0; j < 9; ++j) {
            const CylCoord p{kTwoPi * (static_cast<double>(i) + 0.21) / 17.0,
                             -kHalfPi + kPi * (static_cast<double>(j) + 0.33) / 9.0,
                             0.0};
            CHECK(static_cast<double>(pt.hTect(p)) ==
                  doctest::Approx(expectedHTect(pt, p)).epsilon(1e-6));
        }
    }

    // Ordinary (non near-antipodal) N=12 maps keep exactly one component
    // per unique edge.
    for (std::uint64_t seed : {0ULL, 42ULL, 7ULL, 20ULL, 72ULL, 106ULL}) {
        PlateTectonicsConfig c;
        c.plateCount = 12;
        c.structureSeed = seed;
        auto r = CylinderVoronoi::build(c);
        REQUIRE(r.ok());
        CHECK(r.value().boundaries().size() == r.value().edges().size());
    }
}

TEST_CASE("Delaunay: seam-straddling pairs are edges and handled across the seam") {
    int seamMaps = 0;
    for (std::uint64_t seed = 0; seed < 16; ++seed) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.structureSeed = seed;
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
                // Every boundary component of this pair is continuous
                // (|dlon| < pi). boundaries() is indexed per component, so
                // look up all records by pair instead of by edge index.
                int records = 0;
                for (const auto& b : v.boundaries()) {
                    if (b.plateA != e.first || b.plateB != e.second) continue;
                    ++records;
                    for (std::size_t k = 1; k < b.polyline.size(); ++k) {
                        CHECK(std::abs(b.polyline[k].lon -
                                       b.polyline[k - 1].lon) < kPi);
                    }
                }
                CHECK(records >= 1);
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
        cfg.structureSeed = seed;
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
    cfg.structureSeed = 5;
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
        cfg.structureSeed = seed;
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
        cfg.structureSeed = 0;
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
        cfg.structureSeed = seed;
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
            // Wrapped values must jump across the seam between consecutive
            // samples (a |dlon| < pi stored step cannot otherwise leave
            // [0, 2*pi)).
            bool wrappedJump = false;
            for (std::size_t k = 1; k < b.polyline.size(); ++k) {
                const double w0 = wrapLon(b.polyline[k - 1].lon);
                const double w1 = wrapLon(b.polyline[k].lon);
                if (std::abs(w1 - w0) > kPi) wrappedJump = true;
            }
            CHECK(wrappedJump);
        }
    }
    CHECK(found > 0);
}

TEST_CASE("boundaries: custom boundarySamples keeps endpoints and shape") {
    auto buildWith = [](std::uint32_t samples) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = 12;
        cfg.structureSeed = 2;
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
        cfg.structureSeed = 77;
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
    cfg.structureSeed = 4;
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
            cfg.structureSeed = seed;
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
    cfg.structureSeed = 1;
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
    cfg.structureSeed = 0;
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
    cfg.structureSeed = 0;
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
        cfg.structureSeed = seed;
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
    cfg.structureSeed = 0;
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
        cfg.structureSeed = seed;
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
    cfg.structureSeed = 0;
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
    cfg.structureSeed = 0;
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
    const CylCoord farPoint{m.lon - chosenNormal.first * 0.25,
                            m.lat - chosenNormal.second * 0.25, 0.0};
    CHECK(hVals[4] == doctest::Approx(static_cast<double>(pt.baseElev(pt.plateAt(farPoint))))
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
        cfg.structureSeed = seed;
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
    cfg.structureSeed = 0;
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
    cfg.structureSeed = 0;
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

TEST_CASE("warp: fake shift warp evaluates plate via warp, h_tect on warped boundaries (W23)") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.structureSeed = 0;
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
    // W23: setWarp recomputes boundaries as inverse-warped p-space polylines
    // (resampled to max(boundarySamples, 17)) and convergence with the warped
    // normal.
    CHECK(warped.boundaries().size() == base.boundaries().size());
    REQUIRE(!warped.boundaries().empty());
    CHECK(warped.boundaries()[0].polyline.size() == kMinWarpedBoundarySamples);
    for (int a = 0; a < 17; ++a) {
        for (int b = 0; b < 9; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.11) / 17.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.23) / 9.0,
                             0.0};
            CylCoord w{p.lon + 0.4, p.lat - 0.1, 0.0};
            w.wrap();
            CHECK(warped.plateAt(p) == base.plateAt(w));
            // New semantics [G] W23: hTect is baseElev(plateAt(p)) plus the
            // ridge in p-space against the warped boundary contours.
            CHECK(static_cast<double>(warped.hTect(p)) ==
                  doctest::Approx(expectedHTect(warped, p)).epsilon(1e-6));
            const auto nrm = warped.boundaryNormal(warped.boundaries()[0]);
            CHECK(std::abs(std::hypot(nrm.first, nrm.second) - 1.0) < 1e-12);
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
    CHECK(static_cast<double>(warped.hTect(p)) ==
          doctest::Approx(expectedHTect(warped, p)).epsilon(1e-6));
    // clearWarp restores the unwarped map bitwise (W23 recompute).
    warped.clearWarp();
    CHECK(samePlateMapBitwise(warped.map(), base.map()));
}

TEST_CASE("warp: non-finite warp result falls back to identity") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.structureSeed = 0;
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
    cfg.structureSeed = 0;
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
    cfg.structureSeed = 0;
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

TEST_CASE("structureSeed: identical explicit params => bit-identical PlateMap; other seed differs") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.structureSeed = 0x5EED57A0ULL;
    cfg.boundarySamples = 11;
    auto r1 = PlateTectonics::build(cfg);
    auto r2 = PlateTectonics::build(cfg);
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    const PlateTectonics& t1 = r1.value();
    const PlateTectonics& t2 = r2.value();

    // Sites + Delaunay structure bitwise identical.
    REQUIRE(t1.voronoi().sites().size() == t2.voronoi().sites().size());
    bool sitesSame = true;
    for (std::size_t i = 0; i < t1.voronoi().sites().size(); ++i) {
        const PlateSite& a = t1.voronoi().sites()[i];
        const PlateSite& b = t2.voronoi().sites()[i];
        sitesSame = sitesSame && a.id == b.id && a.lon == b.lon && a.lat == b.lat;
    }
    CHECK(sitesSame);
    CHECK(t1.voronoi().edges() == t2.voronoi().edges());
    CHECK(t1.voronoi().adjacency() == t2.voronoi().adjacency());
    CHECK(t1.voronoi().boundaries().size() == t2.voronoi().boundaries().size());

    // Whole PlateMap bitwise: plates (motions/baseElev) + boundaries +
    // convergence classes.
    CHECK(samePlateMapBitwise(t1.map(), t2.map()));

    // Public queries are bit-identical as well (identity warp).
    bool plateAtSame = true;
    bool hTectSame = true;
    for (int a = 0; a < 12; ++a) {
        for (int b = 0; b < 7; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.31) / 12.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.27) / 7.0,
                             0.0};
            plateAtSame = plateAtSame && t1.plateAt(p) == t2.plateAt(p);
            hTectSame = hTectSame && t1.hTect(p) == t2.hTect(p);
        }
    }
    CHECK(plateAtSame);
    CHECK(hTectSame);

    // Different explicit structureSeed => different PlateMap: sites differ,
    // and the derived motions/baseElev differ too (all keyed by structureSeed).
    PlateTectonicsConfig cfg2 = cfg;
    cfg2.structureSeed = cfg.structureSeed ^ 0x1ULL;
    auto r3 = PlateTectonics::build(cfg2);
    REQUIRE(r3.ok());
    const PlateTectonics& t3 = r3.value();
    CHECK(!samePlateMapBitwise(t1.map(), t3.map()));
    bool sitesDiffer = false;
    bool plateFieldsDiffer = false;
    for (std::size_t i = 0; i < t1.voronoi().sites().size(); ++i) {
        const PlateSite& a = t1.voronoi().sites()[i];
        const PlateSite& b = t3.voronoi().sites()[i];
        if (a.lon != b.lon || a.lat != b.lat) sitesDiffer = true;
    }
    for (std::size_t i = 0; i < t1.plates().size(); ++i) {
        const Plate& a = t1.plates()[i];
        const Plate& b = t3.plates()[i];
        if (a.motionX != b.motionX || a.motionY != b.motionY ||
            a.baseElev != b.baseElev) {
            plateFieldsDiffer = true;
        }
    }
    CHECK(sitesDiffer);
    CHECK(plateFieldsDiffer);
}

TEST_CASE("PlateTectonics: two builds are bit-identical and build rejects bad config") {
    PlateTectonicsConfig cfg;
    cfg.plateCount = 12;
    cfg.structureSeed = 314159;
    auto r1 = PlateTectonics::build(cfg);
    auto r2 = PlateTectonics::build(cfg);
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    const auto& p1 = r1.value();
    const auto& p2 = r2.value();
    CHECK(samePlateMapBitwise(p1.map(), p2.map()));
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
            CHECK(p1.hTect(p) == p2.hTect(p));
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

// ---------------------------------------------------------------------------
// W23 — warped boundary polylines (owner #5 "Да", errata #8 CLOSED)
// ---------------------------------------------------------------------------

TEST_CASE("W23 warp: config.warp == setWarp, clearWarp restores, samples/determinism") {
    const auto curlWarp = makeCurlWarp(0xC0FFEEULL);
    PlateTectonicsConfig baseCfg;
    baseCfg.plateCount = 12;
    baseCfg.structureSeed = 0;
    baseCfg.boundarySamples = 9;

    auto baseRes = PlateTectonics::build(baseCfg);
    REQUIRE(baseRes.ok());
    const PlateTectonics base = baseRes.value();

    PlateTectonicsConfig warpedCfg = baseCfg;
    warpedCfg.warp = curlWarp;
    auto w1Res = PlateTectonics::build(warpedCfg);
    auto w2Res = PlateTectonics::build(warpedCfg);
    REQUIRE(w1Res.ok());
    REQUIRE(w2Res.ok());
    const PlateTectonics& w1 = w1Res.value();
    const PlateTectonics& w2 = w2Res.value();

    // Same explicit inputs => bitwise identical warped PlateMap (incl.
    // boundaries and warped-normal convergence).
    CHECK(samePlateMapBitwise(w1.map(), w2.map()));
    CHECK(w1.boundaries().size() == base.boundaries().size());
    CHECK(w1.boundaries().size() == w1.voronoi().boundaries().size());
    REQUIRE(!w1.boundaries().empty());
    for (const auto& b : w1.boundaries()) {
        CHECK(b.polyline.size() == kMinWarpedBoundarySamples);  // max(9, 17)
        CHECK(b.polyline.size() >= 2);
        CHECK(b.plateA < b.plateB);
    }

    // Post-build setWarp produces the exact same map as config.warp.
    PlateTectonics viaSet = base;
    viaSet.setWarp(curlWarp);
    CHECK(samePlateMapBitwise(viaSet.map(), w1.map()));

    // clearWarp restores the unwarped map bitwise.
    viaSet.clearWarp();
    CHECK(samePlateMapBitwise(viaSet.map(), base.map()));
    CHECK(viaSet.boundaries()[0].polyline.size() == baseCfg.boundarySamples);

    // boundarySamples above the minimum keeps the larger count after warp.
    PlateTectonicsConfig bigCfg = warpedCfg;
    bigCfg.boundarySamples = 21;
    auto bigRes = PlateTectonics::build(bigCfg);
    REQUIRE(bigRes.ok());
    CHECK(bigRes.value().boundaries()[0].polyline.size() == 21);

    // Explicit post-build identity warp keeps plateAt/hTect semantics.
    PlateTectonics ident = base;
    ident.setWarp([](const CylCoord& q) { return q; });
    for (int a = 0; a < 13; ++a) {
        for (int b = 0; b < 7; ++b) {
            const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.27) / 13.0,
                             -kHalfPi + kPi * (static_cast<double>(b) + 0.31) / 7.0,
                             0.0};
            CHECK(ident.plateAt(p) == base.plateAt(p));
            CHECK(ident.hTect(p) == doctest::Approx(base.hTect(p)).epsilon(1e-6));
        }
    }
}

TEST_CASE("W23 warp: boundaries == warp^-1(Voronoi edges), normals/convergence/distance/hTect") {
    struct Case {
        std::uint32_t n;
        std::uint64_t structureSeed;
        std::uint64_t warpSeed;
    };
    const Case cases[] = {
        {12u, 0ULL, 0ULL},
        {12u, 0ULL, 0xC0FFEE1234ULL},
        {6u, 42ULL, 42ULL},
    };
    for (const Case& cs : cases) {
        PlateTectonicsConfig cfg;
        cfg.plateCount = cs.n;
        cfg.structureSeed = cs.structureSeed;
        cfg.boundarySamples = 9;
        cfg.dMax = 0.4;
        cfg.kTect = 1.25;
        const auto warpFn = makeCurlWarp(cs.warpSeed);
        cfg.warp = warpFn;
        auto wRes = PlateTectonics::build(cfg);
        REQUIRE(wRes.ok());
        const PlateTectonics& pt = wRes.value();

        // Unwarped reference (same structure) for hTect-vs-base comparison.
        PlateTectonicsConfig baseCfg = cfg;
        baseCfg.warp = nullptr;
        auto bRes = PlateTectonics::build(baseCfg);
        REQUIRE(bRes.ok());
        const PlateTectonics& base = bRes.value();

        const auto& sites = pt.voronoi().sites();
        const auto& vgeoms = pt.voronoi().boundaries();
        REQUIRE(pt.boundaries().size() == vgeoms.size());
        REQUIRE(!pt.boundaries().empty());

        int seamComponents = 0;
        int awaySamples = 0;
        int convergentMidpoints = 0;
        for (std::size_t bi = 0; bi < pt.boundaries().size(); ++bi) {
            const PlateBoundary& b = pt.boundaries()[bi];
            const PlateBoundaryGeometry& geom = vgeoms[bi];
            CHECK(b.plateA == geom.plateA);
            CHECK(b.plateB == geom.plateB);
            REQUIRE(b.polyline.size() == kMinWarpedBoundarySamples);
            CHECK(b.polyline.size() >= 2);

            // (c) finite / canonical first / continuous |dlon| < pi / strip.
            bool leavesCanonical = false;
            for (std::size_t k = 0; k < b.polyline.size(); ++k) {
                const CylCoord& p = b.polyline[k];
                CHECK(std::isfinite(p.lon));
                CHECK(std::isfinite(p.lat));
                CHECK(std::abs(p.lat) <= kHalfPi + 1e-12);
                if (k == 0) {
                    CHECK(p.lon >= 0.0);
                    CHECK(p.lon < kTwoPi);
                } else {
                    CHECK(std::abs(p.lon - b.polyline[k - 1].lon) < kPi);
                }
                if (p.lon < 0.0 || p.lon >= kTwoPi) leavesCanonical = true;
            }
            if (leavesCanonical) ++seamComponents;

            // (a)/(e) midpoint (and interior points away from polar clamp
            // saturation) lies on the unwarped Voronoi edge of A/B:
            // warp(p) is equidistant to sites A/B, no other site is closer,
            // and within tolerance of the unwarped Voronoi edge geometry.
            const std::size_t mid = b.polyline.size() / 2;
            const auto& cm = b.polyline[mid];
            const CylCoord qm = pt.warpPoint(cm);
            const double eqMid = std::abs(
                qm.distanceTo(CylCoord{sites[b.plateA].lon, sites[b.plateA].lat, 0.0}) -
                qm.distanceTo(CylCoord{sites[b.plateB].lon, sites[b.plateB].lat, 0.0}));
            CHECK(eqMid <= 1e-3);
            CHECK(distanceToUnwarpedEdge(geom, qm) <= 1e-3);
            const double dAm = qm.distanceTo(
                CylCoord{sites[b.plateA].lon, sites[b.plateA].lat, 0.0});
            for (const auto& s : sites) {
                const double dC = qm.distanceTo(CylCoord{s.lon, s.lat, 0.0});
                CHECK(dC >= dAm - 1e-3);
            }

            // Several interior samples away from the poles (there the output
            // lat clamp of makeCurlPlateWarp can make the pole-adjacent target
            // lat unreachable; documented [G] W23).
            for (std::size_t k = 0; k < b.polyline.size(); ++k) {
                const CylCoord& ptk = b.polyline[k];
                if (std::abs(ptk.lat) > kHalfPi - 0.45) continue;
                const CylCoord qk = pt.warpPoint(ptk);
                const double eq = std::abs(
                    qk.distanceTo(CylCoord{sites[b.plateA].lon, sites[b.plateA].lat, 0.0}) -
                    qk.distanceTo(CylCoord{sites[b.plateB].lon, sites[b.plateB].lat, 0.0}));
                CHECK(eq <= 1e-3);
                ++awaySamples;
            }

            // (b) normal points A -> B in p-space: +/- delta offsets land in
            // different plates A and B.
            const auto nrm = pt.boundaryNormal(b);
            CHECK(std::abs(std::hypot(nrm.first, nrm.second) - 1.0) < 1e-12);
            const double delta = 2e-3;
            CylCoord pB{wrapLon(cm.lon + delta * nrm.first),
                        clampLat(cm.lat + delta * nrm.second), 0.0};
            CylCoord pA{wrapLon(cm.lon - delta * nrm.first),
                        clampLat(cm.lat - delta * nrm.second), 0.0};
            CHECK(pt.plateAt(pB) == b.plateB);
            CHECK(pt.plateAt(pA) == b.plateA);

            // (d) convergence formula consistent with the warped normal.
            const Plate& pa = pt.plates()[b.plateA];
            const Plate& pb = pt.plates()[b.plateB];
            const double dmx =
                static_cast<double>(pa.motionX) - static_cast<double>(pb.motionX);
            const double dmy =
                static_cast<double>(pa.motionY) - static_cast<double>(pb.motionY);
            CHECK(b.convergence == PlateTectonics::classifyConvergence(
                                       dmx, dmy, nrm.first, nrm.second,
                                       cfg.convergenceEps));
            CHECK(static_cast<std::uint8_t>(b.convergence) <= 2);

            // distanceToBoundary is zero on the warped polyline.
            CHECK(pt.distanceToBoundary(CylCoord{cm.lon, cm.lat, 0.0}, b) <= 1e-12);

            // Convergent midpoint: hTect peak >= base + |dm|*K.
            if (b.convergence == Convergence::Convergent) {
                ++convergentMidpoints;
                const CylCoord pm{cm.lon, cm.lat, 0.0};
                const std::uint32_t pid = pt.plateAt(pm);
                REQUIRE((pid == b.plateA || pid == b.plateB));
                const double dm = std::hypot(dmx, dmy);
                const double baseElev = static_cast<double>(pt.baseElev(pid));
                const double got = static_cast<double>(pt.hTect(pm));
                CHECK(got >= baseElev + dm * cfg.kTect - 1e-3);
                CHECK(got == doctest::Approx(expectedHTect(pt, pm)).epsilon(1e-6));
            }
        }
        CHECK(convergentMidpoints > 0);
        CHECK(awaySamples > 20);
        // Seam-crossing warped polylines exist and stay continuous (checked
        // per sample above). For every case at least one component leaves the
        // canonical range; a seam check is explicit for the first case.
        if (cs.n == 12u && cs.warpSeed == 0ULL) {
            CHECK(seamComponents > 0);
        }
        // Wrapped seam recovery: warp(point) near the seam still lies on the
        // unwarped boundary (equidistance checked on midpoint above; check a
        // seam-leaving component's representative sample).
        for (std::size_t bi = 0; bi < pt.boundaries().size(); ++bi) {
            const PlateBoundary& b = pt.boundaries()[bi];
            bool leaves = false;
            for (const auto& p : b.polyline) {
                if (p.lon < 0.0 || p.lon >= kTwoPi) leaves = true;
            }
            if (!leaves) continue;
            // wrapped queries are invariant under +/- 2*pi on the polyline.
            const auto& cmid = b.polyline[b.polyline.size() / 2];
            const double d1 = pt.distanceToBoundary(
                CylCoord{cmid.lon, cmid.lat, 0.0}, b);
            const double d2 = pt.distanceToBoundary(
                CylCoord{wrapLon(cmid.lon), cmid.lat, 0.0}, b);
            const double d3 = pt.distanceToBoundary(
                CylCoord{cmid.lon + kTwoPi, cmid.lat, 0.0}, b);
            CHECK(d1 <= 1e-12);
            CHECK(d2 <= 1e-12);
            CHECK(d3 <= 1e-12);
            break;
        }

        // hTect grid: documented p-space formula, differs from base(warp(p))
        // for the nontrivial curl warp.
        int vsBaseDiff = 0;
        for (int a = 0; a < 17; ++a) {
            for (int bl = 0; bl < 9; ++bl) {
                const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.37) / 17.0,
                                 -kHalfPi + kPi * (static_cast<double>(bl) + 0.21) / 9.0,
                                 0.0};
                const double got = static_cast<double>(pt.hTect(p));
                CHECK(got == doctest::Approx(expectedHTect(pt, p)).epsilon(1e-6));
                const CylCoord w = pt.warpPoint(p);
                if (std::fabs(got - static_cast<double>(base.hTect(w))) > 1e-5) {
                    ++vsBaseDiff;
                }
                if (pt.plateAt(p) != base.plateAt(w)) {
                    // plateAt stays Voronoi(warp(p)) by definition [G].
                    CHECK(false);
                }
            }
        }
        CHECK(vsBaseDiff > 0);

        // Ridge decay / zero beyond dMax: find a grid point whose distance to
        // every incident CONVERGENT component is >= dMax => pure baseElev.
        bool foundFlat = false;
        for (int a = 0; a < 23 && !foundFlat; ++a) {
            for (int bl = 0; bl < 11 && !foundFlat; ++bl) {
                const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.19) / 23.0,
                                 -kHalfPi + kPi * (static_cast<double>(bl) + 0.41) / 11.0,
                                 0.0};
                const std::uint32_t pid = pt.plateAt(p);
                bool allFar = true;
                for (const auto& b : pt.boundaries()) {
                    if (b.plateA != pid && b.plateB != pid) continue;
                    if (b.convergence != Convergence::Convergent) continue;
                    const CylCoord pc{p.lon, p.lat, 0.0};
                    if (pt.distanceToBoundary(pc, b) < cfg.dMax) {
                        allFar = false;
                        break;
                    }
                }
                if (!allFar) continue;
                foundFlat = true;
                CHECK(static_cast<double>(pt.hTect(p)) ==
                      doctest::Approx(static_cast<double>(pt.baseElev(pid))).epsilon(1e-6));
            }
        }
        CHECK(foundFlat);

        // distanceToBoundary grows monotonically moving away from a warped
        // boundary along its normal (choose a convergent component whose
        // local distance is monotone up to 0.1 rad).
        bool foundMono = false;
        for (const auto& b : pt.boundaries()) {
            if (b.convergence != Convergence::Convergent) continue;
            const auto nrm = pt.boundaryNormal(b);
            const auto& cm = b.polyline[b.polyline.size() / 2];
            const double sVals[4] = {0.0, 0.02, 0.05, 0.10};
            double dVals[4];
            bool mono = true;
            for (int k = 0; k < 4; ++k) {
                const double s = sVals[k];
                const CylCoord p{wrapLon(cm.lon + s * nrm.first),
                                 clampLat(cm.lat + s * nrm.second), 0.0};
                dVals[k] = pt.distanceToBoundary(p, b);
                if (k > 0 && !(dVals[k] > dVals[k - 1])) mono = false;
            }
            if (!mono) continue;
            CHECK(dVals[0] <= 1e-12);
            foundMono = true;
            break;
        }
        CHECK(foundMono);

        // Determinism 2x: same explicit inputs => bitwise identical hTect.
        auto againRes = PlateTectonics::build(cfg);
        REQUIRE(againRes.ok());
        const PlateTectonics& again = againRes.value();
        CHECK(samePlateMapBitwise(pt.map(), again.map()));
        for (int a = 0; a < 9; ++a) {
            for (int bl = 0; bl < 5; ++bl) {
                const CylCoord p{kTwoPi * (static_cast<double>(a) + 0.43) / 9.0,
                                 -kHalfPi + kPi * (static_cast<double>(bl) + 0.29) / 5.0,
                                 0.0};
                CHECK(pt.hTect(p) == again.hTect(p));
                CHECK(pt.plateAt(p) == again.plateAt(p));
            }
        }
    }
}
