#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/surface.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace clim = riftfall::sgm::climate;

static bool approx(double a, double b, double tol = 1e-9) {
    return std::fabs(a - b) <= tol;
}

TEST_CASE("coast_distance_km: all land / all water") {
    const int ny = 4, nx = 5;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    double dx = 100.0, dy = 100.0, maxk = 1500.0;
    auto d = clim::coast_distance_km(water, dx, dy, maxk);
    CHECK(d.size() == static_cast<std::size_t>(ny));
    CHECK(d[0].size() == static_cast<std::size_t>(nx));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            CHECK(approx(d[j][i], maxk));

    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            water[j][i] = true;
    d = clim::coast_distance_km(water, dx, dy, maxk);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            CHECK(approx(d[j][i], 0.0));
}

TEST_CASE("coast_distance_km: single source and neighbors") {
    const int ny = 5, nx = 5;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    water[2][2] = true;
    double dx = 100.0, dy = 250.0;
    auto d = clim::coast_distance_km(water, dx, dy, 1500.0);
    CHECK(approx(d[2][2], 0.0));
    CHECK(approx(d[1][2], dy));
    CHECK(approx(d[3][2], dy));
    CHECK(approx(d[2][3], dx));
    double diag = std::hypot(dx, dy);
    CHECK(approx(d[1][3], diag));
}

TEST_CASE("coast_distance_km: torus wrap longitude") {
    const int ny = 3, nx = 4;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    water[1][nx - 1] = true;
    double dx = 100.0, dy = 100.0;
    auto d = clim::coast_distance_km(water, dx, dy, 1500.0);
    CHECK(approx(d[1][0], dx));
}

TEST_CASE("coast_distance_km: multi-source and max_km saturation") {
    const int ny = 3, nx = 3;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    water[0][0] = true;
    water[2][2] = true;
    double dx = 1000.0, dy = 1000.0;
    auto d = clim::coast_distance_km(water, dx, dy, 1200.0);
    // center should be within 1200
    CHECK(d[1][1] <= 1200.0);
    CHECK(d[1][1] >= 0.0);
}

TEST_CASE("coast_distance_km: errors") {
    std::vector<std::vector<bool>> water(2, std::vector<bool>(2, false));
    CHECK_THROWS(clim::coast_distance_km(water, 0.0, 1.0, 10.0));
    CHECK_THROWS(clim::coast_distance_km(water, 1.0, -1.0, 10.0));
    CHECK_THROWS(clim::coast_distance_km(water, 1.0, 1.0, -10.0));
    std::vector<std::vector<bool>> empty;
    CHECK_THROWS(clim::coast_distance_km(empty, 1.0, 1.0, 10.0));
    std::vector<std::vector<bool>> ragged = { {true, false}, {true} };
    CHECK_THROWS(clim::coast_distance_km(ragged, 1.0, 1.0, 10.0));
}

TEST_CASE("seasonality_fraction: values") {
    CHECK(approx(clim::seasonality_fraction(0.0), 0.25));
    CHECK(approx(clim::seasonality_fraction(1500.0), 1.0));
    CHECK(approx(clim::seasonality_fraction(2000.0), 1.0));
    double f1000 = clim::seasonality_fraction(1000.0);
    CHECK(approx(f1000, 0.8146734677284277));
    // vector
    std::vector<double> v = {0.0, 1500.0};
    auto vf = clim::seasonality_fraction(v);
    CHECK(vf.size() == 2);
    CHECK(approx(vf[0], 0.25));
    CHECK(approx(vf[1], 1.0));
}

TEST_CASE("seasonal_amplitude_k: values") {
    CHECK(approx(clim::seasonal_amplitude_k(0.25), 5.625));
    CHECK(approx(clim::seasonal_amplitude_k(1.0), 18.0));
    CHECK(approx(clim::seasonal_amplitude_k(0.5), 9.75));
}

