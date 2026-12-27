#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include "riftfall/sgm/climate/weather.hpp"
#include "riftfall/sgm/climate/mesh.hpp"

#include <cmath>
#include <filesystem>
#include <vector>

using namespace riftfall::sgm::climate;

TEST_CASE("rng golden splitmix64") {
    // basic determinism
    CHECK(detail::splitmix64(123ULL) == detail::splitmix64(123ULL));
    CHECK(detail::streamSeed(1ULL, "weather.fields") == detail::streamSeed(1ULL, "weather.fields"));
}

TEST_CASE("classify_monsoon cells 0..4") {
    int n = 4;
    std::vector<std::vector<double>> u(12, std::vector<double>(n, 1.0));
    for (int m = 0; m < 6; ++m) u[m][0] = 5.0;
    for (int m = 6; m < 12; ++m) u[m][0] = -5.0;
    std::vector<double> lat = {30.0, 45.0, 60.0, 10.0};
    auto res = classify_monsoon_cells(u, lat, 1.0);
    CHECK(res.size() == 4);
    CHECK(res[0] == 4); // monsoon
}

TEST_CASE("build_weather_model basic") {
    int ny = 2, nx = 3, n = ny*nx;
    std::vector<double> lat = {10.0, -10.0};
    std::vector<char> water(n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>(n, 20.0));
    sf.f_c.assign(n, 0.3);
    MoistureFields mf;
    mf.precip_mm_year.assign(n, 100.0);
    mf.cloudiness.assign(n, 0.4);
    mf.w.assign(n, 5.0);
    auto model = build_weather_model(lat, water, sf, mf, 42ULL);
    CHECK(model.ny == 2);
    CHECK(model.nx == 3);
    auto s = model.sample(5.0, 10.0, 0.0);
    CHECK(std::isfinite(s.temperatureC));
    CHECK(std::isfinite(s.precipitationMmPerHour));
    // determinism
    auto s2 = model.sample(5.0, 10.0, 0.0);
    CHECK(s.temperatureC == s2.temperatureC);
}

TEST_CASE("build_weather_model_mesh + fields") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    int n = mesh.nCells();
    std::vector<char> water(n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>(n, 18.0));
    sf.f_c.assign(n, 0.2);
    MoistureFields mf;
    mf.precip_mm_year.assign(n, 80.0);
    mf.cloudiness.assign(n, 0.5);
    mf.w.assign(n, 4.0);
    auto fields = weather_fields_mesh(mesh, water, sf, mf, 7ULL);
    CHECK(fields.t_month.size() == 12);
    CHECK(fields.wind_kind.size() == (size_t)n);
    CHECK(fields.lat_deg.size() == (size_t)n);
    auto s = fields.model.sample(0.0, 0.0, 1000.0);
    CHECK(std::isfinite(s.windU));
}

TEST_CASE("mesh_cache_grid roundtrip") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    int n = mesh.nCells();
    std::vector<char> water(n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>(n, 18.0));
    sf.f_c.assign(n, 0.2);
    MoistureFields mf;
    mf.precip_mm_year.assign(n, 80.0);
    mf.cloudiness.assign(n, 0.5);
    mf.w.assign(n, 4.0);
    // wind_month
    std::vector<std::vector<double>> um(12, std::vector<double>(n, 1.0));
    std::vector<std::vector<double>> vm(12, std::vector<double>(n, 0.5));
    MeshClimateOut out;
    out.version = 1;
    out.surface = sf;
    out.moisture = mf;
    out.wind_month = {um, vm};
    out.is_water = water;
    out.classify.koppen.assign(n, 1);
    out.classify.biome_id.assign(n, 2);
    out.classify.aridity.assign(n, 3);
    auto cache = cache_climate_fields_mesh(mesh, out, 9ULL, "pcg32", {4, 3});
    auto model = weather_model_from_cache(cache);
    CHECK(model.ny == 3);
    CHECK(model.nx == 4);
    auto s = model.sample(0.0, 0.0, 0.0);
    CHECK(std::isfinite(s.temperatureC));
}

TEST_CASE("project_mesh_field_to_grid 37x72") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    int n = mesh.nCells();
    std::vector<double> vals(n, 1.23);
    auto [lats, lons] = mesh_artifacts_grid();
    auto g = project_mesh_field_to_grid(mesh, vals, lats, lons);
    CHECK(g.size() == 37);
    CHECK(g[0].size() == 72);
    CHECK(g[0][0] == doctest::Approx(1.23));
}