#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W28a2: C++20 header-only port golden tests for
//   climate/ice.hpp, climate/albedo.hpp, climate/insolation.hpp
// (PORT of tools/planet-gen/planetgen/climate/{ice,albedo,insolation}.py).
//
// Golden numbers were produced by the Python reference
// (W:\Python\Python311\python.exe, PYTHONPATH=...\repos\...\tools\planet-gen)
// on 2026-12-26 for the exact scenarios below. Invariants / error / determinism
// checks mirror tests/test_ice.py, test_climate_albedo.py,
// test_climate_albedo_ice.py and test_climate_insolation.py.

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/ice.hpp"
#include "riftfall/sgm/climate/albedo.hpp"
#include "riftfall/sgm/climate/insolation.hpp"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

namespace clim = riftfall::sgm::climate;
namespace ice = clim::ice;
namespace alb = clim::albedo;
namespace ins = clim::insolation;

namespace {

using VecD = std::vector<double>;
using VecU8 = std::vector<std::uint8_t>;

VecD dv(std::initializer_list<double> xs) { return VecD(xs); }
VecU8 wv(std::initializer_list<int> xs) {
    VecU8 v;
    v.reserve(xs.size());
    for (int x : xs) v.push_back(static_cast<std::uint8_t>(x));
    return v;
}

bool close(double a, double b, double tol) {
    return std::abs(a - b) <= tol;
}

// 180 cell-center latitudes, 1-degree spacing north -> south (as the repo).
VecD latGrid180() {
    VecD lat;
    lat.reserve(180);
    for (int k = 0; k < 180; ++k) lat.push_back(89.5 - static_cast<double>(k));
    return lat;
}

} // namespace

// ===========================================================================
// ICE
// ===========================================================================

TEST_CASE("ice config defaults and validation") {
    ice::SeaIceConfig cfg; // defaults
    CHECK(cfg.enabled);
    CHECK(cfg.freeze_temp_c == doctest::Approx(-1.9));
    CHECK(cfg.growth_m_per_day_k == doctest::Approx(0.003));
    CHECK(cfg.melt_m_per_day_k == doctest::Approx(0.010));
    CHECK(cfg.max_thickness_m == doctest::Approx(3.0));
    CHECK(cfg.full_fraction_thickness_m == doctest::Approx(0.5));
    CHECK(cfg.bridge_enabled);
    CHECK(cfg.bridge_fraction_threshold == doctest::Approx(0.9));
    CHECK(cfg.bridge_thickness_threshold_m == doctest::Approx(0.5));
    CHECK_NOTHROW(cfg.validate());

    auto expectInvalid = [](ice::SeaIceConfig c) {
        CHECK_THROWS_AS(c.validate(), std::invalid_argument);
    };
    { ice::SeaIceConfig c; c.freeze_temp_c = 0.0; expectInvalid(c); }
    { ice::SeaIceConfig c; c.growth_m_per_day_k = 0.0; expectInvalid(c); }
    { ice::SeaIceConfig c; c.melt_m_per_day_k = -0.1; expectInvalid(c); }
    { ice::SeaIceConfig c; c.max_thickness_m = 0.0; expectInvalid(c); }
    { ice::SeaIceConfig c; c.full_fraction_thickness_m = 0.0; expectInvalid(c); }
    { ice::SeaIceConfig c; c.bridge_fraction_threshold = 1.2; expectInvalid(c); }
    { ice::SeaIceConfig c; c.bridge_thickness_threshold_m = 0.0; expectInvalid(c); }
    { ice::SeaIceConfig c; c.freeze_temp_c = std::nan(""); expectInvalid(c); }
    { ice::SeaIceConfig c; c.melt_m_per_day_k = std::numeric_limits<double>::infinity(); expectInvalid(c); }
    // melt == 0 is allowed, threshold at the [0,1] boundary is allowed.
    { ice::SeaIceConfig c; c.melt_m_per_day_k = 0.0; CHECK_NOTHROW(c.validate()); }
    { ice::SeaIceConfig c; c.bridge_fraction_threshold = 1.0; CHECK_NOTHROW(c.validate()); }
}

TEST_CASE("ice cold water seasonal growth golden") {
    ice::SeaIceConfig cfg;
    VecU8 water = wv({1});
    VecD t(12 * 1, -10.0);
    ice::SeaIceFields out = ice::seaIceFields(t, water, cfg);

    // Golden monthly thickness from Python sea_ice_fields (t=-10, water).
    const VecD goldenH = dv({0.73963125, 1.4792625, 2.21889375, 2.958525,
                             3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0});
    REQUIRE(out.ice_thickness_m.size() == 12);
    REQUIRE(out.ice_fraction.size() == 12);
    for (int m = 0; m < 12; ++m) {
        CHECK(close(out.ice_thickness_m[m], goldenH[m], 1e-9));
        CHECK(close(out.ice_fraction[m], 1.0, 1e-12));
    }
    // Monotonic growth into the cap, then held at max.
    for (int m = 1; m < 12; ++m)
        CHECK(out.ice_thickness_m[m] >= out.ice_thickness_m[m - 1] - 1e-12);
    CHECK(out.ice_thickness_m[11] > out.ice_thickness_m[0] + 0.1);
    CHECK(close(out.ice_thickness_m[11], 3.0, 1e-12));
    // Bridge on once thick/full, flow suppressed at the end.
    CHECK(out.ice_bridge_mask[11] == 1);
    CHECK(out.flow_mask_month[11] == 0);
    // Annual aggregates.
    CHECK(close(out.ice_fraction_annual[0], 1.0, 1e-12));
    CHECK(close(out.ice_thickness_annual[0], 2.616359375, 1e-9));
    CHECK(out.ice_bridge_mask_annual[0] == 1);
    CHECK(out.flow_mask_annual[0] == 0);
}

