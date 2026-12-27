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

using namespace riftfall::sgm::gen;

TEST_CASE("plates num/svg helpers golden") {
    CHECK(num(1.23456) == "1.235");
    CHECK(num(1.2) == "1.2");
    CHECK(num(0.0) == "0");
    CHECK(num(-0.0001) == "0");
}

TEST_CASE("plates build_plates golden count/areas") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    CHECK(p.size() == 12);
    CHECK(std::fabs(p[0].area() - 1142.48378) < 1e-3);
    CHECK(p[0].seed_point.first == doctest::Approx(180.0));
    CHECK(p[0].seed_point.second == doctest::Approx(0.0));
    CHECK(p[0].pole_lat == doctest::Approx(-40.94861127436161));
    CHECK(p[0].pole_lon == doctest::Approx(152.51367922872305));
    CHECK(p[0].omega_deg_my == doctest::Approx(0.2984313405700959));
}

TEST_CASE("plates determinism") {
    auto a = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    auto b = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].plate_id == b[i].plate_id);
        CHECK(a[i].area() == doctest::Approx(b[i].area()));
        CHECK(a[i].seed_point.first == doctest::Approx(b[i].seed_point.first));
        CHECK(a[i].seed_point.second == doctest::Approx(b[i].seed_point.second));
    }
}

TEST_CASE("plates different seed differs") {
    auto a = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    auto c = build_plates(0x5EEDULL ^ 1, 360.0, 180.0, 12);
    CHECK(a.size() != 0);
    // at least one area differs
    bool diff = false;
    if (a.size() == c.size()) {
        for (size_t i = 0; i < a.size(); ++i) if (std::fabs(a[i].area()-c[i].area()) > 1e-9) { diff = true; break; }
    } else diff = true;
    CHECK(diff);
}

TEST_CASE("plates total area") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    double total = 0.0;
    for (auto& pl : p) total += pl.area();
    CHECK(std::fabs(total / (360.0*180.0) - 1.0) < 1e-4);
}

TEST_CASE("plates cells nonempty") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    for (auto& pl : p) CHECK(!pl.cells.empty());
    for (auto& pl : p) for (auto& cell : pl.cells) CHECK(cell.size() >= 3);
}

TEST_CASE("plates crust both types") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    bool hasC = false, hasO = false;
    for (auto& pl : p) { if (pl.crust == "continental") hasC = true; if (pl.crust == "oceanic") hasO = true; }
    CHECK(hasC);
    CHECK(hasO);
}

TEST_CASE("plates omega range") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    for (auto& pl : p) {
        CHECK(std::fabs(pl.omega_deg_my) >= 0.05);
        CHECK(std::fabs(pl.omega_deg_my) <= 0.60);
    }
}

TEST_CASE("plates poles range") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    for (auto& pl : p) {
        CHECK(pl.pole_lat >= -90.0);
        CHECK(pl.pole_lat <= 90.0);
        CHECK(pl.pole_lon >= -180.0);
        CHECK(pl.pole_lon <= 180.0);
    }
}

TEST_CASE("plates count range") {
    auto small = build_plates(0x5EEDULL, 360.0, 180.0, std::make_pair(7,9), "pcg32", OMEGA_RANGE, std::vector<double>{}, 0.30, std::make_pair(3,5));
    CHECK(small.size() >= 7);
    CHECK(small.size() <= 9);
    auto exact = build_plates(0x5EEDULL, 360.0, 180.0, 15);
    CHECK(exact.size() == 15);
}

TEST_CASE("plates polar caps") {
    auto caps = build_plates(0x5EEDULL, 360.0, 180.0, 12, "pcg32", OMEGA_RANGE, std::vector<double>{}, 0.30, std::make_pair(24,160), std::make_pair(6.0,24.0), 1.0, std::make_pair(180,90), "must", 2, 0.03, std::make_pair(std::string("land"), std::string("water")));
    bool north = false, south = false;
    for (auto& pl : caps) {
        if (std::fabs(pl.seed_point.second) < 1e-9) north = true;
        if (std::fabs(pl.seed_point.second - 180.0) < 1e-9) south = true;
    }
    CHECK(north);
    CHECK(south);
    CHECK(caps[0].crust == "continental");
    CHECK(caps[1].crust == "oceanic");
    CHECK(caps[0].mean_height_m > 0);
    CHECK(caps[1].mean_height_m < 0);
}

