#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/report.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <cstdint>
#include <string>

using riftfall::sgm::gen::canonical_json;
using riftfall::sgm::gen::compute_inputs_digest;
using riftfall::sgm::gen::build_inputs_digest;
using riftfall::sgm::gen::climate_months;
using riftfall::sgm::gen::climate_months_block;
using riftfall::sgm::gen::json_pretty;
using riftfall::sgm::gen::json_pretty_document;
using riftfall::sgm::gen::ice_field_summary;
using riftfall::sgm::gen::orbit_ice_report_blocks;
using riftfall::sgm::gen::fill_orbit_ice_report;
using riftfall::sgm::gen::ORBIT_REPORT_MISSING_REASON;
using riftfall::sgm::gen::SEA_ICE_REPORT_MISSING_REASON;
using riftfall::sgm::gen::PlanetParams;
using riftfall::sgm::worldsim::JsonValue;
using riftfall::sgm::worldsim::JsonObject;
using riftfall::sgm::worldsim::JsonArray;
using riftfall::sgm::worldsim::parse;

static JsonValue arr2(std::initializer_list<std::initializer_list<double>> rows) {
    JsonValue a = JsonValue(JsonArray{});
    for (auto& r : rows) {
        JsonValue row = JsonValue(JsonArray{});
        for (double v : r) row.push_back(JsonValue(v));
        a.push_back(row);
    }
    return a;
}

TEST_CASE("climate_months_block golden structure") {
    auto cm = climate_months();
    CHECK(cm.is_object());
    CHECK(cm.get("monthCountAstro").as_number() == 12.0);
    CHECK(cm.get("sectorDeg").as_number() == 30.0);
    CHECK(cm.get("phaseOffsetDeg").as_number() == 0.0);
    CHECK(cm.get("monthCalendar").as_number() == 12.0);
    CHECK(cm.get("note").is_string());
    // Exact UTF-8 note from temperature.py CLIMATE_MONTHS.
    const std::string expectedNote =
        "\xd0\x90\xd1\x81\xd1\x82\xd1\x80\xd0\xbe\xd0\xbd\xd0\xbe\xd0\xbc\xd0\xb8\xd1\x87\xd0\xb5\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9 "
        "\xd0\xbc\xd0\xb5\xd1\x81\xd1\x8f\xd1\x86 \xe2\x80\x94 "
        "\xd1\x81\xd0\xb5\xd0\xba\xd1\x82\xd0\xbe\xd1\x80 "
        "\xd1\x81\xd0\xbe\xd0\xbb\xd0\xbd\xd0\xb5\xd1\x87\xd0\xbd\xd0\xbe\xd0\xb9 "
        "\xd0\xb4\xd0\xbe\xd0\xbb\xd0\xb3\xd0\xbe\xd1\x82\xd1\x8b 30\xc2\xb0 "
        "\xd0\xbe\xd1\x82 \xd1\x80\xd0\xb0\xd0\xb2\xd0\xbd\xd0\xbe\xd0\xb4\xd0\xb5\xd0\xbd\xd1\x81\xd1\x82\xd0\xb2\xd0\xb8\xd1\x8f; "
        "\xd0\xba\xd0\xb0\xd0\xbb\xd0\xb5\xd0\xbd\xd0\xb4\xd0\xb0\xd1\x80\xd0\xbd\xd1\x8b\xd0\xb9 (12) \xe2\x80\x94 "
        "\xd1\x82\xd0\xbe\xd0\xbb\xd1\x8c\xd0\xba\xd0\xbe \xd0\xbf\xd0\xbe\xd0\xb4\xd0\xbf\xd0\xb8\xd1\x81\xd1\x8c, "
        "\xd0\xb2 \xd1\x84\xd0\xb8\xd0\xb7\xd0\xb8\xd0\xba\xd0\xb5 "
        "\xd0\xbd\xd0\xb5 \xd1\x83\xd1\x87\xd0\xb0\xd1\x81\xd1\x82\xd0\xb2\xd1\x83\xd0\xb5\xd1\x82 [\xd0\x90]";
    CHECK(cm.get("note").as_string() == expectedNote);

    auto block = climate_months_block();
    CHECK(block.is_object());
    CHECK(block.contains("months"));
    CHECK(block.get("months").get("monthCountAstro").as_number() == 12.0);
    // golden canonical form check (structure stable)
    std::string c = canonical_json(block);
    CHECK(c.find("\"monthCountAstro\":12") != std::string::npos);
    CHECK(c.find("\"sectorDeg\":30") != std::string::npos);
    CHECK(c.find("\"monthCalendar\":12") != std::string::npos);
}