TEST_CASE("ice warm water melt and open flow") {
    ice::SeaIceConfig cfg;
    VecU8 water = wv({1});
    VecD t(12, 10.0);
    ice::SeaIceFields out = ice::seaIceFields(t, water, cfg);
    for (int m = 0; m < 12; ++m) {
        CHECK(out.ice_thickness_m[m] == 0.0);
        CHECK(out.ice_fraction[m] == 0.0);
        CHECK(out.ice_bridge_mask[m] == 0);
        CHECK(out.flow_mask_month[m] == 1); // open water flows
    }
    CHECK(out.ice_thickness_annual[0] == 0.0);
    CHECK(out.ice_bridge_mask_annual[0] == 0);
    CHECK(out.flow_mask_annual[0] == 1);
}

TEST_CASE("ice land cells always zero") {
    ice::SeaIceConfig cfg;
    VecU8 water = wv({1, 0}); // cell0 water, cell1 land
    VecD t(12 * 2, -10.0);
    ice::SeaIceFields out = ice::seaIceFields(t, water, cfg);
    for (int m = 0; m < 12; ++m) {
        const std::size_t land = static_cast<std::size_t>(m) * 2 + 1;
        CHECK(out.ice_thickness_m[land] == 0.0);
        CHECK(out.ice_fraction[land] == 0.0);
        CHECK(out.flow_mask_month[land] == 0);
        CHECK(out.ice_bridge_mask[land] == 0);
    }
    CHECK(out.ice_thickness_annual[1] == 0.0);
    CHECK(out.flow_mask_annual[1] == 0);
}

TEST_CASE("ice bridge mask per-cell and disabled") {
    ice::SeaIceConfig cfg;
    // Python test_ice.py::test_ice_bridge_mask_function
    VecU8 water = wv({1, 0, 1});
    VecD frac = dv({1.0, 1.0, 0.5});
    VecD thick = dv({1.0, 1.0, 1.0});
    std::vector<std::vector<int>> noAdj; // unused when pointer null
    auto m = ice::iceBridgeMask(frac, thick, water, cfg, nullptr);
    REQUIRE(m.size() == 3);
    CHECK(m[0] == 1);
    CHECK(m[1] == 0); // land
    CHECK(m[2] == 0); // fraction 0.5 < 0.9

    ice::SeaIceConfig off;
    off.enabled = false;
    auto m0 = ice::iceBridgeMask(frac, thick, water, off, nullptr);
    CHECK(m0[0] == 0);
    CHECK(m0[1] == 0);
    CHECK(m0[2] == 0);

    // Validation errors.
    VecD badFrac = dv({1.0, std::nan(""), 0.5});
    CHECK_THROWS_AS(ice::iceBridgeMask(badFrac, thick, water, cfg, nullptr),
                    std::invalid_argument);
    VecD shortFrac = dv({1.0, 1.0});
    CHECK_THROWS_AS(ice::iceBridgeMask(shortFrac, thick, water, cfg, nullptr),
                    std::invalid_argument);
}

TEST_CASE("ice bridge connectivity 1D adjacency") {
    ice::SeaIceConfig cfg;
    const std::vector<std::vector<int>> adj = {{1}, {0, 2}, {1}};

    // Land - fastice - land: one component touches two distinct land cells.
    VecU8 w1 = wv({0, 1, 0});
    VecD f1 = dv({0.0, 1.0, 0.0});
    VecD h1 = dv({0.0, 1.0, 0.0});
    auto m1 = ice::iceBridgeMask(f1, h1, w1, cfg, &adj);
    REQUIRE(m1.size() == 3);
    CHECK(m1[0] == 0);
    CHECK(m1[1] == 1);
    CHECK(m1[2] == 0);

    // Land - fastice - fastice, only one land side: not a bridge.
    VecU8 w2 = wv({0, 1, 1});
    VecD f2 = dv({0.0, 1.0, 1.0});
    VecD h2 = dv({0.0, 1.0, 1.0});
    auto m2 = ice::iceBridgeMask(f2, h2, w2, cfg, &adj);
    CHECK(m2[0] == 0);
    CHECK(m2[1] == 0);
    CHECK(m2[2] == 0);
}

