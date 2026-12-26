#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W28c: C++ port golden tests for climate/solver.hpp and climate/sampling.hpp.
// Golden numbers were produced by the Python reference
// (tools/planet-gen/planetgen/climate/{solver,sampling}.py) on the small
// 8-cell synthetic mesh (4 longitude sectors x 2 latitude belts, R = 6371 km)
// and the default 4x8 raster grid.

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/climate/sampling.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace clim = riftfall::sgm::climate;

namespace {

constexpr double kRadiusM = 6371000.0;

// 8-cell synthetic mesh from test_climate_sampling.py.
clim::CellGraph makeSmallGraph() {
    static const double kLon[4] = {-135.0, -45.0, 45.0, 135.0};
    static const double kLat[8] = {45.0, 45.0, 45.0, 45.0, -45.0, -45.0, -45.0, -45.0};
    static const int kPairs[12][2] = {{0, 1}, {0, 3}, {0, 4}, {1, 2}, {1, 5}, {2, 3},
                                      {2, 6}, {3, 7}, {4, 5}, {4, 7}, {5, 6}, {6, 7}};
    clim::CellGraph g;
    g.radius_m = kRadiusM;
    const double cell_area = (4.0 * clim::kPi * (kRadiusM * kRadiusM)) / 8.0;
    for (int i = 0; i < 8; ++i) {
        g.area_m2.push_back(cell_area);
        g.center_lon_deg.push_back(kLon[i % 4]);
        g.center_lat_deg.push_back(kLat[i]);
    }
    for (const auto& pair : kPairs) {
        const int a = pair[0];
        const int b = pair[1];
        const clim::Vec3 va = clim::lonLatToXyz(kLon[a % 4], kLat[a]);
        const clim::Vec3 vb = clim::lonLatToXyz(kLon[b % 4], kLat[b]);
        double dot = va.x * vb.x + va.y * vb.y + va.z * vb.z;
        if (dot > 1.0) dot = 1.0;
        if (dot < -1.0) dot = -1.0;
        const double length_m = kRadiusM * std::acos(dot);
        g.edge_a.push_back(a);
        g.edge_b.push_back(b);
        g.edge_length_m.push_back(length_m);
        g.edge_shared_m.push_back(0.5 * length_m);
    }
    return g;
}

const std::vector<double>& goldenFlux() {
    static const std::vector<double> v = {
        0.8892343316980014,  1.203635856899898,   1.0337646684707773,
        0.44165310213844444, -0.31817730050508347, -0.9161372863259608,
        -1.0999333910562332, -0.8104669021939573, -0.2070221759755233,
        0.4098536435119401,  0.7412982913997841,  0.6315267960615144};
    return v;
}

const std::vector<double>& goldenRhs() {
    static const std::vector<double> v = {
        0.6935218727725498,  0.996038774638389,   0.9120203876989831,   0.6310921295306162,
        0.3711225372604017,  0.21205500216453738, 0.06400404032841642, -0.21324105213343192};
    return v;
}

std::vector<clim::Vec3> smallGraphXyz() {
    const auto g = makeSmallGraph();
    std::vector<clim::Vec3> xyz;
    for (int i = 0; i < g.nCells(); ++i) {
        xyz.push_back(clim::lonLatToXyz(g.center_lon_deg[static_cast<std::size_t>(i)],
                                        g.center_lat_deg[static_cast<std::size_t>(i)]));
    }
    return xyz;
}

std::vector<double> smallPhi() {
    const auto xyz = smallGraphXyz();
    std::vector<double> phi;
    for (const auto& x : xyz) phi.push_back(0.7 * x.x + 0.3 * x.y + 0.2 * x.z * x.z);
    return phi;
}

clim::Vec3Field smallRotation() {
    const auto xyz = smallGraphXyz();
    clim::Vec3Field rot;
    for (const auto& x : xyz) rot.push_back({-x.y, x.x, 0.0});
    return rot;
}

void checkVecApprox(const std::vector<double>& got, const std::vector<double>& exp, double rel,
                    double abs_tol = 0.0) {
    REQUIRE(got.size() == exp.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        const double tol = std::max(abs_tol, rel * std::max(1.0, std::fabs(exp[i])));
        INFO("index " << i << " got=" << got[i] << " exp=" << exp[i]);
        CHECK(std::fabs(got[i] - exp[i]) <= tol);
    }
}

double maxAbs(const std::vector<double>& v) {
    double m = 0.0;
    for (double x : v) m = std::max(m, std::fabs(x));
    return m;
}

std::vector<double> makeHeightRows() {
    return {
        2026.9715916530652,  2151.2356603649937,  2326.9715916530654,  2451.2356603649937,
        2451.2356603649937,  2326.9715916530654,  2151.2356603649937,  2026.9715916530652,
        1294.0147115361074,  1594.0147115361076,  2018.2787802480361,  2318.278780248036,
        2318.278780248036,   2018.2787802480361,  1594.0147115361076,  1294.0147115361074,
        681.721219751964,    981.721219751964,    1405.9852884638926,  1705.9852884638926,
        1705.9852884638926,  1405.9852884638926,  981.721219751964,    681.721219751964,
        548.7643396350063,   673.0284083469348,   848.7643396350063,   973.0284083469348,
        973.0284083469348,   848.7643396350063,   673.0284083469348,   548.7643396350063};
}

clim::Raster makeHeightRaster4x8() {
    return clim::Raster(4, 8, makeHeightRows());
}

clim::Raster makeWaterRaster4x8() {
    std::vector<double> w(32, 0.0);
    for (int j = 0; j < 4; j += 2) {
        for (int i = 0; i < 8; i += 3) {
            w[static_cast<std::size_t>(j) * 8 + static_cast<std::size_t>(i)] = 1.0;
        }
    }
    return clim::Raster(4, 8, w);
}

double analyticTemperature(double lat_deg) {
    return 1.0 + 0.1 * std::sin(lat_deg * clim::kDegToRad);
}

clim::Lake makeLake(std::vector<std::pair<int, int>> cells) {
    clim::Lake lake;
    lake.cells = std::move(cells);
    return lake;
}

} // namespace

// ── solver: constants / operators / golden ──────────────────────────────────

