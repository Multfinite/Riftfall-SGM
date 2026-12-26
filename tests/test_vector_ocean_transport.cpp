#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/vector_regions/domain_ocean.hpp"

#include <cmath>
#include <vector>
#include <cstdint>
#include <algorithm>

using namespace riftfall::sgm::vector_regions;

static DomainGraph make_synthetic_graph() {
    // Matches Python _synthetic_graph() in test_vector_ocean_transport.py
    DomainGraph g;
    g.radius_m = 6'371'000.0;
    g.strategy = "test";
    const int nbrs[4][2] = {{1,2},{0,3},{0,3},{1,2}};
    const int nn[4] = {2,2,2,2};
    const char* kinds[4] = {"ocean","ocean","lake","land"};
    for (int i = 0; i < 4; ++i) {
        Domain d;
        d.id = i;
        d.centroid_lon = static_cast<double>(i * 10 - 15);
        d.centroid_lat = static_cast<double>((i % 2) * 20 - 10);
        d.area_m2 = 1.0e6;
        d.neighbors = std::vector<int>(nbrs[i], nbrs[i] + nn[i]);
        d.elevation_min_m = 0.0;
        d.elevation_max_m = 100.0;
        d.elevation_mean_m = 50.0;
        d.kind = kinds[i];
        d.is_water = (d.kind == "ocean" || d.kind == "lake");
        // representative_xyz not required by solver
        g.domains.push_back(d);
    }
    struct E { int a; int b; };
    E es[4] = {{0,1},{0,2},{1,3},{2,3}};
    for (auto &e : es) {
        BoundaryEdge be;
        be.a = e.a; be.b = e.b;
        be.length_m = 1.0e5;
        be.shared_length_m = 1.0e4;
        be.kind = "internal";
        // normal azimuth not needed
        g.edges.push_back(be);
    }
    // neighbors should be symmetric/complete (they are)
    return g;
}

static DomainGraph make_two_ocean_graph() {
    DomainGraph g;
    g.radius_m = 6'371'000.0;
    g.strategy = "test";
    for (int i = 0; i < 2; ++i) {
        Domain d;
        d.id = i;
        d.centroid_lon = static_cast<double>(i * 10);
        d.centroid_lat = (i == 0) ? 0.0 : 10.0;
        d.area_m2 = 1.0e6;
        d.neighbors = {1 - i};
        d.elevation_mean_m = 0.0;
        d.kind = "ocean";
        d.is_water = true;
        g.domains.push_back(d);
    }
    BoundaryEdge be;
    be.a = 0; be.b = 1; be.length_m = 1.0e5; be.shared_length_m = 1.0e4; be.kind = "internal";
    g.edges.push_back(be);
    return g;
}

static DomainGraph make_ring_graph(int nTotal, int nOcean) {
    // Simple deterministic ring: first nOcean are ocean, rest land.
    DomainGraph g;
    g.radius_m = 6'371'000.0;
    g.strategy = "test";
    for (int i = 0; i < nTotal; ++i) {
        Domain d;
        d.id = i;
        const double ang = 2.0 * 3.141592653589793 * static_cast<double>(i) / static_cast<double>(nTotal);
        d.centroid_lon = (static_cast<double>(i) / nTotal) * 360.0 - 180.0;
        d.centroid_lat = 30.0 * std::sin(ang);
        d.area_m2 = 1.0e10;
        d.neighbors = {(i + nTotal - 1) % nTotal, (i + 1) % nTotal};
        d.elevation_mean_m = (i < nOcean) ? -100.0 : 100.0;
        d.kind = (i < nOcean) ? "ocean" : "land";
        d.is_water = (i < nOcean);
        g.domains.push_back(d);
    }
    for (int i = 0; i < nTotal; ++i) {
        int a = i;
        int b = (i + 1) % nTotal;
        if (a > b) std::swap(a, b);
        BoundaryEdge be;
        be.a = a; be.b = b;
        be.length_m = 1.0e5;
        be.shared_length_m = 1.0e4;
        be.kind = "internal";
        g.edges.push_back(be);
    }
    // fix neighbors uniqueness/order
    for (auto &d : g.domains) { std::sort(d.neighbors.begin(), d.neighbors.end()); d.neighbors.erase(std::unique(d.neighbors.begin(), d.neighbors.end()), d.neighbors.end()); }
    // dedupe edges
    std::sort(g.edges.begin(), g.edges.end(), [](auto &x, auto &y){ if(x.a!=y.a) return x.a<y.a; return x.b<y.b; });
    g.edges.erase(std::unique(g.edges.begin(), g.edges.end(), [](auto &x, auto &y){return x.a==y.a && x.b==y.b;}), g.edges.end());
    return g;
}

