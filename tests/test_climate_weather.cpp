#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include "riftfall/sgm/climate/weather.hpp"
#include "riftfall/sgm/climate/surface.hpp"
#include "riftfall/sgm/climate/mesh.hpp"

#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <vector>

using namespace riftfall::sgm::climate;

namespace {

struct BuiltModel {
    WeatherModel model;
    BuiltModel() : model(make()) {}
    static WeatherModel make() {
        const int NY = 12;
        const int NX = 24;
        const int N = NY * NX;
        const unsigned long long SEED = 0x5EEDULL;
        std::vector<double> lat(NY);
        for (int j = 0; j < NY; ++j) lat[j] = 90.0 - ((double)j + 0.5) * 180.0 / (double)NY;
        std::vector<char> water(N, 0);
        for (int j = 0; j < NY; ++j)
            for (int i = 0; i < NX; ++i)
                if (lat[j] < 0.0) water[j * NX + i] = 1;
        std::vector<std::vector<double>> t_sfc(NY, std::vector<double>(NX, 0.0));
        std::vector<std::vector<double>> f_c2(NY, std::vector<double>(NX, 0.0));
        std::vector<double> f_c_flat(N, 0.0);
        std::vector<double> p_year(N, 0.0);
        std::vector<double> cloud(N, 0.0);
        std::vector<double> wmm(N, 0.0);
        for (int j = 0; j < NY; ++j) {
            for (int i = 0; i < NX; ++i) {
                const double absLat = std::fabs(lat[j]);
                t_sfc[j][i] = 27.0 - 45.0 * std::pow(absLat / 90.0, 1.5);
                const double fc = water[j * NX + i] ? F_C_BASE : 1.0;
                f_c2[j][i] = fc;
                f_c_flat[j * NX + i] = fc;
                const double latRad = lat[j] * 3.14159265358979323846 / 180.0;
                const double c = std::cos(latRad);
                const double p = 2500.0 * c * c + 200.0;
                p_year[j * NX + i] = p;
                const double cl = 0.3 + 0.4 * p / 2700.0;
                cloud[j * NX + i] = std::min(1.0, std::max(0.0, cl));
                wmm[j * NX + i] = 10.0 + 30.0 * p / 2700.0;
            }
        }
        auto a_season = seasonal_amplitude_k(f_c2);
        auto t_month_2d = monthly_temperatures(t_sfc, a_season, lat);
        SurfaceFields sf;
        sf.t_month.assign(12, std::vector<double>(N, 0.0));
        sf.f_c = f_c_flat;
        for (int m = 0; m < 12; ++m)
            for (int j = 0; j < NY; ++j)
                for (int i = 0; i < NX; ++i)
                    sf.t_month[m][j * NX + i] = t_month_2d[m][j][i];
        MoistureFields mf;
        mf.precip_mm_year = p_year;
        mf.cloudiness = cloud;
        mf.w = wmm;
        return build_weather_model(lat, water, sf, mf, SEED);
    }
};

} // namespace

TEST_CASE("rng golden splitmix64/streamSeed deterministic") {
    CHECK(detail::splitmix64(123ULL) == detail::splitmix64(123ULL));
    CHECK(detail::streamSeed(1ULL, "weather.fields") == detail::streamSeed(1ULL, "weather.fields"));
    CHECK(detail::splitmix64(123ULL) != detail::splitmix64(124ULL));
}

TEST_CASE("classify_monsoon grid golden (Python weather.py case)") {
    std::vector<std::vector<std::vector<double>>> u(12, std::vector<std::vector<double>>(4, std::vector<double>(1, 0.0)));
    for (int m = 0; m < 6; ++m) u[m][0][0] = 5.0;
    for (int m = 6; m < 12; ++m) u[m][0][0] = -5.0;
    std::vector<double> lat = {30.0, 45.0, 60.0, 10.0};
    auto res = classify_monsoon(u, lat, 1.0);
    CHECK(res.size() == 4);
    CHECK((int)res[0] == 4); // monsoon: sign flip
    CHECK((int)res[1] == 5); // annual 0 -> local (Python base)
    CHECK((int)res[2] == 5);
    CHECK((int)res[3] == 5);
}