TEST_CASE("ice bridge connectivity grid4 3x3") {
    ice::SeaIceConfig cfg;
    const int ny = 3, nx = 3;
    auto adj = ice::gridAdjacency(nx, ny);
    REQUIRE(adj.size() == 9);
    // gridAdjacency((2,2)) length 4 parity.
    CHECK(ice::gridAdjacency(2, 2).size() == 4);

    auto idx = [](int j, int i) { return j * 3 + i; };

    // Bridge: middle water column, land on left and right; single fast-ice
    // center cell touches two distinct land cells -> kept.
    VecU8 water(9, 1);
    for (int j = 0; j < 3; ++j) {
        water[static_cast<std::size_t>(idx(j, 0))] = 0; // col0 land
        water[static_cast<std::size_t>(idx(j, 2))] = 0; // col2 land
    }
    VecD frac(9, 0.0), thick(9, 0.0);
    frac[static_cast<std::size_t>(idx(1, 1))] = 1.0;
    thick[static_cast<std::size_t>(idx(1, 1))] = 1.0;

    auto bridge = ice::iceBridgeMask(frac, thick, water, cfg, &adj);
    int sum = 0;
    for (auto b : bridge) sum += b;
    CHECK(sum == 1);
    CHECK(bridge[static_cast<std::size_t>(idx(1, 1))] == 1);

    // No adjacency -> old per-cell behaviour also keeps the center.
    auto perCell = ice::iceBridgeMask(frac, thick, water, cfg, nullptr);
    int sumPc = 0;
    for (auto b : perCell) sumPc += b;
    CHECK(sumPc == 1);

    // Isolated fast-ice in fully open water -> no land, removed.
    VecU8 waterOpen(9, 1);
    VecD fIso(9, 0.0), hIso(9, 0.0);
    fIso[static_cast<std::size_t>(idx(1, 1))] = 1.0;
    hIso[static_cast<std::size_t>(idx(1, 1))] = 1.0;
    auto iso = ice::iceBridgeMask(fIso, hIso, waterOpen, cfg, &adj);
    int sumIso = 0;
    for (auto b : iso) sumIso += b;
    CHECK(sumIso == 0);

    // Land on one side only -> removed.
    VecU8 waterOneSide(9, 1);
    for (int j = 0; j < 3; ++j)
        waterOneSide[static_cast<std::size_t>(idx(j, 0))] = 0;
    auto oneSide = ice::iceBridgeMask(fIso, hIso, waterOneSide, cfg, &adj);
    int sumOs = 0;
    for (auto b : oneSide) sumOs += b;
    CHECK(sumOs == 0);
}

TEST_CASE("ice disabled and bridge-disabled flow equals water") {
    VecU8 water = wv({1, 1});
    VecD t(12 * 2, -10.0);

    ice::SeaIceConfig dis;
    dis.enabled = false;
    auto od = ice::seaIceFields(t, water, dis);
    CHECK(od.ice_fraction_annual[0] == 0.0);
    CHECK(od.ice_fraction_annual[1] == 0.0);
    for (std::size_t k = 0; k < od.flow_mask_month.size(); ++k)
        CHECK(od.flow_mask_month[k] == 1); // both cells water
    CHECK(od.flow_mask_annual[0] == 1);
    CHECK(od.flow_mask_annual[1] == 1);

    ice::SeaIceConfig nb;
    nb.bridge_enabled = false;
    auto onb = ice::seaIceFields(t, water, nb);
    for (std::size_t k = 0; k < onb.fast_ice_mask.size(); ++k) {
        CHECK(onb.fast_ice_mask[k] == 0);
        CHECK(onb.ice_bridge_mask[k] == 0);
        CHECK(onb.flow_mask_month[k] == 1);
    }
    CHECK(onb.flow_mask_annual[0] == 1);
    CHECK(onb.flow_mask_annual[1] == 1);
}

TEST_CASE("ice input validation and determinism") {
    ice::SeaIceConfig cfg;
    VecU8 water = wv({1, 1});

    CHECK_THROWS_AS(ice::seaIceFields(VecD(11 * 2, -5.0), water, cfg),
                    std::invalid_argument); // months != 12
    CHECK_THROWS_AS(ice::seaIceFields(VecD(12 * 2, -5.0), wv({1}), cfg),
                    std::invalid_argument); // water shape mismatch
    VecD nanT(12 * 2, -5.0); nanT[3] = std::nan("");
    CHECK_THROWS_AS(ice::seaIceFields(nanT, water, cfg), std::invalid_argument);
    VecD infT(12 * 2, -5.0); infT[3] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(ice::seaIceFields(infT, water, cfg), std::invalid_argument);
    CHECK_THROWS_AS(ice::seaIceFields(VecD(12 * 2, -5.0), water, cfg, 0.0),
                    std::invalid_argument); // month_days <= 0
    CHECK_THROWS_AS(ice::seaIceFields(VecD(12 * 2, -5.0), water, cfg,
                                      std::nan("")),
                    std::invalid_argument);

    // Determinism: two identical runs match.
    VecD t(12 * 2, -5.0);
    auto a = ice::seaIceFields(t, water, cfg);
    auto b = ice::seaIceFields(t, water, cfg);
    CHECK(a.ice_fraction == b.ice_fraction);
    CHECK(a.ice_thickness_m == b.ice_thickness_m);
    CHECK(a.ice_bridge_mask == b.ice_bridge_mask);
    CHECK(a.flow_mask_month == b.flow_mask_month);
    CHECK(a.ice_fraction_annual == b.ice_fraction_annual);
    CHECK(a.flow_mask_annual == b.flow_mask_annual);
}