TEST_CASE("canonical_json sort_keys separators and numbers") {
    // payload has no integer-valued float ambiguity (1.5, -2.25 are non-integer; bool/null/string)
    JsonValue payload = JsonValue(JsonObject{});
    JsonValue b = JsonValue(JsonArray{});
    b.push_back(JsonValue(true));
    b.push_back(JsonValue(nullptr));
    b.push_back(JsonValue(std::string("\xC3\xA9"))); // é UTF-8
    payload.set("b", b);
    payload.set("a", JsonValue(1.5));
    JsonValue c = JsonValue(JsonObject{});
    c.set("d", JsonValue(-2.25));
    c.set("e", JsonValue(std::string("x")));
    payload.set("c", c);

    const std::string cj = canonical_json(payload);
    // Python: {"a":1.5,"b":[true,null,"é"],"c":{"d":-2.25,"e":"x"}} (ensure_ascii=False)
    const std::string expected = std::string("{\"a\":1.5,\"b\":[true,null,\"") + "\xC3\xA9" + "\"],\"c\":{\"d\":-2.25,\"e\":\"x\"}}";
    CHECK(cj == expected);

    // digest golden from Python
    const std::string dig = compute_inputs_digest(payload);
    CHECK(dig == "sha256:9224ddf31ed3d26aa3ec2d3f9a68c12a0f8dc689a6590adffbef323864adb724");

    // determinism
    CHECK(canonical_json(payload) == cj);
    CHECK(compute_inputs_digest(payload) == dig);
}

TEST_CASE("canonical_json integer-valued numbers and order") {
    JsonValue v = JsonValue(JsonObject{});
    v.set("z", JsonValue(1.0));
    v.set("a", JsonValue(0.0));
    v.set("m", JsonValue(-2.0));
    // integer-valued printed as integer (no .0) per task [G]
    CHECK(canonical_json(v) == "{\"a\":0,\"m\":-2,\"z\":1}");
}

TEST_CASE("build_inputs_digest") {
    PlanetParams p{};
    const std::string d1 = build_inputs_digest(42, 1920.0, 960.0, "pcg32", p, "all", "json");
    CHECK(d1.rfind("sha256:", 0) == 0);
    CHECK(d1.size() == std::string("sha256:").size() + 64);
    // determinism
    const std::string d2 = build_inputs_digest(42, 1920.0, 960.0, "pcg32", p, "all", "json");
    CHECK(d1 == d2);
    // default climate_engine == "vector" equals explicit
    const std::string d3 = build_inputs_digest(42, 1920.0, 960.0, "pcg32", p, "all", "json",
        JsonValue(JsonObject{}), "vector");
    CHECK(d1 == d3);
    // change seed changes digest
    const std::string d4 = build_inputs_digest(43, 1920.0, 960.0, "pcg32", p, "all", "json");
    CHECK(d4 != d1);
    // change params changes digest
    PlanetParams p2{};
    p2.sea_ice_enabled = false;
    const std::string d5 = build_inputs_digest(42, 1920.0, 960.0, "pcg32", p2, "all", "json");
    CHECK(d5 != d1);

    // [G] Python golden mismatch expected: default PlanetParams.to_dict() contains integer-valued floats
    // (e.g. periodSeconds 86400.0, grid 1440/720) which Python json.dumps prints as 86400.0/1440.0,
    // but our canonical_json prints integer-valued doubles as integers (86400/1440). Therefore the
    // digest will NOT match Python's _build_inputs_digest for this payload. We verify determinism and
    // structure instead. (If a future JsonValue gains int/float distinction, add Python golden here.)
    // Python reference (informational): sha256:eece372781d1734a77beb87c35a8b830fe16aaba9470cfa443e757b0bb65f57c
    CHECK(d1 != "sha256:eece372781d1734a77beb87c35a8b830fe16aaba9470cfa443e757b0bb65f57c");
}