TEST_CASE("classify_monsoon 18-lat Python case (tropical/mid/polar)") {
    // Mirrors tests/test_climate_weather.py: linspace(80,-80,18), 4 lon bands.
    std::vector<double> lat_m(18);
    for (int i = 0; i < 18; ++i) lat_m[i] = 80.0 + (double)i * ((-80.0 - 80.0) / 17.0);
    std::vector<std::vector<std::vector<double>>> u(12, std::vector<std::vector<double>>(18, std::vector<double>(4, 0.0)));
    for (int i = 0; i < 18; ++i) {
        const double la = lat_m[i];
        const double absLa = std::fabs(la);
        if (absLa < 30.0) {
            const double m0 = (la > 0.0) ? 4.0 : 10.0;
            for (int m = 0; m < 12; ++m) {
                double diff = std::fmod((double)m - m0 + 6.0, 12.0);
                if (diff < 0.0) diff += 12.0;
                diff = std::fabs(diff - 6.0);
                const double v = (diff < 3.0) ? 8.0 : -8.0;
                for (int k = 0; k < 4; ++k) u[m][i][k] = v;
            }
        } else if (absLa < 60.0) {
            for (int m = 0; m < 12; ++m) for (int k = 0; k < 4; ++k) u[m][i][k] = 5.0;
        } else {
            for (int m = 0; m < 12; ++m) for (int k = 0; k < 4; ++k) u[m][i][k] = -5.0;
        }
    }
    auto kind = classify_monsoon(u, lat_m, 1.0);
    CHECK(kind.size() == 18);
    // Python golden: [3,3,3,2,2,2,4,4,4,4,4,4,2,2,2,3,3,3]
    const int expected[18] = {3,3,3,2,2,2,4,4,4,4,4,4,2,2,2,3,3,3};
    for (int i = 0; i < 18; ++i) CHECK((int)kind[(size_t)i] == expected[i]);
}

TEST_CASE("classify_monsoon_cells golden (Python parity)") {
    std::vector<std::vector<double>> uc(12, std::vector<double>(4, 0.0));
    for (int m = 0; m < 6; ++m) uc[m][0] = 5.0;
    for (int m = 6; m < 12; ++m) uc[m][0] = -5.0;
    std::vector<double> lat = {30.0, 45.0, 60.0, 10.0};
    auto res = classify_monsoon_cells(uc, lat, 1.0);
    CHECK(res.size() == 4);
    CHECK((int)res[0] == 4);
    CHECK((int)res[1] == 5);
    CHECK((int)res[2] == 5);
    CHECK((int)res[3] == 5);
}

TEST_CASE("build_weather_model golden sample (lat=12.5 lon=30 t=266400)") {
    // Python golden (planetgen.climate.weather.WeatherModel.from_stages, seed=0x5EED)
    BuiltModel bm;
    auto s = bm.model.sample(12.5, 30.0, 266400.0);
    CHECK(s.temperatureC == doctest::Approx(3.641622489948059) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.10134267684629851) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(15.214824237760526) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(23.350544336218626) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(98.29877906995532) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1003.0741897622056) .epsilon(1e-6));
}

TEST_CASE("build_weather_model golden sample (lat=0 lon=0 t=0)") {
    BuiltModel bm;
    auto s = bm.model.sample(0.0, 0.0, 0.0);
    CHECK(s.temperatureC == doctest::Approx(18.746859899160654) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(1.5682009403518042) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(-34.19221398978997) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(-14.623146867653311) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(100.0) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(979.3264205177894) .epsilon(1e-6));
}

TEST_CASE("build_weather_model golden sample (lat=45 lon=30 t=1e6)") {
    BuiltModel bm;
    auto s = bm.model.sample(45.0, 30.0, 1000000.0);
    CHECK(s.temperatureC == doctest::Approx(19.34443462651909) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.00475990277098059) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(4.242085390364432) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(0.0027144832111763444) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(51.48459068927384) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1013.2489635974026) .epsilon(1e-6));
}

TEST_CASE("build_weather_model golden sample (lat=-30 lon=120 t=5e6)") {
    BuiltModel bm;
    auto s = bm.model.sample(-30.0, 120.0, 5000000.0);
    CHECK(s.temperatureC == doctest::Approx(14.871154667984912) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.15946386326395204) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(0.008195685199443015) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(0.0048536641206457995) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(64.18300139253817) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1013.2474125799226) .epsilon(1e-6));
}

TEST_CASE("build_weather_model golden sample (lat=80 lon=-170 t=1.23e8)") {
    BuiltModel bm;
    auto s = bm.model.sample(80.0, -170.0, 123000000.0);
    CHECK(s.temperatureC == doctest::Approx(-42.3868075315819) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.0002968296542787091) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(-4.242581117196458) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(1.9192305853377606e-05) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(34.39294130297926) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1013.2499496967107) .epsilon(1e-6));
}

TEST_CASE("build_weather_model determinism (same args -> bit-identical)") {
    BuiltModel bm;
    auto s1 = bm.model.sample(12.5, 30.0, 266400.0);
    auto s2 = bm.model.sample(0.0, 0.0, 1.0); // different call in between
    (void)s2;
    auto s3 = bm.model.sample(12.5, 30.0, 266400.0);
    CHECK(s1.temperatureC == s3.temperatureC);
    CHECK(s1.precipitationMmPerHour == s3.precipitationMmPerHour);
    CHECK(s1.windU == s3.windU);
    CHECK(s1.windV == s3.windV);
    CHECK(s1.cloudPercent == s3.cloudPercent);
    CHECK(s1.pressureHpa == s3.pressureHpa);
}