TEST_CASE("climate solver golden operators on small CellGraph") {
    const auto g = makeSmallGraph();
    const auto ops = clim::meshGraph(g);
    CHECK(ops.n_cells == 8);
    CHECK(ops.n_edges == 12);
    CHECK(ops.conductance[0] == doctest::Approx(0.5).epsilon(1e-12));
    for (int i = 0; i < 8; ++i) CHECK(ops.diag[static_cast<std::size_t>(i)] == doctest::Approx(1.5));

    const std::vector<double> phi = smallPhi();
    checkVecApprox(phi, {-0.39999999999999997, 0.30000000000000004, 0.6000000000000001,
                         -0.09999999999999992, -0.39999999999999997, 0.30000000000000004,
                         0.6000000000000001, -0.09999999999999992},
                   1e-12);

    // edge difference / gradient (golden)
    checkVecApprox(clim::edgeDifference(ops, phi),
                   {0.7, 0.30000000000000004, 0.0, 0.30000000000000004, 0.0, -0.7, 0.0, 0.0,
                    0.7, 0.30000000000000004, 0.30000000000000004, -0.7},
                   1e-12);
    checkVecApprox(clim::gradient(ops, phi),
                   {0.35, 0.15000000000000002, 0.0, 0.15000000000000002, 0.0, -0.35, 0.0, 0.0,
                    0.35, 0.15000000000000002, 0.15000000000000002, -0.35},
                   1e-12);
    const auto eg = clim::edgeGradient(ops, phi);
    const auto ed = clim::edgeDifference(ops, phi);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        CHECK(eg[ki] == doctest::Approx(ed[ki] / ops.length_m[ki]).epsilon(1e-14));
    }

    // weighted laplacian of this harmonic-ish phi is ~0 (golden extrema ~7.8e-15)
    const auto lap = clim::weightedLaplacian(ops, phi);
    CHECK(maxAbs(lap) <= 1e-13);
    // div(gradient(phi)) == weighted_laplacian(phi)
    const auto div_grad = clim::divergence(ops, clim::gradient(ops, phi));
    for (std::size_t i = 0; i < lap.size(); ++i) CHECK(div_grad[i] == doctest::Approx(lap[i]).epsilon(1e-15));

    // laplacian alias
    const auto lap2 = clim::laplacian(ops, phi);
    for (std::size_t i = 0; i < lap.size(); ++i) CHECK(lap[i] == lap2[i]);

    // divergence golden (flux literal)
    const auto div = clim::divergence(ops, goldenFlux());
    checkVecApprox(div,
                   {-4.903905336298999e-14, 1.2010380212485376e-14, 3.8547656853156713e-14,
                    1.7220810830550605e-14, 1.3032598766554708e-14, -1.986412052011163e-14,
                    -1.552998807402664e-14, 3.621715294380862e-15},
                   1e-9, 1e-25);

    // conservation: sum A_i div_i == 0 within machine precision of sum|F|
    double sum_a_div = 0.0;
    double sum_flux = 0.0;
    for (int i = 0; i < ops.n_cells; ++i) sum_a_div += ops.area[static_cast<std::size_t>(i)] * div[static_cast<std::size_t>(i)];
    for (double f : goldenFlux()) sum_flux += std::fabs(f);
    CHECK(std::fabs(sum_a_div) <= 1e-12 * sum_flux);

    // adjointness <div F, phi>_A == <F, edgeDifference(phi)>
    double lhs = 0.0;
    double rhs = 0.0;
    for (int i = 0; i < ops.n_cells; ++i) {
        lhs += ops.area[static_cast<std::size_t>(i)] * div[static_cast<std::size_t>(i)] *
               phi[static_cast<std::size_t>(i)];
    }
    const auto diff_phi = clim::edgeDifference(ops, phi);
    for (int k = 0; k < ops.n_edges; ++k) {
        rhs += goldenFlux()[static_cast<std::size_t>(k)] * diff_phi[static_cast<std::size_t>(k)];
    }
    CHECK(std::fabs(lhs - rhs) <= 1e-11 * std::max({std::fabs(lhs), std::fabs(rhs), 1.0}));

    // constant field -> zero laplacian
    const std::vector<double> const_field(8, 3.25);
    const auto lap_c = clim::weightedLaplacian(ops, const_field);
    CHECK(maxAbs(lap_c) == 0.0);

    // validation
    CHECK_THROWS_AS(clim::divergence(ops, std::vector<double>(8, 0.0)), std::invalid_argument);
    CHECK_THROWS_AS(clim::edgeDifference(ops, std::vector<double>(12, 0.0)), std::invalid_argument);
    std::vector<double> bad = goldenRhs();
    bad[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(clim::weightedLaplacian(ops, bad), std::invalid_argument);

    // empty mesh rejected
    clim::CellGraph empty;
    CHECK_THROWS_AS(clim::meshGraph(empty), std::invalid_argument);
}

// ── solver: golden poisson / project_flux ───────────────────────────────────

TEST_CASE("climate solver golden Poisson and projection") {
    const auto g = makeSmallGraph();
    const auto ops = clim::meshGraph(g);
    const auto phi = smallPhi();
    const auto flux = goldenFlux();
    const auto rhs = goldenRhs();

    // Poisson golden
    const auto r = clim::poissonSolve(ops, rhs);
    checkVecApprox(r.phi,
                   {19964910277932.457, 33984164329547.727, 25517871369674.062, 9753934305258.809,
                    -13834541729412.7, -12097243535862.973, -25037740861443.91,
                    -38251354155693.47},
                   1e-9);
    CHECK(r.iterations == 3);
    CHECK(r.converged == true);
    CHECK(r.method == "cg-jacobi");
    CHECK(r.tol == doctest::Approx(1e-10));
    CHECK(r.max_iter == 2000);
    CHECK(r.rhs_mean == doctest::Approx(0.4583267115325577).epsilon(1e-12));
    CHECK(r.rel_residual <= 1e-12);
    CHECK(r.rel_residual <= r.tol);
    CHECK(r.rhs_norm == doctest::Approx(71422824403185.31).epsilon(1e-12));

    // A-weighted mean of phi == 0
    double sum_ap = 0.0;
    double sum_a = 0.0;
    for (int i = 0; i < ops.n_cells; ++i) {
        sum_ap += ops.area[static_cast<std::size_t>(i)] * r.phi[static_cast<std::size_t>(i)];
        sum_a += ops.area[static_cast<std::size_t>(i)];
    }
    CHECK(std::fabs(sum_ap / sum_a) <= 1e-12 * maxAbs(r.phi));

    // preconditioner "none"
    const auto rn = clim::poissonSolve(ops, rhs, clim::kSolverDefaultTol, 2000, "none");
    checkVecApprox(rn.phi,
                   {19964910277932.453, 33984164329547.723, 25517871369674.06, 9753934305258.809,
                    -13834541729412.7, -12097243535862.97, -25037740861443.914,
                    -38251354155693.47},
                   1e-9);
    CHECK(rn.method == "cg");
    CHECK(rn.converged == true);
    CHECK(rn.iterations == 3);

    // max_iter exhausted (golden)
    const auto rl = clim::poissonSolve(ops, rhs, 1e-15, 1);
    checkVecApprox(rl.phi,
                   {13452947425674.553, 30756636645821.105, 25950862001790.652, 9882023393036.395,
                    -4987998756426.782, -14086515815596.77, -22554894992282.05,
                    -38413059902017.12},
                   1e-9);
    CHECK(rl.iterations == 1);
    CHECK(rl.converged == false);
    CHECK(rl.rel_residual > 0.3);

    // project_flux golden
    const auto p = clim::projectFlux(ops, flux);
    checkVecApprox(p.flux,
                   {-0.13369620799832105, -0.13104869946763076, 0.2647449074659525,
                    -0.4019139598046857, 0.26821775180636426, -0.38432424105403695,
                    -0.01758971875064841, -0.515372940521668, 0.12546209764442684,
                    0.13928280982152552, 0.39367984945079104, 0.37609013070014274},
                   1e-9);
    checkVecApprox(p.phi,
                   {-1.8133531175305275, 0.23250796186211728, 1.9196420857483776,
                    0.85601599520453, -0.2753135955208779, -0.9402821427607782,
                    -0.2450452588627921, 0.2658280718599513},
                   1e-9);
    CHECK(p.iterations == 3);
    CHECK(p.converged == true);
    CHECK(p.method == "cg-jacobi");
    CHECK(std::fabs(p.rhs_mean) <= 1e-20);

    // divergence after projection ~0
    const auto div_before = clim::divergence(ops, flux);
    const auto div_after = clim::divergence(ops, p.flux);
    const double max0 = maxAbs(div_before);
    const double max1 = maxAbs(div_after);
    CHECK(max1 <= 1e-8 * max0);
    CHECK(max1 <= 1e-25);
    CHECK(max0 > 0.0);

    // idempotence
    const auto p2 = clim::projectFlux(ops, p.flux);
    double diff2 = 0.0;
    for (std::size_t k = 0; k < p.flux.size(); ++k) {
        diff2 = std::max(diff2, std::fabs(p2.flux[k] - p.flux[k]));
    }
    CHECK(diff2 <= 1e-8 * std::max(1.0, maxAbs(p.flux)));

    // gradient projects to ~0
    const auto grad = clim::gradient(ops, phi);
    const auto pg = clim::projectFlux(ops, grad);
    CHECK(maxAbs(pg.flux) <= 1e-8 * maxAbs(grad));
    CHECK(pg.converged == true);

    // zero flux
    const auto pz = clim::projectFlux(ops, std::vector<double>(12, 0.0));
    CHECK(pz.iterations == 0);
    CHECK(pz.converged == true);
    CHECK(maxAbs(pz.flux) == 0.0);
    CHECK(maxAbs(pz.phi) == 0.0);

    // cell-graph overload matches operators overload
    const auto p_graph = clim::projectFlux(g, flux);
    REQUIRE(p_graph.flux.size() == p.flux.size());
    for (std::size_t k = 0; k < p.flux.size(); ++k) CHECK(p_graph.flux[k] == p.flux[k]);
}