TEST_CASE("json_pretty golden") {
    JsonValue v = JsonValue(JsonObject{});
    v.set("a", JsonValue(1.0));
    JsonValue b = JsonValue(JsonArray{});
    b.push_back(JsonValue(true));
    b.push_back(JsonValue(nullptr));
    b.push_back(JsonValue(std::string("\xC3\xA9")));
    v.set("b", b);
    JsonValue c = JsonValue(JsonObject{});
    c.set("d", JsonValue(1.5));
    v.set("c", c);

    const std::string p = json_pretty(v);
    const std::string expected =
        "{\n"
        "  \"a\": 1,\n"
        "  \"b\": [\n"
        "    true,\n"
        "    null,\n"
        "    \"\xC3\xA9\"\n"
        "  ],\n"
        "  \"c\": {\n"
        "    \"d\": 1.5\n"
        "  }\n"
        "}";
    CHECK(p == expected);
    CHECK(json_pretty_document(v) == expected + "\n");

    // empty {} and []
    CHECK(json_pretty(JsonValue(JsonObject{})) == "{}");
    CHECK(json_pretty(JsonValue(JsonArray{})) == "[]");
}

TEST_CASE("ice_field_summary float64 2d") {
    auto a = arr2({{0.0, 0.25}, {0.5, 0.0}});
    auto s = ice_field_summary(a, "float64");
    CHECK(s.get("shape").is_array());
    CHECK(s.get("shape").as_array().size() == 2);
    CHECK(s.get("shape").as_array()[0].as_number() == 2.0);
    CHECK(s.get("shape").as_array()[1].as_number() == 2.0);
    CHECK(s.get("dtype").as_string() == "float64");
    CHECK(s.get("size").as_number() == 4.0);
    CHECK(s.get("min").as_number() == doctest::Approx(0.0));
    CHECK(s.get("max").as_number() == doctest::Approx(0.5));
    CHECK(s.get("nonzero").as_number() == 2.0);
}

TEST_CASE("ice_field_summary uint8 1d") {
    JsonValue a = JsonValue(JsonArray{});
    a.push_back(JsonValue(1.0));
    a.push_back(JsonValue(0.0));
    a.push_back(JsonValue(2.0));
    a.push_back(JsonValue(0.0));
    auto s = ice_field_summary(a, "uint8");
    CHECK(s.get("shape").as_array().size() == 1);
    CHECK(s.get("shape").as_array()[0].as_number() == 4.0);
    CHECK(s.get("dtype").as_string() == "uint8");
    CHECK(s.get("size").as_number() == 4.0);
    CHECK(s.get("min").as_number() == doctest::Approx(0.0));
    CHECK(s.get("max").as_number() == doctest::Approx(2.0));
    CHECK(s.get("nonzero").as_number() == 2.0);
}