// ===========================================================================
// ALBEDO
// ===========================================================================

TEST_CASE("albedo constants and sigmoid midpoints") {
    CHECK(alb::ALBEDO_OCEAN == 0.06);
    CHECK(alb::ALBEDO_ICE == 0.62);
    CHECK(alb::ALBEDO_LAND_DEFAULT == 0.16);
    CHECK(alb::ICE_SIGMA_K == 2.5);
    CHECK(alb::SEA_ICE_THRESHOLD_C == -2.0);
    CHECK(alb::LAND_ICE_THRESHOLD_C == 0.0);
    CHECK(alb::CLOUD_ALBEDO == 0.50);
    CHECK(alb::DEFAULT_CLOUDINESS == 0.5);

    // Sea at T=-2: midpoint between ocean and ice = 0.34.
    auto sea = alb::surfaceAlbedo(dv({-2.0}), wv({1}));
    REQUIRE(sea.size() == 1);
    CHECK(close(sea[0], 0.34, 1e-12));
    // Land at T=0: midpoint between land and ice = 0.39.
    auto land = alb::surfaceAlbedo(dv({0.0}), wv({0}));
    CHECK(close(land[0], 0.39, 1e-12));
    // Warm/cold tails approach ocean / ice (golden Python values).
    auto warm = alb::surfaceAlbedo(dv({10.0}), wv({1}));
    auto cold = alb::surfaceAlbedo(dv({-14.0}), wv({1}));
    CHECK(close(warm[0], 0.06457103984576953, 1e-9));
    CHECK(close(cold[0], 0.6154289601542304, 1e-9));
    CHECK(warm[0] > alb::ALBEDO_OCEAN - 1e-9);
    CHECK(cold[0] < alb::ALBEDO_ICE + 1e-9);
}

TEST_CASE("albedo effective formula and default cloud") {
    VecD a = dv({0.30});
    CHECK(close(alb::effectiveAlbedo(a, 0.0)[0], 0.30, 1e-12));
    CHECK(close(alb::effectiveAlbedo(a, 0.25)[0], 0.35, 1e-12));
    CHECK(close(alb::effectiveAlbedo(a, 0.5)[0], 0.40, 1e-12));
    CHECK(close(alb::effectiveAlbedo(a, 1.0)[0], 0.50, 1e-12));
    // Default cloudiness 0.5.
    CHECK(close(alb::effectiveAlbedo(a)[0], 0.40, 1e-12));
    // Cloud field overload.
    VecD cloud = dv({0.25});
    CHECK(close(alb::effectiveAlbedo(a, cloud)[0], 0.35, 1e-12));
}

TEST_CASE("albedo smooth3x3 constant spike and longitude wrap") {
    const int ny = 5, nx = 8;
    VecD flat(static_cast<std::size_t>(ny * nx), 0.4);
    auto sc = alb::smooth3x3(flat, ny, nx);
    for (double x : sc) CHECK(close(x, 0.4, 1e-12));

    // Single spike at (2,2).
    VecD spike = flat;
    spike[static_cast<std::size_t>(2 * nx + 2)] = 0.9;
    auto sm = alb::smooth3x3(spike, ny, nx);
    const double expected = (0.9 + 8.0 * 0.4) / 9.0; // 4.1/9
    CHECK(close(sm[static_cast<std::size_t>(2 * nx + 2)], expected, 1e-12));
    CHECK(sm[static_cast<std::size_t>(2 * nx + 2)] < 0.9);
    CHECK(sm[static_cast<std::size_t>(2 * nx + 2)] > 0.4);

    // Longitude wrap: spike at x=0 smooths the x=nx-1 cell.
    VecD wrap = flat;
    wrap[static_cast<std::size_t>(2 * nx + 0)] = 0.9;
    auto sw = alb::smooth3x3(wrap, ny, nx);
    CHECK(close(sw[static_cast<std::size_t>(2 * nx + (nx - 1))], expected, 1e-12));
}

