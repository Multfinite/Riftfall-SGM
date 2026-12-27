#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include "riftfall/sgm/gen/hillshade.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::vector<std::vector<double>> make_field(int nx, int ny) {
    std::vector<std::vector<double>> field;
    field.reserve(static_cast<std::size_t>(ny) + 1);
    const double pi = 3.14159265358979323846;
    for (int j = 0; j <= ny; ++j) {
        std::vector<double> row;
        row.reserve(static_cast<std::size_t>(nx) + 1);
        for (int i = 0; i <= nx; ++i) {
            const double v = 900.0
                + 500.0 * std::sin((static_cast<double>(i) * 360.0 / static_cast<double>(nx)) * (pi / 180.0))
                + 320.0 * std::cos((static_cast<double>(j) * 180.0 / static_cast<double>(ny) - 40.0) * (pi / 180.0));
            row.push_back(v);
        }
        field.push_back(std::move(row));
    }
    return field;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return s;
}

} // namespace

TEST_CASE("light_vector azimuth/zenith and 3-vector") {
    const auto lv = riftfall::sgm::gen::light_vector(315.0, 45.0);
    CHECK(lv.lx == doctest::Approx(-0.5));
    CHECK(lv.ly == doctest::Approx(-0.5));
    CHECK(lv.lz == doctest::Approx(0.7071067811865476));

    const std::array<double, 3> v3 = {0.2, -0.5, 0.7};
    const auto lv3 = riftfall::sgm::gen::light_vector(v3);
    CHECK(lv3.lx == doctest::Approx(0.22645540682891915));
    CHECK(lv3.ly == doctest::Approx(-0.5661385170722979));
    CHECK(lv3.lz == doctest::Approx(0.792593923901217));
}

TEST_CASE("hillshade bytes deterministic and in range") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto a = riftfall::sgm::gen::hillshade(field, nx, ny, 72, 36, 315.0, 45.0);
    const auto b = riftfall::sgm::gen::hillshade(field, nx, ny, 72, 36, 315.0, 45.0);
    CHECK(a == b);
    CHECK(a.size() == static_cast<std::size_t>(72 * 36));

    unsigned char mn = 255;
    unsigned char mx = 0;
    for (unsigned char v : a) {
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    CHECK(mn == static_cast<unsigned char>(135));
    CHECK(mx == static_cast<unsigned char>(238));

    CHECK(a[0] == static_cast<unsigned char>(136));
    CHECK(a[1] == static_cast<unsigned char>(136));
    CHECK(a[2] == static_cast<unsigned char>(137));
    CHECK(a[3] == static_cast<unsigned char>(137));
    CHECK(a[4] == static_cast<unsigned char>(140));
    CHECK(a[5] == static_cast<unsigned char>(140));
    CHECK(a[6] == static_cast<unsigned char>(144));
    CHECK(a[7] == static_cast<unsigned char>(144));
    CHECK(a[8] == static_cast<unsigned char>(151));
    CHECK(a[9] == static_cast<unsigned char>(151));

    const std::size_t last = a.size();
    CHECK(a[last - 10] == static_cast<unsigned char>(158));
    CHECK(a[last - 9] == static_cast<unsigned char>(158));
    CHECK(a[last - 8] == static_cast<unsigned char>(149));
    CHECK(a[last - 7] == static_cast<unsigned char>(149));
    CHECK(a[last - 6] == static_cast<unsigned char>(143));
    CHECK(a[last - 5] == static_cast<unsigned char>(143));
    CHECK(a[last - 4] == static_cast<unsigned char>(138));
    CHECK(a[last - 3] == static_cast<unsigned char>(138));
    CHECK(a[last - 2] == static_cast<unsigned char>(136));
    CHECK(a[last - 1] == static_cast<unsigned char>(136));

    CHECK(a[static_cast<std::size_t>(0) * 72 + 0] == static_cast<unsigned char>(136));
    CHECK(a[static_cast<std::size_t>(0) * 72 + 71] == static_cast<unsigned char>(137));
    CHECK(a[static_cast<std::size_t>(17) * 72 + 35] == static_cast<unsigned char>(219));
    CHECK(a[static_cast<std::size_t>(35) * 72 + 71] == static_cast<unsigned char>(136));
    CHECK(a[static_cast<std::size_t>(10) * 72 + 20] == static_cast<unsigned char>(218));
}

TEST_CASE("shade_grid dimensions values and wrap") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto sg = riftfall::sgm::gen::shade_grid(field, nx, ny, 315.0, 45.0);
    CHECK(sg.size() == static_cast<std::size_t>(ny + 1));
    CHECK(sg[0].size() == static_cast<std::size_t>(nx + 1));
    CHECK(sg[0][0] == doctest::Approx(0.2506842557805335));
    CHECK(sg[0][static_cast<std::size_t>(nx)] == doctest::Approx(0.2506842557805335));
    CHECK(sg[static_cast<std::size_t>(ny / 2)][static_cast<std::size_t>(nx / 2)] == doctest::Approx(0.8595831491557245));
    CHECK(sg[static_cast<std::size_t>(ny)][0] == doctest::Approx(0.25067397121975454));

    double mn = sg[0][0];
    double mx = sg[0][0];
    for (const auto& row : sg) {
        CHECK(row[0] == doctest::Approx(row[static_cast<std::size_t>(nx)]));
        for (double v : row) {
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
    }
    CHECK(mn == doctest::Approx(0.25067397121975454));
    CHECK(mx == doctest::Approx(0.9143873767216386));
}

