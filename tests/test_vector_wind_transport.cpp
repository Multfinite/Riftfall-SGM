#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/domain_wind.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace riftfall::sgm::vector_regions;

namespace {

DomainGraph makeSyntheticGraph() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    // domains
    std::vector<int> nbrs0 = {1, 2};
    std::vector<int> nbrs1 = {0, 3};
    std::vector<int> nbrs2 = {0, 3};
    std::vector<int> nbrs3 = {1, 2};
    std::vector<std::vector<int>> nbrs = {nbrs0, nbrs1, nbrs2, nbrs3};
    for (int i = 0; i < 4; ++i) {
        Domain d;
        d.id = i;
        d.centroid_lon = static_cast<double>(i * 10 - 15);
        d.centroid_lat = static_cast<double>((i % 2) * 20 - 10);
        d.area_m2 = 1.0e6;
        d.neighbors = nbrs[i];
        std::sort(d.neighbors.begin(), d.neighbors.end());
        d.elevation_min_m = 1000.0;
        d.elevation_max_m = 2000.0;
        d.elevation_mean_m = 1500.0;
        d.landform_class = 2;
        d.is_water = false;
        g.domains.push_back(d);
    }
    std::vector<std::pair<int,int>> pairs = {{0,1},{0,2},{1,3},{2,3}};
    for (auto& p : pairs) {
        BoundaryEdge e;
        e.a = p.first;
        e.b = p.second;
        e.length_m = 1.0e5;
        e.shared_length_m = 1.0e4;
        e.kind = "internal";
        g.edges.push_back(e);
    }
    // enrich normals? not needed for wind
    return g;
}

DomainGraph makeTerrainGraph() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    std::vector<int> nbrs0 = {1, 2};
    std::vector<int> nbrs1 = {0, 3};
    std::vector<int> nbrs2 = {0, 3};
    std::vector<int> nbrs3 = {1, 2};
    std::vector<std::vector<int>> nbrs = {nbrs0, nbrs1, nbrs2, nbrs3};
    std::vector<double> hs = {0.0, 1000.0, 2000.0, 3000.0};
    for (int i = 0; i < 4; ++i) {
        Domain d;
        d.id = i;
        d.centroid_lon = static_cast<double>(i * 10 - 15);
        d.centroid_lat = static_cast<double>((i % 2) * 20 - 10);
        d.area_m2 = 1.0e6;
        d.neighbors = nbrs[i];
        std::sort(d.neighbors.begin(), d.neighbors.end());
        d.elevation_min_m = hs[i];
        d.elevation_max_m = hs[i] + 500.0;
        d.elevation_mean_m = hs[i] + 250.0;
        d.landform_class = 1;
        d.is_water = false;
        g.domains.push_back(d);
    }
    std::vector<std::pair<int,int>> pairs = {{0,1},{0,2},{1,3},{2,3}};
    for (auto& p : pairs) {
        BoundaryEdge e;
        e.a = p.first;
        e.b = p.second;
        e.length_m = 1.0e5;
        e.shared_length_m = 1.0e4;
        e.kind = "internal";
        g.edges.push_back(e);
    }
    return g;
}

} // namespace

TEST_CASE("vector wind: divergence after projection") {
    DomainGraph g = makeSyntheticGraph();
    WindDomainsOptions opts;
    opts.terrain_influence = false;
    WindDomainsResult res = thermalWindDomains(g, opts);
    std::vector<double> div = windDivergence(g, res.flux);
    for (double d : div) CHECK(std::isfinite(d));
    double mx = 0.0;
    for (double d : div) mx = std::max(mx, std::fabs(d));
    CHECK(mx < 1e-7);
    // golden divergenceFinalMax
    CHECK(res.divergenceFinalMax == doctest::Approx(2.1827872842550278e-17).epsilon(1e-6));
}

