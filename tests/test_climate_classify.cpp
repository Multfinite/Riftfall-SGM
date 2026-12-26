#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/climate/classify.hpp"
#include "riftfall/sgm/climate/common.hpp"

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

using namespace riftfall::sgm::climate;

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {
constexpr double kEps = 1e-9;
std::vector<double> even12(double total) { return std::vector<double>(12, total / 12.0); }
}

TEST_CASE("koppen_str basic") {
    CHECK(koppen_str((1 << 5) | 1) == "Af");
    CHECK(koppen_str((2 << 5) | 4) == "BWh");
    CHECK(koppen_str((3 << 5) | 9) == "Cfb");
    CHECK(koppen_str((5 << 5) | 20) == "ET");
    CHECK(koppen_str((5 << 5) | 21) == "EF");
}

TEST_CASE("Af tropical rainforest") {
    std::vector<double> t(12, 27.0);
    auto p = even12(2500.0);
    // build 3D
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 2500.0));
    std::vector<double> lat = {5.0};
    auto res = classify(tm, pa, lat, sm);
    CHECK(koppen_str(res.koppen[0][0]) == "Af");
    CHECK(res.koppen[0][0] == (uint8_t)((1 << 5) | 1));
    CHECK(res.biome_id[0][0] == 1);
    CHECK(res.aridity[0][0] >= 100);
}

TEST_CASE("BWh desert") {
    std::vector<double> t(12, 30.0);
    auto p = even12(20.0);
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 20.0));
    std::vector<double> lat = {20.0};
    // precip_month even
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) pm[m][0][0] = p[m];
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(koppen_str(res.koppen[0][0]) == "BWh");
    CHECK(res.koppen[0][0] == (uint8_t)((2 << 5) | 4));
    CHECK(res.biome_id[0][0] == 4);
    CHECK(res.aridity[0][0] < 10);
}

TEST_CASE("Aw savanna") {
    std::vector<double> p_aw(12);
    p_aw[0] = 30.0;
    for (int i = 1; i < 12; ++i) p_aw[i] = 1470.0 / 11.0;
    std::vector<double> t(12, 27.0);
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; pm[m][0][0] = p_aw[m]; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 1500.0));
    std::vector<double> lat = {5.0};
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(koppen_str(res.koppen[0][0]) == "Aw");
}

TEST_CASE("Cfb temperate") {
    std::vector<double> t(12);
    for (int k = 0; k < 12; ++k) t[k] = 10.0 + 7.0 * std::cos(2.0 * M_PI * (k - 4) / 12.0);
    auto p = even12(900.0);
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; pm[m][0][0] = p[m]; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 900.0));
    std::vector<double> lat = {45.0};
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(koppen_str(res.koppen[0][0]) == "Cfb");
    CHECK(res.koppen[0][0] == (uint8_t)((3 << 5) | 9));
    CHECK(res.biome_id[0][0] == 7);
}

TEST_CASE("ET tundra") {
    std::vector<double> t(12);
    for (int k = 0; k < 12; ++k) t[k] = 0.0 + 4.0 * std::cos(2.0 * M_PI * (k - 4) / 12.0);
    auto p = even12(150.0);
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; pm[m][0][0] = p[m]; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 150.0));
    std::vector<double> lat = {80.0};
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(koppen_str(res.koppen[0][0]) == "ET");
    CHECK(res.biome_id[0][0] == 11);
}

TEST_CASE("EF polar") {
    std::vector<double> t(12);
    for (int k = 0; k < 12; ++k) t[k] = -8.0 + 4.0 * std::cos(2.0 * M_PI * (k - 4) / 12.0);
    auto p = even12(100.0);
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; pm[m][0][0] = p[m]; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 100.0));
    std::vector<double> lat = {85.0};
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(koppen_str(res.koppen[0][0]) == "EF");
    CHECK(res.biome_id[0][0] == 11);
}

TEST_CASE("p_th winter/summer") {
    std::vector<double> t(12, 10.0);
    std::vector<double> pw(12, 0.0);
    for (int k : {7,8,9,10,11,0}) pw[k] = 50.0;
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(1, std::vector<double>(1)));
    for (int m = 0; m < 12; ++m) { tm[m][0][0] = t[m]; sm[m][0][0] = 340.0; pm[m][0][0] = pw[m]; }
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 300.0));
    std::vector<double> lat = {40.0};
    auto res = classify(tm, pa, lat, sm, &pm);
    CHECK(std::fabs(res.p_th[0][0] - 20.0) < kEps);
}

TEST_CASE("biome tie -> lower id") {
    std::vector<Biome> biomes = {{5, "Later", {{10.0, 1000.0}}}, {2, "Earlier", {{10.0, 1000.0}}}};
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(2, std::vector<double>(2, 10.0)));
    std::vector<std::vector<double>> pa(2, std::vector<double>(2, 1000.0));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(2, std::vector<double>(2, 340.0)));
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(2, std::vector<double>(2)));
    for (int m = 0; m < 12; ++m) for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) pm[m][y][x] = 1000.0 / 12.0;
    std::vector<double> lat = {45.0, -45.0};
    auto res = classify(tm, pa, lat, sm, &pm, &biomes);
    std::set<int> ids;
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) ids.insert(res.biome_id[y][x]);
    CHECK(ids == std::set<int>{2});
}