TEST_CASE("monthly_temperatures: phase and amplitude") {
    const int ny = 2, nx = 3;
    std::vector<std::vector<double>> t(ny, std::vector<double>(nx, 20.0));
    std::vector<std::vector<double>> a(ny, std::vector<double>(nx, 5.0));
    std::vector<double> lat = {45.0, -45.0};
    auto tm = clim::monthly_temperatures(t, a, lat);
    CHECK(tm.size() == 12);
    CHECK(tm[0].size() == static_cast<std::size_t>(ny));
    CHECK(tm[0][0].size() == static_cast<std::size_t>(nx));

    // north max month
    double maxv = tm[0][0][0];
    int maxm = 0;
    for (int m = 1; m < 12; ++m) {
        if (tm[m][0][0] > maxv) { maxv = tm[m][0][0]; maxm = m; }
    }
    CHECK(maxm == 4);
    // south max month
    maxv = tm[0][1][0];
    maxm = 0;
    for (int m = 1; m < 12; ++m) {
        if (tm[m][1][0] > maxv) { maxv = tm[m][1][0]; maxm = m; }
    }
    CHECK(maxm == 10);

    // amplitude
    double half = (tm[0][0][0] - tm[0][0][0]); // placeholder no-op
    (void)half;
    double mx = tm[0][0][0], mn = tm[0][0][0];
    for (int m = 0; m < 12; ++m) { mx = std::max(mx, tm[m][0][0]); mn = std::min(mn, tm[m][0][0]); }
    CHECK(approx((mx - mn) / 2.0, 5.0));

    // mean equals t_sfc
    double mean = 0.0;
    for (int m = 0; m < 12; ++m) mean += tm[m][0][0];
    mean /= 12.0;
    CHECK(approx(mean, 20.0));
}

TEST_CASE("monthly_temperatures: errors") {
    std::vector<std::vector<double>> t(2, std::vector<double>(3, 1.0));
    std::vector<std::vector<double>> a(2, std::vector<double>(3, 1.0));
    std::vector<double> lat = {1.0, 2.0, 3.0}; // wrong size
    CHECK_THROWS(clim::monthly_temperatures(t, a, lat));
    std::vector<double> lat2 = {1.0, 2.0};
    std::vector<std::vector<double>> a2(2, std::vector<double>(2, 1.0)); // shape mismatch
    CHECK_THROWS(clim::monthly_temperatures(t, a2, lat2));
}

TEST_CASE("surface_corrections: all land") {
    const int ny = 4, nx = 6;
    std::vector<double> tflat(ny * nx, 20.0);
    std::vector<std::vector<double>> temperature(ny, std::vector<double>(nx, 20.0));
    double height = 1000.0;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    std::vector<double> lat(ny, 45.0);
    auto res = clim::surface_corrections(temperature, height, water, lat);
    CHECK(res.t_sfc.size() == static_cast<std::size_t>(ny));
    CHECK(res.t_sfc[0].size() == static_cast<std::size_t>(nx));
    CHECK(approx(res.t_sfc[0][0], 13.5));
    CHECK(approx(res.a_season[0][0], 18.0));
    CHECK(res.f_c[0][0] >= 0.99);
    CHECK(res.t_month.size() == 12);
}

TEST_CASE("surface_corrections: all water") {
    const int ny = 4, nx = 6;
    std::vector<std::vector<double>> temperature(ny, std::vector<double>(nx, 20.0));
    double height = 1000.0;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, true));
    std::vector<double> lat(ny, 45.0);
    auto res = clim::surface_corrections(temperature, height, water, lat);
    CHECK(approx(res.a_season[0][0], 5.625));
    CHECK(approx(res.f_c[0][0], 0.25));
}