static bool approx(double a, double b, double tol=1e-6) { return std::abs(a-b) <= tol; }

TEST_CASE("flux divergence conservation (synthetic)") {
    auto g = make_synthetic_graph();
    const size_t n = g.domains.size();
    OceanDomainsOptions opt;
    std::vector<double> u(n, 0.0), v(n, 0.0), t(n, 10.0);
    opt.u_wind = &u; opt.v_wind = &v; opt.t_sfc = &t;
    auto res = oceanCirculationDomains(g, opt);
    CHECK(res.flux.size() == g.edges.size());
    auto div = oceanDivergence(g, res.flux);
    double maxabs = 0.0; for (double x : div) { CHECK(std::isfinite(x)); maxabs = std::max(maxabs, std::abs(x)); }
    CHECK(maxabs < 1e-6);
    double fr = fluxResidualSum(g, res.flux);
    CHECK(std::abs(fr) < 1e-6);
    CHECK(std::isfinite(res.diagnostics.flux_residual));
}

TEST_CASE("helmholtz divergence") {
    auto g = make_ring_graph(8, 5);
    const size_t n = g.domains.size();
    OceanDomainsOptions opt;
    std::vector<double> u(n, 0.0), v(n, 0.0), t(n, 0.0);
    for (size_t i=0;i<n;++i){ u[i] = -3.0 + 6.0*i/(n-1); v[i] = -2.0 + 4.0*i/(n-1); t[i] = 20.0*std::cos(g.domains[i].centroid_lat * 3.141592653589793/180.0); }
    opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t;
    auto res = oceanCirculationDomains(g, opt);
    auto div = oceanDivergence(g, res.flux);
    double maxabs=0.0; for(double x:div){ CHECK(std::isfinite(x)); maxabs=std::max(maxabs,std::abs(x)); }
    CHECK(maxabs < 1e-5);
}

TEST_CASE("uv finite speed limit") {
    auto g = make_ring_graph(8, 5);
    const size_t n=g.domains.size();
    OceanDomainsOptions opt;
    std::vector<double> u(n,5.0), v(n,2.0), t(n,15.0);
    opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t;
    auto res = oceanCirculationDomains(g,opt);
    for(double x:res.u) CHECK(std::isfinite(x));
    for(double x:res.v) CHECK(std::isfinite(x));
    double mx=0.0; for(double s:res.speed) mx=std::max(mx,s);
    CHECK(mx <= 100.0);
}

TEST_CASE("sst salinity ranges") {
    auto g = make_ring_graph(10, 6);
    const size_t n=g.domains.size();
    OceanDomainsOptions opt;
    std::vector<double> u(n,4.0), v(n,0.0), t(n,0.0);
    for(size_t i=0;i<n;++i) t[i] = 25.0*std::cos(g.domains[i].centroid_lat * 3.141592653589793/180.0);
    opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t;
    opt.e_minus_p_kgm2 = 1.0;
    auto res = oceanCirculationDomains(g,opt);
    for(double x:res.t_ocean){ CHECK(std::isfinite(x)); CHECK(x > -5.0); CHECK(x < 40.0); }
    for(double x:res.salinity_ppt){ CHECK(std::isfinite(x)); CHECK(x > 0.0); CHECK(x < 60.0); }
    CHECK(res.current_kind.size() == n);
}