// ── solver: velocity conversion + projection ────────────────────────────────

TEST_CASE("climate solver velocity flux roundtrip and projection") {
    const auto g = makeSmallGraph();
    const auto ops = clim::meshGraph(g);
    const auto rot = smallRotation();

    const auto flux = clim::velocityToFlux(g, rot);
    checkVecApprox(flux,
                   {1925952.6249227005, -1925952.6249227012, 0.0, 1925952.6249227007, 0.0,
                    1925952.6249227005, 0.0, 0.0, 1925952.6249227005, -1925952.6249227012,
                    1925952.6249227007, 1925952.6249227005},
                   1e-9, 1e-6);

    // rotation roundtrip velocity -> flux -> velocity is exact
    const auto vel_rt = clim::fluxToVelocity(g, flux);
    REQUIRE(vel_rt.size() == rot.size());
    double max_rt = 0.0;
    for (std::size_t i = 0; i < rot.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            max_rt = std::max(max_rt,
                              std::fabs(vel_rt[i][static_cast<std::size_t>(c)] - rot[i][static_cast<std::size_t>(c)]));
        }
    }
    CHECK(max_rt <= 1e-12);

    // arbitrary flux -> velocity golden + tangentiality
    const auto f2v = clim::fluxToVelocity(g, goldenFlux());
    static const double kF2V[8][3] = {
        {5.876455884113243e-09, 8.749879724739445e-08, 6.60262746842995e-08},
        {1.7692025597432098e-07, 1.6859380719996462e-07, -5.8876883915497994e-09},
        {6.614426303193092e-08, -5.703742327942382e-08, -6.439508144176993e-09},
        {3.0882280170475924e-07, 2.4149528914416214e-07, 4.760774069202064e-08},
        {-7.563501825359459e-09, 1.525847311853622e-07, -1.0254549469646759e-07},
        {3.918940225276384e-08, 9.951497409338443e-08, -4.265662092745907e-08},
        {-1.0655493379871664e-07, 2.49846638518359e-07, 1.013225360950395e-07},
        {-1.3143676830321397e-07, 7.388780534300836e-08, 1.451863983694805e-07}};
    for (std::size_t i = 0; i < f2v.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            CHECK(std::fabs(f2v[i][static_cast<std::size_t>(c)] - kF2V[i][c]) <= 1e-10);
        }
    }
    // tangentiality: V . x == 0
    for (int i = 0; i < g.nCells(); ++i) {
        const clim::Vec3 x = clim::lonLatToXyz(g.center_lon_deg[static_cast<std::size_t>(i)],
                                               g.center_lat_deg[static_cast<std::size_t>(i)]);
        const auto& v = f2v[static_cast<std::size_t>(i)];
        const double radial = v[0] * x.x + v[1] * x.y + v[2] * x.z;
        CHECK(std::fabs(radial) <= 1e-12 * std::max(1.0, maxAbs({v[0], v[1], v[2]})));
    }

    // projectVelocity on rotation
    const auto pv = clim::projectVelocity(g, rot);
    CHECK(pv.converged == true);
    CHECK(pv.iterations >= 1);
    CHECK(pv.iterations <= 2);
    CHECK(pv.method == "cg-jacobi");
    REQUIRE(pv.velocity.size() == rot.size());
    double max_vdiff = 0.0;
    for (std::size_t i = 0; i < rot.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            max_vdiff = std::max(
                max_vdiff,
                std::fabs(pv.velocity[i][static_cast<std::size_t>(c)] - rot[i][static_cast<std::size_t>(c)]));
        }
    }
    CHECK(max_vdiff <= 1e-9);
    const auto div_after = clim::divergence(ops, pv.flux);
    CHECK(maxAbs(div_after) <= 1e-8 * std::max(1e-30, maxAbs(clim::divergence(g, clim::velocityToFlux(g, rot)))));

    // zero velocity
    const clim::Vec3Field zero_vel(8, {0.0, 0.0, 0.0});
    const auto pz = clim::projectVelocity(g, zero_vel);
    CHECK(pz.iterations == 0);
    CHECK(maxAbs(pz.flux) == 0.0);
    double max_zv = 0.0;
    for (const auto& v : pz.velocity) max_zv = std::max({max_zv, std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2])});
    CHECK(max_zv == 0.0);

    // validation
    CHECK_THROWS_AS(clim::velocityToFlux(g, clim::Vec3Field(2, {0.0, 0.0, 0.0})),
                    std::invalid_argument);
    clim::Vec3Field bad_vel = rot;
    bad_vel[0][0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(clim::velocityToFlux(g, bad_vel), std::invalid_argument);
    CHECK_THROWS_AS(clim::projectVelocity(g, bad_vel), std::invalid_argument);
    CHECK_THROWS_AS(clim::fluxToVelocity(g, std::vector<double>(13, 0.0)), std::invalid_argument);
}

// ── solver: edge cases, determinism, validation ─────────────────────────────