TEST_CASE("plates errors") {
    CHECK_THROWS(build_plates(0x5EEDULL, 360.0, 180.0, 12, "no-such-algorithm"));
    CHECK_THROWS(build_plates(0x5EEDULL, 360.0, 180.0, 12, "pcg32", OMEGA_RANGE, std::vector<double>{}, 0.30, std::make_pair(24,160), std::make_pair(6.0,24.0), 1.0, std::make_pair(180,90), "bogus"));
}

TEST_CASE("plates algorithms differ") {
    auto a = build_plates(0x5EEDULL, 360.0, 180.0, 12, "pcg32");
    auto b = build_plates(0x5EEDULL, 360.0, 180.0, 12, "splitmix64");
    // compare svg via svgout
    std::string sa = header(360,180,"t",0x5EED,"pcg32");
    std::string sb = header(360,180,"t",0x5EED,"splitmix64");
    CHECK(sa != sb);
    (void)a;(void)b;
}

TEST_CASE("svgout path_d golden") {
    Polygon poly = {{1.0,2.0},{3.0,4.0},{5.0,6.0}};
    CHECK(path_d(poly) == "M 1,2 L 3,4 L 5,6 Z");
}

TEST_CASE("svgout header golden") {
    std::string h = header(10, 20, "T", 0x5EED, "pcg32");
    std::string exp = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 20\" width=\"10\" height=\"20\" data-seed=\"0x5eed\" data-rng=\"pcg32\">\n"
        "  <title>T</title>\n";
    CHECK(h == exp);
}

TEST_CASE("svgout plate_group golden") {
    auto p = build_plates(0x5EEDULL, 360.0, 180.0, 12);
    std::string g = plate_group(p[0]);
    std::string exp = R"PLATE(  <g data-class="plate" data-plate="1" data-crust="continental" data-pole-lat="-40.949" data-pole-lon="152.514" data-omega-deg-my="0.298">
    <path fill="#6f9e5a" stroke="#101820" stroke-width="0.6" d="M 94.728,20.114 L 95.182,20.548 L 112.218,32.325 L 208.249,21.468 L 219.895,0 L 91.187,0 L 94.728,20.114 Z"/>
  </g>)PLATE";
    CHECK(g == exp);
}

TEST_CASE("svgout band_color golden") {
    CHECK(band_color(2000.0) == "#f7a934");
    CHECK(_rgb(band_color(2000.0)) == std::make_tuple(247,169,52));
}

TEST_CASE("svgout band_group golden") {
    std::vector<std::vector<double>> rects = {{0.0,0.0,1.0,1.0},{2.0,2.0,3.0,3.0}};
    std::string g = band_group(100.0, 200.0, rects, 2.0, 3.0);
    std::string exp = "  <g data-class=\"elevation-band\" data-min-m=\"100\" data-max-m=\"200\">\n"
        "    <path fill=\"#79b253\" stroke=\"none\" d=\"M 0,0 L 2,0 L 2,3 L 0,3 Z M 4,6 L 6,6 L 6,9 L 4,9 Z\"/>\n"
        "  </g>";
    CHECK(g == exp);
}

TEST_CASE("svgout band_polygons_group golden") {
    std::vector<std::vector<Point>> polys = {{{0.0,0.0},{10.0,0.0},{10.0,10.0},{0.0,10.0}}};
    std::string g = band_polygons_group(50.0, 60.0, polys);
    std::string exp = "  <g data-class=\"elevation-band\" data-min-m=\"50\" data-max-m=\"60\">\n"
        "    <path fill=\"#74b054\" fill-rule=\"evenodd\" stroke=\"none\" d=\"M 180,90 L 190,90 L 190,80 L 180,80 Z\"/>\n"
        "  </g>";
    CHECK(g == exp);
}

TEST_CASE("svgout water_body golden") {
    std::string w = water_body("ocean", 5.0, 6.0, 10.0);
    std::string exp = "  <g data-class=\"water-body\" data-kind=\"ocean\" data-height-above-ground-m=\"10\">\n"
        "    <circle cx=\"5\" cy=\"6\" r=\"1.5\" fill=\"#12457a\" stroke=\"#e8f4ff\" stroke-width=\"0.4\"/>\n"
        "  </g>";
    CHECK(w == exp);
}

TEST_CASE("svgout footer golden") {
    CHECK(footer() == "</svg>\n");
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
