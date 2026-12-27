#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include "riftfall/sgm/gen/capvector.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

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

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

double max_abs_lat(const std::vector<riftfall::sgm::gen::CapBand>& bands) {
    double m = 0.0;
    for (const auto& b : bands)
        for (const auto& poly : b.polygons)
            for (const auto& ring : poly)
                for (const auto& pt : ring)
                    m = std::max(m, std::fabs(pt.second));
    return m;
}
double min_lat(const std::vector<riftfall::sgm::gen::CapBand>& bands) {
    double m = 1e9;
    bool any = false;
    for (const auto& b : bands)
        for (const auto& poly : b.polygons)
            for (const auto& ring : poly)
                for (const auto& pt : ring) { m = std::min(m, pt.second); any = true; }
    return any ? m : 0.0;
}
double max_lat(const std::vector<riftfall::sgm::gen::CapBand>& bands) {
    double m = -1e9;
    bool any = false;
    for (const auto& b : bands)
        for (const auto& poly : b.polygons)
            for (const auto& ring : poly)
                for (const auto& pt : ring) { m = std::max(m, pt.second); any = true; }
    return any ? m : 0.0;
}

} // namespace

TEST_CASE("cap_rows basic and clamp") {
    using namespace riftfall::sgm::gen;
    CHECK(cap_rows(1, 84.5) == 1);
    CHECK(cap_rows(100, 90.0) == 1);
    CHECK(cap_rows(100, 80.0) >= 1);
    CHECK(cap_rows(100, 80.0) <= 100);
    // formula banker's
    CHECK(cap_rows(18, 84.5) == _py_round_int((90.0-84.5)/180.0*18.0));
}

TEST_CASE("supersample_2x shape") {
    using namespace riftfall::sgm::gen;
    std::vector<std::vector<double>> sub = {{1.0,2.0,3.0},{4.0,5.0,6.0},{7.0,8.0,9.0}};
    auto r = _supersample_2x(sub, 2, 2);
    CHECK(r.hnx == 4);
    CHECK(r.hny == 4);
    CHECK(r.grid.size() == 5);
    CHECK(r.grid[0].size() == 5);
    // corners preserved
    CHECK(r.grid[0][0] == doctest::Approx(1.0));
    CHECK(r.grid[4][4] == doctest::Approx(9.0));
}

TEST_CASE("clamp_ring and clamp_bands") {
    using namespace riftfall::sgm::gen;
    std::vector<LonLat> ring = {LonLat{-180.0, 80.0}, LonLat{0.0, 95.0}};
    auto cr = _clamp_ring(ring, true, 84.5);
    CHECK(cr[1].second == doctest::Approx(90.0));
    CHECK(cr[0].second == doctest::Approx(84.5));
}

TEST_CASE("cap_relief_bands north/south ranges") {
    using namespace riftfall::sgm::gen;
    const int nx = 36, ny = 18;
    auto field = make_field(nx, ny);
    std::vector<double> levels = {0.0, 1000.0};
    auto nb = cap_relief_bands(field, nx, ny, levels, true, 0.08);
    CHECK(nb.size() == 1);
    CHECK(max_abs_lat(nb) == doctest::Approx(90.0));
    CHECK(min_lat(nb) >= 84.5);
    auto sb = cap_relief_bands(field, nx, ny, levels, false, 0.08);
    CHECK(sb.size() == 1);
    CHECK(max_lat(sb) <= -84.5);
}

TEST_CASE("cap_shade_bands count and colors") {
    using namespace riftfall::sgm::gen;
    const int nx = 36, ny = 18;
    auto field = make_field(nx, ny);
    auto res = cap_shade_bands(field, nx, ny, 12, true, 0.08);
    CHECK(res.bands.size() == 12);
    CHECK(res.colors.size() == 12);
    CHECK(res.colors[0].size() == 7); // #rrggbb
    CHECK(res.colors[0][0] == '#');
}

TEST_CASE("cap_coast_chains no pole vertices") {
    using namespace riftfall::sgm::gen;
    const int nx = 36, ny = 18;
    auto field = make_field(nx, ny);
    auto runs = cap_coast_chains(field, nx, ny, true, 0.06);
    // may be empty or not; check invariant
    for (const auto& run : runs) {
        for (const auto& pt : run) {
            CHECK(std::fabs(pt.second) < 89.0);
            CHECK(std::fabs(pt.second) >= 84.5);
        }
    }
    // sorted by length desc
    for (std::size_t i = 1; i < runs.size(); ++i) {
        CHECK(runs[i-1].size() >= runs[i].size());
    }
}