TEST_CASE("climate solver edge cases and determinism") {
    const auto g = makeSmallGraph();
    const auto ops = clim::meshGraph(g);
    const auto rhs = goldenRhs();
    const auto phi = smallPhi();

    // zero rhs
    const auto r0 = clim::poissonSolve(ops, std::vector<double>(8, 0.0));
    CHECK(r0.iterations == 0);
    CHECK(r0.converged == true);
    CHECK(r0.rel_residual == 0.0);
    CHECK(r0.rhs_mean == 0.0);
    CHECK(maxAbs(r0.phi) == 0.0);

    // constant rhs -> null mode
    const auto rc = clim::poissonSolve(ops, std::vector<double>(8, 2.5));
    CHECK(rc.iterations == 0);
    CHECK(rc.converged == true);
    CHECK(rc.rhs_mean == doctest::Approx(2.5).epsilon(1e-12));
    CHECK(maxAbs(rc.phi) <= 1e-14);

    // shift rhs by constant does not change phi
    std::vector<double> shifted = rhs;
    for (double& v : shifted) v += 7.0;
    const auto ra = clim::poissonSolve(ops, rhs);
    const auto rb = clim::poissonSolve(ops, shifted);
    CHECK(rb.rhs_mean == doctest::Approx(7.0 + 0.4583267115325577).epsilon(1e-12));
    for (std::size_t i = 0; i < ra.phi.size(); ++i) {
        CHECK(std::fabs(ra.phi[i] - rb.phi[i]) <= 1e-12 * std::max(1.0, std::fabs(ra.phi[i])));
    }

    // x0 = exact discrete solution -> 0 iterations
    const auto rx = clim::poissonSolve(ops, rhs, clim::kSolverDefaultTol, 2000,
                                       clim::kSolverDefaultPreconditioner, &ra.phi);
    CHECK(rx.iterations == 0);
    CHECK(rx.converged == true);

    // x0 validation
    std::vector<double> bad_x0(7, 0.0);
    CHECK_THROWS_AS(clim::poissonSolve(ops, rhs, clim::kSolverDefaultTol, 2000, "jacobi", &bad_x0),
                    std::invalid_argument);

    // parameter validation
    CHECK_THROWS_AS(clim::poissonSolve(ops, rhs, 0.0, 2000), std::invalid_argument);
    CHECK_THROWS_AS(clim::poissonSolve(ops, rhs, 1e-10, -1), std::invalid_argument);
    CHECK_THROWS_AS(clim::poissonSolve(ops, rhs, 1e-10, 2000, "bad"), std::invalid_argument);
    CHECK_THROWS_AS(clim::poissonSolve(ops, std::vector<double>(7, 0.0)), std::invalid_argument);
    std::vector<double> bad_rhs = rhs;
    bad_rhs[3] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(clim::poissonSolve(ops, bad_rhs), std::invalid_argument);

    // determinism: bitwise equal repeated calls
    const auto p1 = clim::projectFlux(g, goldenFlux());
    const auto p2 = clim::projectFlux(g, goldenFlux());
    REQUIRE(p1.phi.size() == p2.phi.size());
    for (std::size_t i = 0; i < p1.phi.size(); ++i) CHECK(p1.phi[i] == p2.phi[i]);
    REQUIRE(p1.flux.size() == p2.flux.size());
    for (std::size_t k = 0; k < p1.flux.size(); ++k) CHECK(p1.flux[k] == p2.flux[k]);
    CHECK(p1.iterations == p2.iterations);
    CHECK(p1.rel_residual == p2.rel_residual);

    const auto rot = smallRotation();
    const auto v1 = clim::projectVelocity(g, rot);
    const auto v2 = clim::projectVelocity(g, rot);
    for (std::size_t i = 0; i < v1.velocity.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            CHECK(v1.velocity[i][static_cast<std::size_t>(c)] ==
                  v2.velocity[i][static_cast<std::size_t>(c)]);
        }
    }

    // small-N (freq=1-like) graph: 4-cell ring has 4 edges; still solves
    clim::CellGraph ring;
    ring.radius_m = 1.0;
    for (int i = 0; i < 4; ++i) {
        ring.area_m2.push_back(1.0);
        ring.center_lon_deg.push_back(90.0 * static_cast<double>(i));
        ring.center_lat_deg.push_back(0.0);
    }
    for (int i = 0; i < 4; ++i) {
        ring.edge_a.push_back(i);
        ring.edge_b.push_back((i + 1) % 4 == 0 ? 0 : i + 1);
        ring.edge_length_m.push_back(1.0);
        ring.edge_shared_m.push_back(1.0);
    }
    const std::vector<double> ring_rhs = {1.0, -1.0, 0.5, -0.5};
    const auto rr = clim::poissonSolve(ring, ring_rhs);
    CHECK(rr.converged == true);
    CHECK(rr.phi.size() == 4);
    for (double v : rr.phi) CHECK(std::isfinite(v));
}

// ── sampling: grid convention, raster lookup ────────────────────────────────

