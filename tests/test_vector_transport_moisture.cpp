#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W29f: C++ port golden/contract tests for vector_regions/domain_transport.hpp
// and vector_regions/domain_moisture.hpp.
//
// Golden numbers generated with Python reference
// (tools/planet-gen/planetgen/vector_regions/{domain_transport,domain_moisture}.py,
// numpy) on synthetic DomainGraph fixtures (see test bodies).
//
// [G] The Python water/moisture test suites also include cases built from
//     solve_planet+relief_builder; those are not ported 1:1 here because the
//     relief builder is not a dependency of this slot. Equivalent invariants
//     (mass conservation, antisymmetry, direction, CFL, E-P, clipping,
//     determinism, monthly aggregation, shadow/orographic/convergence, applied
//     budget closure) are covered on synthetic DomainGraph fixtures with
//     Python-golden numbers.

#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/domain_transport.hpp"
#include "riftfall/sgm/vector_regions/domain_moisture.hpp"

#include <cmath>
#include <vector>

namespace vr = riftfall::sgm::vector_regions;

namespace {

void expectClose(double actual, double expected, const char* what,
                 double rel = 1e-9, double absTol = 1e-9) {
    const double tol = absTol + rel * std::fabs(expected);
    INFO(what << ": actual=" << actual << " expected=" << expected << " tol=" << tol);
    CHECK(std::fabs(actual - expected) <= tol);
}

vr::Domain makeDomain(int id, double lon, double lat, double area_m2,
                      std::vector<int> neighbors, double elev = 0.0,
                      bool has_elev = false, bool is_water = false, bool set_water = false,
                      const std::string& kind = "unknown") {
    vr::Domain d;
    d.id = id;
    d.centroid_lon = lon;
    d.centroid_lat = lat;
    d.area_m2 = area_m2;
    d.neighbors = std::move(neighbors);
    if (has_elev) d.elevation_mean_m = elev;
    if (set_water) d.is_water = is_water;
    d.kind = kind;
    return d;
}

vr::BoundaryEdge makeEdge(int a, int b, double length_m, double shared_length_m) {
    vr::BoundaryEdge e;
    e.a = a; e.b = b; e.length_m = length_m; e.shared_length_m = shared_length_m;
    e.kind = "internal";
    return e;
}

vr::DomainGraph makeGraph2() {
    vr::DomainGraph g;
    g.radius_m = 6371000.0;
    g.domains.push_back(makeDomain(0, 0.0, 0.0, 1000.0, {1}));
    g.domains.push_back(makeDomain(1, 1.0, 0.0, 1000.0, {0}));
    g.edges.push_back(makeEdge(0, 1, 100.0, 100.0));
    return g;
}

vr::DomainGraph makeGraph3Chain(bool setWater=false, const std::vector<bool>& water = {}, const std::vector<double>& elev = {0.0,2000.0,0.0}) {
    vr::DomainGraph g;
    g.radius_m = 6371000.0;
    const double lons[3] = {-10.0, 0.0, 10.0};
    const std::vector<std::vector<int>> nbrs = {{1},{0,2},{1}};
    for (int i=0;i<3;++i) {
        bool iw = (setWater && i < static_cast<int>(water.size())) ? water[static_cast<std::size_t>(i)] : false;
        std::string kind = iw ? "ocean" : "land";
        g.domains.push_back(makeDomain(i, lons[i], 0.0, 1.0e10, nbrs[static_cast<std::size_t>(i)], elev[static_cast<std::size_t>(i)], true, iw, setWater, kind));
    }
    g.edges.push_back(makeEdge(0,1,1.0e6,1.0e5));
    g.edges.push_back(makeEdge(1,2,1.0e6,1.0e5));
    return g;
}

} // namespace

TEST_CASE("domain_transport: cflSubstepCount basic + single-edge conservative") {
    auto g = makeGraph2();
    vr::CflSubstepInfo info = vr::cflSubstepCount(g, {1.0}, 3600.0, 0.8);
    CHECK(info.n_sub == 5);
    expectClose(info.max_rate, 0.001, "max_rate");
    expectClose(info.cfl_macro, 3.6, "cfl_macro");
    expectClose(info.cfl_max, 0.72, "cfl_max");
    expectClose(info.dt_sub, 720.0, "dt_sub");

    // Python test_cfl_conservative_single_edge (small receiver area -> large n_sub)
    vr::DomainGraph g2;
    g2.radius_m = 6371000.0;
    g2.domains.push_back(makeDomain(0,0.0,0.0,1000.0,{1}));
    g2.domains.push_back(makeDomain(1,1.0,0.0,1.0,{0}));
    g2.edges.push_back(makeEdge(0,1,1.0,1.0));
    vr::CflSubstepInfo info2 = vr::cflSubstepCount(g2, {1.0}, 3600.0, 0.8);
    expectClose(info2.max_rate, 1.0, "max_rate_small");
    CHECK(info2.n_sub == 4500);
}