TEST_CASE("ocean mask excludes land inland") {
    auto g = make_synthetic_graph();
    const size_t n=g.domains.size();
    OceanDomainsOptions opt;
    std::vector<double> u(n,0.0), v(n,0.0), t(n,10.0);
    std::vector<std::uint8_t> isw(n,1); // try to force all water
    opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t; opt.is_water=&isw;
    auto res = oceanCirculationDomains(g,opt);
    REQUIRE(res.water_mask.size()==n);
    CHECK(res.water_mask[0] == 1);
    CHECK(res.water_mask[1] == 1);
    CHECK(res.water_mask[2] == 0); // land
    CHECK(res.water_mask[3] == 0); // land
    CHECK(res.u[2] == 0.0);
    CHECK(res.u[3] == 0.0);
    CHECK(res.v[2] == 0.0);
    CHECK(res.v[3] == 0.0);
}

TEST_CASE("determinism") {
    auto g1 = make_ring_graph(8,5);
    auto g2 = make_ring_graph(8,5);
    const size_t n=g1.domains.size();
    std::vector<double> u(n,3.0), v(n,1.0), t(n,12.0);
    OceanDomainsOptions opt; opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t;
    auto r1 = oceanCirculationDomains(g1,opt);
    auto r2 = oceanCirculationDomains(g2,opt);
    CHECK(r1.u == r2.u);
    CHECK(r1.v == r2.v);
    CHECK(r1.flux == r2.flux);
    CHECK(r1.t_ocean == r2.t_ocean);
}

TEST_CASE("monthly shape") {
    auto g = make_ring_graph(6,4);
    const size_t n=g.domains.size();
    std::vector<double> t_month(12*n, 0.0);
    for(int m=0;m<12;++m) for(size_t i=0;i<n;++i) t_month[m*n+i] = 5.0 + (20.0-5.0)*static_cast<double>(i)/static_cast<double>(n-1);
    OceanDomainsOptions opt; opt.t_month=&t_month;
    auto res = oceanCirculationDomains(g,opt);
    CHECK(res.has_monthly);
    CHECK(res.u_month.size() == 12*n);
    CHECK(res.v_month.size() == 12*n);
    CHECK(res.u_wind_month.size() == 12*n);
    CHECK(res.v_wind_month.size() == 12*n);
    CHECK(res.u_th_month.size() == 12*n);
    CHECK(res.v_th_month.size() == 12*n);
    CHECK(res.t_ocean_month.size() == 12*n);
    CHECK(res.sst_month.size() == 12*n);
    CHECK(res.t_anomaly_month.size() == 12*n);
    CHECK(res.salinity_ppt_month.size() == 12*n);
    CHECK(res.current_kind_month.size() == 12*n);
    CHECK(res.flux_month.size() == 12*g.edges.size());
    CHECK(res.flux_th_month.size() == 12*g.edges.size());
    CHECK(res.flux_total_month.size() == 12*g.edges.size());
    CHECK(res.phi_month.size() == 12*n);
    for(double x:res.u_month) CHECK(std::isfinite(x));
    for(double x:res.flux_month) CHECK(std::isfinite(x));
    auto res2 = oceanCirculationDomains(g,opt);
    CHECK(res.u_month == res2.u_month);
    CHECK(res.flux_month == res2.flux_month);
    CHECK(res.t_ocean_month == res2.t_ocean_month);
}

TEST_CASE("hooks") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    OceanDomainsOptions opt;
    std::vector<std::uint8_t> ice0(n,0);
    opt.ice_mask = &ice0;
    auto res = oceanCirculationDomains(g,opt);
    CHECK(res.diagnostics.n_water == 0);
    OceanDomainsOptions opt2;
    opt2.mixed_layer_m = 0.0;
    auto res2 = oceanCirculationDomains(g,opt2);
    CHECK(res2.mixed_layer_m > 0.0);
}