TEST_CASE("climate sampling default centers and grid preparation") {
    const auto lat = clim::defaultLatCenters(12);
    const auto lon = clim::defaultLonCenters(24);
    REQUIRE(lat.size() == 12);
    REQUIRE(lon.size() == 24);
    CHECK(lat.front() == doctest::Approx(82.5).epsilon(1e-12));
    CHECK(lat.back() == doctest::Approx(-82.5).epsilon(1e-12));
    for (std::size_t j = 1; j < lat.size(); ++j) CHECK(lat[j] < lat[j - 1]);
    CHECK(lon.front() == doctest::Approx(-172.5).epsilon(1e-12));
    CHECK(lon.back() == doctest::Approx(172.5).epsilon(1e-12));
    for (std::size_t i = 1; i < lon.size(); ++i) CHECK(lon[i] > lon[i - 1]);

    CHECK_THROWS_AS(clim::defaultLatCenters(1), std::invalid_argument);
    CHECK_THROWS_AS(clim::defaultLatCenters(0), std::invalid_argument);
    CHECK_THROWS_AS(clim::defaultLatCenters(-2), std::invalid_argument);
    CHECK_THROWS_AS(clim::defaultLonCenters(1), std::invalid_argument);
    CHECK_THROWS_AS(clim::defaultLonCenters(0), std::invalid_argument);
    CHECK_THROWS_AS(clim::defaultLonCenters(-2), std::invalid_argument);

    const auto grid = clim::prepareGrid(4, 8);
    checkVecApprox(grid.lat, {67.5, 22.5, -22.5, -67.5}, 1e-12);
    checkVecApprox(grid.lon, {-157.5, -112.5, -67.5, -22.5, 22.5, 67.5, 112.5, 157.5}, 1e-12);

    std::vector<double> bad_lat = grid.lat;
    std::swap(bad_lat[0], bad_lat[3]);
    CHECK_THROWS_AS(clim::prepareGrid(4, 8, &bad_lat, nullptr), std::invalid_argument);
    std::vector<double> bad_lon = grid.lon;
    std::swap(bad_lon[0], bad_lon[7]);
    CHECK_THROWS_AS(clim::prepareGrid(4, 8, nullptr, &bad_lon), std::invalid_argument);
    std::vector<double> wide_lon = {-180.0, -90.0, 0.0, 90.0, 180.0};
    CHECK_THROWS_AS(clim::prepareGrid(4, 5, nullptr, &wide_lon), std::invalid_argument);
    std::vector<double> short_lat = {45.0, -45.0};
    CHECK_THROWS_AS(clim::prepareGrid(4, 8, &short_lat, nullptr), std::invalid_argument);
    std::vector<double> nan_lat = grid.lat;
    nan_lat[1] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(clim::prepareGrid(4, 8, &nan_lat, nullptr), std::invalid_argument);

    // 4x8 area weights golden: sum == 4*pi steradians, sum*R^2 == 4*pi*R^2
    const auto w = clim::rasterAreaWeights(4, 8, grid.lat, grid.lon);
    REQUIRE(w.size() == 32);
    double wsum = 0.0;
    for (double v : w) wsum += v;
    CHECK(wsum == doctest::Approx(4.0 * clim::kPi).epsilon(1e-12));
    CHECK(wsum * kRadiusM * kRadiusM ==
          doctest::Approx(4.0 * clim::kPi * kRadiusM * kRadiusM).epsilon(1e-12));
    CHECK(w[0] == doctest::Approx(0.2300377961276525).epsilon(1e-12));
    CHECK(w[8] == doctest::Approx(0.5553603672697958).epsilon(1e-12));
    CHECK(w[16] == doctest::Approx(0.5553603672697958).epsilon(1e-12));
    CHECK(w[24] == doctest::Approx(0.2300377961276525).epsilon(1e-12));
    for (int j = 0; j < 4; ++j) {
        for (int i = 1; i < 8; ++i) {
            CHECK(w[static_cast<std::size_t>(j) * 8 + static_cast<std::size_t>(i)] ==
                  doctest::Approx(w[static_cast<std::size_t>(j) * 8]));
        }
    }
    CHECK_THROWS_AS(clim::rasterAreaWeights(4, 8, bad_lat, grid.lon), std::invalid_argument);
    CHECK_THROWS_AS(clim::rasterAreaWeights(4, 8, grid.lat, bad_lon), std::invalid_argument);
}