TEST_CASE("domain_transport: upwind donor flux values (positive/negative)") {
    auto g = makeGraph2();
    auto fm = vr::upwindMassFlux(g, {5.0, 2.0}, {3.0});
    REQUIRE(fm.size() == 1);
    expectClose(fm[0], 15.0, "upwind_pos"); // flux>0 => donor a => 3*5
    auto fm2 = vr::upwindMassFlux(g, {5.0, 2.0}, {-3.0});
    REQUIRE(fm2.size() == 1);
    expectClose(fm2[0], -6.0, "upwind_neg"); // flux<0 => donor b => -3*2
}

TEST_CASE("domain_transport: pure transport step mass conservation and direction") {
    auto g = makeGraph2();
    auto res = vr::waterTransportStep(g, {10.0, 0.0}, {10.0}, 10.0);
    expectClose(res.w[0], 9.0, "w0");
    expectClose(res.w[1], 1.0, "w1");
    expectClose(res.mass_residual, 0.0, "mass_residual", 0.0, 1e-9);
    expectClose(res.transport_net, 0.0, "transport_net", 0.0, 1e-9);
    CHECK(res.n_sub == 1);

    // direction: negative flux moves from b to a (donor b)
    auto resNeg = vr::waterTransportStep(g, {0.0, 10.0}, {-10.0}, 10.0);
    expectClose(resNeg.w[0], 1.0, "neg_w0");
    expectClose(resNeg.w[1], 9.0, "neg_w1");
    expectClose(resNeg.mass_residual, 0.0, "neg_mass_residual", 0.0, 1e-9);
}

TEST_CASE("domain_transport: multi-step conservation and determinism") {
    auto g = makeGraph2();
    auto res = vr::transportWater(g, {10.0, 0.0}, {10.0}, 10.0, 5);
    expectClose(res.w[0], 5.9049, "multi_w0");
    expectClose(res.w[1], 4.0951, "multi_w1");
    expectClose(res.mass_residual, 0.0, "multi_mass_residual", 0.0, 1e-9);
    CHECK(res.n_sub == 1);

    // determinism
    auto res2 = vr::transportWater(g, {10.0, 0.0}, {10.0}, 10.0, 5);
    CHECK(res.w == res2.w);
}

TEST_CASE("domain_transport: zero flux no change") {
    auto g = makeGraph2();
    std::vector<double> w0 = {3.0, 7.0};
    auto res = vr::transportWater(g, w0, {0.0}, 3600.0, 3);
    expectClose(res.w[0], 3.0, "zf_w0", 0.0, 1e-12);
    expectClose(res.w[1], 7.0, "zf_w1", 0.0, 1e-12);
    expectClose(res.mass_residual, 0.0, "zf_res", 0.0, 1e-12);
}

TEST_CASE("domain_transport: source/sink budget and E-P") {
    auto g = makeGraph2();
    std::vector<double> src = {1.0, 0.0};
    std::vector<double> sink = {0.0, 0.5};
    auto res = vr::waterTransportStep(g, {5.0, 5.0}, {0.0}, 10.0, 0.8, -1, nullptr, &src, &sink);
    expectClose(res.w[0], 15.0, "src_w0");
    expectClose(res.w[1], 0.0, "sink_w1");
    expectClose(res.source_mass, 10000.0, "source_mass");
    expectClose(res.sink_mass, 5000.0, "sink_mass");
    expectClose(res.sources_net, 5000.0, "sources_net");
    expectClose(res.mass_residual, 0.0, "mass_residual", 0.0, 1e-9);

    // E-P net
    std::vector<double> ep = {2.0, -1.0};
    auto res2 = vr::waterTransportStep(g, {5.0, 5.0}, {0.0}, 10.0, 0.8, -1, nullptr, nullptr, nullptr, true, 100000, &ep);
    expectClose(res2.w[0], 25.0, "ep_w0");
    expectClose(res2.w[1], 0.0, "ep_w1_clamped");
    expectClose(res2.ep_mass, 10000.0, "ep_mass");
    expectClose(res2.sources_net, 15000.0, "ep_sources_net");
}