TEST_CASE("surface_corrections: errors") {
    std::vector<std::vector<double>> temperature(2, std::vector<double>(2, 1.0));
    std::vector<std::vector<bool>> water(2, std::vector<bool>(2, false));
    std::vector<double> lat(2, 1.0);
    // radius <=0
    CHECK_THROWS(clim::surface_corrections(temperature, 0.0, water, lat, 0.0));
    // nan in temperature
    std::vector<std::vector<double>> tn = temperature;
    tn[0][0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(clim::surface_corrections(tn, 0.0, water, lat));
}

TEST_CASE("coast_distance_cells: simple graph") {
    const int N = 5;
    std::vector<bool> water(N, false);
    water[0] = true;
    std::vector<int> edges = {0,1, 1,2, 2,3, 3,4};
    std::vector<double> lens = {100000.0, 100000.0, 100000.0, 100000.0};
    auto d = clim::coast_distance_cells(water, edges, lens, 1000.0);
    CHECK(d.size() == static_cast<std::size_t>(N));
    CHECK(approx(d[0], 0.0));
    CHECK(approx(d[4], 400.0));
}

TEST_CASE("coast_distance_cells: nested edges and errors") {
    const int N = 3;
    std::vector<bool> water(N, false);
    std::vector<std::vector<int>> edges = {{0,1},{1,2}};
    std::vector<double> lens = {50000.0, 50000.0};
    water[0] = true;
    auto d = clim::coast_distance_cells(water, edges, lens, 100.0);
    CHECK(approx(d[2], 100.0));
    // no water -> all max_km
    std::vector<bool> nowater(N, false);
    auto dn = clim::coast_distance_cells(nowater, edges, lens, 100.0);
    for (int i = 0; i < N; ++i) CHECK(approx(dn[i], 100.0));
    // Instead test invalid edge index
    std::vector<std::vector<int>> bad = {{0,5}};
    std::vector<double> lens2 = {1000.0};
    CHECK_THROWS(clim::coast_distance_cells(water, bad, lens2, 100.0));
    // self loop
    std::vector<std::vector<int>> loop = {{0,0}};
    CHECK_THROWS(clim::coast_distance_cells(water, loop, lens2, 100.0));
}

TEST_CASE("coast_distance_mesh: mock CellGraph") {
    const int N = 5;
    clim::CellGraph mesh;
    mesh.area_m2.assign(N, 1e14);
    mesh.center_lat_deg.assign(N, 0.0);
    mesh.center_lon_deg.assign(N, 0.0);
    mesh.edge_a = {0,1,1,2,2,3,3,4};
    mesh.edge_b = {1,0,2,1,3,2,4,3};
    mesh.edge_length_m.assign(8, 100000.0);
    std::vector<bool> water(N, false);
    water[0] = true;
    auto d = clim::coast_distance_mesh(mesh, water, 1000.0);
    CHECK(d.size() == static_cast<std::size_t>(N));
    CHECK(approx(d[0], 0.0));
    CHECK(approx(d[4], 400.0));
}

TEST_CASE("monthly_temperatures_cells: basic") {
    const int N = 4;
    std::vector<double> t(N, 20.0);
    std::vector<double> a(N, 5.0);
    std::vector<double> lat(N, 30.0);
    auto tm = clim::monthly_temperatures_cells(t, a, lat);
    CHECK(tm.size() == 12);
    CHECK(tm[0].size() == static_cast<std::size_t>(N));
    // max month 4
    double mx = tm[0][0]; int mm = 0;
    for (int m = 1; m < 12; ++m) if (tm[m][0] > mx) { mx = tm[m][0]; mm = m; }
    CHECK(mm == 4);
}

TEST_CASE("surface_corrections_cells: with d_coast") {
    const int N = 4;
    std::vector<double> t(N, 20.0);
    std::vector<double> hv(N, 1000.0);
    std::vector<bool> water(N, false);
    std::vector<double> lat(N, 45.0);
    std::vector<double> dcoast(N, 1500.0);
    auto res = clim::surface_corrections_cells(t, hv, water, lat, dcoast);
    CHECK(res.t_sfc.size() == static_cast<std::size_t>(N));
    CHECK(res.f_c.size() == static_cast<std::size_t>(N));
    CHECK(approx(res.f_c[0], 1.0));
    CHECK(approx(res.a_season[0], 18.0));
    CHECK(res.t_month.size() == 12);
    CHECK(res.t_month[0].size() == static_cast<std::size_t>(N));
}

TEST_CASE("surface_corrections_cells: with edges") {
    const int N = 5;
    std::vector<double> t(N, 20.0);
    std::vector<double> hv(N, 0.0);
    std::vector<bool> water(N, false);
    water[0] = true;
    std::vector<double> lat(N, 30.0);
    std::vector<std::vector<int>> edges = {{0,1},{1,2},{2,3},{3,4}};
    std::vector<double> lens = {100000.0,100000.0,100000.0,100000.0};
    auto res = clim::surface_corrections_cells(t, hv, water, lat, edges, lens);
    CHECK(res.d_coast_km.size() == static_cast<std::size_t>(N));
    CHECK(res.d_coast_km[4] <= 401.0);
}

TEST_CASE("surface_corrections_cells: errors") {
    const int N = 3;
    std::vector<double> t(N, 20.0);
    std::vector<double> h(N, 0.0);
    std::vector<bool> water(N, false);
    std::vector<double> lat(N, 10.0);
    // neither d nor edges -> throw
    CHECK_THROWS(clim::surface_corrections_cells(t, h, water, lat));
    // bad lat range
    std::vector<double> latbad = {0.0, 0.0, 100.0};
    CHECK_THROWS(clim::surface_corrections_cells(t, h, water, latbad, std::vector<double>(N, 1.0)));
}

TEST_CASE("surface_corrections_mesh: mock") {
    const int N = 5;
    clim::CellGraph mesh;
    mesh.area_m2.assign(N, 1e14);
    mesh.center_lat_deg.assign(N, 45.0);
    mesh.edge_a = {0,1,1,2,2,3,3,4};
    mesh.edge_b = {1,0,2,1,3,2,4,3};
    mesh.edge_length_m.assign(8, 100000.0);
    std::vector<double> t(N, 20.0);
    double h = 1000.0;
    std::vector<bool> water(N, false);
    water[0] = true;
    std::vector<double> dcoast(N, 1500.0);
    auto res = clim::surface_corrections_mesh(mesh, t, h, water, &dcoast);
    CHECK(res.t_sfc.size() == static_cast<std::size_t>(N));
    CHECK(res.f_c[0] <= 1.0);
    // without d_coast uses edges
    auto res2 = clim::surface_corrections_mesh(mesh, t, h, water);
    CHECK(res2.d_coast_km.size() == static_cast<std::size_t>(N));
}

TEST_CASE("surface_corrections_monthly_cells: constant and height") {
    const int N = 4;
    std::vector<double> t(N, 20.0);
    std::vector<std::vector<double>> tm(12, std::vector<double>(N, 20.0));
    auto res = clim::surface_corrections_monthly_cells(t, tm, 0.0);
    CHECK(res.t_sfc.size() == static_cast<std::size_t>(N));
    CHECK(res.t_month.size() == 12);
    CHECK(res.t_month[0].size() == static_cast<std::size_t>(N));
    CHECK(approx(res.t_sfc[0], 20.0));
    CHECK(approx(res.t_month[0][0], 20.0));
    CHECK(approx(res.a_season[0], 0.0));

    auto res2 = clim::surface_corrections_monthly_cells(t, tm, 1000.0, 6.5);
    CHECK(approx(res2.t_sfc[0], 13.5));
    CHECK(approx(res2.t_month[0][0], 13.5));
}

TEST_CASE("surface_corrections_monthly_cells: seasonal amplitude") {
    const int N = 3;
    std::vector<double> t(N, 10.0);
    std::vector<std::vector<double>> tm(12, std::vector<double>(N, 0.0));
    for (int m = 0; m < 12; ++m)
        for (int i = 0; i < N; ++i)
            tm[m][i] = t[i] + 3.0 * std::cos(clim::kPi * m / 6.0);
    auto res = clim::surface_corrections_monthly_cells(t, tm, 0.0);
    CHECK(approx(res.a_season[0], 3.0));
}

TEST_CASE("surface_corrections_monthly_cells: errors") {
    const int N = 3;
    std::vector<double> t(N, 1.0);
    std::vector<std::vector<double>> tm(12, std::vector<double>(N, 1.0));
    CHECK_THROWS(clim::surface_corrections_monthly_cells(std::vector<double>(), tm, 0.0));
    std::vector<std::vector<double>> tm2(11, std::vector<double>(N, 1.0));
    CHECK_THROWS(clim::surface_corrections_monthly_cells(t, tm2, 0.0));
    std::vector<double> h(N + 1, 0.0);
    CHECK_THROWS(clim::surface_corrections_monthly_cells(t, tm, h));
    CHECK_THROWS(clim::surface_corrections_monthly_cells(t, tm, 0.0, 0.0));
    CHECK_THROWS(clim::surface_corrections_monthly_cells(t, tm, 0.0, -1.0));
}

TEST_CASE("surface_corrections_monthly_mesh: mock") {
    const int N = 4;
    clim::CellGraph mesh;
    mesh.area_m2.assign(N, 1e14);
    mesh.center_lat_deg.assign(N, 45.0);
    std::vector<double> t(N, 20.0);
    std::vector<std::vector<double>> tm(12, std::vector<double>(N, 20.0));
    auto res = clim::surface_corrections_monthly_mesh(mesh, t, tm, 1000.0);
    CHECK(res.t_sfc.size() == static_cast<std::size_t>(N));
    CHECK(res.t_month.size() == 12);
    for (int m = 0; m < 12; ++m)
        CHECK(res.t_month[m].size() == static_cast<std::size_t>(N));
    // empty mesh
    clim::CellGraph empty;
    CHECK_THROWS(clim::surface_corrections_monthly_mesh(empty, t, tm, 1000.0));
}

TEST_CASE("determinism: coast_distance_km") {
    const int ny = 4, nx = 5;
    std::vector<std::vector<bool>> water(ny, std::vector<bool>(nx, false));
    water[1][2] = true;
    auto a = clim::coast_distance_km(water, 100.0, 200.0, 1500.0);
    auto b = clim::coast_distance_km(water, 100.0, 200.0, 1500.0);
    CHECK(a.size() == b.size());
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            CHECK(approx(a[j][i], b[j][i]));
}

// avoid M_PI usage
TEST_CASE("constants: kEarthRadiusM from common") {
    CHECK(clim::kEarthRadiusM == 6371000.0);
}