TEST_CASE("vector wind: terrain drag reduces speed") {
    DomainGraph g = makeTerrainGraph();
    std::vector<double> t = {5.0, 4.0, 3.0, 2.0};
    WindDomainsOptions opts0;
    opts0.t_sfc = t;
    opts0.height_m = std::nullopt;
    opts0.terrain_influence = false;
    WindDomainsResult res0 = thermalWindDomains(g, opts0);

    std::vector<double> heights(4);
    for (int i = 0; i < 4; ++i) heights[i] = (i==0?0.0:(i==1?1000.0:(i==2?2000.0:3000.0))) + 2000.0 + 250.0; // not exact but fine
    // better: use domain elevation + 2000
    heights.clear();
    for (int i = 0; i < 4; ++i) {
        double em = (i==0?0.0:(i==1?1000.0:(i==2?2000.0:3000.0))) + 250.0;
        heights.push_back(em + 2000.0);
    }
    WindDomainsOptions opts1;
    opts1.t_sfc = t;
    opts1.height_m = heights;
    opts1.terrain_influence = true;
    WindDomainsResult res1 = thermalWindDomains(g, opts1);

    double s0 = 0.0, s1 = 0.0;
    for (int i = 0; i < 4; ++i) { s0 += std::hypot(res0.u[i], res0.v[i]); s1 += std::hypot(res1.u[i], res1.v[i]); }
    s0 /= 4.0; s1 /= 4.0;
    CHECK(s1 < s0);
    CHECK(res1.dragMean > 0.0);
    CHECK(res1.dragMean < 1.0);
    CHECK(res1.blockedFraction >= 0.0);
    CHECK(res1.blockedFraction <= 1.0);
    CHECK(res1.maxDragFraction >= 0.0);
    CHECK(res1.maxDragFraction <= 1.0);
}

TEST_CASE("vector wind: blocked fractions range") {
    DomainGraph g = makeSyntheticGraph();
    std::vector<double> t = {5.0, 4.0, 3.0, 2.0};
    std::vector<double> heights(4, 3000.0);
    WindDomainsOptions opts;
    opts.t_sfc = t;
    opts.height_m = heights;
    opts.terrain_influence = true;
    WindDomainsResult res = thermalWindDomains(g, opts);
    CHECK(res.blockedFraction >= 0.0);
    CHECK(res.blockedFraction <= 1.0);
    CHECK(res.maxDragFraction >= 0.0);
    CHECK(res.maxDragFraction <= 1.0);
    CHECK(res.dragMean >= 0.0);
    // golden
    CHECK(res.blockedFraction == doctest::Approx(0.8106581815453736).epsilon(1e-6));
}

TEST_CASE("vector wind: finite uv") {
    DomainGraph g = makeSyntheticGraph();
    WindDomainsOptions opts;
    // defaults: t_sfc none -> proxy; terrain false? default true but height none -> no terrain
    WindDomainsResult res = windTransport(g, opts);
    for (double x : res.u) CHECK(std::isfinite(x));
    for (double x : res.v) CHECK(std::isfinite(x));
    for (double x : res.flux) CHECK(std::isfinite(x));
    for (double x : res.phi) CHECK(std::isfinite(x));
}

TEST_CASE("vector wind: determinism") {
    DomainGraph g1 = makeSyntheticGraph();
    DomainGraph g2 = makeSyntheticGraph();
    WindDomainsOptions opts;
    opts.terrain_influence = true;
    opts.height_m = std::vector<double>(4, 3000.0);
    opts.t_sfc = std::vector<double>{5.0,4.0,3.0,2.0};
    WindDomainsResult r1 = thermalWindDomains(g1, opts);
    WindDomainsResult r2 = thermalWindDomains(g2, opts);
    CHECK(r1.u == r2.u);
    CHECK(r1.v == r2.v);
    CHECK(r1.flux == r2.flux);
}