TEST_CASE("build_weather_model_mesh + weather_fields_mesh structure") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    const int n = mesh.nCells();
    std::vector<char> water((size_t)n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>((size_t)n, 18.0));
    sf.f_c.assign((size_t)n, 0.2);
    MoistureFields mf;
    mf.precip_mm_year.assign((size_t)n, 80.0);
    mf.cloudiness.assign((size_t)n, 0.5);
    mf.w.assign((size_t)n, 4.0);
    auto fields = weather_fields_mesh(mesh, water, sf, mf, 7ULL);
    CHECK(fields.t_month.size() == 12);
    CHECK(fields.p_month.size() == 12);
    CHECK(fields.u_month.size() == 12);
    CHECK(fields.v_month.size() == 12);
    CHECK(fields.wind_kind.size() == (size_t)n);
    CHECK(fields.lat_deg.size() == (size_t)n);
    CHECK(fields.lon_deg.size() == (size_t)n);
    CHECK(fields.t_annual.size() == (size_t)n);
    CHECK(fields.p_annual.size() == (size_t)n);
    CHECK(fields.is_water.size() == (size_t)n);
    auto s = fields.model.sample(0.0, 0.0, 1000.0);
    CHECK(std::isfinite(s.temperatureC));
    CHECK(std::isfinite(s.precipitationMmPerHour));
    CHECK(std::isfinite(s.windU));
    CHECK(std::isfinite(s.windV));
    CHECK(std::isfinite(s.cloudPercent));
    CHECK(std::isfinite(s.pressureHpa));
}

TEST_CASE("build_weather_model_mesh golden sample (Python parity)") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    const int n = mesh.nCells();
    std::vector<char> water((size_t)n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>((size_t)n, 18.0));
    sf.f_c.assign((size_t)n, 0.2);
    MoistureFields mf;
    mf.precip_mm_year.assign((size_t)n, 80.0);
    mf.cloudiness.assign((size_t)n, 0.5);
    mf.w.assign((size_t)n, 4.0);
    auto model = build_weather_model_mesh(mesh, water, sf, mf, 7ULL);
    auto s = model.sample(0.0, 0.0, 1000.0);
    // Python golden: weather.build_weather_model_mesh(..., seed=7).sample(0,0,1000)
    CHECK(s.temperatureC == doctest::Approx(10.978614814989665) .epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.00045630846452201704) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(0.7272135954999575) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(0.0) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(50.0) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1013.25) .epsilon(1e-6));
}

TEST_CASE("mesh_artifacts_grid 37x72 values") {
    auto [lats, lons] = mesh_artifacts_grid();
    CHECK(lats.size() == 37);
    CHECK(lons.size() == 72);
    CHECK(lats[0] == doctest::Approx(-90.0));
    CHECK(lats[36] == doctest::Approx(90.0));
    CHECK(lons[0] == doctest::Approx(-180.0));
    CHECK(lons[71] == doctest::Approx(175.0));
    CHECK(lats[1] - lats[0] == doctest::Approx(5.0));
    CHECK(lons[1] - lons[0] == doctest::Approx(5.0));
}

TEST_CASE("mesh_cache_grid values and validation") {
    auto [lats, lons] = mesh_cache_grid(4, 3);
    CHECK(lats.size() == 3);
    CHECK(lons.size() == 4);
    CHECK(lats[0] == doctest::Approx(60.0));
    CHECK(lats[1] == doctest::Approx(0.0));
    CHECK(lats[2] == doctest::Approx(-60.0));
    CHECK(lons[0] == doctest::Approx(-135.0));
    CHECK(lons[1] == doctest::Approx(-45.0));
    CHECK(lons[2] == doctest::Approx(45.0));
    CHECK(lons[3] == doctest::Approx(135.0));
    CHECK_THROWS_AS(mesh_cache_grid(0, 3), std::invalid_argument);
    CHECK_THROWS_AS(mesh_cache_grid(4, 0), std::invalid_argument);
}

TEST_CASE("project_mesh_field_to_grid constant field") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    const int n = mesh.nCells();
    std::vector<double> vals((size_t)n, 1.23);
    auto [lats, lons] = mesh_artifacts_grid();
    auto g = project_mesh_field_to_grid(mesh, vals, lats, lons);
    CHECK(g.size() == 37);
    CHECK(g[0].size() == 72);
    CHECK(g[0][0] == doctest::Approx(1.23));
    CHECK(g[18][36] == doctest::Approx(1.23));
    CHECK(g[36][71] == doctest::Approx(1.23));
}