TEST_CASE("hooks flux (synthetic golden)") {
    auto g = make_synthetic_graph();
    const size_t n=g.domains.size();
    std::vector<double> u(n,0.0), v(n,0.0), t(n,10.0);
    OceanDomainsOptions baseOpt; baseOpt.u_wind=&u; baseOpt.v_wind=&v; baseOpt.t_sfc=&t;
    auto base = oceanCirculationDomains(g, baseOpt);

    // external flux size N
    OceanDomainsOptions o2=baseOpt; std::vector<double> efN(n,0.7); o2.external_flux=&efN;
    auto res2 = oceanCirculationDomains(g,o2);
    CHECK(approx(res2.u[0], base.u[0] + 0.7, 1e-9));
    CHECK(approx(res2.u[1], base.u[1] + 0.7, 1e-9));
    CHECK(approx(res2.u[2], 0.0, 1e-12)); // land
    CHECK(approx(res2.u[3], 0.0, 1e-12));

    // external flux size E (use graph where N!=E to avoid N/E ambiguity)
    auto gE = make_ring_graph(5, 3); // 5 nodes, 5 edges still equal in a ring -> use chain-like: 3 nodes 2 edges
    DomainGraph gC; gC.radius_m=6'371'000.0; gC.strategy="test";
    for(int i=0;i<3;++i){ Domain d; d.id=i; d.centroid_lon=i*10.0; d.centroid_lat=0.0; d.area_m2=1.0e6; d.kind="ocean"; d.is_water=true; d.elevation_mean_m=-100.0; if(i>0) d.neighbors.push_back(i-1); if(i<2) d.neighbors.push_back(i+1); gC.domains.push_back(d);} 
    for(int i=0;i<2;++i){ BoundaryEdge be; be.a=i; be.b=i+1; be.length_m=1.0e5; be.shared_length_m=1.0e4; be.kind="internal"; gC.edges.push_back(be);} 
    const size_t nC=gC.domains.size();
    std::vector<double> uC(nC,0.0), vC(nC,0.0), tC(nC,10.0);
    OceanDomainsOptions baseOptC; baseOptC.u_wind=&uC; baseOptC.v_wind=&vC; baseOptC.t_sfc=&tC;
    auto baseC = oceanCirculationDomains(gC, baseOptC);
    OceanDomainsOptions o3=baseOptC; std::vector<double> efE(gC.edges.size(), 0.01); o3.external_flux=&efE;
    auto res3 = oceanCirculationDomains(gC,o3);
    REQUIRE(res3.flux_total.size()==gC.edges.size());
    REQUIRE(nC != gC.edges.size()); // ensure N!=E branch
    for(size_t e=0;e<gC.edges.size();++e) CHECK(approx(res3.flux_total[e], baseC.flux_total[e] + 0.01, 1e-12));

    // thermohaline hook only in thermohaline mode, size N
    OceanDomainsOptions thBase=baseOpt; thBase.thermohaline=true;
    auto baseTh = oceanCirculationDomains(g, thBase);
    OceanDomainsOptions thHook=thBase; std::vector<double> thN(n,0.5); thHook.thermohaline_flux=&thN;
    auto resTh = oceanCirculationDomains(g, thHook);
    CHECK(approx(resTh.u[0], baseTh.u[0] + 0.5, 1e-9));
    CHECK(approx(resTh.u[1], baseTh.u[1] + 0.5, 1e-9));
    CHECK(approx(resTh.u[2], 0.0, 1e-12));

    // in wind-only mode thermohaline_flux is ignored
    OceanDomainsOptions wo=baseOpt; wo.thermohaline=false; std::vector<double> thN2(n,0.5); wo.thermohaline_flux=&thN2;
    auto resWo = oceanCirculationDomains(g, wo);
    auto baseWo = oceanCirculationDomains(g, baseOpt);
    for(size_t i=0;i<n;++i) CHECK(approx(resWo.u[i], baseWo.u[i], 1e-12));

    // external flux works in wind-only mode
    OceanDomainsOptions wo2=baseOpt; wo2.thermohaline=false; std::vector<double> efN2(n,0.7); wo2.external_flux=&efN2;
    auto resWo2 = oceanCirculationDomains(g, wo2);
    CHECK(approx(resWo2.u[0], baseWo.u[0] + 0.7, 1e-9));
    CHECK(approx(resWo2.u[1], baseWo.u[1] + 0.7, 1e-9));
}

