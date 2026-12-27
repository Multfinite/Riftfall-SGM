#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/plates.hpp"
#include "riftfall/sgm/gen/svgout.hpp"
#include "riftfall/sgm/gen/spin.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace riftfall::sgm::gen;

TEST_CASE("svgout num/path_d/header golden") {
    CHECK(num(1.23456) == "1.235");
    CHECK(num(1.2) == "1.2");
    CHECK(num(0.0) == "0");
    CHECK(num(-0.0001) == "0");

    riftfall::sgm::gen::Polygon poly = {{1.0, 2.0}, {3.0, 4.0}, {5.0, 6.0}};
    CHECK(path_d(poly) == "M 1,2 L 3,4 L 5,6 Z");

    const std::string h = header(10, 20, "T", 0x5EED, "pcg32");
    const std::string exp =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 20\" width=\"10\" height=\"20\" data-seed=\"0x5eed\" data-rng=\"pcg32\">\n"
        "  <title>T</title>\n";
    CHECK(h == exp);
    CHECK(footer() == "</svg>\n");
}

TEST_CASE("svgout band/water/river golden") {
    CHECK(band_color(2000.0) == "#f7a934");
    CHECK(_rgb(band_color(2000.0)) == std::make_tuple(247, 169, 52));

    std::vector<std::vector<double>> rects = {{0.0, 0.0, 1.0, 1.0}, {2.0, 2.0, 3.0, 3.0}};
    const std::string bg = band_group(100.0, 200.0, rects, 2.0, 3.0);
    const std::string bg_exp =
        "  <g data-class=\"elevation-band\" data-min-m=\"100\" data-max-m=\"200\">\n"
        "    <path fill=\"#79b253\" stroke=\"none\" d=\"M 0,0 L 2,0 L 2,3 L 0,3 Z M 4,6 L 6,6 L 6,9 L 4,9 Z\"/>\n"
        "  </g>";
    CHECK(bg == bg_exp);

    std::vector<std::vector<Point>> polys = {{{0.0, 0.0}, {10.0, 0.0}, {10.0, 10.0}, {0.0, 10.0}}};
    const std::string bpg = band_polygons_group(50.0, 60.0, polys);
    const std::string bpg_exp =
        "  <g data-class=\"elevation-band\" data-min-m=\"50\" data-max-m=\"60\">\n"
        "    <path fill=\"#74b054\" fill-rule=\"evenodd\" stroke=\"none\" d=\"M 180,90 L 190,90 L 190,80 L 180,80 Z\"/>\n"
        "  </g>";
    CHECK(bpg == bpg_exp);

    const std::string w = water_body("ocean", 5.0, 6.0, 10.0);
    const std::string w_exp =
        "  <g data-class=\"water-body\" data-kind=\"ocean\" data-height-above-ground-m=\"10\">\n"
        "    <circle cx=\"5\" cy=\"6\" r=\"1.5\" fill=\"#12457a\" stroke=\"#e8f4ff\" stroke-width=\"0.4\"/>\n"
        "  </g>";
    CHECK(w == w_exp);

    // river_path: reference has NO smoothing
    const std::string r4 = river_path({{10.0, 20.0}, {30.0, 40.0}, {50.0, 25.0}, {70.0, 60.0}}, 5.0, 2.0, 1.0, 1.0);
    const std::string r4_exp =
        "  <path data-class=\"river\" data-flow=\"to-end\" data-width-m=\"5,5,5,5\" data-depth-m=\"2,2,2,2\" "
        "stroke=\"#3f8fc4\" stroke-width=\"1.1\" fill=\"none\" stroke-linecap=\"round\" d=\"M 10,20 L 30,40 L 50,25 L 70,60\"/>";
    CHECK(r4 == r4_exp);

    const std::string r3 = river_path({{0.0, 0.0}, {10.0, 10.0}, {20.0, 0.0}}, 3.0, 1.5, 2.0, 3.0);
    const std::string r3_exp =
        "  <path data-class=\"river\" data-flow=\"to-end\" data-width-m=\"3,3,3\" data-depth-m=\"1.5,1.5,1.5\" "
        "stroke=\"#3f8fc4\" stroke-width=\"1.1\" fill=\"none\" stroke-linecap=\"round\" d=\"M 0,0 L 20,30 L 40,0\"/>";
    CHECK(r3 == r3_exp);
}