TEST_CASE("smooth_shade reduces range and keeps wrap") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto sg = riftfall::sgm::gen::shade_grid(field, nx, ny, 315.0, 45.0);
    const auto sm = riftfall::sgm::gen::smooth_shade(sg, nx, ny, 1);
    CHECK(sm.size() == sg.size());
    CHECK(sm[0].size() == sg[0].size());
    double mn = sm[0][0];
    double mx = sm[0][0];
    for (const auto& row : sm) {
        CHECK(row[0] == doctest::Approx(row[static_cast<std::size_t>(nx)]));
        for (double v : row) {
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
    }
    CHECK(mn == doctest::Approx(0.5061560327850412));
    CHECK(mx == doctest::Approx(0.8941329071144435));
    CHECK(sm[0][0] == doctest::Approx(0.511237537362445));
    CHECK(sm[static_cast<std::size_t>(ny / 2)][static_cast<std::size_t>(nx / 2)] == doctest::Approx(0.859648987719861));
    CHECK(sm[static_cast<std::size_t>(ny)][static_cast<std::size_t>(nx)] == doctest::Approx(0.5061560327850412));
}

TEST_CASE("shade_levels and shade_color") {
    const auto l4 = riftfall::sgm::gen::shade_levels(4);
    CHECK(l4.size() == 5);
    CHECK(l4[0] == doctest::Approx(0.0));
    CHECK(l4[1] == doctest::Approx(0.25));
    CHECK(l4[2] == doctest::Approx(0.5));
    CHECK(l4[3] == doctest::Approx(0.75));
    CHECK(l4[4] == doctest::Approx(1.0));

    const auto l12 = riftfall::sgm::gen::shade_levels(12);
    CHECK(l12.size() == 13);
    CHECK(l12[0] == doctest::Approx(0.0));
    CHECK(l12[1] == doctest::Approx(0.08333333333333333));
    CHECK(l12[2] == doctest::Approx(0.16666666666666666));
    CHECK(l12[12] == doctest::Approx(1.0));

    CHECK_THROWS_AS(riftfall::sgm::gen::shade_levels(1), std::invalid_argument);

    CHECK(riftfall::sgm::gen::shade_color(0.0) == "#000000");
    CHECK(riftfall::sgm::gen::shade_color(0.5) == "#808080");
    CHECK(riftfall::sgm::gen::shade_color(1.0) == "#ffffff");
    CHECK(riftfall::sgm::gen::shade_color(-0.1) == "#000000");
    CHECK(riftfall::sgm::gen::shade_color(1.2) == "#ffffff");
    CHECK(riftfall::sgm::gen::shade_color(0.1234) == "#1f1f1f");
}

TEST_CASE("resample_shade grid and lat_top") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto sg = riftfall::sgm::gen::shade_grid(field, nx, ny, 315.0, 45.0);
    const auto rs = riftfall::sgm::gen::resample_shade(sg, nx, ny, 85.0, 3);
    CHECK(rs.snx == 12);
    CHECK(rs.sny == 6);
    CHECK(rs.lat_top == doctest::Approx(90.0));
    CHECK(rs.grid.size() == static_cast<std::size_t>(rs.sny + 1));
    CHECK(rs.grid[0].size() == static_cast<std::size_t>(rs.snx + 1));
    CHECK(rs.grid[0][0] == doctest::Approx(0.2506842557805335));
    CHECK(rs.grid[static_cast<std::size_t>(rs.sny / 2)][static_cast<std::size_t>(rs.snx / 2)] == doctest::Approx(0.8595831491557245));
    CHECK(rs.grid[static_cast<std::size_t>(rs.sny)][static_cast<std::size_t>(rs.snx)] == doctest::Approx(0.25067397121975454));
    CHECK(rs.grid[0][static_cast<std::size_t>(rs.snx)] == doctest::Approx(rs.grid[0][0]));

    const auto rs1 = riftfall::sgm::gen::resample_shade(sg, nx, ny, 85.0, 1);
    CHECK(rs1.snx == 36);
    CHECK(rs1.sny == 18);
    CHECK(rs1.lat_top == doctest::Approx(90.0));
}