TEST_CASE("thermohaline flux properties") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    std::vector<double> t(n,0.0), sal(n,35.0);
    for(size_t i=0;i<n;++i) t[i] = 20.0*std::cos(g.domains[i].centroid_lat * 3.141592653589793/180.0);
    auto flux = thermohalineFlux(g, &t, &sal);
    CHECK(flux.size() == g.edges.size());
    for(double v:flux) CHECK(std::isfinite(v));
    CHECK(antisymmetryCheck(g, flux));
    CHECK(std::abs(fluxResidualSum(g, flux)) < 1e-9);
}

TEST_CASE("thermohaline flux sign golden") {
    auto g = make_two_ocean_graph();
    std::vector<double> t = {25.0, 5.0};
    std::vector<double> sal = {34.0, 36.0};
    auto flux = thermohalineFlux(g, &t, &sal);
    REQUIRE(flux.size() == 1);
    // Python golden: -11315.999999999804
    CHECK(approx(flux[0], -11315.999999999804, 1e-3));
    CHECK(flux[0] < 0.0); // rho_b > rho_a -> flux a->b negative
    CHECK(antisymmetryCheck(g, flux));
    CHECK(std::abs(fluxResidualSum(g, flux)) < 1e-9);
}

TEST_CASE("thermohaline flux edge no-double") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    std::vector<double> u(n,0.0), v(n,0.0), t(n,10.0), sal(n,35.0);
    auto th = thermohalineFlux(g, &t, &sal);
    OceanDomainsOptions opt; opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t; opt.thermohaline=true; opt.thermohaline_flux=&th;
    opt.salinity_ppt = 35.0;
    auto res = oceanCirculationDomains(g,opt);
    REQUIRE(res.flux_total.size() == g.edges.size());
    REQUIRE(res.flux.size() == g.edges.size());
    for(size_t e=0;e<g.edges.size();++e) CHECK(approx(res.flux_total[e], res.flux[e] + th[e], 1e-9));
}

TEST_CASE("ice flow mask barrier") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    std::vector<double> tMonth(12*n, -10.0);
    OceanDomainsOptions baseOpt; std::vector<double> u(n,0.0), v(n,0.0), ts(n,10.0);
    baseOpt.u_wind=&u; baseOpt.v_wind=&v; baseOpt.t_sfc=&ts;
    auto base = oceanCirculationDomains(g, baseOpt);

    auto fm = flowMask(g, &tMonth, nullptr, nullptr, nullptr, riftfall::sgm::climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT, nullptr, true, -1);
    // fm is annual (N)
    CHECK(fm.size() == n);

    OceanDomainsOptions o2 = baseOpt;
    o2.flow_mask = &fm;
    auto res = oceanCirculationDomains(g,o2);
    CHECK(res.ocean_mask == base.ocean_mask);
    int wEff = 0, wBase = 0;
    for(size_t i=0;i<n;++i){ wEff += res.water_mask[i]?1:0; wBase += base.water_mask[i]?1:0; }
    CHECK(wEff <= wBase);
    for(double x:res.u) CHECK(std::isfinite(x));
    for(double x:res.v) CHECK(std::isfinite(x));
}

TEST_CASE("ice does not change relief is_water") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    std::vector<int> before(n);
    for(size_t i=0;i<n;++i) before[i] = g.domains[i].is_water.has_value() ? (*g.domains[i].is_water ? 1:0) : -1;
    std::vector<double> tMonth(12*n, -5.0);
    (void)flowMask(g, &tMonth);
    for(size_t i=0;i<n;++i) {
        int after = g.domains[i].is_water.has_value() ? (*g.domains[i].is_water ? 1:0) : -1;
        CHECK(before[i] == after);
    }
}