TEST_CASE("write_cap_vectors files and merge") {
    using namespace riftfall::sgm::gen;
    const int nx = 36, ny = 18;
    auto field = make_field(nx, ny);
    auto shade = make_field(nx, ny);
    std::vector<double> levels = {0.0, 1000.0};
    fs::path tmp = fs::temp_directory_path() / "capv_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    // pre-create global files for merge
    {
        riftfall::sgm::worldsim::JsonValue coll(riftfall::sgm::worldsim::JsonObject{});
        coll.as_object().push_back({"type", riftfall::sgm::worldsim::JsonValue("FeatureCollection")});
        riftfall::sgm::worldsim::JsonArray feats;
        coll.as_object().push_back({"features", riftfall::sgm::worldsim::JsonValue(std::move(feats))});
        riftfall::sgm::gen::write_collection((tmp / "relief.geojson").string(), coll);
        riftfall::sgm::gen::write_collection((tmp / "relief-hillshade.geojson").string(), coll);
        riftfall::sgm::gen::write_collection((tmp / "coast.geojson").string(), coll);
    }
    auto block = write_cap_vectors(tmp, field, shade, nx, ny, levels, 0.08, 0.06, 12);
    // 6 files
    const char* names[] = {"pole-north-relief.geojson","pole-south-relief.geojson",
        "pole-north-hillshade.geojson","pole-south-hillshade.geojson",
        "pole-north-coast.geojson","pole-south-coast.geojson"};
    for (const char* n : names) {
        CHECK(fs::exists(tmp / n));
    }
    // bytes match
    auto reliefObj = block.find("relief");
    // find north entry
    // Just check bytes for one
    std::string content = read_file(tmp / "pole-north-relief.geojson");
    // block relief.north.bytes
    // navigate
    const auto& rNorth = reliefObj->as_object();
    // rNorth is array of pairs; find "north"
    for (const auto& kv : rNorth) {
        if (kv.first == "north") {
            double bytes = kv.second.find("bytes")->as_number();
            CHECK(bytes == static_cast<double>(content.size()));
            double features = kv.second.find("features")->as_number();
            // features >=0
            CHECK(features >= 0.0);
        }
    }
    // mergedSources present
    CHECK(block.find("mergedSources") != nullptr);
    // check polar features in relief.geojson
    std::string rtext = read_file(tmp / "relief.geojson");
    auto rcoll = riftfall::sgm::worldsim::parse(rtext);
    const auto* rfeatures = rcoll.find("features");
    CHECK(rfeatures != nullptr);
    bool hasPolar = false;
    if (rfeatures && rfeatures->is_array()) {
        for (const auto& f : rfeatures->as_array()) {
            const auto* props = f.find("properties");
            if (props && props->is_object()) {
                const auto* p = props->find("polar");
                if (p && p->is_bool() && p->as_bool()) { hasPolar = true; break; }
            }
        }
    }
    CHECK(hasPolar);

    // idempotency: re-run merge, totalFeatures unchanged
    // capture total
    int totalBefore = 0;
    if (rfeatures && rfeatures->is_array()) totalBefore = static_cast<int>(rfeatures->as_array().size());
    auto info2 = merge_polar_into_global(tmp);
    std::string rtext2 = read_file(tmp / "relief.geojson");
    auto rcoll2 = riftfall::sgm::worldsim::parse(rtext2);
    const auto* rf2 = rcoll2.find("features");
    int totalAfter = rf2 && rf2->is_array() ? static_cast<int>(rf2->as_array().size()) : 0;
    CHECK(totalAfter == totalBefore);

    fs::remove_all(tmp);
}

TEST_CASE("merge_polar_into_global graceful skip") {
    using namespace riftfall::sgm::gen;
    fs::path tmp = fs::temp_directory_path() / "capv_empty";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    // no files
    auto info = merge_polar_into_global(tmp);
    CHECK(info.is_object());
    // empty object
    CHECK(info.as_object().empty());
    fs::remove_all(tmp);
}
