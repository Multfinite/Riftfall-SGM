#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/climate/ocean.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace riftfall::sgm::climate;
using riftfall::sgm::climate::ocean::MeshOceanParams;

namespace {

CellGraph makeTwoCellGraph() {
    // Two cells on equator, sharing one edge. Deterministic tiny graph.
    CellGraph g;
    g.radius_m = kEarthRadiusM;
    g.area_m2 = {1.0e10, 1.0e10};
    g.center_lon_deg = { -10.0, 10.0 };
    g.center_lat_deg = { 0.0, 0.0 };
    g.edge_a = {0};
    g.edge_b = {1};
    g.edge_length_m = {haversineM(-10.0,0.0,10.0,0.0,g.radius_m)};
    g.edge_shared_m = {1.0e5};
    return g;
}

CellGraph makeRingGraph(int n) {
    // Small non-degenerate graph: two latitude bands forming a ring with cross links.
    // Ensures valence>=2 and non-collinear local geometry for fluxToVelocity.
    CellGraph g;
    g.radius_m = kEarthRadiusM;
    const int m = n; // per band
    const int N = 2*m;
    g.area_m2.assign(N, 1.0e10);
    g.center_lon_deg.assign(N, 0.0);
    g.center_lat_deg.assign(N, 0.0);
    for (int i = 0; i < m; ++i) {
        const double lon = -180.0 + 360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(m);
        g.center_lon_deg[static_cast<std::size_t>(i)] = lon;
        g.center_lat_deg[static_cast<std::size_t>(i)] = 20.0;
        g.center_lon_deg[static_cast<std::size_t>(m + i)] = lon;
        g.center_lat_deg[static_cast<std::size_t>(m + i)] = -20.0;
    }
    auto addEdge=[&](int a,int b){
        g.edge_a.push_back(a); g.edge_b.push_back(b);
        g.edge_length_m.push_back(haversineM(g.center_lon_deg[a],g.center_lat_deg[a],g.center_lon_deg[b],g.center_lat_deg[b],g.radius_m));
        g.edge_shared_m.push_back(1.0e5);
    };
    for (int i = 0; i < m; ++i) {
        addEdge(i, (i+1)%m);                 // upper ring
        addEdge(m+i, m + ((i+1)%m));         // lower ring
        addEdge(i, m+i);                     // cross
        addEdge(i, m + ((i+1)%m));           // diagonal for non-collinearity
    }
    return g;
}

} // namespace

TEST_CASE("ocean: densityWater golden") {
    CHECK(ocean::densityWater(20.0, 35.0) == doctest::Approx(1020.9));
    CHECK(ocean::densityWater(0.0, 35.0) == doctest::Approx(1025.0));
}

TEST_CASE("ocean: windStress golden") {
    const auto s = ocean::windStress(10.0, 0.0);
    CHECK(s.u == doctest::Approx(0.156));
    CHECK(s.v == doctest::Approx(0.0));
}

TEST_CASE("ocean: salinityFromForcing golden") {
    CHECK(ocean::salinityFromForcing(35.0, 1000.0) == doctest::Approx(35.34146341463415));
}

TEST_CASE("ocean: classifyCurrentKind") {
    CHECK(ocean::classifyCurrentKind(0.1, 1.0, true) == ocean::CURRENT_KIND_WARM);
    CHECK(ocean::classifyCurrentKind(0.01, 1.0, true) == ocean::CURRENT_KIND_NONE);
    CHECK(ocean::classifyCurrentKind(0.1, -1.0, true) == ocean::CURRENT_KIND_COLD);
    CHECK(ocean::classifyCurrentKind(0.1, 0.0, true) == ocean::CURRENT_KIND_MIXED);
    CHECK(ocean::classifyCurrentKind(0.1, 1.0, false) == ocean::CURRENT_KIND_NONE);
}

TEST_CASE("ocean: errors") {
    CHECK_THROWS_AS(ocean::densityWater(std::numeric_limits<double>::quiet_NaN(), 35.0), std::invalid_argument);
    CHECK_THROWS_AS(ocean::salinityFromForcing(0.0, 0.0), std::invalid_argument);
    CellGraph g = makeTwoCellGraph();
    std::vector<double> u(2, 0.0), v(2, 0.0), t(2, 20.0);
    std::vector<std::uint8_t> w(2, 1);
    MeshOceanParams p; p.steps = 0;
    CHECK_THROWS_AS(ocean::oceanCirculationCells(g,u,v,t,w,nullptr,nullptr,p), std::invalid_argument);
}

TEST_CASE("ocean mesh: small graph projection/phi finite and zero speed on land") {
    CellGraph g = makeRingGraph(8);
    const std::size_t n = static_cast<std::size_t>(g.nCells());
    std::vector<double> u(n, 5.0), v(n, 0.0), t(n, 20.0);
    std::vector<std::uint8_t> water(n, 1);
    water[0] = 0; water[1] = 0; // some land
    MeshOceanParams p; p.steps = 2; p.solverMaxIter = 500; p.solverTol = 1e-9;
    auto r = ocean::oceanCirculationCells(g, u, v, t, water, nullptr, nullptr, p);
    REQUIRE(r.u.size() == n);
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(std::isfinite(r.u[i]));
        CHECK(std::isfinite(r.v[i]));
        CHECK(std::isfinite(r.t_ocean[i]));
        CHECK(std::isfinite(r.phi[i]));
        if (!water[i]) {
            CHECK(r.u[i] == doctest::Approx(0.0));
            CHECK(r.v[i] == doctest::Approx(0.0));
            CHECK(r.current_kind[i] == ocean::CURRENT_KIND_NONE);
        }
    }
    // divergence of projected wind flux should be small on water component
    auto divAfter = divergence(g, r.flux);
    for (std::size_t i = 0; i < n; ++i) {
        if (water[i]) CHECK(std::abs(divAfter[i]) < 1e-6);
    }
}

TEST_CASE("ocean mesh: determinism") {
    CellGraph g = makeRingGraph(10);
    const std::size_t n = static_cast<std::size_t>(g.nCells());
    std::vector<double> u(n, 3.0), v(n, -1.0), t(n, 15.0);
    for (std::size_t i = 0; i < n; ++i) t[i] += 0.1 * static_cast<double>(i);
    std::vector<std::uint8_t> water(n, 1);
    MeshOceanParams p; p.steps = 3; p.solverMaxIter = 500;
    auto a = ocean::oceanCirculationCells(g, u, v, t, water, nullptr, nullptr, p);
    auto b = ocean::oceanCirculationCells(g, u, v, t, water, nullptr, nullptr, p);
    REQUIRE(a.u.size() == b.u.size());
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(a.u[i] == doctest::Approx(b.u[i]));
        CHECK(a.v[i] == doctest::Approx(b.v[i]));
        CHECK(a.t_ocean[i] == doctest::Approx(b.t_ocean[i]));
        CHECK(a.phi[i] == doctest::Approx(b.phi[i]));
        CHECK(a.current_kind[i] == b.current_kind[i]);
    }
}