TEST_CASE("climate sampling raster values nearest and bilinear golden") {
    const auto raster = makeHeightRaster4x8();
    const std::vector<std::pair<double, double>> pts = {
        {10.3, 22.7}, {-33.2, -170.0}, {45.0, 180.0}, {0.0, 0.0}, {88.0, 123.0}, {-80.0, 200.0}};
    std::vector<double> lat;
    std::vector<double> lon;
    for (const auto& p : pts) {
        lat.push_back(p.first);
        lon.push_back(p.second);
    }
    checkVecApprox(clim::rasterValuesAt(raster, lat, lon, "nearest"),
                   {2318.278780248036, 681.721219751964, 2026.9715916530652, 2318.278780248036,
                    2151.2356603649937, 548.7643396350063},
                   1e-12);
    checkVecApprox(clim::rasterValuesAt(raster, lat, lon, "bilinear"),
                   {2150.9458780310015, 650.1070282574874, 1660.4931515945864, 2012.1320343559644,
                    2122.240710998877, 548.7643396350063},
                   1e-12);

    // scalar overload matches vector overload
    CHECK(clim::rasterValuesAt(raster, 10.3, 22.7, "nearest") ==
          clim::rasterValuesAt(raster, lat, lon, "nearest")[0]);
    CHECK(clim::rasterValuesAt(raster, 10.3, 22.7, "bilinear") ==
          doctest::Approx(clim::rasterValuesAt(raster, lat, lon, "bilinear")[0]));
    // broadcast overloads (scalar lat / vector lon and vice versa)
    const auto bcast_a = clim::rasterValuesAt(raster, 10.3, std::vector<double>{22.7, 0.0},
                                              "nearest");
    REQUIRE(bcast_a.size() == 2);
    CHECK(bcast_a[0] == doctest::Approx(2318.278780248036));
    const auto bcast_b = clim::rasterValuesAt(raster, std::vector<double>{10.3, 0.0}, 0.0,
                                              "nearest");
    REQUIRE(bcast_b.size() == 2);
    CHECK(bcast_b[1] == doctest::Approx(2318.278780248036));

    // default method is bilinear
    CHECK(clim::rasterValuesAt(raster, 10.3, 22.7) ==
          doctest::Approx(clim::rasterValuesAt(raster, 10.3, 22.7, "bilinear")));

    // in raster centres: nearest exact, bilinear within 1e-9
    const auto lat12 = clim::defaultLatCenters(12);
    const auto lon24 = clim::defaultLonCenters(24);
    clim::Raster smooth = clim::Raster::fromRows(std::vector<std::vector<double>>(
        12, std::vector<double>(24, 0.0)));
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            smooth.at(j, i) = 1500.0 + 800.0 * std::sin(lat12[static_cast<std::size_t>(j)] * clim::kDegToRad) +
                              600.0 * std::cos(lat12[static_cast<std::size_t>(j)] * clim::kDegToRad) *
                                  std::cos(lon24[static_cast<std::size_t>(i)] * clim::kDegToRad);
        }
    }
    // centre grid as vectors
    std::vector<double> grid_lat;
    std::vector<double> grid_lon;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            grid_lat.push_back(lat12[static_cast<std::size_t>(j)]);
            grid_lon.push_back(lon24[static_cast<std::size_t>(i)]);
        }
    }
    const auto near_c = clim::rasterValuesAt(smooth, grid_lat, grid_lon, "nearest");
    const auto bil_c = clim::rasterValuesAt(smooth, grid_lat, grid_lon, "bilinear");
    REQUIRE(near_c.size() == 288);
    double max_bil_err = 0.0;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            const std::size_t k = static_cast<std::size_t>(j) * 24 + static_cast<std::size_t>(i);
            CHECK(near_c[k] == smooth.at(j, i));
            max_bil_err = std::max(max_bil_err, std::fabs(bil_c[k] - smooth.at(j, i)));
        }
    }
    CHECK(max_bil_err <= 1e-9);

    // constant field bilinear exact
    const auto const_raster = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 1234.5)));
    const std::vector<double> test_lat = {90.0, 0.0, -45.0, -90.0, 23.7};
    const std::vector<double> test_lon = {-180.0, -179.999, 0.0, 180.0, 270.0};
    const auto const_val = clim::rasterValuesAt(const_raster, test_lat, test_lon, "bilinear");
    for (double v : const_val) CHECK(std::fabs(v - 1234.5) <= 1e-12);

    // longitude wrap: 180 == -180, 270 == -90, 540 == 180
    const auto lat12_r = clim::defaultLatCenters(12);
    const auto lon24_r = clim::defaultLonCenters(24);
    clim::Raster raster12 = clim::Raster::fromRows(std::vector<std::vector<double>>(
        12, std::vector<double>(24, 0.0)));
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            const double la = lat12_r[static_cast<std::size_t>(j)] * clim::kDegToRad;
            const double lo = lon24_r[static_cast<std::size_t>(i)] * clim::kDegToRad;
            raster12.at(j, i) = 1500.0 + 800.0 * std::sin(la) + 600.0 * std::cos(la) * std::cos(lo);
        }
    }
    for (const char* meth : {"nearest", "bilinear"}) {
        CHECK(clim::rasterValuesAt(raster12, 17.5, 180.0, meth) ==
              doctest::Approx(clim::rasterValuesAt(raster12, 17.5, -180.0, meth)));
        CHECK(clim::rasterValuesAt(raster12, -23.0, 270.0, meth) ==
              doctest::Approx(clim::rasterValuesAt(raster12, -23.0, -90.0, meth)));
        CHECK(clim::rasterValuesAt(raster12, 5.0, 540.0, meth) ==
              doctest::Approx(clim::rasterValuesAt(raster12, 5.0, 180.0, meth)));
        // pole clamp
        CHECK(clim::rasterValuesAt(raster12, 90.0, 33.0, meth) ==
              doctest::Approx(clim::rasterValuesAt(raster12, 95.0, 33.0, meth)));
        CHECK(clim::rasterValuesAt(raster12, -90.0, 33.0, meth) ==
              doctest::Approx(clim::rasterValuesAt(raster12, -95.0, 33.0, meth)));
    }
    // poles: nearest selects north/south row and column 3; bilinear == row value (no extrapolation)
    CHECK(clim::rasterValuesAt(raster12, 90.0, lon24_r[3], "nearest") == raster12.at(0, 3));
    CHECK(clim::rasterValuesAt(raster12, -90.0, lon24_r[3], "nearest") == raster12.at(11, 3));
    CHECK(std::fabs(clim::rasterValuesAt(raster12, 90.0, lon24_r[3], "bilinear") - raster12.at(0, 3)) <= 1e-9);

    // tie on boundaries: smaller row/column index; seam -> column 0
    clim::Raster lon_field = clim::Raster::fromRows(std::vector<std::vector<double>>(
        12, std::vector<double>(24, 0.0)));
    clim::Raster lat_field = clim::Raster::fromRows(std::vector<std::vector<double>>(
        12, std::vector<double>(24, 0.0)));
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            lon_field.at(j, i) = static_cast<double>(i);
            lat_field.at(j, i) = static_cast<double>(j);
        }
    }
    const double boundary_lon = lon24_r[0] + 7.5;
    const double boundary_lon2 = lon24_r[1] + 7.5;
    CHECK(clim::rasterValuesAt(lon_field, lat12_r[0], boundary_lon, "nearest") == 0.0);
    CHECK(clim::rasterValuesAt(lon_field, lat12_r[0], boundary_lon2, "nearest") == 1.0);
    CHECK(clim::rasterValuesAt(lon_field, lat12_r[0], 180.0, "nearest") == 0.0);
    const double boundary_lat = lat12_r[0] - 7.5;
    const double boundary_lat2 = lat12_r[1] - 7.5;
    CHECK(clim::rasterValuesAt(lat_field, boundary_lat, lon24_r[0], "nearest") == 0.0);
    CHECK(clim::rasterValuesAt(lat_field, boundary_lat2, lon24_r[0], "nearest") == 1.0);

    // custom 2x4 grid
    const std::vector<double> c_lat = {45.0, -45.0};
    const std::vector<double> c_lon = {-135.0, -45.0, 45.0, 135.0};
    const clim::Raster small = clim::Raster::fromRows({{0.0, 1.0, 2.0, 3.0}, {4.0, 5.0, 6.0, 7.0}});
    CHECK(clim::rasterValuesAt(small, 45.0, -45.0, "nearest", &c_lat, &c_lon) == 1.0);
    CHECK(std::fabs(clim::rasterValuesAt(small, -45.0, 135.0, "bilinear", &c_lat, &c_lon) - 7.0) <=
          1e-12);
    CHECK(std::fabs(clim::rasterValuesAt(small, 0.0, -90.0, "bilinear", &c_lat, &c_lon) - 2.5) <=
          1e-12);
    const double seam_eq = clim::rasterValuesAt(small, 0.0, 180.0, "bilinear", &c_lat, &c_lon);
    const double seam_eq_m = clim::rasterValuesAt(small, 0.0, -180.0, "bilinear", &c_lat, &c_lon);
    CHECK(std::fabs(seam_eq - 3.5) <= 1e-12);
    CHECK(seam_eq == seam_eq_m);

    // validation errors
    clim::Raster one_row(1, 4, std::vector<double>(4, 0.0));
    CHECK_THROWS_AS(clim::rasterValuesAt(one_row, 0.0, 0.0), std::invalid_argument);
    clim::Raster one_col(4, 1, std::vector<double>(4, 0.0));
    CHECK_THROWS_AS(clim::rasterValuesAt(one_col, 0.0, 0.0), std::invalid_argument);
    clim::Raster bad_raster = raster;
    bad_raster.at(2, 3) = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(clim::rasterValuesAt(bad_raster, 0.0, 0.0), std::invalid_argument);

    const auto h_dummy = clim::Raster(4, 8, makeHeightRows());
    CHECK_THROWS_AS(clim::rasterValuesAt(h_dummy, 0.0, 0.0, "cubic"), std::invalid_argument);
    std::vector<double> short_lat = {67.5, 22.5, -22.5};
    CHECK_THROWS_AS(clim::rasterValuesAt(h_dummy, 0.0, 0.0, "bilinear", &short_lat, nullptr),
                    std::invalid_argument);
    std::vector<double> asc_lat = {-67.5, -22.5, 22.5, 67.5};
    CHECK_THROWS_AS(clim::rasterValuesAt(h_dummy, 0.0, 0.0, "bilinear", &asc_lat, nullptr),
                    std::invalid_argument);
    std::vector<double> desc_lon = {-157.5, -112.5, -67.5, -22.5, 22.5, 67.5, 112.5, 157.5};
    std::reverse(desc_lon.begin(), desc_lon.end());
    CHECK_THROWS_AS(clim::rasterValuesAt(h_dummy, 0.0, 0.0, "bilinear", nullptr, &desc_lon),
                    std::invalid_argument);
    std::vector<double> span_lon = {-180.0, -90.0, 0.0, 90.0, 180.0};
    CHECK_THROWS_AS(clim::rasterValuesAt(h_dummy, 0.0, 0.0, "bilinear", nullptr, &span_lon),
                    std::invalid_argument);
    CHECK_THROWS_AS(
        clim::rasterValuesAt(h_dummy, std::numeric_limits<double>::infinity(), 0.0),
        std::invalid_argument);
    CHECK_THROWS_AS(
        clim::rasterValuesAt(h_dummy, 0.0, std::numeric_limits<double>::quiet_NaN()),
        std::invalid_argument);
}

// ── sampling: mesh centres, sample raster/water/inputs, nearest cells ───────