TEST_CASE("smooth 3x3 all Af") {
    int ny = 8, nx = 8;
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(ny, std::vector<double>(nx, 27.0)));
    std::vector<std::vector<double>> pa(ny, std::vector<double>(nx, 2000.0));
    pa[3][3] = 10.0;
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(ny, std::vector<double>(nx)));
    for (int m = 0; m < 12; ++m) for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) pm[m][y][x] = pa[y][x] / 12.0;
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(ny, std::vector<double>(nx, 340.0)));
    std::vector<double> lat(ny, 5.0);
    auto res = classify(tm, pa, lat, sm, &pm);
    std::set<std::string> codes;
    for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) codes.insert(koppen_str(res.koppen[y][x]));
    CHECK(codes == std::set<std::string>{"Af"});
}

TEST_CASE("determinism") {
    std::vector<double> lat = {80.0, -80.0, 0.0, 45.0};
    // build simple grid 4x? use 2x2
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(2, std::vector<double>(2)));
    std::vector<std::vector<double>> pa(2, std::vector<double>(2));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(2, std::vector<double>(2, 340.0)));
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        pa[y][x] = 2500.0 - y * 1000.0 + x * 100.0;
        for (int m = 0; m < 12; ++m) tm[m][y][x] = 30.0 - y * 20.0 + (x==0?0:5);
    }
    std::vector<std::vector<std::vector<double>>> pm(12, std::vector<std::vector<double>>(2, std::vector<double>(2)));
    for (int m = 0; m < 12; ++m) for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) pm[m][y][x] = pa[y][x] / 12.0;
    std::vector<double> latv = {45.0, -45.0};
    auto r1 = classify(tm, pa, latv, sm, &pm);
    auto r2 = classify(tm, pa, latv, sm, &pm);
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        CHECK(r1.koppen[y][x] == r2.koppen[y][x]);
        CHECK(r1.biome_id[y][x] == r2.biome_id[y][x]);
        CHECK(r1.aridity[y][x] == r2.aridity[y][x]);
    }
}

TEST_CASE("uint8 types") {
    std::vector<std::vector<std::vector<double>>> tm(12, std::vector<std::vector<double>>(1, std::vector<double>(1, 27.0)));
    std::vector<std::vector<double>> pa(1, std::vector<double>(1, 2500.0));
    std::vector<std::vector<std::vector<double>>> sm(12, std::vector<std::vector<double>>(1, std::vector<double>(1, 340.0)));
    std::vector<double> lat = {5.0};
    auto r = classify(tm, pa, lat, sm);
    CHECK(r.koppen.size() == 1);
}

TEST_CASE("cells basic Af") {
    std::vector<double> t(12, 27.0);
    std::vector<std::vector<double>> tm(12, std::vector<double>(1));
    for (int m = 0; m < 12; ++m) tm[m][0] = 27.0;
    std::vector<double> pa = {2500.0};
    std::vector<double> lat = {5.0};
    std::vector<std::vector<double>> sm(12, std::vector<double>(1, 340.0));
    auto res = classifyCells(tm, pa, lat, sm);
    CHECK(koppen_str(res.koppen[0]) == "Af");
    CHECK(res.biome_id[0] == 1);
}

TEST_CASE("cells error NaN") {
    std::vector<std::vector<double>> tm(12, std::vector<double>(1, 27.0));
    tm[0][0] = std::nan("");
    std::vector<double> pa = {2500.0};
    std::vector<double> lat = {5.0};
    std::vector<std::vector<double>> sm(12, std::vector<double>(1, 340.0));
    CHECK_THROWS(classifyCells(tm, pa, lat, sm));
}

TEST_CASE("mesh classify") {
    CellGraph mesh;
    mesh.area_m2 = {1.0, 1.0};
    mesh.center_lat_deg = {5.0, -5.0};
    mesh.neighbors = {{1}, {0}};
    std::vector<std::vector<double>> tm(12, std::vector<double>(2));
    for (int m = 0; m < 12; ++m) { tm[m][0] = 27.0; tm[m][1] = 27.0; }
    std::vector<double> pa = {2500.0, 2500.0};
    std::vector<std::vector<double>> sm(12, std::vector<double>(2, 340.0));
    auto res = classifyMesh(mesh, tm, pa, sm);
    CHECK(res.koppen.size() == 2);
    CHECK(koppen_str(res.koppen[0]) == "Af");
}

TEST_CASE("legend") {
    std::vector<int> codes = { (1<<5)|1, (2<<5)|4 };
    auto kl = koppen_legend(codes);
    CHECK(kl.size() == 2);
    CHECK(kl.at(std::to_string((1<<5)|1)) == "Af");
    std::vector<int> bids = {1, 4};
    auto bl = biome_legend(bids);
    CHECK(bl.size() == 2);
    CHECK(bl.at("1") == "TropicalRainForest");
}

TEST_CASE("monthlyPrecipClimatology cells sum") {
    std::vector<double> pa = {120.0};
    std::vector<std::vector<double>> tm(12, std::vector<double>(1));
    for (int m = 0; m < 12; ++m) tm[m][0] = 20.0 + m;
    auto res = monthlyPrecipClimatologyCells(pa, tm);
    double s = 0.0;
    for (int m = 0; m < 12; ++m) s += res[m][0];
    CHECK(std::fabs(s - 120.0) < 1e-6);
}

TEST_CASE("thermalEquatorLatCells") {
    std::vector<std::vector<double>> tm(12, std::vector<double>(3));
    // hotter at middle belt
    for (int m = 0; m < 12; ++m) { tm[m][0] = 10.0; tm[m][1] = 30.0; tm[m][2] = 10.0; }
    std::vector<double> lat = {60.0, 0.0, -60.0};
    double te = thermalEquatorLatCells(tm, lat);
    CHECK(std::fabs(te - (-2.5)) < 1e-9);
}