TEST_CASE("domain_transport: divergence antisymmetry and helper") {
    auto g = makeGraph2();
    auto d1 = vr::divergence(g, {5.0});
    auto d2 = vr::divergence(g, {-5.0});
    REQUIRE(d1.size() == 2);
    expectClose(d1[0], -0.005, "div0");
    expectClose(d1[1], 0.005, "div1");
    expectClose(d2[0], 0.005, "neg_div0");
    expectClose(d2[1], -0.005, "neg_div1");
    CHECK(vr::antisymmetryCheck(g, {5.0}));
}

TEST_CASE("domain_transport: massBalance helper and nonNegative") {
    auto g = makeGraph2();
    std::vector<double> w0 = {5.0, 5.0};
    std::vector<double> w1 = {4.0, 6.0};
    auto mb = vr::massBalance(g, w0, w1);
    expectClose(mb.mass_before, 10000.0, "mb_before");
    expectClose(mb.mass_after, 10000.0, "mb_after");
    expectClose(mb.mass_residual, 0.0, "mb_res", 0.0, 1e-12);
    CHECK(vr::nonNegative(w1));
    CHECK(!vr::nonNegative({-1.0, 0.0}));
}

TEST_CASE("domain_transport: CFL override clamped / forced warning") {
    auto g = makeGraph2();
    // Make a flux that requires many substeps
    std::vector<double> flux = {1000.0}; // max_rate = 1000/1000 = 1.0, dt=3600 => n_sub=4500 at cfl 0.8
    auto forced = vr::waterTransportStep(g, {10.0, 10.0}, flux, 3600.0, 0.8, 1, nullptr, nullptr, nullptr, true, 100000, nullptr, nullptr, nullptr, true);
    CHECK(forced.cfl_warning);
    CHECK(forced.cfl_violated);
    // clamped (not forced)
    auto clamped = vr::waterTransportStep(g, {10.0, 10.0}, flux, 3600.0, 0.8, 1, nullptr, nullptr, nullptr, true, 100000, nullptr, nullptr, nullptr, false);
    CHECK(clamped.n_sub >= forced.required_n_sub);
    CHECK(clamped.cfl_warning);
}