TEST_CASE("with_moat pads grid") {
    const std::vector<std::vector<double>> src = {{1.0, 2.0}, {3.0, 4.0}};
    const auto m = riftfall::sgm::gen::_with_moat(src, 2, 1);
    CHECK(m.size() == 4);
    CHECK(m[0].size() == 5);
    CHECK(m[0][0] == doctest::Approx(-1.0e9));
    CHECK(m[0][4] == doctest::Approx(-1.0e9));
    CHECK(m[1][0] == doctest::Approx(-1.0e9));
    CHECK(m[1][1] == doctest::Approx(1.0));
    CHECK(m[1][2] == doctest::Approx(2.0));
    CHECK(m[1][3] == doctest::Approx(-1.0e9));
    CHECK(m[2][1] == doctest::Approx(3.0));
    CHECK(m[2][2] == doctest::Approx(4.0));
    CHECK(m[3][2] == doctest::Approx(-1.0e9));
}

TEST_CASE("bands from resampled shade") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto sg = riftfall::sgm::gen::shade_grid(field, nx, ny, 315.0, 45.0);
    const auto rs = riftfall::sgm::gen::resample_shade(sg, nx, ny, 85.0, 3);
    const auto thresholds = riftfall::sgm::gen::shade_levels(4);
    const auto bands = riftfall::sgm::gen::_bands(rs.grid, rs.snx, rs.sny, rs.lat_top, thresholds, 0.08);
    CHECK(bands.size() == 4);
    CHECK(bands[0].low == doctest::Approx(0.0));
    CHECK(bands[0].high == doctest::Approx(0.25));
    CHECK(bands[1].low == doctest::Approx(0.25));
    CHECK(bands[1].high == doctest::Approx(0.5));
    CHECK(bands[2].low == doctest::Approx(0.5));
    CHECK(bands[2].high == doctest::Approx(0.75));
    CHECK(bands[3].low == doctest::Approx(0.75));
    CHECK(bands[3].high == doctest::Approx(1.0));
    for (const auto& b : bands) {
        CHECK(b.polygons.size() >= 1);
    }
}

TEST_CASE("build_hillshade_vector produces geojson and deterministic result") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto built = riftfall::sgm::gen::build_hillshade_vector(field, nx, ny, 6, 315.0, 45.0, 9556.5, 85.0, 3, 1, 0.08, nullptr);
    CHECK(built.collection.is_object());
    CHECK(built.collection.get("type").as_string() == "FeatureCollection");
    const auto features_val = built.collection.get("features");
    const auto& features = features_val.as_array();
    CHECK(features.size() == 6);
    CHECK(built.bands.size() == 6);
    CHECK(built.shade_min == doctest::Approx(0.5061560327850412));
    CHECK(built.shade_max == doctest::Approx(0.8941329071144435));

    const std::vector<std::string> expected_colors = {"#151515", "#404040", "#6a6a6a", "#959595", "#bfbfbf", "#eaeaea"};
    const std::vector<double> expected_shades = {0.0, 0.1667, 0.3333, 0.5, 0.6667, 0.8333};
    for (std::size_t i = 0; i < features.size(); ++i) {
        const auto& props = features[i].get("properties");
        CHECK(props.get("level").as_number() == doctest::Approx(static_cast<double>(i)));
        CHECK(props.get("color").as_string() == expected_colors[i]);
        CHECK(props.get("shade").as_number() == doctest::Approx(expected_shades[i]));
        CHECK(props.get("opacity").as_number() == doctest::Approx(1.0));
    }

    const auto built2 = riftfall::sgm::gen::build_hillshade_vector(field, nx, ny, 6, 315.0, 45.0, 9556.5, 85.0, 3, 1, 0.08, nullptr);
    const std::string j1 = riftfall::sgm::gen::dump_geojson(built.collection);
    const std::string j2 = riftfall::sgm::gen::dump_geojson(built2.collection);
    CHECK(j1 == j2);
}

TEST_CASE("write_hillshade_vector writes file and round-trips json") {
    const int nx = 36;
    const int ny = 18;
    const auto field = make_field(nx, ny);
    const auto out_path = std::filesystem::temp_directory_path() / "riftfall_test_hillshade_w33hs.geojson";
    std::error_code ec;
    std::filesystem::remove(out_path, ec);

    const auto info = riftfall::sgm::gen::write_hillshade_vector(out_path.string(), field, nx, ny, 6, 315.0, 45.0, 9556.5, 85.0, 3, 1, 0.08, nullptr);
    CHECK(info.levels == 6);
    CHECK(info.file == out_path.string());
    CHECK(std::filesystem::exists(out_path));
    const auto bytes = std::filesystem::file_size(out_path);
    CHECK(info.bytes == static_cast<std::size_t>(bytes));

    const std::string text = read_file(out_path);
    const auto parsed = riftfall::sgm::worldsim::parse(text);
    CHECK(parsed.is_object());
    CHECK(parsed.get("type").as_string() == "FeatureCollection");
    CHECK(parsed.get("features").as_array().size() == 6);

    // cleanup
    {
        std::ifstream in(out_path, std::ios::binary);
        CHECK(in.good());
    }
    std::filesystem::remove(out_path, ec);
}