TEST_CASE("ice_field_summary empty and scalar") {
    auto empty = ice_field_summary(JsonValue(JsonArray{}), "float64");
    CHECK(empty.get("shape").as_array().size() == 1);
    CHECK(empty.get("shape").as_array()[0].as_number() == 0.0);
    CHECK(empty.get("dtype").as_string() == "float64");
    CHECK(empty.get("size").as_number() == 0.0);
    CHECK(!empty.contains("min"));
    CHECK(!empty.contains("max"));
    CHECK(!empty.contains("nonzero"));

    auto scalar = ice_field_summary(JsonValue(3.5), "float64");
    CHECK(scalar.get("shape").as_array().empty());
    CHECK(scalar.get("size").as_number() == 1.0);
    CHECK(scalar.get("min").as_number() == doctest::Approx(3.5));
    CHECK(scalar.get("max").as_number() == doctest::Approx(3.5));
    CHECK(scalar.get("nonzero").as_number() == 1.0);
}

TEST_CASE("orbit_ice_report_blocks golden") {
    PlanetParams p{};
    JsonValue climate = JsonValue(JsonObject{});

    JsonValue orbit = JsonValue(JsonObject{});
    orbit.set("eccentricity", JsonValue(0.0167));
    orbit.set("obliquityDeg", JsonValue(23.44));
    orbit.set("perihelionLongitudeDeg", JsonValue(102.9));
    orbit.set("periodDays", JsonValue(365.25));
    orbit.set("months", JsonValue(12.0));
    JsonValue mb = JsonValue(JsonArray{}); mb.push_back(JsonValue(0.0)); mb.push_back(JsonValue(30.0));
    orbit.set("monthBoundariesDays", mb);
    JsonValue mw = JsonValue(JsonArray{});
    for (int i = 0; i < 12; ++i) mw.push_back(JsonValue(1.0));
    orbit.set("monthWeights", mw);
    orbit.set("solarConstantWm2", JsonValue(1361.0));
    orbit.set("timeWeighted", JsonValue(true));
    orbit.set("extra", JsonValue(std::string("keep"))); // extra key preserved
    climate.set("orbit", orbit);

    JsonValue ice = JsonValue(JsonObject{});
    ice.set("ice_fraction_annual", arr2({{0.0, 0.25}, {0.5, 0.0}}));
    // uint8 mask named with "mask" -> dtype heuristic uint8
    ice.set("ice_mask", arr2({{0.0, 1.0}, {1.0, 0.0}}));
    climate.set("ice", ice);

    auto blocks = orbit_ice_report_blocks(climate, p);
    REQUIRE(blocks.first.has_value());
    REQUIRE(blocks.second.has_value());
    const auto& ob = *blocks.first;
    CHECK(ob.get("eccentricity").as_number() == doctest::Approx(0.0167));
    CHECK(ob.get("obliquityDeg").as_number() == doctest::Approx(23.44));
    CHECK(ob.get("perihelionLongitudeDeg").as_number() == doctest::Approx(102.9));
    CHECK(ob.get("periodDays").as_number() == doctest::Approx(365.25));
    CHECK(ob.get("months").as_number() == 12.0);
    CHECK(ob.get("solarConstantWm2").as_number() == doctest::Approx(1361.0));
    CHECK(ob.get("timeWeighted").as_bool() == true);
    CHECK(ob.get("extra").as_string() == "keep");
    // order: first key should be eccentricity (from _ORBIT_REPORT_FIELDS)
    REQUIRE(ob.is_object());
    CHECK(ob.as_object().at(0).first == "eccentricity");

    const auto& sb = *blocks.second;
    CHECK(sb.get("schema").as_string() == "planet.sea-ice/1");
    CHECK(sb.get("months").as_number() == 12.0);
    CHECK(sb.get("fields").is_object());
    auto frac = sb.get("fields").get("ice_fraction_annual");
    CHECK(frac.get("dtype").as_string() == "float64");
    CHECK(frac.get("nonzero").as_number() == 2.0);
    auto mask = sb.get("fields").get("ice_mask");
    CHECK(mask.get("dtype").as_string() == "uint8"); // heuristic
    CHECK(mask.get("nonzero").as_number() == 2.0);

    const auto& sp = sb.get("params");
    CHECK(sp.get("sea_ice_enabled").as_bool() == true);
    CHECK(sp.get("sea_ice_freeze_temp_c").as_number() == doctest::Approx(-1.9));
    CHECK(sp.get("sea_ice_growth_m_per_day_k").as_number() == doctest::Approx(0.003));
    CHECK(sp.get("sea_ice_melt_m_per_day_k").as_number() == doctest::Approx(0.01));
    CHECK(sp.get("sea_ice_max_thickness_m").as_number() == doctest::Approx(3.0));
    CHECK(sp.get("sea_ice_full_fraction_thickness_m").as_number() == doctest::Approx(0.5));
    CHECK(sp.get("ice_bridge_enabled").as_bool() == true);
    CHECK(sp.get("ice_bridge_fraction_threshold").as_number() == doctest::Approx(0.9));
    CHECK(sp.get("ice_bridge_thickness_threshold_m").as_number() == doctest::Approx(0.5));
    CHECK(sp.get("ice_albedo_passes").as_number() == 2.0);
    CHECK(sp.get("ice_ocean_passes").as_number() == 2.0);
    CHECK(sp.get("ice_albedo").as_number() == doctest::Approx(0.45));
}