TEST_CASE("albedo ice_fraction override water and land ignores") {
    // Warm water, no T-ice: fraction 0 -> ocean, 1 -> ice.
    VecD t = dv({10.0, 10.0});
    VecU8 water = wv({1, 1});
    VecD f0 = dv({0.0, 0.0});
    VecD f1 = dv({1.0, 1.0});
    CHECK(close(alb::surfaceAlbedo(t, water, alb::ALBEDO_LAND_DEFAULT,
                                   alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &f0)[0],
                alb::ALBEDO_OCEAN, 1e-12));
    CHECK(close(alb::surfaceAlbedo(t, water, alb::ALBEDO_LAND_DEFAULT,
                                   alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &f1)[1],
                alb::ALBEDO_ICE, 1e-12));

    // Intermediate 0.4 -> linear ocean/ice mix (golden 0.284).
    VecD t5 = dv({5.0, 5.0, 5.0, 5.0, 5.0});
    VecU8 w5 = wv({1, 1, 1, 1, 1});
    VecD mid = dv({0.4, 0.4, 0.4, 0.4, 0.4});
    auto am = alb::surfaceAlbedo(t5, w5, alb::ALBEDO_LAND_DEFAULT,
                                 alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &mid);
    for (double x : am) CHECK(close(x, 0.284, 1e-9));

    // Cold water forced open by ice_fraction=0 overrides the T sigmoid.
    VecD cold = dv({-20.0, -20.0});
    VecD open0 = dv({0.0, 0.0});
    auto ao = alb::surfaceAlbedo(cold, wv({1, 1}), alb::ALBEDO_LAND_DEFAULT,
                                 alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &open0);
    for (double x : ao) CHECK(close(x, alb::ALBEDO_OCEAN, 1e-12));

    // Land cells ignore ice_fraction: identical to no fraction.
    VecD tl = dv({20.0, 0.0, -10.0, 5.0});
    VecU8 landMask = wv({0, 0, 0, 0});
    VecD fracLand = dv({0.0, 0.5, 1.0, 0.7});
    auto landOld = alb::surfaceAlbedo(tl, landMask, 0.2);
    auto landNew = alb::surfaceAlbedo(tl, landMask, 0.2, alb::ALBEDO_OCEAN,
                                       alb::ALBEDO_ICE, &fracLand);
    for (int i = 0; i < 4; ++i) CHECK(close(landOld[i], landNew[i], 1e-12));

    // Clipping of out-of-range fraction.
    VecD outRange = dv({-0.5, 0.3, 2.0});
    VecD clipped = dv({0.0, 0.3, 1.0});
    VecD tw = dv({5.0, 5.0, 5.0});
    VecU8 ww = wv({1, 1, 1});
    auto aOut = alb::surfaceAlbedo(tw, ww, alb::ALBEDO_LAND_DEFAULT,
                                   alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &outRange);
    auto aRef = alb::surfaceAlbedo(tw, ww, alb::ALBEDO_LAND_DEFAULT,
                                   alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &clipped);
    for (int i = 0; i < 3; ++i) CHECK(close(aOut[i], aRef[i], 1e-12));

    // Validation: shape / NaN / inf.
    VecD badShape = dv({0.0, 0.0});
    CHECK_THROWS_AS(alb::surfaceAlbedo(dv({0, 0, 0}), wv({1, 1, 1}),
                                       alb::ALBEDO_LAND_DEFAULT,
                                       alb::ALBEDO_OCEAN, alb::ALBEDO_ICE,
                                       &badShape),
                    std::invalid_argument);
    VecD nanIce = dv({0.0, std::nan(""), 0.0});
    CHECK_THROWS_AS(alb::surfaceAlbedo(dv({0, 0, 0}), wv({1, 1, 1}),
                                       alb::ALBEDO_LAND_DEFAULT,
                                       alb::ALBEDO_OCEAN, alb::ALBEDO_ICE,
                                       &nanIce),
                    std::invalid_argument);
    VecD infIce = dv({0.0, 0.0, std::numeric_limits<double>::infinity()});
    CHECK_THROWS_AS(alb::surfaceAlbedo(dv({0, 0, 0}), wv({1, 1, 1}),
                                       alb::ALBEDO_LAND_DEFAULT,
                                       alb::ALBEDO_OCEAN, alb::ALBEDO_ICE,
                                       &infIce),
                    std::invalid_argument);
    // Scalar land out of [0,1] throws; array land only shape-checked.
    CHECK_THROWS_AS(alb::surfaceAlbedo(dv({1.0}), wv({0}), 1.5),
                    std::invalid_argument);
}

TEST_CASE("albedo cells golden and graph smooth") {
    // 4-cell ring graph: neighbors [[1,3],[0,2],[1,3],[2,0]].
    const std::vector<std::vector<int>> nbr = {{1, 3}, {0, 2}, {1, 3}, {2, 0}};
    VecD tc = dv({10.0, 10.0, 10.0, 10.0});
    VecU8 wc = wv({1, 1, 0, 1});
    VecD ice = dv({1.0, 0.0, 0.0, 0.5});

    // smooth=false, cloud=0 -> equals surface_albedo (golden Python values).
    alb::AlbedoCellsOptions o0;
    o0.cloudiness = 0.0;
    o0.smooth = false;
    o0.iceFraction = &ice;
    auto a0 = alb::albedoCells(tc, wc, &nbr, o0);
    const VecD goldenNoSmooth = dv({0.62, 0.06, 0.168273657, 0.34});
    REQUIRE(a0.size() == 4);
    for (int i = 0; i < 4; ++i)
        CHECK(close(a0[i], goldenNoSmooth[i], 1e-7));

    // smooth=true, cloud=0.5 -> graph smooth then effective (golden).
    alb::AlbedoCellsOptions o1;
    o1.cloudiness = 0.5;
    o1.smooth = true;
    o1.iceFraction = &ice;
    auto a1 = alb::albedoCells(tc, wc, &nbr, o1);
    const VecD goldenSmooth = dv({0.42, 0.391378943, 0.344712276, 0.438045609});
    for (int i = 0; i < 4; ++i)
        CHECK(close(a1[i], goldenSmooth[i], 1e-7));

    // Determinism.
    auto a1b = alb::albedoCells(tc, wc, &nbr, o1);
    CHECK(a1 == a1b);

    // smooth=true without neighbors throws.
    alb::AlbedoCellsOptions oSmooth; // smooth defaults true
    CHECK_THROWS_AS(alb::albedoCells(tc, wc, nullptr, oSmooth),
                    std::invalid_argument);
    // Cloud out of range throws.
    alb::AlbedoCellsOptions oBadCloud;
    oBadCloud.cloudiness = 1.5;
    oBadCloud.smooth = false;
    CHECK_THROWS_AS(alb::albedoCells(tc, wc, &nbr, oBadCloud),
                    std::invalid_argument);
    // Bad ice_fraction shape propagates.
    VecD badIce = dv({1.0, 0.0});
    alb::AlbedoCellsOptions oBadIce;
    oBadIce.smooth = false;
    oBadIce.iceFraction = &badIce;
    CHECK_THROWS_AS(alb::albedoCells(tc, wc, &nbr, oBadIce),
                    std::invalid_argument);

    // smoothCells rejects self / duplicate / out-of-range.
    const std::vector<std::vector<int>> selfRow = {{0, 1}};
    CHECK_THROWS_AS(alb::smoothCells(dv({1.0, 2.0}), selfRow),
                    std::invalid_argument);
    const std::vector<std::vector<int>> dupRow = {{1, 1}, {0}};
    CHECK_THROWS_AS(alb::smoothCells(dv({1.0, 2.0}), dupRow),
                    std::invalid_argument);
    const std::vector<std::vector<int>> oorRow = {{5}, {0}};
    CHECK_THROWS_AS(alb::smoothCells(dv({1.0, 2.0}), oorRow),
                    std::invalid_argument);
}