TEST_CASE("vector wind: monthly shape") {
    DomainGraph g = makeSyntheticGraph();
    int n = g.n_domains();
    std::vector<std::vector<double>> t_month(12, std::vector<double>(n));
    for (int m = 0; m < 12; ++m)
        for (int i = 0; i < n; ++i)
            t_month[m][i] = (double)i; // linspace-ish
    // use linspace 0..10
    for (int m = 0; m < 12; ++m)
        for (int i = 0; i < n; ++i)
            t_month[m][i] = 0.0 + (10.0 - 0.0) * (double)i / (double)(n-1);

    WindDomainsOptions opts;
    opts.t_month = t_month;
    opts.terrain_influence = true;
    opts.height_m = std::vector<double>(4, 3000.0);
    WindDomainsResult res = thermalWindDomains(g, opts);
    CHECK(res.u_month.size() == 12);
    CHECK(res.u_month[0].size() == (std::size_t)n);
    CHECK(res.v_month.size() == 12);
    CHECK(res.phi_month.size() == 12);
    CHECK(res.flux_month.size() == 12);
    CHECK(res.flux_month[0].size() == g.n_edges());
    CHECK(res.wind_kind_month.size() == 12);
    CHECK(res.terrainDragMean_month.size() == 12);
    for (int m = 0; m < 12; ++m) {
        for (double x : res.u_month[m]) CHECK(std::isfinite(x));
    }
    // determinism
    WindDomainsResult res2 = thermalWindDomains(g, opts);
    CHECK(res.u_month == res2.u_month);
    CHECK(res.flux_month == res2.flux_month);
    // golden monthly first
    CHECK(res.u_month[0][0] == doctest::Approx(-4.28888646).epsilon(1e-6));
}

TEST_CASE("vector wind: aliases") {
    DomainGraph g = makeSyntheticGraph();
    WindDomainsResult a = windTransport(g);
    WindDomainsResult b = runWind(g);
    CHECK(a.u == b.u);
}

TEST_CASE("vector wind: errors") {
    DomainGraph g = makeSyntheticGraph();
    WindDomainsOptions opts;
    opts.t_sfc = std::vector<double>{1.0, 2.0}; // wrong size
    CHECK_THROWS_AS(thermalWindDomains(g, opts), std::invalid_argument);

    WindDomainsOptions opts2;
    std::vector<double> bad = {1.0, std::numeric_limits<double>::quiet_NaN(), 3.0, 4.0};
    opts2.t_sfc = bad;
    CHECK_THROWS_AS(thermalWindDomains(g, opts2), std::invalid_argument);

    WindDomainsOptions opts3;
    opts3.lat_deg = std::vector<double>{1.0, 2.0}; // wrong size
    CHECK_THROWS_AS(thermalWindDomains(g, opts3), std::invalid_argument);
}

TEST_CASE("vector wind: golden synthetic single") {
    DomainGraph g = makeSyntheticGraph();
    std::vector<double> t = {5.0, 4.0, 3.0, 2.0};
    std::vector<double> heights(4, 3000.0);
    WindDomainsOptions opts;
    opts.t_sfc = t;
    opts.height_m = heights;
    opts.terrain_influence = true;
    WindDomainsResult res = thermalWindDomains(g, opts);
    CHECK(res.u[0] == doctest::Approx(4.28888646).epsilon(1e-6));
    CHECK(res.u[1] == doctest::Approx(-4.42328576).epsilon(1e-6));
    CHECK(res.v[0] == doctest::Approx(-7.20810945).epsilon(1e-6));
    CHECK(res.phi[0] == doctest::Approx(-363396.65815376).epsilon(1e-5));
    CHECK(res.flux[0] == doctest::Approx(-45074.7812455).epsilon(1e-3));
    CHECK(res.speed[0] == doctest::Approx(8.38757348).epsilon(1e-6));
    CHECK(res.blockedFraction == doctest::Approx(0.8106581815453736).epsilon(1e-6));
    CHECK(res.divergenceFinalMax == doctest::Approx(3.6379788070917126e-17).epsilon(1e-6));
    CHECK(res.temperatureSource == "provided");
    CHECK(res.heightSource == "provided");
    CHECK(res.solver_iterations == 2);
    CHECK(res.solver_converged == true);
}