TEST_CASE("climate sampling on small CellGraph") {
    const auto g = makeSmallGraph();
    const auto raster = makeHeightRaster4x8();
    const auto water = makeWaterRaster4x8();

    const auto centers = clim::meshCenterLatlon(g);
    checkVecApprox(centers.first, {45.0, 45.0, 45.0, 45.0, -45.0, -45.0, -45.0, -45.0}, 1e-12);
    checkVecApprox(centers.second, {-135.0, -45.0, 45.0, 135.0, -135.0, -45.0, 45.0, 135.0},
                   1e-12);
    checkVecApprox(clim::sampleLatitude(g), centers.first, 1e-12);
    checkVecApprox(clim::sampleLongitude(g), centers.second, 1e-12);

    const auto near_vals = clim::sampleNearest(g, raster);
    checkVecApprox(near_vals,
                   {2026.9715916530652, 2326.9715916530654, 2451.2356603649937,
                    2151.2356603649937, 681.721219751964, 1405.9852884638926,
                    1705.9852884638926, 981.721219751964},
                   1e-12);
    const auto bil = clim::sampleBilinear(g, raster);
    checkVecApprox(bil,
                   {1766.5591687725685, 2278.691203128533, 2278.691203128533, 1766.5591687725685,
                    721.3087968714673, 1233.4408312274315, 1233.4408312274315, 721.3087968714673},
                   1e-12);
    checkVecApprox(clim::sampleRaster(g, raster, "nearest"), near_vals, 1e-12);
    checkVecApprox(clim::sampleRaster(g, raster, "bilinear"), bil, 1e-12);

    const auto wmask = clim::sampleWaterMask(g, water);
    const std::vector<double> expected_water = {1, 0, 0, 1, 1, 0, 0, 1};
    REQUIRE(wmask.size() == 8);
    for (std::size_t i = 0; i < wmask.size(); ++i) {
        CHECK(static_cast<double>(wmask[i]) == expected_water[i]);
        CHECK(wmask[i] <= 1);
    }

    // lakes overlay (ci, cj) = (col, row): mesh cell 1 (lat 45, lon -45)
    // samples grid (row 0, col 2), which is dry in |water|; the lake overlay
    // must turn it into water (mirrors Python pipeline lakes overlay).
    CHECK(wmask[1] == 0);
    const std::vector<clim::Lake> lakes_ok = {makeLake({{2, 0}})};
    const auto wl_lake = clim::sampleWaterMask(g, water, &lakes_ok);
    REQUIRE(wl_lake.size() == 8);
    CHECK(wl_lake[1] == 1);
    for (std::size_t i = 0; i < wl_lake.size(); ++i) {
        if (i != 1) CHECK(wl_lake[i] == wmask[i]);
    }

    // sampleInputs
    const auto inputs = clim::sampleInputs(g, raster, water);
    checkVecApprox(inputs.height_m, bil, 1e-12);
    REQUIRE(inputs.is_water.size() == 8);
    for (std::size_t i = 0; i < inputs.is_water.size(); ++i) {
        CHECK(static_cast<double>(inputs.is_water[i]) == expected_water[i]);
    }
    checkVecApprox(inputs.lat_deg, centers.first, 1e-12);
    checkVecApprox(inputs.lon_deg, centers.second, 1e-12);

    // determinism
    const auto inputs_again = clim::sampleInputs(g, raster, water);
    for (std::size_t i = 0; i < bil.size(); ++i) {
        CHECK(inputs.height_m[i] == inputs_again.height_m[i]);
        CHECK(inputs.is_water[i] == inputs_again.is_water[i]);
    }

    // errors: mask values must be 0/1
    const auto bad_water = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 0.5)));
    CHECK_THROWS_AS(clim::sampleWaterMask(g, bad_water), std::invalid_argument);
    const auto bad_water2 = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 2.0)));
    CHECK_THROWS_AS(clim::sampleWaterMask(g, bad_water2), std::invalid_argument);
    const std::vector<clim::Lake> bad_lakes_col = {makeLake({{8, 0}})};
    CHECK_THROWS_AS(clim::sampleWaterMask(g, water, &bad_lakes_col), std::invalid_argument);
    const std::vector<clim::Lake> bad_lakes_row = {makeLake({{0, -1}})};
    CHECK_THROWS_AS(clim::sampleWaterMask(g, water, &bad_lakes_row), std::invalid_argument);

    // sampleInputs shape mismatch / bad method
    const clim::Raster small_water = clim::Raster::fromRows(std::vector<std::vector<double>>(
        3, std::vector<double>(8, 0.0)));
    CHECK_THROWS_AS(clim::sampleInputs(g, raster, small_water), std::invalid_argument);
    CHECK_THROWS_AS(clim::sampleInputs(g, raster, water, nullptr, "cubic"), std::invalid_argument);

    // nearest cells golden
    const auto lat12 = clim::defaultLatCenters(12);
    const auto lon24 = clim::defaultLonCenters(24);
    std::vector<double> pts_lat = {lat12[0], lat12[1], lat12[3]};
    std::vector<double> pts_lon = {lon24[0], lon24[3], lon24[7]};
    // golden from Python nearest_cell_indices: points
    // (82.5,-172.5), (67.5,-127.5), (37.5,-67.5) -> cells [0, 0, 1]
    const auto idx = clim::nearestCellIndices(g, pts_lat, pts_lon);
    REQUIRE(idx.size() == 3);
    CHECK(idx[0] == 0);
    CHECK(idx[1] == 0);
    CHECK(idx[2] == 1);
    CHECK(clim::nearestCellIndices(g, pts_lat[0], pts_lon[0]) == 0);
    CHECK(clim::nearestCellIndices(g, pts_lat[2], pts_lon[2]) == 1);
    const auto idx_b = clim::nearestCellIndices(g, pts_lat[0], pts_lon);
    REQUIRE(idx_b.size() == 3);
    CHECK(idx_b[0] == 0);
    CHECK(idx_b[1] == 0);
    CHECK(idx_b[2] == 1);

    // nearest_cell_indices validation
    CHECK_THROWS_AS(
        clim::nearestCellIndices(g, std::vector<double>{10.0}, std::vector<double>{10.0, 20.0}),
        std::invalid_argument);
    CHECK_THROWS_AS(
        clim::nearestCellIndices(g, std::numeric_limits<double>::quiet_NaN(), 0.0),
        std::invalid_argument);

    // inverse check: bilinear default points exact within 1e-12
    const auto rep_bil = clim::inverseCheck(g, bil, raster, "bilinear", nullptr, nullptr,
                                            clim::CellLookupFn(), nullptr, nullptr, nullptr, 1e-12);
    CHECK(rep_bil.n_points == 8);
    CHECK(rep_bil.assignment == "nearest_center");
    CHECK(rep_bil.method == "bilinear");
    CHECK(rep_bil.reference_method == "bilinear");
    CHECK(rep_bil.max_abs_error <= 1e-12);
    CHECK(rep_bil.exact_match_count == 8);
    CHECK(rep_bil.mismatch_count == 0);
    CHECK(rep_bil.ok == true);
    CHECK(rep_bil.tol == doctest::Approx(1e-12));

    // inverse check: known error, constant raster 5, cell 0 value 7
    const auto const_raster = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 5.0)));
    std::vector<double> vals(8, 5.0);
    vals[0] = 7.0;
    const auto rep = clim::inverseCheck(g, vals, const_raster, "nearest");
    CHECK(rep.max_abs_error == doctest::Approx(2.0));
    CHECK(rep.mean_abs_error == doctest::Approx(0.25));
    CHECK(rep.rms_error == doctest::Approx(std::sqrt(0.5)));
    CHECK(rep.relative_max_error == doctest::Approx(0.4));
    CHECK(rep.exact_match_count == 7);
    CHECK(rep.mismatch_count == 1);
    CHECK(rep.exact_match_fraction == doctest::Approx(0.875));
    CHECK(rep.ok == false);
    const auto rep_tol = clim::inverseCheck(g, vals, const_raster, "nearest", nullptr, nullptr,
                                            clim::CellLookupFn(), nullptr, nullptr, nullptr, 2.0);
    CHECK(rep_tol.ok == true);

    // inverse check: explicit points + cell_lookup
    std::vector<double> lookup_calls_lat;
    std::vector<double> lookup_calls_lon;
    clim::CellLookupFn lookup = [&](double la, double lo) {
        lookup_calls_lat.push_back(la);
        lookup_calls_lon.push_back(lo);
        return 2;
    };
    const std::vector<double> p_lat = {10.0, -20.0};
    const std::vector<double> p_lon = {30.0, 180.0};
    const auto rep_lookup = clim::inverseCheck(g, std::vector<double>(8, 5.0), const_raster,
                                               "nearest", &p_lat, &p_lon, lookup);
    CHECK(rep_lookup.n_points == 2);
    CHECK(rep_lookup.assignment == "cell_lookup");
    CHECK(rep_lookup.ok == true);
    CHECK(std::fabs(rep_lookup.max_abs_error) <= 1e-12);
    REQUIRE(lookup_calls_lat.size() == 2);
    CHECK(lookup_calls_lat[0] == 10.0);
    CHECK(lookup_calls_lat[1] == -20.0);
    CHECK(lookup_calls_lon[0] == 30.0);
    CHECK(lookup_calls_lon[1] == 180.0);

    clim::CellLookupFn bad_lookup = [](double, double) { return 99; };
    CHECK_THROWS_AS(clim::inverseCheck(g, vals, const_raster, "nearest", &p_lat, &p_lon, bad_lookup),
                    std::invalid_argument);

    // inverse check: empty point set
    const std::vector<double> empty_pts;
    const auto rep_empty = clim::inverseCheck(g, near_vals, raster, "nearest", &empty_pts, &empty_pts);
    CHECK(rep_empty.n_points == 0);
    CHECK(rep_empty.ok == true);
    CHECK(rep_empty.exact_match_fraction == 1.0);

    // inverse check: water mask nearest exact (values converted to double)
    std::vector<double> wvals(wmask.begin(), wmask.end());
    const auto rep_mask = clim::inverseCheck(g, wvals, water, "nearest");
    CHECK(rep_mask.max_abs_error == 0.0);
    CHECK(rep_mask.mismatch_count == 0);
    CHECK(rep_mask.exact_match_count == 8);
    CHECK(rep_mask.ok == true);

    // inverse check validation
    CHECK_THROWS_AS(clim::inverseCheck(g, vals, const_raster, "nearest", &p_lat, nullptr),
                    std::invalid_argument);
    const std::vector<double> p_lon_one = {0.0};
    CHECK_THROWS_AS(clim::inverseCheck(g, vals, const_raster, "nearest", &p_lat, &p_lon_one),
                    std::invalid_argument);
    const std::vector<double> p_lat95 = {95.0};
    const std::vector<double> p_lon0 = {0.0};
    CHECK_THROWS_AS(clim::inverseCheck(g, vals, const_raster, "nearest", &p_lat95, &p_lon0),
                    std::invalid_argument);
    CHECK_THROWS_AS(clim::inverseCheck(g, std::vector<double>(7, 0.0), const_raster),
                    std::invalid_argument);
    std::vector<double> bad_vals = vals;
    bad_vals[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(clim::inverseCheck(g, bad_vals, const_raster), std::invalid_argument);
    CHECK_THROWS_AS(
        clim::inverseCheck(g, vals, const_raster, "nearest", nullptr, nullptr, clim::CellLookupFn(),
                           nullptr, nullptr, nullptr, -1.0),
        std::invalid_argument);
    CHECK_THROWS_AS(clim::inverseCheck(g, vals, const_raster, "cubic"), std::invalid_argument);

    // conservation report: constant field
    const std::vector<double> const_vals(8, 1234.0);
    const auto const_raster2 = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 1234.0)));
    const auto cons_const = clim::conservationReport(g, const_vals, const_raster2);
    CHECK(cons_const.mesh_mean == doctest::Approx(1234.0).epsilon(1e-12));
    CHECK(cons_const.raster_mean == doctest::Approx(1234.0).epsilon(1e-12));
    CHECK(cons_const.abs_diff <= 1e-11);
    CHECK(cons_const.rel_diff <= 1e-12);
    CHECK(cons_const.n_cells == 8);

    // conservation report: analytic 1 + 0.1*sin(lat) -> mean 1.0
    std::vector<double> temp_vals(8);
    for (int i = 0; i < 8; ++i) temp_vals[static_cast<std::size_t>(i)] = analyticTemperature(centers.first[static_cast<std::size_t>(i)]);
    clim::Raster temp_raster = clim::Raster::fromRows(std::vector<std::vector<double>>(
        4, std::vector<double>(8, 0.0)));
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 8; ++i) {
            temp_raster.at(j, i) = analyticTemperature(
                clim::defaultLatCenters(4)[static_cast<std::size_t>(j)]);
        }
    }
    const auto cons_temp = clim::conservationReport(g, temp_vals, temp_raster);
    CHECK(std::fabs(cons_temp.mesh_mean - 1.0) <= 1e-9);
    CHECK(std::fabs(cons_temp.raster_mean - 1.0) <= 1e-9);
    CHECK(cons_temp.rel_diff <= 1e-9);

    // conservation report: height golden
    const auto cons_height = clim::conservationReport(g, bil, raster);
    CHECK(std::isfinite(cons_height.mesh_mean));
    CHECK(std::isfinite(cons_height.raster_mean));
    CHECK(std::isfinite(cons_height.abs_diff));
    CHECK(std::isfinite(cons_height.rel_diff));
    CHECK(std::fabs(cons_height.mesh_mean - 1500.0) <= 1e-9);
    CHECK(std::fabs(cons_height.raster_mean - 1500.0) <= 1e-9);
    CHECK(cons_height.rel_diff <= 1e-9);

    // conservation report validation
    CHECK_THROWS_AS(clim::conservationReport(g, std::vector<double>(7, 0.0), raster),
                    std::invalid_argument);
    std::vector<double> bad_cons = const_vals;
    bad_cons[2] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(clim::conservationReport(g, bad_cons, raster), std::invalid_argument);
}