TEST_CASE("orbit_ice_report_blocks empty climate") {
    PlanetParams p{};
    auto blocks = orbit_ice_report_blocks(JsonValue(JsonObject{}), p);
    CHECK(!blocks.first.has_value());
    CHECK(!blocks.second.has_value());
    // non-object climate
    auto blocks2 = orbit_ice_report_blocks(JsonValue(nullptr), p);
    CHECK(!blocks2.first.has_value());
    CHECK(!blocks2.second.has_value());
}

TEST_CASE("fill_orbit_ice_report fills and removes reason") {
    PlanetParams p{};
    JsonValue climate = JsonValue(JsonObject{});
    JsonValue orbit = JsonValue(JsonObject{});
    orbit.set("eccentricity", JsonValue(0.0));
    climate.set("orbit", orbit);
    JsonValue ice = JsonValue(JsonObject{});
    ice.set("ice_fraction_annual", arr2({{0.0}}));
    climate.set("ice", ice);

    JsonValue report = JsonValue(JsonObject{});
    report.set("orbitUnavailableReason", JsonValue(std::string("old")));
    report.set("seaIceUnavailableReason", JsonValue(std::string("old")));
    fill_orbit_ice_report(report, climate, p);
    CHECK(report.get("orbit").is_object());
    CHECK(!report.contains("orbitUnavailableReason"));
    CHECK(report.get("seaIce").is_object());
    CHECK(!report.contains("seaIceUnavailableReason"));
}

TEST_CASE("fill_orbit_ice_report missing sets null and exact reasons") {
    PlanetParams p{};
    JsonValue report = JsonValue(JsonObject{});
    fill_orbit_ice_report(report, JsonValue(JsonObject{}), p);
    CHECK(report.get("orbit").is_null());
    CHECK(report.get("seaIce").is_null());
    CHECK(report.get("orbitUnavailableReason").as_string() == std::string(ORBIT_REPORT_MISSING_REASON));
    CHECK(report.get("seaIceUnavailableReason").as_string() == std::string(SEA_ICE_REPORT_MISSING_REASON));
}

TEST_CASE("fill_orbit_ice_report does not overwrite existing blocks") {
    PlanetParams p{};
    JsonValue report = JsonValue(JsonObject{});
    JsonValue existing = JsonValue(JsonObject{});
    existing.set("kept", JsonValue(true));
    report.set("orbit", existing);
    fill_orbit_ice_report(report, JsonValue(JsonObject{}), p);
    // orbit existed -> must not be replaced
    CHECK(report.get("orbit").is_object());
    CHECK(report.get("orbit").get("kept").as_bool() == true);
    // seaIce missing -> filled
    CHECK(report.get("seaIce").is_null());
    CHECK(report.get("seaIceUnavailableReason").as_string() == std::string(SEA_ICE_REPORT_MISSING_REASON));
}