TEST_CASE("albedo mesh reads CellGraph neighbors") {
    const std::vector<std::vector<int>> nbr = {{1, 3}, {0, 2}, {1, 3}, {2, 0}};
    clim::CellGraph g;
    for (int i = 0; i < 4; ++i) g.area_m2.push_back(1.0);
    g.neighbors = nbr;

    VecD tc = dv({10.0, 10.0, 10.0, 10.0});
    VecU8 wc = wv({1, 1, 0, 1});
    VecD ice = dv({1.0, 0.0, 0.0, 0.5});

    // smooth=false, cloud=0 -> surface.
    alb::AlbedoCellsOptions o0;
    o0.cloudiness = 0.0;
    o0.smooth = false;
    o0.iceFraction = &ice;
    auto m0 = alb::albedoMesh(g, tc, wc, o0);
    auto ref = alb::surfaceAlbedo(tc, wc, alb::ALBEDO_LAND_DEFAULT,
                                  alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &ice);
    for (int i = 0; i < 4; ++i) CHECK(close(m0[i], ref[i], 1e-12));

    // smooth=true (default) uses graph.neighbors -> cells golden.
    alb::AlbedoCellsOptions o1;
    o1.cloudiness = 0.5;
    o1.iceFraction = &ice;
    auto m1 = alb::albedoMesh(g, tc, wc, o1);
    const VecD goldenSmooth = dv({0.42, 0.391378943, 0.344712276, 0.438045609});
    for (int i = 0; i < 4; ++i) CHECK(close(m1[i], goldenSmooth[i], 1e-7));

    // Size mismatch.
    VecD shortT = dv({1.0, 2.0});
    CHECK_THROWS_AS(alb::albedoMesh(g, shortT, wc, o1), std::invalid_argument);
}

TEST_CASE("albedo grid raster pass-through and determinism") {
    const int ny = 4, nx = 6;
    const int n = ny * nx;
    VecD gt(static_cast<std::size_t>(n), 8.0);
    VecU8 gw(static_cast<std::size_t>(n), 1);
    VecD gice(static_cast<std::size_t>(n), 0.0);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < 3; ++i)
            gice[static_cast<std::size_t>(j * nx + i)] = 1.0;

    // smooth=false, cloud=0 -> surface with ice_fraction.
    auto grid0 = alb::albedoGrid(gt, gw, ny, nx, alb::ALBEDO_LAND_DEFAULT, 0.0,
                                 false, alb::ALBEDO_OCEAN, alb::ALBEDO_ICE,
                                 &gice);
    CHECK(close(grid0[0], alb::ALBEDO_ICE, 1e-12));       // col0 ice=1
    CHECK(close(grid0[3], alb::ALBEDO_OCEAN, 1e-12));    // col3 ice=0
    auto ref = alb::surfaceAlbedo(gt, gw, alb::ALBEDO_LAND_DEFAULT,
                                  alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &gice);
    for (int i = 0; i < n; ++i) CHECK(close(grid0[i], ref[i], 1e-12));

    // smooth=true with cloud, deterministic across runs.
    auto g1 = alb::albedoGrid(gt, gw, ny, nx, alb::ALBEDO_LAND_DEFAULT, 0.3,
                              true, alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &gice);
    auto g2 = alb::albedoGrid(gt, gw, ny, nx, alb::ALBEDO_LAND_DEFAULT, 0.3,
                              true, alb::ALBEDO_OCEAN, alb::ALBEDO_ICE, &gice);
    CHECK(g1 == g2);
    for (double x : g1) {
        CHECK(std::isfinite(x));
        CHECK(x >= alb::ALBEDO_OCEAN - 1e-9);
        CHECK(x <= alb::ALBEDO_ICE + 1e-9);
    }
    // NaN ice_fraction propagates as invalid_argument.
    VecD badIce = gice; badIce[5] = std::nan("");
    CHECK_THROWS_AS(alb::albedoGrid(gt, gw, ny, nx, alb::ALBEDO_LAND_DEFAULT,
                                    0.3, true, alb::ALBEDO_OCEAN,
                                    alb::ALBEDO_ICE, &badIce),
                    std::invalid_argument);
}