TEST_CASE("ice determinism") {
    auto g1 = make_ring_graph(8,5);
    auto g2 = make_ring_graph(8,5);
    const size_t n=g1.domains.size();
    std::vector<double> tMonth(12*n, -8.0);
    auto a = flowMask(g1, &tMonth);
    auto b = flowMask(g2, &tMonth);
    CHECK(a == b);
    std::vector<double> ts(n,12.0);
    auto f1 = thermohalineFlux(g1, &ts);
    auto f2 = thermohalineFlux(g2, &ts);
    CHECK(f1 == f2);
}

TEST_CASE("none wind driven preserved") {
    auto g = make_ring_graph(8,5);
    const size_t n=g.domains.size();
    std::vector<double> u(n,2.0), v(n,0.0), t(n,10.0);
    OceanDomainsOptions baseOpt; baseOpt.u_wind=&u; baseOpt.v_wind=&v; baseOpt.t_sfc=&t;
    auto base = oceanCirculationDomains(g, baseOpt);
    OceanDomainsOptions none = baseOpt;
    none.thermohaline=false;
    // all hooks null by default
    auto res = oceanCirculationDomains(g, none);
    CHECK(base.u == res.u);
    CHECK(base.flux == res.flux);
}

TEST_CASE("golden synthetic basic") {
    auto g = make_synthetic_graph();
    const size_t n=g.domains.size();
    std::vector<double> u(n,0.0), v(n,0.0), t(n,10.0);
    OceanDomainsOptions opt; opt.u_wind=&u; opt.v_wind=&v; opt.t_sfc=&t;
    auto res = oceanCirculationDomains(g,opt);
    // Golden from Python (W:\Python\Python311, PYTHONPATH=.../tools/planet-gen)
    for(size_t i=0;i<n;++i) {
        CHECK(approx(res.u[i], 0.0, 1e-9));
        CHECK(approx(res.v[i], 0.0, 1e-9));
        CHECK(approx(res.t_ocean[i], 10.0, 1e-9));
        CHECK(approx(res.salinity_ppt[i], 35.0, 1e-9));
        CHECK(approx(res.speed[i], 0.0, 1e-9));
    }
    for(size_t e=0;e<g.edges.size();++e) CHECK(approx(res.flux[e], 0.0, 1e-9));
    CHECK(res.diagnostics.n_water == 2);
    CHECK(res.diagnostics.n_ocean_domains == 2);
    CHECK(approx(res.diagnostics.mass_conservation, 0.0, 1e-9));
    CHECK(res.diagnostics.wind_source == "provided");
    CHECK(res.diagnostics.temp_source == "provided");
}

TEST_CASE("monthly golden synthetic proxy") {
    auto g = make_synthetic_graph();
    const size_t n=g.domains.size();
    std::vector<double> t_month(12*n, 0.0);
    for(int m=0;m<12;++m) for(size_t i=0;i<n;++i) t_month[m*n+i] = 5.0 + (20.0-5.0)*static_cast<double>(i)/static_cast<double>((n>1)?(n-1):1);
    OceanDomainsOptions opt; opt.t_month=&t_month;
    auto res = oceanCirculationDomains(g,opt);
    CHECK(res.has_monthly);
    REQUIRE(res.u_month.size()==12*n);
    // Golden from Python: first month u ~ 2.05e-17 on ocean cells, 0 on land
    CHECK(std::abs(res.u_month[0]) < 1e-9);
    CHECK(std::abs(res.u_month[1]) < 1e-9);
    CHECK(approx(res.u_month[2], 0.0, 1e-12));
    CHECK(approx(res.u_month[3], 0.0, 1e-12));
    for(size_t e=0;e<g.edges.size();++e) CHECK(std::abs(res.flux_month[e]) < 1e-9);
}