TEST_CASE("plates build_plates golden (repos-clone reference)") {
    auto p = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12);
    CHECK(p.size() == 12);

    // plate 0 (id 1) golden
    CHECK(p[0].plate_id == 1);
    CHECK(p[0].crust == "oceanic");
    CHECK(p[0].area_value == doctest::Approx(8230.917433927625));
    CHECK(p[0].seed_point.first == doctest::Approx(299.21740396879613));
    CHECK(p[0].seed_point.second == doctest::Approx(130.33594210008562));
    CHECK(p[0].pole_lat == doctest::Approx(35.3746684640646));
    CHECK(p[0].pole_lon == doctest::Approx(137.49768929556012));
    CHECK(p[0].omega_deg_my == doctest::Approx(-0.2556316964328289));
    CHECK(p[0].radius_deg == doctest::Approx(13.70587096363306));
    CHECK(p[0].weight == doctest::Approx(0.028611328059464702));
    CHECK(p[0].target_points == 15);
    CHECK(p[0].age == doctest::Approx(0.18101874133571982));
    CHECK(p[0].mean_height_m == doctest::Approx(-4207.880057301372));
    CHECK(p[0].cells.size() == 720);
    CHECK(p[0].outline.size() == 2);
    CHECK(p[0].outline[0].size() == 37);
    CHECK(p[0].outline[0].front().first == doctest::Approx(360.0));
    CHECK(p[0].outline[0].front().second == doctest::Approx(164.25));
    CHECK(p[0].outline[0].back().first == doctest::Approx(360.0));
    CHECK(p[0].outline[0].back().second == doctest::Approx(164.25));
    CHECK(p[0].cells[0].size() == 4);
    CHECK(p[0].cells[0][0].first == doctest::Approx(0.0));
    CHECK(p[0].cells[0][0].second == doctest::Approx(164.5));

    // spot checks other plates
    CHECK(p[1].plate_id == 2);
    CHECK(p[1].crust == "oceanic");
    CHECK(p[1].area_value == doctest::Approx(4257.543087675089));
    CHECK(p[1].seed_point.first == doctest::Approx(246.93177536129951));
    CHECK(p[1].seed_point.second == doctest::Approx(52.81758231466507));
    CHECK(p[1].omega_deg_my == doctest::Approx(-0.5726041712798178));
    CHECK(p[1].target_points == 13);
    CHECK(p[1].cells.size() == 135);
    CHECK(p[1].outline.size() == 1);

    CHECK(p[11].plate_id == 12);
    CHECK(p[11].crust == "continental");
    CHECK(p[11].area_value == doctest::Approx(10709.166064490326));
    CHECK(p[11].target_points == 12);
    CHECK(p[11].outline.size() == 1);

    // total area coverage
    double total = 0.0;
    for (const auto& pl : p) total += pl.area();
    CHECK(total == doctest::Approx(64800.2056172142));
    CHECK(std::fabs(total / (360.0 * 180.0) - 1.0) < 1e-4);
}

TEST_CASE("plates determinism and different seed") {
    auto a = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12);
    auto b = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12);
    CHECK(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].plate_id == b[i].plate_id);
        CHECK(a[i].area_value == doctest::Approx(b[i].area_value));
        CHECK(a[i].seed_point.first == doctest::Approx(b[i].seed_point.first));
        CHECK(a[i].seed_point.second == doctest::Approx(b[i].seed_point.second));
        CHECK(a[i].omega_deg_my == doctest::Approx(b[i].omega_deg_my));
        CHECK(a[i].crust == b[i].crust);
        CHECK(a[i].target_points == b[i].target_points);
    }

    auto c = build_plates(static_cast<std::uint64_t>(0x5EEDULL ^ 1ULL), 360.0, 180.0, 12);
    bool diff = (a.size() != c.size());
    if (!diff) {
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::fabs(a[i].area_value - c[i].area_value) > 1e-9) { diff = true; break; }
        }
    }
    CHECK(diff);
}

TEST_CASE("plates caps, crust, ranges, invariants") {
    auto caps = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12,
                             "pcg32", OMEGA_RANGE, std::vector<double>{}, 0.30,
                             std::make_pair(7, 37), std::make_pair(6.0, 24.0), 1.0,
                             std::make_pair(720, 360), true, true, 2, 0.03,
                             std::make_pair(std::string("land"), std::string("water")));
    REQUIRE(caps.size() == 12);
    // north/south caps
    CHECK(caps[0].seed_point.first == doctest::Approx(180.0));
    CHECK(caps[0].seed_point.second == doctest::Approx(0.0));
    CHECK(caps[0].crust == "continental");
    CHECK(caps[0].mean_height_m > 0.0);
    CHECK(caps[0].radius_deg == doctest::Approx(6.0));

    CHECK(caps[1].seed_point.first == doctest::Approx(180.0));
    CHECK(caps[1].seed_point.second == doctest::Approx(180.0));
    CHECK(caps[1].crust == "oceanic");
    CHECK(caps[1].mean_height_m < 0.0);
    CHECK(caps[1].radius_deg == doctest::Approx(6.0));

    // invariants on default build
    auto p = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12);
    bool hasC = false;
    bool hasO = false;
    for (const auto& pl : p) {
        if (pl.crust == "continental") hasC = true;
        if (pl.crust == "oceanic") hasO = true;
        CHECK(std::fabs(pl.omega_deg_my) >= 0.05);
        CHECK(std::fabs(pl.omega_deg_my) <= 0.60);
        CHECK(pl.pole_lat >= -90.0);
        CHECK(pl.pole_lat <= 90.0);
        CHECK(pl.pole_lon >= -180.0);
        CHECK(pl.pole_lon <= 180.0);
        CHECK(pl.age >= 0.0);
        CHECK(pl.age <= 1.0);
        CHECK(!pl.cells.empty());
        CHECK(!pl.outline.empty());
        for (const auto& cell : pl.cells) CHECK(cell.size() >= 3);
    }
    CHECK(hasC);
    CHECK(hasO);
}