// ===========================================================================
// INSOLATION
// ===========================================================================

TEST_CASE("insolation daily mean equator pole and eccentricity") {
    const double s0 = ins::S0_DEFAULT;
    // Equator at equinox, tilt 0: S0/pi (golden 433.2197550961391).
    double eq = ins::dailyMeanFlux(0.0, 0.0, 0.0, s0, 0.0);
    CHECK(close(eq, s0 / clim::kPi, 1e-9));
    CHECK(close(eq, 433.2197550961391, 1e-6));

    // North pole polar day: S0 sin(delta), delta=tilt at lambda_s=90.
    double day = ins::dailyMeanFlux(90.0, 90.0, 23.44, s0, 0.0);
    double expectDay = s0 * std::sin(23.44 * clim::kDegToRad);
    CHECK(close(day, expectDay, 1e-6));
    CHECK(close(day, 541.3901585686096, 1e-6));
    // Polar night: zero.
    double night = ins::dailyMeanFlux(90.0, 270.0, 23.44, s0, 0.0);
    CHECK(close(night, 0.0, 1e-9));

    // Eccentricity modulation: perihelion 1/(1-e)^2, aphelion 1/(1+e)^2.
    const double ecc = 0.05;
    double peri = ins::dailyMeanFlux(0.0, 0.0, 0.0, s0, ecc);
    double apo = ins::dailyMeanFlux(0.0, 180.0, 0.0, s0, ecc);
    double base = s0 / clim::kPi; // equator/equinox circular value
    CHECK(close(peri / base, 1.0 / ((1.0 - ecc) * (1.0 - ecc)), 1e-9));
    CHECK(close(apo / base, 1.0 / ((1.0 + ecc) * (1.0 + ecc)), 1e-9));
    CHECK(close(peri / base, 1.10803324099723, 1e-9));
    CHECK(close(apo / base, 0.9070294784580498, 1e-9));
}

TEST_CASE("insolation annual planet mean S0/4 and tilt extremes") {
    const double s0 = ins::S0_DEFAULT;
    const VecD lat = latGrid180();
    // Python test: for tilt 0, 23.44, 90 the area-weighted annual mean is
    // S0/4 within 0.1%; golden means 340.245681 / 340.247882 / 340.251159.
    const double goldenMean[3] = {340.245681, 340.247882, 340.251159};
    const double tilts[3] = {0.0, 23.44, 90.0};
    for (int k = 0; k < 3; ++k) {
        VecD annual = ins::annualMeanFlux(lat, tilts[k], s0, 0.0);
        REQUIRE(annual.size() == 180);
        for (double x : annual) CHECK(std::isfinite(x));
        double mean = ins::areaMeanZonal(annual, lat);
        CHECK(close(mean, goldenMean[k], 1e-3));
        CHECK(std::abs(mean - s0 / 4.0) <= 0.001 * s0 / 4.0);
        if (tilts[k] == 90.0) {
            double mn = annual[0], mx = annual[0];
            for (double x : annual) { mn = std::min(mn, x); mx = std::max(mx, x); }
            CHECK(mn >= -1e-9);
            CHECK(mx <= s0 + 1e-9);
        }
    }

    // Tilt 0 zonal analytic: monthly == S0 cos(lat)/pi, all months equal.
    VecD monthly0 = ins::monthlyMeanFlux(lat, 0.0, s0, 0.0);
    REQUIRE(monthly0.size() == 12 * 180);
    for (int j = 0; j < 180; ++j) {
        double expect = s0 * std::cos(lat[static_cast<std::size_t>(j)] *
                                      clim::kDegToRad) / clim::kPi;
        for (int m = 0; m < 12; ++m) {
            double v = monthly0[static_cast<std::size_t>(m) * 180 +
                                static_cast<std::size_t>(j)];
            CHECK(close(v, expect, 1e-6 * s0));
        }
    }
}

