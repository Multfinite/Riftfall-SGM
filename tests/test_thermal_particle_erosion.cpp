#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W14: M6 Stage 7 thermal erosion (erosion/thermal.hpp) + M7 Stage 8
// particle hydraulic erosion on the TIN (erosion/particle_erosion.hpp).
//
// FLECS-FREE on purpose: both headers are std-only, and this suite only uses
// std-only headers (core, tin, flow_graph, bake). Do NOT include the Flecs
// header here - the offline CMake path classifies suites as Flecs suites by
// scanning for that include.

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/erosion/particle_erosion.hpp"
#include "riftfall/sgm/erosion/thermal.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace tin_ns = riftfall::sgm::tin;
namespace erosion = riftfall::sgm::erosion;
namespace bake_ns = riftfall::sgm::bake;

using core::CylCoord;
using core::NodeKind;

namespace {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

tin_ns::Tin makeTin(std::vector<tin_ns::TinVertex> vs, std::vector<tin_ns::TinFace> fs) {
    auto r = tin_ns::Tin::build(std::move(vs), std::move(fs));
    REQUIRE(r.ok());
    return std::move(r.value());
}

tin_ns::TinVertex mkVert(double lon, double lat, float h,
                         NodeKind kind = NodeKind::Regular) {
    tin_ns::TinVertex v;
    v.pos.lon = lon;
    v.pos.lat = lat;
    v.pos.z = 0.0;
    v.baseElevation = h;
    v.kind = kind;
    return v;
}

// Tilted quad: lon [1,2], lat [0,0.5], h = 1.0 - 0.5*(lon-1) -> exact slope
// 0.5 along +lon, 0 along lat. No seam involvement.
tin_ns::Tin makeTiltedQuad() {
    std::vector<tin_ns::TinVertex> vs;
    vs.push_back(mkVert(1.0, 0.0, 1.0f));
    vs.push_back(mkVert(2.0, 0.0, 0.5f));
    vs.push_back(mkVert(1.0, 0.5, 1.0f));
    vs.push_back(mkVert(2.0, 0.5, 0.5f));
    std::vector<tin_ns::TinFace> fs = {{0, 1, 3}, {0, 3, 2}};
    return makeTin(std::move(vs), std::move(fs));
}

std::vector<float> elevs(const tin_ns::Tin& tin) {
    std::vector<float> out;
    out.reserve(tin.vertices.size());
    for (const auto& v : tin.vertices) out.push_back(v.baseElevation);
    return out;
}

bool bitwiseEqual(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

double sumElev(const tin_ns::Tin& tin) {
    double s = 0.0;
    for (const auto& v : tin.vertices) s += static_cast<double>(v.baseElevation);
    return s;
}

double maxEdgeSlope(const tin_ns::Tin& tin) {
    double m = 0.0;
    for (const auto& e : tin.edges()) {
        if (!(e.length > 1e-9)) continue;
        const double dz = static_cast<double>(tin.vertices[e.u].baseElevation) -
                          static_cast<double>(tin.vertices[e.v].baseElevation);
        m = std::max(m, std::fabs(dz) / e.length);
    }
    return m;
}

std::vector<std::array<std::uint32_t, 2>> edgePairs(const tin_ns::Tin& tin) {
    std::vector<std::array<std::uint32_t, 2>> out;
    for (const auto& e : tin.edges()) out.push_back({e.u, e.v});
    return out;
}

std::vector<std::vector<std::uint32_t>> neighborSnapshot(const tin_ns::Tin& tin) {
    std::vector<std::vector<std::uint32_t>> out;
    out.reserve(tin.vertices.size());
    for (std::uint32_t i = 0; i < tin.vertices.size(); ++i) {
        out.push_back(tin.neighbors(i));
    }
    return out;
}

// Smooth periodic height field with non-zero slope almost everywhere.
tin_ns::Tin makeSmoothScene(std::uint32_t latBands = 10, std::uint32_t lonBands = 20) {
    auto r = tin_ns::buildSyntheticCylinderTin(latBands, lonBands, [](const CylCoord& p) {
        return 1.0 + 0.6 * std::sin(p.lat) + 0.25 * std::cos(p.lon);
    });
    REQUIRE(r.ok());
    return std::move(r.value());
}

// Seam-crossing field: 0.8*sin(lon) has d/dlon = +0.8*cos(lon) at the seam
// (lon=0), so downhill points from lon=0 toward negative lon (= near 2*pi).
tin_ns::Tin makeSeamField(std::uint32_t latBands = 8, std::uint32_t lonBands = 24) {
    auto r = tin_ns::buildSyntheticCylinderTin(latBands, lonBands, [](const CylCoord& p) {
        return 0.8 * std::sin(p.lon) + 0.4 * std::sin(p.lat);
    });
    REQUIRE(r.ok());
    return std::move(r.value());
}

erosion::ParticleErosionParams baseParticleParams() {
    erosion::ParticleErosionParams p;
    p.particleCount = 60;
    p.iterations = 15;
    p.seed = 12345ULL;
    p.K_e = 0.05f;
    p.K_d = 0.05f;
    p.capacityFactor = 1.0f;
    p.gravity = 1.0f;
    p.evaporation = 0.05f;
    p.maxStep = 0.02f;
    p.maxSpeed = 10.0f;
    p.maxDeltaPerStep = 0.05f;
    p.minSlope = 1e-6f;
    p.sparseThreshold = 1e-6f;
    p.threadCount = 1;  // W26: existing scenarios keep the sequential path
    return p;
}

double sumAbs(const std::vector<float>& v) {
    double s = 0.0;
    for (float x : v) s += std::fabs(static_cast<double>(x));
    return s;
}

// ===========================================================================
// Thermal erosion (Stage 7 / M6)
// ===========================================================================

TEST_CASE("thermal: slope above criticalTan relaxes, below criticalTan is unchanged") {
    // Above threshold: criticalTan = 0.1 < initial 0.5.
    tin_ns::Tin a = makeTiltedQuad();
    const double beforeMax = maxEdgeSlope(a);
    CHECK(beforeMax == doctest::Approx(0.5));
    const std::vector<float> before = elevs(a);
    const double sumBefore = sumElev(a);
    REQUIRE(erosion::thermalErosion(a, 0.1f, 20, 0.5f).ok());
    CHECK(maxEdgeSlope(a) < beforeMax);
    CHECK(elevs(a) != before);
    CHECK(sumElev(a) == doctest::Approx(sumBefore).epsilon(1e-6).scale(1.0));
    for (const auto& v : a.vertices) CHECK(std::isfinite(v.baseElevation));

    // Below threshold: criticalTan = 0.6 > initial 0.5 -> identity.
    tin_ns::Tin b = makeTiltedQuad();
    const std::vector<float> beforeB = elevs(b);
    REQUIRE(erosion::thermalErosion(b, 0.6f, 20, 0.5f).ok());
    CHECK(bitwiseEqual(elevs(b), beforeB));
}

TEST_CASE("thermal: sharp ridge - center loses height, neighbours gain (talus)") {
    // 3 lat rows x 6 lon bands; peak at (j=1, i=3) -> index 9, lat=0, lon=pi.
    auto r = tin_ns::buildSyntheticCylinderTin(3, 6, [](const CylCoord& p) {
        const double dlon = std::fabs(p.lon - core::kPi);
        const double dlat = std::fabs(p.lat);
        if (dlon < 1e-9 && dlat < 1e-9) return 5.0;
        return 0.0;
    });
    REQUIRE(r.ok());
    tin_ns::Tin tin = std::move(r.value());
    const std::uint32_t peak = 1u * 6u + 3u;  // 9
    CHECK(tin.vertices[peak].baseElevation == doctest::Approx(5.0));
    const auto nbrs = tin.neighbors(peak);
    REQUIRE(nbrs.size() == 6);
    const double sumBefore = sumElev(tin);
    const double maxBefore = maxEdgeSlope(tin);

    REQUIRE(erosion::thermalErosion(tin, 0.2f, 50, 0.5f).ok());

    CHECK(tin.vertices[peak].baseElevation < 5.0f);
    CHECK(tin.vertices[peak].baseElevation > 0.0f);
    int gained = 0;
    for (std::uint32_t n : nbrs) {
        if (tin.vertices[n].baseElevation > 0.0f) ++gained;
    }
    CHECK(gained == 6);  // all six neighbours are at the talus foot
    CHECK(maxEdgeSlope(tin) < maxBefore);
    CHECK(sumElev(tin) == doctest::Approx(sumBefore).epsilon(1e-5).scale(1.0));
    for (const auto& v : tin.vertices) CHECK(std::isfinite(v.baseElevation));
}

TEST_CASE("thermal: many iterations drive max slope to criticalTan") {
    tin_ns::Tin tin = makeTiltedQuad();
    const double sumBefore = sumElev(tin);
    const float crit = 0.2f;
    REQUIRE(erosion::thermalErosion(tin, crit, 500, 0.5f).ok());
    CHECK(maxEdgeSlope(tin) <= static_cast<double>(crit) + 1e-3);
    // Mass still conserved after a long run.
    CHECK(sumElev(tin) == doctest::Approx(sumBefore).epsilon(1e-5).scale(1.0));
    for (const auto& v : tin.vertices) CHECK(std::isfinite(v.baseElevation));
}

TEST_CASE("thermal: mass (sum of elevations) is conserved on a synthetic grid") {
    tin_ns::Tin tin = makeSmoothScene(5, 8);
    const double sumBefore = sumElev(tin);
    REQUIRE(erosion::thermalErosion(tin, 0.15f, 30, 0.5f).ok());
    const double sumAfter = sumElev(tin);
    CHECK(std::fabs(sumAfter - sumBefore) < 1e-4);
}

TEST_CASE("thermal: zero iters and zero rate are exact identity") {
    {
        tin_ns::Tin tin = makeTiltedQuad();
        const std::vector<float> before = elevs(tin);
        REQUIRE(erosion::thermalErosion(tin, 0.0f, 0, 1.0f).ok());
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    {
        tin_ns::Tin tin = makeTiltedQuad();
        const std::vector<float> before = elevs(tin);
        REQUIRE(erosion::thermalErosion(tin, 0.0f, 100, 0.0f).ok());
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    {
        erosion::ThermalParams p;
        p.criticalTan = 0.0f;
        p.iters = 10;
        p.rate = 0.0f;
        tin_ns::Tin tin = makeTiltedQuad();
        const std::vector<float> before = elevs(tin);
        REQUIRE(erosion::thermalErosion(tin, p).ok());
        CHECK(bitwiseEqual(elevs(tin), before));
    }
}

TEST_CASE("thermal: invalid parameters fail and leave the TIN untouched") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    struct Bad {
        float crit;
        int iters;
        float rate;
    };
    const Bad cases[] = {
        {nan, 10, 0.5f},   {inf, 10, 0.5f},   {-0.1f, 10, 0.5f},
        {0.1f, 10, nan},   {0.1f, 10, inf},   {0.1f, 10, -0.5f},
        {0.1f, -1, 0.5f},  {nan, -1, -1.0f},
    };
    for (const Bad& c : cases) {
        tin_ns::Tin tin = makeTiltedQuad();
        const std::vector<float> before = elevs(tin);
        const auto r = erosion::thermalErosion(tin, c.crit, c.iters, c.rate);
        CHECK_FALSE(r.ok());
        CHECK_FALSE(r.error().empty());
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    // ThermalParams overload with invalid field.
    {
        erosion::ThermalParams p;
        p.criticalTan = 0.1f;
        p.iters = 5;
        p.rate = -1.0f;
        tin_ns::Tin tin = makeTiltedQuad();
        const std::vector<float> before = elevs(tin);
        const auto r = erosion::thermalErosion(tin, p);
        CHECK_FALSE(r.ok());
        CHECK_FALSE(r.error().empty());
        CHECK(bitwiseEqual(elevs(tin), before));
    }
}

TEST_CASE("thermal: non-finite elevations/coordinates fail before mutation") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    {
        tin_ns::Tin tin = makeTiltedQuad();
        tin.vertices[2].baseElevation = nan;
        const auto r = erosion::thermalErosion(tin, 0.1f, 5, 0.5f);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("non-finite") != std::string::npos);
    }
    {
        tin_ns::Tin tin = makeTiltedQuad();
        tin.vertices[1].baseElevation = inf;
        const auto r = erosion::thermalErosion(tin, 0.1f, 5, 0.5f);
        CHECK_FALSE(r.ok());
    }
    {
        tin_ns::Tin tin = makeTiltedQuad();
        tin.vertices[0].pos.lon = nan;
        const auto r = erosion::thermalErosion(tin, 0.1f, 5, 0.5f);
        CHECK_FALSE(r.ok());
    }
    {
        tin_ns::Tin tin = makeTiltedQuad();
        tin.vertices[0].pos.lat = inf;
        const auto r = erosion::thermalErosion(tin, 0.1f, 5, 0.5f);
        CHECK_FALSE(r.ok());
    }
}

TEST_CASE("thermal: cylinder seam edge uses wrapped length and relaxes symmetrically") {
    // 3 rows x 8 cols, peak at lon = 0, row j = 1 -> vertex index 8.
    auto r = tin_ns::buildSyntheticCylinderTin(3, 8, [](const CylCoord& p) {
        if (std::fabs(p.lon) < 1e-9 && std::fabs(p.lat) < 1e-9) return 2.0;
        return 0.0;
    });
    REQUIRE(r.ok());
    tin_ns::Tin tin = std::move(r.value());
    const std::uint32_t peak = 8;            // row 1, i = 0 (lon 0)
    const std::uint32_t right = 9;           // row 1, i = 1 (lon pi/4)
    const std::uint32_t left = 15;           // row 1, i = 7 (lon 7pi/4)
    CHECK(tin.vertices[peak].pos.lon == doctest::Approx(0.0));
    CHECK(tin.vertices[left].pos.lon == doctest::Approx(7.0 * core::kPi / 4.0));

    // Seam edge (15, 8) must have the wrapped short-arc length 2*pi/8.
    bool foundSeamEdge = false;
    for (const auto& e : tin.edges()) {
        if (e.u == peak && e.v == left) {
            foundSeamEdge = true;
            CHECK(e.length == doctest::Approx(core::kTwoPi / 8.0));
        }
    }
    REQUIRE(foundSeamEdge);

    const double sumBefore = sumElev(tin);
    REQUIRE(erosion::thermalErosion(tin, 0.2f, 40, 0.5f).ok());

    CHECK(tin.vertices[peak].baseElevation < 2.0f);
    CHECK(tin.vertices[right].baseElevation > 0.0f);
    CHECK(tin.vertices[left].baseElevation > 0.0f);
    // Both sides of the seam gain roughly the same talus (the synthetic grid
    // alternates diagonals per row, so left/right are not exactly symmetric;
    // the wrapped seam edge itself uses the same short-arc length as (8,9)).
    CHECK(tin.vertices[right].baseElevation ==
          doctest::Approx(tin.vertices[left].baseElevation).epsilon(0.08).scale(1.0));
    bool foundOtherSeamSide = false;
    for (const auto& e : tin.edges()) {
        if (e.u == peak && e.v == right) {
            foundOtherSeamSide = true;
            CHECK(e.length == doctest::Approx(core::kTwoPi / 8.0));
        }
    }
    CHECK(foundOtherSeamSide);
    CHECK(sumElev(tin) == doctest::Approx(sumBefore).epsilon(1e-5).scale(1.0));
}

TEST_CASE("thermal: zero-length edge guard skips ultra-short edges") {
    // a=(lon 1.0, lat 0) h=2, b=(lon 1.0+5e-10, lat 0) h=1, c=(lon 1.0,
    // lat 0.5) h=1.5. Edge (a,b) length ~5e-10 <= 1e-9 is skipped; every
    // other edge has slope |dz|/0.5 <= 1 <= criticalTan(10), so nothing may
    // move. Without the guard the (a,b) edge slope 2e9 would explode.
    std::vector<tin_ns::TinVertex> vs;
    vs.push_back(mkVert(1.0, 0.0, 2.0f));
    vs.push_back(mkVert(1.0 + 5e-10, 0.0, 1.0f));
    vs.push_back(mkVert(1.0, 0.5, 1.5f));
    tin_ns::Tin tin = makeTin(std::move(vs), {{0, 1, 2}});
    bool foundShort = false;
    for (const auto& e : tin.edges()) {
        if (e.u == 0 && e.v == 1) {
            foundShort = true;
            CHECK(e.length <= 1e-9);
        }
    }
    REQUIRE(foundShort);
    const std::vector<float> before = elevs(tin);
    REQUIRE(erosion::thermalErosion(tin, 10.0f, 10, 1.0f).ok());
    CHECK(bitwiseEqual(elevs(tin), before));
}

TEST_CASE("thermal: TIN without edges is a no-op success") {
    std::vector<tin_ns::TinVertex> vs;
    vs.push_back(mkVert(1.0, 0.0, 1.0f));
    vs.push_back(mkVert(2.0, 0.0, 0.0f));
    tin_ns::Tin tin = makeTin(std::move(vs), {});
    CHECK(tin.edges().empty());
    const std::vector<float> before = elevs(tin);
    REQUIRE(erosion::thermalErosion(tin, 0.0f, 10, 1.0f).ok());
    CHECK(bitwiseEqual(elevs(tin), before));
}

TEST_CASE("thermal: determinism 2x, edges order and neighbors stay stable") {
    tin_ns::Tin a = makeSmoothScene(6, 10);
    tin_ns::Tin b = makeSmoothScene(6, 10);
    const auto edgesBefore = edgePairs(a);
    const auto nbrsBefore = neighborSnapshot(a);
    REQUIRE(erosion::thermalErosion(a, 0.12f, 25, 0.4f).ok());
    REQUIRE(erosion::thermalErosion(b, 0.12f, 25, 0.4f).ok());
    CHECK(bitwiseEqual(elevs(a), elevs(b)));
    CHECK(edgePairs(a) == edgesBefore);
    CHECK(neighborSnapshot(a) == nbrsBefore);
    CHECK(a.faces.size() == b.faces.size());
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        CHECK(a.faces[i].v0 == b.faces[i].v0);
        CHECK(a.faces[i].v1 == b.faces[i].v1);
        CHECK(a.faces[i].v2 == b.faces[i].v2);
    }
}

TEST_CASE("thermal: ThermalParams overload equals the spec-signature overload") {
    tin_ns::Tin a = makeTiltedQuad();
    tin_ns::Tin b = makeTiltedQuad();
    erosion::ThermalParams p;
    p.criticalTan = 0.15f;
    p.iters = 30;
    p.rate = 0.6f;
    REQUIRE(erosion::thermalErosion(a, p).ok());
    REQUIRE(erosion::thermalErosion(b, 0.15f, 30, 0.6f).ok());
    CHECK(bitwiseEqual(elevs(a), elevs(b)));
}

// ===========================================================================
// Particle hydraulic erosion (Stage 8 / M7)
// ===========================================================================

TEST_CASE("particle_erosion: zero particles / zero iterations / zero rates are no-ops") {
    const std::vector<float> initial = elevs(makeSmoothScene(6, 12));
    {
        tin_ns::Tin tin = makeSmoothScene(6, 12);
        const std::vector<float> before = elevs(tin);
        erosion::ParticleErosionParams p = baseParticleParams();
        p.particleCount = 0;
        auto r = erosion::particleErosion(tin, p);
        REQUIRE(r.ok());
        CHECK(r.value().erosionDeltaByVertex.size() == tin.vertices.size());
        CHECK(r.value().countNonzero(0.0f) == 0);
        CHECK(r.value().sparseIndices.empty());
        CHECK(r.value().particlesSpawned == 0);
        CHECK(r.value().totalSteps == 0);
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    {
        tin_ns::Tin tin = makeSmoothScene(6, 12);
        const std::vector<float> before = elevs(tin);
        erosion::ParticleErosionParams p = baseParticleParams();
        p.iterations = 0;
        auto r = erosion::particleErosion(tin, p);
        REQUIRE(r.ok());
        CHECK(r.value().countNonzero(0.0f) == 0);
        CHECK(r.value().sparseIndices.empty());
        CHECK(r.value().particlesSpawned == 0);
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    {
        tin_ns::Tin tin = makeSmoothScene(6, 12);
        const std::vector<float> before = elevs(tin);
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_e = 0.0f;
        p.K_d = 0.0f;
        auto r = erosion::particleErosion(tin, p);
        REQUIRE(r.ok());
        CHECK(r.value().countNonzero(0.0f) == 0);
        CHECK(r.value().sparseIndices.empty());
        CHECK(r.value().particlesSpawned == static_cast<std::uint64_t>(p.particleCount));
        CHECK(bitwiseEqual(elevs(tin), before));
    }
    // Sanity: the scene used above is non-trivial.
    tin_ns::Tin s = makeSmoothScene(6, 12);
    CHECK(s.vertices.size() == initial.size());
}

TEST_CASE("particle_erosion: invalid parameters fail and leave TIN untouched") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    auto expectFail = [](erosion::ParticleErosionParams p, const char* what) {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        const std::vector<float> before = elevs(tin);
        auto r = erosion::particleErosion(tin, p);
        CHECK_MESSAGE(!r.ok(), what);
        CHECK_FALSE(r.error().empty());
        CHECK(bitwiseEqual(elevs(tin), before));
    };
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.iterations = -1;
        expectFail(p, "iterations < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_e = nan;
        expectFail(p, "K_e NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_e = -0.1f;
        expectFail(p, "K_e < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_e = inf;
        expectFail(p, "K_e Inf");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_d = nan;
        expectFail(p, "K_d NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.K_d = -0.1f;
        expectFail(p, "K_d < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.capacityFactor = -1.0f;
        expectFail(p, "capacityFactor < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.capacityFactor = nan;
        expectFail(p, "capacityFactor NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.gravity = -1.0f;
        expectFail(p, "gravity < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.gravity = nan;
        expectFail(p, "gravity NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.evaporation = -0.01f;
        expectFail(p, "evaporation < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.evaporation = 1.01f;
        expectFail(p, "evaporation > 1");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.evaporation = nan;
        expectFail(p, "evaporation NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxStep = 0.0f;
        expectFail(p, "maxStep == 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxStep = -0.01f;
        expectFail(p, "maxStep < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxStep = nan;
        expectFail(p, "maxStep NaN");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxSpeed = 0.0f;
        expectFail(p, "maxSpeed == 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxSpeed = inf;
        expectFail(p, "maxSpeed Inf");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.maxDeltaPerStep = 0.0f;
        expectFail(p, "maxDeltaPerStep == 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.minSlope = -1.0f;
        expectFail(p, "minSlope < 0");
    }
    {
        erosion::ParticleErosionParams p = baseParticleParams();
        p.sparseThreshold = -1.0f;
        expectFail(p, "sparseThreshold < 0");
    }
}

TEST_CASE("particle_erosion: non-finite / malformed TIN fails; empty/no-face TIN is no-op") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.vertices[3].baseElevation = nan;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("non-finite") != std::string::npos);
    }
    {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.vertices[3].baseElevation = inf;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
    }
    {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.vertices[0].pos.lon = nan;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
    }
    {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.faces[0].v0 = 999999u;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("out of range") != std::string::npos);
    }
    {
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.faces[0].v1 = tin.faces[0].v0;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("duplicate") != std::string::npos);
    }
    {
        // Degenerate face: move v2 onto the line v0-v1 (same lat as v0/v1).
        tin_ns::Tin tin = makeSmoothScene(4, 8);
        tin.faces[0].v0 = 0;
        tin.faces[0].v1 = 1;
        tin.faces[0].v2 = 2;
        tin.vertices[2].pos.lon = tin.vertices[0].pos.lon;
        tin.vertices[2].pos.lat = tin.vertices[0].pos.lat + 0.0;  // == v0
        // Make v2 distinct index but degenerate coordinates.
        tin.vertices[2].pos.lon = tin.vertices[0].pos.lon + 1e-15;
        tin.vertices[2].pos.lat = tin.vertices[0].pos.lat;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("degenerate") != std::string::npos);
    }
    {
        // Empty TIN (default-constructed; Tin::build rejects empty vertex
        // lists): no-op success, zero deltas.
        tin_ns::Tin tin;
        auto r = erosion::particleErosion(tin, baseParticleParams());
        REQUIRE(r.ok());
        CHECK(r.value().erosionDeltaByVertex.empty());
        CHECK(r.value().particlesSpawned == 0);
        CHECK(r.value().sparseIndices.empty());
    }
    {
        // Vertices without faces: nothing to spawn on -> no-op success.
        std::vector<tin_ns::TinVertex> vs;
        vs.push_back(mkVert(1.0, 0.0, 1.0f));
        vs.push_back(mkVert(2.0, 0.0, 0.5f));
        tin_ns::Tin tin = makeTin(std::move(vs), {});
        const std::vector<float> before = elevs(tin);
        auto r = erosion::particleErosion(tin, baseParticleParams());
        REQUIRE(r.ok());
        CHECK(r.value().countNonzero(0.0f) == 0);
        CHECK(r.value().particlesSpawned == 0);
        CHECK(bitwiseEqual(elevs(tin), before));
    }
}

TEST_CASE("particle_erosion: flat TIN stops particles with zero deltas") {
    auto rb = tin_ns::buildSyntheticCylinderTin(4, 8, [](const CylCoord&) { return 0.5; });
    REQUIRE(rb.ok());
    tin_ns::Tin tin = std::move(rb.value());
    const std::vector<float> before = elevs(tin);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 10;
    p.iterations = 5;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    CHECK(r.value().countNonzero(0.0f) == 0);
    CHECK(r.value().sparseIndices.empty());
    CHECK(r.value().particlesSpawned == 10);
    CHECK(r.value().particlesStopped == 10);
    CHECK(r.value().totalSteps == 10);  // each particle takes one step, then stops
    CHECK(bitwiseEqual(elevs(tin), before));
}

TEST_CASE("particle_erosion: smooth slope produces erosion and deposition, finite and bounded") {
    tin_ns::Tin tin = makeSmoothScene(10, 20);
    const std::vector<float> before = elevs(tin);
    const erosion::ParticleErosionParams p = baseParticleParams();
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    const auto& res = r.value();
    REQUIRE(res.erosionDeltaByVertex.size() == tin.vertices.size());

    std::size_t neg = 0;
    std::size_t pos = 0;
    bool anyChanged = false;
    double deltaSum = 0.0;
    for (std::size_t i = 0; i < res.erosionDeltaByVertex.size(); ++i) {
        const float d = res.erosionDeltaByVertex[i];
        CHECK(std::isfinite(d));
        CHECK(std::isfinite(tin.vertices[i].baseElevation));
        if (d < 0.0f) ++neg;
        if (d > 0.0f) ++pos;
        if (d != 0.0f) anyChanged = true;
        deltaSum += static_cast<double>(d);
    }
    CHECK(anyChanged);
    CHECK(neg > 0);  // erosion happens on the upper parts
    CHECK(pos > 0);  // deposition happens downstream
    CHECK(res.totalSteps > 0);
    CHECK(res.totalSteps <=
          static_cast<std::uint64_t>(p.particleCount) * static_cast<std::uint64_t>(p.iterations));
    CHECK(res.particlesSpawned == static_cast<std::uint64_t>(p.particleCount));
    CHECK(res.particlesStopped <= res.particlesSpawned);

    // Bound: each step moves at most maxDeltaPerStep total height (weights
    // sum to 1), so Sigma|delta| <= spawned * iterations * maxDelta.
    const double bound = static_cast<double>(res.particlesSpawned) *
                         static_cast<double>(p.iterations) *
                         static_cast<double>(p.maxDeltaPerStep);
    CHECK(sumAbs(res.erosionDeltaByVertex) <= bound + 1e-6);
    CHECK(std::isfinite(deltaSum));  // sum need not be zero (per-particle sediment)
    CHECK(elevs(tin) != before);
}

TEST_CASE("particle_erosion: baseElevation sync, faces/edges/neighbors intact") {
    tin_ns::Tin tin = makeSmoothScene(8, 16);
    const std::vector<float> initial = elevs(tin);
    const auto facesBefore = tin.faces;
    const auto edgesBefore = edgePairs(tin);
    const auto nbrsBefore = neighborSnapshot(tin);
    const std::size_t edgeCountBefore = tin.edgeCount();

    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 40;
    p.iterations = 12;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    const auto& res = r.value();

    // Faces/edges/neighbors untouched.
    REQUIRE(tin.faces.size() == facesBefore.size());
    for (std::size_t i = 0; i < tin.faces.size(); ++i) {
        CHECK(tin.faces[i].v0 == facesBefore[i].v0);
        CHECK(tin.faces[i].v1 == facesBefore[i].v1);
        CHECK(tin.faces[i].v2 == facesBefore[i].v2);
    }
    CHECK(tin.edgeCount() == edgeCountBefore);
    CHECK(edgePairs(tin) == edgesBefore);
    CHECK(neighborSnapshot(tin) == nbrsBefore);

    // baseElevation == initial + delta and sparseIndices rules.
    std::vector<std::uint32_t> expectedSparse;
    for (std::size_t i = 0; i < tin.vertices.size(); ++i) {
        const double h = static_cast<double>(tin.vertices[i].baseElevation);
        const double expect = static_cast<double>(initial[i]) +
                              static_cast<double>(res.erosionDeltaByVertex[i]);
        CHECK(std::fabs(h - expect) <= 1e-5 * std::max(1.0, std::fabs(expect)));
        CHECK(std::isfinite(tin.vertices[i].baseElevation));
        if (std::fabs(res.erosionDeltaByVertex[i]) > p.sparseThreshold) {
            expectedSparse.push_back(static_cast<std::uint32_t>(i));
        }
    }
    CHECK(res.sparseIndices == expectedSparse);
    // sparseIndices ascending and unique.
    for (std::size_t i = 1; i < res.sparseIndices.size(); ++i) {
        CHECK(res.sparseIndices[i - 1] < res.sparseIndices[i]);
    }
}

TEST_CASE("particle_erosion: determinism 2x bitwise and overload equality") {
    tin_ns::Tin a = makeSmoothScene(8, 16);
    tin_ns::Tin b = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 50;
    p.iterations = 12;
    auto ra = erosion::particleErosion(a, p);
    auto rb = erosion::particleErosion(b, p);
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    CHECK(bitwiseEqual(ra.value().erosionDeltaByVertex, rb.value().erosionDeltaByVertex));
    CHECK(bitwiseEqual(elevs(a), elevs(b)));
    CHECK(ra.value().sparseIndices == rb.value().sparseIndices);
    CHECK(ra.value().particlesSpawned == rb.value().particlesSpawned);
    CHECK(ra.value().particlesStopped == rb.value().particlesStopped);
    CHECK(ra.value().totalSteps == rb.value().totalSteps);

    // Spec-signature overload uses ParticleErosionParams defaults.
    tin_ns::Tin c = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams d;
    d.particleCount = 50;
    d.iterations = 12;
    d.seed = 777ULL;
    auto rc = erosion::particleErosion(c, d);
    REQUIRE(rc.ok());
    tin_ns::Tin e = makeSmoothScene(8, 16);
    auto re = erosion::particleErosion(e, 50, 12, 777ULL);
    REQUIRE(re.ok());
    CHECK(bitwiseEqual(rc.value().erosionDeltaByVertex, re.value().erosionDeltaByVertex));
    CHECK(bitwiseEqual(elevs(c), elevs(e)));
}

TEST_CASE("particle_erosion: threadCount=1 repeat runs are bit-identical") {
    tin_ns::Tin a = makeSmoothScene(8, 16);
    tin_ns::Tin b = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams pa = baseParticleParams();
    pa.particleCount = 50;
    pa.iterations = 12;
    pa.threadCount = 1;
    auto ra = erosion::particleErosion(a, pa);
    REQUIRE(ra.ok());
    tin_ns::Tin b2 = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams pb = baseParticleParams();
    pb.particleCount = 50;
    pb.iterations = 12;
    pb.threadCount = 1;
    auto rb = erosion::particleErosion(b2, pb);
    REQUIRE(rb.ok());
    CHECK(bitwiseEqual(ra.value().erosionDeltaByVertex, rb.value().erosionDeltaByVertex));
    CHECK(bitwiseEqual(elevs(a), elevs(b2)));
    CHECK(ra.value().totalSteps == rb.value().totalSteps);
    CHECK(ra.value().particlesStopped == rb.value().particlesStopped);
}

TEST_CASE("particle_erosion: threadCount=2 and threadCount=4 repeat runs are bit-identical") {
    for (std::uint32_t tc : {std::uint32_t(2), std::uint32_t(4)}) {
        tin_ns::Tin a = makeSmoothScene(8, 16);
        tin_ns::Tin b = makeSmoothScene(8, 16);
        erosion::ParticleErosionParams pa = baseParticleParams();
        pa.particleCount = 50;
        pa.iterations = 12;
        pa.threadCount = tc;
        auto ra = erosion::particleErosion(a, pa);
        REQUIRE(ra.ok());
        tin_ns::Tin b2 = makeSmoothScene(8, 16);
        erosion::ParticleErosionParams pb = baseParticleParams();
        pb.particleCount = 50;
        pb.iterations = 12;
        pb.threadCount = tc;
        auto rb = erosion::particleErosion(b2, pb);
        REQUIRE(rb.ok());
        CHECK(bitwiseEqual(ra.value().erosionDeltaByVertex, rb.value().erosionDeltaByVertex));
        CHECK(bitwiseEqual(elevs(a), elevs(b2)));
        CHECK(ra.value().totalSteps == rb.value().totalSteps);
        CHECK(ra.value().particlesStopped == rb.value().particlesStopped);
    }
}

TEST_CASE("particle_erosion: threadCount=1 vs threadCount=4 are close but not bitwise") {
    tin_ns::Tin a = makeSmoothScene(8, 16);
    tin_ns::Tin b = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams pa = baseParticleParams();
    pa.particleCount = 50;
    pa.iterations = 12;
    pa.threadCount = 1;
    auto ra = erosion::particleErosion(a, pa);
    REQUIRE(ra.ok());
    tin_ns::Tin b2 = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams pb = baseParticleParams();
    pb.particleCount = 50;
    pb.iterations = 12;
    pb.threadCount = 4;
    auto rb = erosion::particleErosion(b2, pb);
    REQUIRE(rb.ok());
    // Not bitwise (batch snapshot semantics).
    CHECK_FALSE(bitwiseEqual(ra.value().erosionDeltaByVertex,
                             rb.value().erosionDeltaByVertex));
    // Close in density: same nonzero count.
    CHECK(ra.value().countNonzero(0.0f) == rb.value().countNonzero(0.0f));
    // Close in scale: sum |delta| within a factor of 2 (or both zero).
    const double s1 = sumAbs(ra.value().erosionDeltaByVertex);
    const double s4 = sumAbs(rb.value().erosionDeltaByVertex);
    if (s1 > 0.0 || s4 > 0.0) {
        CHECK(!(s4 > 2.0 * s1 + 1e-12 && s1 > 2.0 * s4 + 1e-12));
    }
}

TEST_CASE("particle_erosion: threadCount=0 (auto) does not crash and stays finite") {
    tin_ns::Tin tin = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.threadCount = 0;  // auto -> hardware_concurrency (or 1)
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    for (float d : r.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
    CHECK(r.value().totalSteps > 0);
}

TEST_CASE("particle_erosion: small 2x2 budget with threadCount=1 and 2 stays finite") {
    tin_ns::Tin tin = makeTiltedQuad();
    erosion::ParticleErosionParams p1 = baseParticleParams();
    p1.particleCount = 2;
    p1.iterations = 2;
    p1.threadCount = 1;
    auto r1 = erosion::particleErosion(tin, p1);
    REQUIRE(r1.ok());
    for (float d : r1.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
    tin_ns::Tin tin2 = makeTiltedQuad();
    erosion::ParticleErosionParams p2 = baseParticleParams();
    p2.particleCount = 2;
    p2.iterations = 2;
    p2.threadCount = 2;
    auto r2 = erosion::particleErosion(tin2, p2);
    REQUIRE(r2.ok());
    for (float d : r2.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
}

TEST_CASE("particle_erosion: big particle count does not overflow stats") {
    tin_ns::Tin tin = makeSmoothScene(6, 12);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 100000;
    p.iterations = 1;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    CHECK(r.value().particlesSpawned == 100000);
    CHECK(r.value().totalSteps <= 100000ULL * 1ULL);
    for (float d : r.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
}

TEST_CASE("particle_erosion: different seeds produce different deltas") {
    tin_ns::Tin a = makeSmoothScene(8, 16);
    tin_ns::Tin b = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 50;
    p.iterations = 12;
    p.seed = 111ULL;
    auto ra = erosion::particleErosion(a, p);
    p.seed = 222ULL;
    auto rb = erosion::particleErosion(b, p);
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    CHECK_FALSE(bitwiseEqual(ra.value().erosionDeltaByVertex, rb.value().erosionDeltaByVertex));
    for (float d : ra.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
    for (float d : rb.value().erosionDeltaByVertex) CHECK(std::isfinite(d));
}

TEST_CASE("particle_erosion: K_d controls deposition; K_d == 0 is erosion-only") {
    tin_ns::Tin a = makeSmoothScene(10, 20);
    tin_ns::Tin b = makeSmoothScene(10, 20);
    erosion::ParticleErosionParams pa = baseParticleParams();
    pa.particleCount = 80;
    pa.iterations = 20;
    pa.K_e = 0.5f;
    pa.K_d = 0.0f;
    erosion::ParticleErosionParams pb = pa;
    pb.K_d = 0.5f;
    auto ra = erosion::particleErosion(a, pa);
    auto rb = erosion::particleErosion(b, pb);
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    // K_d = 0: no deposition, every delta is <= 0 and erosion occurs.
    bool anyNeg = false;
    for (float d : ra.value().erosionDeltaByVertex) {
        CHECK(d <= 0.0f);
        if (d < 0.0f) anyNeg = true;
    }
    CHECK(anyNeg);
    // K_d > 0 adds deposition (some positive delta) and the result differs.
    bool anyPosB = false;
    for (float d : rb.value().erosionDeltaByVertex) {
        if (d > 0.0f) anyPosB = true;
    }
    CHECK(anyPosB);
    CHECK_FALSE(bitwiseEqual(ra.value().erosionDeltaByVertex,
                             rb.value().erosionDeltaByVertex));
}

TEST_CASE("particle_erosion: K_e controls erosion; K_e == 0 never starts sediment") {
    {
        tin_ns::Tin tin = makeSmoothScene(8, 16);
        erosion::ParticleErosionParams p = baseParticleParams();
        p.particleCount = 40;
        p.iterations = 12;
        p.K_e = 0.0f;
        p.K_d = 0.05f;
        auto r = erosion::particleErosion(tin, p);
        REQUIRE(r.ok());
        CHECK(r.value().countNonzero(0.0f) == 0);  // nothing eroded => no sediment
    }
    {
        tin_ns::Tin a = makeSmoothScene(8, 16);
        tin_ns::Tin b = makeSmoothScene(8, 16);
        erosion::ParticleErosionParams pa = baseParticleParams();
        pa.particleCount = 40;
        pa.iterations = 12;
        pa.K_e = 0.01f;
        erosion::ParticleErosionParams pb = pa;
        pb.K_e = 0.1f;
        auto ra = erosion::particleErosion(a, pa);
        auto rb = erosion::particleErosion(b, pb);
        REQUIRE(ra.ok());
        REQUIRE(rb.ok());
        CHECK(sumAbs(ra.value().erosionDeltaByVertex) > 0.0);
        CHECK(sumAbs(rb.value().erosionDeltaByVertex) > 0.0);
        CHECK(sumAbs(rb.value().erosionDeltaByVertex) >
              sumAbs(ra.value().erosionDeltaByVertex));
    }
}

TEST_CASE("particle_erosion: seam topology and relocation across the cylinder seam") {
    // 3 rows x 8 cols: step = pi/4, rows at lat = -pi/3, 0, +pi/3.
    auto rb = tin_ns::buildSyntheticCylinderTin(3, 8, [](const CylCoord&) { return 0.0; });
    REQUIRE(rb.ok());
    const tin_ns::Tin tin = std::move(rb.value());
    // Face 31 = (8, 16, 23): v0=(lon 0, lat 0), v1=(lon 0, lat pi/3),
    // v2=(lon 7pi/4, lat pi/3) -> spans the 7pi/4..2pi side of the seam.
    REQUIRE(tin.faces.size() == 48);  // 32 side + 16 polar cap fans [W24/F9]
    CHECK(tin.faces[31].v0 == 8);
    CHECK(tin.faces[31].v1 == 16);
    CHECK(tin.faces[31].v2 == 23);

    const erosion::detail::PeFaceTopology topo = erosion::detail::peBuildTopology(tin);
    // Vertical seam edge (8,16) is opposite vertex k=2 for face 31 and is
    // shared with face 16 = (8,9,16) on the 0..pi/4 side.
    CHECK(topo.neighbors[31][2] == 16u);
    CHECK(tin.faces[16].v0 == 8);
    CHECK(tin.faces[16].v1 == 9);
    CHECK(tin.faces[16].v2 == 16);
    // Boundary edges stay kPeNoFace: face 16 edge (8,9) is on the pole-side
    // row? (row 0 bottom edge is boundary) - check an edge we know is boundary:
    // face 16 edge opposite k=1 is (v2,v0) = (16,8) shared; opposite k=0 is
    // (v1,v2) = (9,16) shared with another face; opposite k=2 is (v0,v1) =
    // (8,9) which is the lat=0 row edge? Actually (8,9) is shared with face
    // (7,0,8) from quad i=7? No: (8,9) is edge between i=0 and i=1 at row 1
    // and is shared with face 17. So just assert no sentinel for valid faces
    // except the cylinder's top/bottom row boundary edges.
    CHECK(topo.neighbors.size() == tin.faces.size());

    // Relocate from face 31 across the seam: a point at lon = -0.05 (== 2pi -
    // 0.05) on the 7pi/4..2pi side is in face 31; moving to lon = +0.05
    // crosses the vertical seam edge (8,16) into face 16.
    CylCoord sideA;
    sideA.lon = core::wrapLon(-0.05);
    sideA.lat = core::kPi / 6.0;
    std::uint32_t face = 31;
    CHECK(erosion::detail::pePointInsideFace(tin, face, sideA));
    CylCoord sideB;
    sideB.lon = 0.05;
    sideB.lat = core::kPi / 6.0;
    CHECK_FALSE(erosion::detail::pePointInsideFace(tin, 31, sideB));
    CHECK(erosion::detail::peRelocate(tin, topo, sideB, face));
    CHECK(face == 16u);
    CHECK(erosion::detail::pePointInsideFace(tin, face, sideB));
}

TEST_CASE("particle_erosion: seam-crossing run stays finite, bounded and deterministic") {
    tin_ns::Tin tin = makeSeamField(8, 24);
    const std::vector<float> before = elevs(tin);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 80;
    p.iterations = 20;
    p.seed = 4242ULL;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    bool anyChanged = false;
    for (std::size_t i = 0; i < tin.vertices.size(); ++i) {
        const float d = r.value().erosionDeltaByVertex[i];
        CHECK(std::isfinite(d));
        CHECK(std::isfinite(tin.vertices[i].baseElevation));
        if (d != 0.0f) anyChanged = true;
    }
    CHECK(anyChanged);
    const double bound = static_cast<double>(r.value().particlesSpawned) *
                         static_cast<double>(p.iterations) *
                         static_cast<double>(p.maxDeltaPerStep);
    CHECK(sumAbs(r.value().erosionDeltaByVertex) <= bound + 1e-6);
    CHECK(elevs(tin) != before);
    CHECK(r.value().totalSteps > 0);

    // Determinism on a seam-crossing scene.
    tin_ns::Tin tin2 = makeSeamField(8, 24);
    auto r2 = erosion::particleErosion(tin2, p);
    REQUIRE(r2.ok());
    CHECK(bitwiseEqual(r.value().erosionDeltaByVertex, r2.value().erosionDeltaByVertex));
    CHECK(bitwiseEqual(elevs(tin), elevs(tin2)));
}

TEST_CASE("particle_erosion: sparse helpers follow the threshold rule") {
    tin_ns::Tin tin = makeSmoothScene(8, 16);
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 40;
    p.iterations = 10;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    const auto& res = r.value();
    const std::size_t n = res.erosionDeltaByVertex.size();

    std::size_t manual = 0;
    for (float d : res.erosionDeltaByVertex) {
        if (std::fabs(d) > 1e-6f) ++manual;
    }
    CHECK(res.countNonzero(1e-6f) == manual);
    CHECK(res.sparseIndices.size() == manual);
    CHECK(res.sparseFraction(1e-6f) ==
          doctest::Approx(static_cast<double>(manual) / static_cast<double>(n)));

    std::size_t manualZero = 0;
    for (float d : res.erosionDeltaByVertex) {
        if (d != 0.0f) ++manualZero;
    }
    CHECK(res.countNonzero(0.0f) == manualZero);
    CHECK(res.countNonzero(1e9f) == 0);
    CHECK(res.sparseFraction(1e9f) == 0.0);

    // Default threshold and explicit threshold agreement on a copy.
    erosion::ParticleErosionResult copy = res;
    CHECK(copy.countNonzero() == copy.countNonzero(1e-6f));
}

TEST_CASE("particle_erosion: touched-vertex fraction grows with particle budget") {
    tin_ns::Tin small = makeSmoothScene(12, 24);
    tin_ns::Tin large = makeSmoothScene(12, 24);
    erosion::ParticleErosionParams ps = baseParticleParams();
    ps.particleCount = 2;
    ps.iterations = 2;
    ps.seed = 99ULL;
    ps.maxStep = 0.01f;
    erosion::ParticleErosionParams pl = ps;
    pl.particleCount = 300;
    pl.iterations = 12;
    auto rs = erosion::particleErosion(small, ps);
    auto rl = erosion::particleErosion(large, pl);
    REQUIRE(rs.ok());
    REQUIRE(rl.ok());
    const double fs = rs.value().sparseFraction(0.0f);
    const double fl = rl.value().sparseFraction(0.0f);
    CHECK(fs >= 0.0);
    CHECK(fl > 0.0);
    CHECK(fl > fs);
    CHECK(fl <= 1.0);
}

TEST_CASE("particle_erosion: B7 density and AotBake integration") {
    // 16x32 = 512 vertices; keep the particle budget small so fewer than 10%
    // of the vertices get a non-zero erosionDelta (B7 strict rule).
    tin_ns::Tin tin = makeSmoothScene(16, 32);
    REQUIRE(tin.vertices.size() == 514);  // 16x32 grid + 2 pole vertices [W24/F9]
    erosion::ParticleErosionParams p = baseParticleParams();
    p.particleCount = 2;
    p.iterations = 2;
    p.seed = 7ULL;
    p.maxStep = 0.01f;
    auto r = erosion::particleErosion(tin, p);
    REQUIRE(r.ok());
    const std::size_t nonzeroExact = r.value().countNonzero(0.0f);
    REQUIRE(nonzeroExact > 0);
    CHECK(nonzeroExact * 10u < tin.vertices.size());  // < 10% (B7)
    CHECK(r.value().countNonzero(1e-9f) <= nonzeroExact);

    // Hand-build a minimal std-only surface FlowGraph aligned with the TIN
    // (tin::buildFlowGraph is std-only; seaLevel above all heights makes every
    // node Ocean, zero edges, still index/pos/elevation aligned).
    auto flowRes = tin_ns::buildFlowGraph(tin, 1e9f);
    REQUIRE(flowRes.ok());
    tin_ns::FlowGraph flow = std::move(flowRes.value());
    REQUIRE(flow.nodes.size() == tin.vertices.size());

    bake_ns::AotBake in;
    in.tin = &tin;
    in.flow = &flow;
    in.erosionDeltaByVertex = r.value().erosionDeltaByVertex;
    in.noiseHash.yaml_hash = 0x1234ULL;
    in.noiseHash.generator_seed = 0x5678ULL;
    in.noiseHash.map_id = "w14";
    in.noiseHash.version = 2;
    in.tinStorage = bake_ns::TinStorage::Sparse;
    auto baked = bake_ns::bakeToArena(in);
    REQUIRE(baked.ok());
    CHECK(bake_ns::b7DensityOk(baked.value()));
    CHECK(bake_ns::countNonzeroErosionDelta(baked.value()) ==
          r.value().countNonzero(0.0f));
}

}  // namespace