TEST_CASE("plates count range, omega_explicit, errors") {
    auto small = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, std::make_pair(7, 9));
    CHECK(small.size() == 9);

    auto exact = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 15);
    CHECK(exact.size() == 15);

    std::vector<double> oe = {0.1, 0.2};
    auto p = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 5,
                          "pcg32", OMEGA_RANGE, oe);
    REQUIRE(p.size() == 5);
    // magnitudes abs(0.1), abs(0.2), then extend last (0.2)
    CHECK(std::fabs(p[0].omega_deg_my) == doctest::Approx(0.1));
    CHECK(std::fabs(p[1].omega_deg_my) == doctest::Approx(0.2));
    CHECK(std::fabs(p[2].omega_deg_my) == doctest::Approx(0.2));
    CHECK(std::fabs(p[3].omega_deg_my) == doctest::Approx(0.2));
    CHECK(std::fabs(p[4].omega_deg_my) == doctest::Approx(0.2));
    // exact signs from reference
    CHECK(p[0].omega_deg_my == doctest::Approx(0.1));
    CHECK(p[1].omega_deg_my == doctest::Approx(-0.2));
    CHECK(p[2].omega_deg_my == doctest::Approx(-0.2));
    CHECK(p[3].omega_deg_my == doctest::Approx(-0.2));
    CHECK(p[4].omega_deg_my == doctest::Approx(0.2));

    CHECK_THROWS(build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12, "no-such-algorithm"));
}

TEST_CASE("svgout plate_group golden (repos-clone reference)") {
    auto p = build_plates(static_cast<std::uint64_t>(0x5EEDULL), 360.0, 180.0, 12);
    const std::string g = plate_group(p[0]);
    const std::string exp =
        "  <g data-class=\"plate\" data-plate=\"1\" data-crust=\"oceanic\" data-pole-lat=\"35.375\" data-pole-lon=\"137.498\" data-omega-deg-my=\"-0.256\">\n"
        "    <path fill=\"#2f6f9f\" stroke=\"#101820\" stroke-width=\"0.6\" d=\"M 360,164.25 L 351.266,159.484 L 346.75,155.5 L 343.516,151.234 L 338.844,141.906 L 336.344,134.406 L 333.141,120.859 L 322.516,120.734 L 308.016,119.234 L 294.594,116.656 L 280.016,112.453 L 279.391,119.641 L 270.109,119.641 L 269.484,108.766 L 252.75,101.281 L 238.406,107.656 L 221,113.344 L 213.234,119.484 L 204.922,124.672 L 191.359,130.859 L 184.984,144.234 L 180.984,149.734 L 177.5,153.25 L 171.422,157.672 L 164.406,161.156 L 156.906,163.656 L 147.484,165.734 L 136.484,167.234 L 121.5,168.25 L 100.016,168.266 L 87.484,170.234 L 72,171.25 L 43,171.25 L 28.016,170.234 L 13.094,168.156 L 0.75,164.5 L 360,164.25 Z\"/>\n"
        "    <path fill=\"#2f6f9f\" stroke=\"#101820\" stroke-width=\"0.6\" d=\"M 360,179.75 L 1,179.75 L 360,179.75 Z\"/>\n"
        "  </g>";
    CHECK(g == exp);
}

TEST_CASE("spin json round trip") {
    PlanetParams pp;
    auto tmp = std::filesystem::temp_directory_path() / "spin_test.json";
    write_spin_json(tmp, pp);
    std::ifstream in(tmp);
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::filesystem::remove(tmp);
    auto parsed = riftfall::sgm::worldsim::parse(content);
    CHECK(parsed.is_object());
    CHECK(parsed.get("schema").as_string() == "planet.spin/1");
    CHECK(parsed.get("periodSeconds").as_number() == doctest::Approx(86400.0));
    CHECK(parsed.get("axisTiltDeg").as_number() == doctest::Approx(0.0));
    CHECK(parsed.get("retrograde").as_bool() == false);
    CHECK(parsed.get("tidalLock").as_bool() == false);
}

TEST_CASE("spin descriptor golden values") {
    PlanetParams pp;
    pp.rotation_period_seconds = 123.0;
    pp.rotation_retrograde = true;
    auto d = spin_descriptor(pp);
    CHECK(d.get("periodSeconds").as_number() == doctest::Approx(123.0));
    CHECK(d.get("retrograde").as_bool() == true);
}