TEST_CASE("domain_moisture: zero wind no transport mass balance") {
    auto g = makeGraph3Chain(true, {true,true,true}, {0.0,0.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {10.0,10.0,10.0};
    opt.wind_flux = {0.0,0.0};
    opt.u = {0.0,0.0,0.0}; opt.v = {0.0,0.0,0.0};
    opt.temperature = {10.0,10.0,10.0};
    opt.is_water = {1,1,1};
    opt.dt_seconds = 3600.0;
    opt.steps = 4;
    auto res = vr::moistureBudgetDomains(g, opt);
    CHECK(std::abs(res.diagnostics.mass_residual_rel) <= 1e-9);
    CHECK(res.diagnostics.transport_net == 0.0);
    CHECK(res.moisture[0] >= -1e-9);
    expectClose(res.diagnostics.mass_residual_rel, 1.3508224387460145e-16, "zw_mass_rel", 1e-6, 1e-12);
}

TEST_CASE("domain_moisture: orographic windward > leeward + mass balance") {
    auto g = makeGraph3Chain(true, {true,false,false}, {0.0,2000.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {20.0,20.0,20.0};
    opt.wind_flux = {0.0,0.0}; // isolate orographic
    opt.u = {8.0,8.0,8.0};
    opt.v = {0.0,0.0,0.0};
    opt.height_m = {0.0,2000.0,0.0};
    opt.temperature = {20.0,20.0,20.0};
    opt.is_water = {1,0,0};
    opt.dt_seconds = 3600.0;
    opt.steps = 6;
    auto res = vr::moistureBudgetDomains(g, opt);
    // Python goldens
    expectClose(res.precipitation_mm_year[0], 78.77243488173949, "p0", 1e-6);
    expectClose(res.precipitation_mm_year[1], 0.0, "p1", 0.0, 1e-6);
    expectClose(res.precipitation_mm_year[2], 0.0, "p2", 0.0, 1e-6);
    expectClose(res.p_oro_mm_year[0], 78.77243488173949, "poro0", 1e-6);
    expectClose(res.p_oro_mm_year[2], 0.0, "poro2", 0.0, 1e-9);
    CHECK(res.p_oro_mm_year[0] > res.p_oro_mm_year[2] + 1e-6);
    CHECK(res.precipitation_mm_year[0] > res.precipitation_mm_year[2] + 1e-6);
    CHECK(res.diagnostics.orographic_fraction > 0.0);
    CHECK(std::abs(res.diagnostics.mass_residual_rel) <= 1e-9);
    expectClose(res.moisture[0], 34.946521981302915, "w0", 1e-6);
    expectClose(res.moisture[1], 11.242848903936451, "w1", 1e-6);
    expectClose(res.moisture[2], 11.242848903936451, "w2", 1e-6);
}

TEST_CASE("domain_moisture: convergence term increases precip and conserves mass") {
    auto g = makeGraph3Chain(true, {true,true,true}, {0.0,0.0,0.0});
    vr::MoistureBudgetOptions base;
    base.moisture0 = {20.0,20.0,20.0};
    base.wind_flux = {5000.0, -5000.0}; // convergent into node 0 and 2
    base.temperature = {20.0,20.0,20.0};
    base.is_water = {1,1,1};
    base.dt_seconds = 3600.0;
    base.steps = 3;
    base.convergence_k = 0.0;
    auto r0 = vr::moistureBudgetDomains(g, base);
    base.convergence_k = 0.2;
    auto r1 = vr::moistureBudgetDomains(g, base);
    expectClose(r0.p_conv_mm_year[0], 0.0, "pconv0_0", 0.0, 1e-9);
    expectClose(r1.p_conv_mm_year[0], 70.99009388658683, "pconv1_0", 1e-5);
    expectClose(r1.p_conv_mm_year[2], 70.99009388658683, "pconv1_2", 1e-5);
    expectClose(r1.p_conv_mm_year[1], 0.0, "pconv1_1", 0.0, 1e-6);
    CHECK(r1.p_conv_mm_year[0] > r0.p_conv_mm_year[0] + 1e-6);
    CHECK(r1.p_conv_mm_year[2] > r0.p_conv_mm_year[2] + 1e-6);
    CHECK(std::abs(r0.diagnostics.mass_residual_rel) <= 1e-8);
    CHECK(std::abs(r1.diagnostics.mass_residual_rel) <= 1e-8);
}

TEST_CASE("domain_moisture: monthly shapes, aggregation, mass balance") {
    auto g = makeGraph3Chain(true, {true,true,true}, {0.0,0.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {20.0,20.0,20.0};
    opt.u_month.assign(12*3, 0.0);
    opt.v_month.assign(12*3, 0.0);
    opt.t_month.resize(12*3);
    for (int m=0;m<12;++m) {
        const double t = -5.0 + (25.0 - (-5.0)) * (static_cast<double>(m) / 11.0);
        for (int i=0;i<3;++i) opt.t_month[static_cast<std::size_t>(m)*3 + static_cast<std::size_t>(i)] = t;
    }
    opt.is_water = {1,1,1};
    opt.dt_seconds = 3600.0;
    opt.steps = 2;
    auto res = vr::moistureBudgetDomains(g, opt);
    CHECK(res.has_monthly);
    CHECK(res.months == 12);
    CHECK(res.precip_month.size() == 12*3);
    CHECK(res.evap_month.size() == 12*3);
    CHECK(res.runoff_month.size() == 12*3);
    CHECK(res.p_ls_month.size() == 12*3);
    CHECK(res.p_conv_month.size() == 12*3);
    CHECK(res.p_oro_month.size() == 12*3);
    // non-trivial months differ
    double minp = res.precip_month[0], maxp = res.precip_month[0];
    for (int m=0;m<12;++m) { double v = res.precip_month[static_cast<std::size_t>(m)*3]; minp=std::min(minp,v); maxp=std::max(maxp,v); }
    CHECK((maxp - minp) > 1e-9);
    // annual == mean of monthly slices
    double mean0 = 0.0; for(int m=0;m<12;++m) mean0 += res.precip_month[static_cast<std::size_t>(m)*3];
    mean0 /= 12.0;
    expectClose(res.precipitation_mm_year[0], mean0, "annual_mean0", 1e-9);
    expectClose(res.precipitation_mm_year[0], 3864.3496139236768, "annual0", 1e-5);
    expectClose(res.evaporation_mm_year[0], 3864.3496139236768, "evap_annual0", 1e-5);
    CHECK(std::abs(res.diagnostics.mass_residual_rel) <= 1e-8);
}

TEST_CASE("domain_moisture: wind_flux_month uses edge count (12*E)") {
    auto g = makeGraph3Chain(true, {true,true,true}, {0.0,0.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {20.0,20.0,20.0};
    opt.wind_flux_month.assign(12*g.edges.size(), 0.0); // 12*2
    opt.t_month.assign(12*3, 20.0);
    opt.is_water = {1,1,1};
    opt.dt_seconds = 3600.0;
    opt.steps = 1;
    auto res = vr::moistureBudgetDomains(g, opt);
    CHECK(std::abs(res.diagnostics.mass_residual_rel) <= 1e-9);
    CHECK(res.moisture.size() == 3);

    // bad shape (12*n_domains instead of 12*n_edges) should throw
    vr::MoistureBudgetOptions bad = opt;
    bad.wind_flux_month.assign(12*3, 0.0); // wrong (n_domains) when n_edges==2
    CHECK_THROWS_AS(vr::moistureBudgetDomains(g, bad), std::invalid_argument);
}

TEST_CASE("domain_moisture: applied budget closure with sources/sinks/clipping") {
    auto g = makeGraph3Chain(true, {true,false,true}, {0.0,1500.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {290.0, 50.0, 290.0};
    opt.u = {8.0, 8.0, -8.0};
    opt.v = {0.0, 0.0, 0.0};
    opt.height_m = {0.0, 1500.0, 0.0};
    opt.temperature = {30.0, 10.0, 30.0};
    opt.is_water = {1,0,1};
    opt.source_rate = {0.0, 1e-5, 0.0};
    opt.dt_seconds = 3600.0;
    opt.steps = 6;
    opt.convergence_k = 0.2;
    auto res = vr::moistureBudgetDomains(g, opt);
    const auto& d = res.diagnostics;
    CHECK(d.budget_basis == "applied_terms_v4b2b_f1");
    CHECK(d.source_applied_mass > 0.0);
    const double applied = (d.transport_net + d.shadow_applied_mass + d.evap_applied_mass
        + d.source_applied_mass - d.precip_applied_mass - d.runoff_applied_mass
        + d.neg_clip_mass + d.wmax_clip_mass);
    const double residual = (d.mass_after - d.mass_before) - applied;
    CHECK(std::abs(residual - d.mass_residual) <= 1e-6 * std::max(1.0, std::abs(d.mass_residual) + std::abs(residual)));
    CHECK(std::abs(d.mass_residual) <= 1e-6 * std::max(1.0, d.mass_ref));
    CHECK(d.mass_residual_rel <= 1e-9);
    CHECK(d.precip_applied_mass > 0.0);
    for (double w : res.moisture) { CHECK(std::isfinite(w)); CHECK(w >= -1e-12); CHECK(w <= opt.w_max_mm + 1e-9); }
    expectClose(d.source_applied_mass, 2160000000.0, "src_applied", 1e-6);
    expectClose(res.moisture[0], 29.74359181283046, "bw0", 1e-5);
    expectClose(res.moisture[1], 28.18932656802134, "bw1", 1e-5);
    expectClose(res.moisture[2], 86.22067840824191, "bw2", 1e-5);
    expectClose(res.p_oro_mm_year[0], 108.03998709163744, "boro0", 1e-5);
    expectClose(res.p_oro_mm_year[2], 108.03998709163744, "boro2", 1e-5);
    expectClose(d.evap_scale, 21.626690818931667, "evap_scale", 1e-5);
}

TEST_CASE("domain_moisture: determinism") {
    auto g = makeGraph3Chain(true, {true,false,true}, {0.0,1000.0,0.0});
    vr::MoistureBudgetOptions opt;
    opt.moisture0 = {20.0,20.0,20.0};
    opt.wind_flux = {100.0, -50.0};
    opt.temperature = {15.0,15.0,15.0};
    opt.is_water = {1,0,1};
    opt.dt_seconds = 1800.0;
    opt.steps = 3;
    auto r1 = vr::moistureBudgetDomains(g, opt);
    auto r2 = vr::moistureBudgetDomains(g, opt);
    CHECK(r1.moisture == r2.moisture);
    CHECK(r1.precipitation_mm_year == r2.precipitation_mm_year);
}