TEST_CASE("insolation tidal locked cells and grid") {
    const double s0 = ins::S0_DEFAULT;
    // 5 lat x 4 lon raster from the Python test (subsolar phi0=15, lam0=30).
    VecD lat5 = dv({45.0, 15.0, 0.0, -15.0, -45.0});
    VecD lon4 = dv({30.0, 100.0, -150.0, 0.0});
    VecD grid = ins::tidalLockedGrid(lat5, lon4, 15.0, 30.0, s0);
    REQUIRE(grid.size() == 20);
    // Row-major (ny=5, nx=4): flat j*4+i == Python grid[j,i].
    CHECK(close(grid[1 * 4 + 0], s0, 1e-9));    // grid[1,0] subsolar point
    CHECK(close(grid[3 * 4 + 2], 0.0, 1e-9));   // grid[3,2] antisolar point
    // grid[0,1] (lat 45, lon 100): S0 max(0, cos(45-15) cos(100-30)).
    double expected = s0 * std::max(
        0.0, std::cos((45.0 - 15.0) * clim::kDegToRad) *
                 std::cos((100.0 - 30.0) * clim::kDegToRad));
    CHECK(close(grid[0 * 4 + 1], expected, 1e-9));
    CHECK(close(grid[0 * 4 + 1], 403.12565864011856, 1e-6));
    for (double x : grid) {
        CHECK(std::isfinite(x));
        CHECK(x >= -1e-12);
        CHECK(x <= s0 + 1e-12);
    }

    // Cell (N,) parallel form: subsolar cell -> S0, antisolar cell -> 0.
    VecD cells = ins::tidalLockedCells(dv({15.0, -15.0}),
                                       dv({30.0, -150.0}), 15.0, 30.0, s0);
    REQUIRE(cells.size() == 2);
    CHECK(close(cells[0], s0, 1e-9));
    CHECK(close(cells[1], 0.0, 1e-9));
}

TEST_CASE("insolation monthly and annual cells golden") {
    const double s0 = ins::S0_DEFAULT;
    VecD lat = dv({0.0, 45.0, -45.0});
    VecD lon = dv({0.0, 90.0, -90.0});

    VecD monthly = ins::monthlyFluxCells(lat, lon, 23.44, s0, 0.0);
    REQUIRE(monthly.size() == 12 * 3);
    // Month 0 (sector [0,30)) golden m0 values.
    const VecD goldenM0 = dv({430.247002, 355.335291, 257.364478});
    for (int j = 0; j < 3; ++j)
        CHECK(close(monthly[static_cast<std::size_t>(j)], goldenM0[j], 1e-4));

    VecD annual = ins::annualFluxCells(lat, lon, 23.44, s0, 0.0);
    const VecD goldenAnnual = dv({415.536836, 306.902599, 306.902599});
    REQUIRE(annual.size() == 3);
    for (int j = 0; j < 3; ++j)
        CHECK(close(annual[j], goldenAnnual[j], 1e-4));

    // insolationCells returns both and annual == mean of monthly.
    auto res = ins::insolationCells(lat, lon, 23.44, s0, 0.0);
    CHECK(res.monthly.size() == 12 * 3);
    CHECK(res.annual.size() == 3);
    for (int j = 0; j < 3; ++j) {
        double mean = 0.0;
        for (int m = 0; m < 12; ++m)
            mean += res.monthly[static_cast<std::size_t>(m) * 3 +
                               static_cast<std::size_t>(j)];
        mean /= 12.0;
        CHECK(close(res.annual[j], mean, 1e-12));
        CHECK(close(res.annual[j], annual[j], 1e-12));
    }

    // Tidal-lock cells: same constant field all 12 months, annual = that.
    VecD tl = ins::monthlyFluxCells(lat, lon, 23.44, s0, 0.0,
                                    /*tidalLock=*/true, 15.0, 30.0);
    VecD tlAnnual = ins::annualFluxCells(lat, lon, 23.44, s0, 0.0,
                                         /*tidalLock=*/true, 15.0, 30.0);
    VecD sub = ins::tidalLockedCells(lat, lon, 15.0, 30.0, s0);
    for (int m = 0; m < 12; ++m)
        for (int j = 0; j < 3; ++j)
            CHECK(close(tl[static_cast<std::size_t>(m) * 3 +
                          static_cast<std::size_t>(j)],
                        sub[j], 1e-12));
    for (int j = 0; j < 3; ++j)
        CHECK(close(tlAnnual[j], sub[j], 1e-12));

    // Determinism.
    VecD again = ins::monthlyFluxCells(lat, lon, 23.44, s0, 0.0);
    CHECK(monthly == again);
}

TEST_CASE("insolation area mean grid matches zonal and validation") {
    VecD lat = dv({0.0, 30.0, -30.0});
    VecD zonal = dv({400.0, 300.0, 310.0});
    double zmean = ins::areaMeanZonal(zonal, lat);

    const int ny = 3, nx = 5;
    VecD grid(static_cast<std::size_t>(ny * nx), 0.0);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            grid[static_cast<std::size_t>(j * nx + i)] = zonal[j];
    double gmean = ins::areaMeanGrid(grid, lat, ny, nx);
    CHECK(close(gmean, zmean, 1e-10));

    // Validation.
    VecD badLat = dv({0.0, 95.0}); // out of [-90,90]
    VecD lon = dv({0.0, 0.0});
    CHECK_THROWS_AS(ins::tidalLockedCells(badLat, lon), std::invalid_argument);
    VecD mismatchLon = dv({0.0});
    CHECK_THROWS_AS(ins::tidalLockedCells(lat, mismatchLon),
                    std::invalid_argument);
    CHECK_THROWS_AS(ins::areaMeanZonal(dv({1.0, 2.0}), lat),
                    std::invalid_argument);
    CHECK_THROWS_AS(ins::monthlyFluxCells(VecD(), VecD(), 23.44),
                    std::invalid_argument);
}