TEST_CASE("project_mesh_field_to_grid non-uniform (nearest-center by lat)") {
    // Non-uniform field = cell center latitude (Python golden).
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    CellGraph cg = meshToCellGraph(mesh);
    auto ll = meshCenterLatlon(cg);
    std::vector<double> vals = ll.first; // lat of each cell
    auto [lats, lons] = mesh_artifacts_grid();
    auto g = project_mesh_field_to_grid(mesh, vals, lats, lons);
    CHECK(g.size() == 37);
    CHECK(g[0].size() == 72);
    // Python golden picks (mesh build_mesh 6371,freq=1,refine_levels=0,refine_threshold=0.85)
    CHECK(g[0][0] == doctest::Approx(-58.282525588538995) .epsilon(1e-6));
    CHECK(g[18][36] == doctest::Approx(-31.717474411461005) .epsilon(1e-6));
    CHECK(g[36][71] == doctest::Approx(58.282525588538995) .epsilon(1e-6));
    CHECK(g[10][20] == doctest::Approx(-58.282525588538995) .epsilon(1e-6));
    // min/max across grid should match cell-lat extremes
    double minv = g[0][0];
    double maxv = g[0][0];
    for (int j = 0; j < 37; ++j) for (int i = 0; i < 72; ++i) {
        if (g[j][i] < minv) minv = g[j][i];
        if (g[j][i] > maxv) maxv = g[j][i];
    }
    CHECK(minv == doctest::Approx(-58.282525588538995) .epsilon(1e-6));
    CHECK(maxv == doctest::Approx(58.282525588538995) .epsilon(1e-6));
}

TEST_CASE("cache_climate_fields_mesh -> weather_model_from_cache round-trip") {
    Mesh mesh = build_mesh(6371.0, 1, 0, 0.85);
    const int n = mesh.nCells();
    std::vector<char> water((size_t)n, 0);
    SurfaceFields sf;
    sf.t_month.assign(12, std::vector<double>((size_t)n, 18.0));
    sf.f_c.assign((size_t)n, 0.2);
    MoistureFields mf;
    mf.precip_mm_year.assign((size_t)n, 80.0);
    mf.cloudiness.assign((size_t)n, 0.5);
    mf.w.assign((size_t)n, 4.0);
    std::vector<std::vector<double>> um(12, std::vector<double>((size_t)n, 1.0));
    std::vector<std::vector<double>> vm(12, std::vector<double>((size_t)n, 0.5));
    MeshClimateOut mout;
    mout.version = 1;
    mout.surface = sf;
    mout.moisture = mf;
    mout.wind_month = {um, vm};
    mout.is_water = water;
    mout.classify.koppen.assign((size_t)n, 1);
    mout.classify.biome_id.assign((size_t)n, 2);
    mout.classify.aridity.assign((size_t)n, 3);
    auto cache = cache_climate_fields_mesh(mesh, mout, 9ULL, "pcg32", {4, 3});
    auto model = weather_model_from_cache(cache);
    CHECK(model.ny == 3);
    CHECK(model.nx == 4);
    auto s = model.sample(0.0, 0.0, 0.0);
    // Golden from C++ self-consistent round-trip (Python float32-lat cache gives
    // T=11.438049057101843; C++ stores lat as double in JSON, delta ~1.4e-8 [G]).
    CHECK(s.temperatureC == doctest::Approx(11.438049070588836).epsilon(1e-6));
    CHECK(s.precipitationMmPerHour == doctest::Approx(0.00045630846452201704) .epsilon(1e-6));
    CHECK(s.windU == doctest::Approx(1.0) .epsilon(1e-6));
    CHECK(s.windV == doctest::Approx(0.5) .epsilon(1e-6));
    CHECK(s.cloudPercent == doctest::Approx(50.0) .epsilon(1e-6));
    CHECK(s.pressureHpa == doctest::Approx(1013.25) .epsilon(1e-6));
    // determinism
    auto s2 = model.sample(0.0, 0.0, 0.0);
    CHECK(s.temperatureC == s2.temperatureC);
    CHECK(s.pressureHpa == s2.pressureHpa);
}

TEST_CASE("weather_model_from_cache validation errors") {
    riftfall::sgm::worldsim::JsonValue bad(riftfall::sgm::worldsim::JsonObject{});
    CHECK_THROWS_AS(weather_model_from_cache(bad), std::invalid_argument);
    riftfall::sgm::worldsim::JsonValue notObj(1.0);
    CHECK_THROWS_AS(weather_model_from_cache(notObj), std::invalid_argument);
}



