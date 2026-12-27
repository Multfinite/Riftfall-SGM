#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/generate.hpp"
#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace riftfall::sgm::gen;
namespace fs = std::filesystem;
namespace worldsim = riftfall::sgm::worldsim;

static std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static worldsim::JsonValue readJson(const fs::path& p) {
    return worldsim::parse(readFile(p));
}

static void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    for (;;) {
        auto pos = s.find(from);
        if (pos == std::string::npos) break;
        s.replace(pos, from.size(), to);
    }
}

static std::string normalizeOutDir(std::string s, const fs::path& outDir) {
    // JSON on Windows stores backslash separators escaped as "\\"; normalize
    // both the native path string and its JSON-escaped form, plus generic form.
    for (const std::string& raw : {outDir.string(), outDir.generic_string()}) {
        std::string escaped;
        for (char c : raw) {
            if (c == '\\') escaped += "\\\\";
            else escaped += c;
        }
        replaceAll(s, escaped, "<OUT>");
        replaceAll(s, raw, "<OUT>");
    }
    return s;
}

static PlanetParams makeSmallParams() {
    PlanetParams pp;
    pp.plates_min = 6;
    pp.plates_max = 6;
    pp.grid = {24, 12};
    pp.band_step_m = 1000.0;
    pp.land_fraction = 0.35;
    return pp;
}

static void requireCommonArtifacts(const fs::path& out) {
    const fs::path maps = out / "maps";
    const std::vector<std::string> required = {
        "tectonics.svg",
        "relief.svg",
        "water.svg",
        "plates.geojson",
        "plate-poles.geojson",
        "relief.geojson",
        "coast.geojson",
        "water.geojson",
        "relief-hillshade.geojson",
        "pole-north-relief.geojson",
        "pole-south-relief.geojson",
        "pole-north-hillshade.geojson",
        "pole-south-hillshade.geojson",
        "pole-north-coast.geojson",
        "pole-south-coast.geojson",
        "spin.json",
        "velocity-field.json",
        "velocity-arrows.geojson",
        "overlays.json",
        "layers.json",
        "wind-field.json",
        "currents-lines.geojson",
        "climate/temperature-annual.json",
        "climate/temperature-annual.geojson",
        "climate/precipitation-annual.geojson",
        "wind-arrows.geojson"
    };
    for (const auto& name : required) {
        INFO("missing: " << name);
        CHECK(fs::exists(maps / name));
        CHECK(fs::file_size(maps / name) > 0);
    }

    // top-level artifacts
    for (const char* name : {"state.t000000.json", "state.latest.json", "budget-report.json", "run-manifest.json", "report.json"}) {
        INFO("missing top-level: " << name);
        CHECK(fs::exists(out / name));
        CHECK(fs::file_size(out / name) > 0);
    }
}

TEST_CASE("generate e2e (export none) produces maps and report") {
    const fs::path out = fs::temp_directory_path() / "riftfall_test_gen_generate_e2e";
    std::error_code ec;
    fs::remove_all(out, ec);

    auto pp = makeSmallParams();
    GenerateOptions opt;
    opt.seed = 0x5eedULL;
    opt.width = 360.0;
    opt.height = 180.0;
    opt.algorithm = "pcg32";
    opt.export_fields = "none";
    opt.field_format = "json";

    const auto t0 = std::chrono::steady_clock::now();
    auto res = generate(out, pp, opt);
    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    INFO("generate(e2e,export=none) ms=" << ms);
    CHECK(ms < 120000); // generous upper bound; observed should be much lower

    requireCommonArtifacts(out);

    // SVG checks
    const std::string tect = readFile(out / "maps" / "tectonics.svg");
    CHECK(tect.rfind("<?xml", 0) == 0);
    CHECK(tect.find("<svg") != std::string::npos);
    CHECK(tect.size() >= 6);
    CHECK(tect.size() >= 7);
    CHECK(tect.substr(tect.size() - 7) == "</svg>\n");

    const std::string relief = readFile(out / "maps" / "relief.svg");
    CHECK(relief.rfind("<?xml", 0) == 0);
    CHECK(relief.find("<svg") != std::string::npos);
    CHECK(relief.size() >= 7);
    CHECK(relief.substr(relief.size() - 7) == "</svg>\n");

    const std::string water = readFile(out / "maps" / "water.svg");
    CHECK(water.rfind("<?xml", 0) == 0);
    CHECK(water.find("<svg") != std::string::npos);
    CHECK(water.size() >= 7);
    CHECK(water.substr(water.size() - 7) == "</svg>\n");

    // report checks
    const auto report = readJson(out / "report.json");
    CHECK(report.get("seed").as_string() == "0x5eed");
    CHECK(report.get("rng").as_string() == "pcg32");
    CHECK(report.get("plateCount").as_number() == doctest::Approx(6.0));
    CHECK(report.get("params").is_object());
    CHECK(report.get("platePoles").get("features").as_number() == doctest::Approx(6.0));
    CHECK(report.get("relief").get("bands").as_number() > 0.0);
    CHECK(report.get("hillshadeVector").get("levels").as_number() == doctest::Approx(12.0));
    const bool waterHasInfo = report.get("water").contains("info");
    const bool waterIsObj = report.get("water").is_object();
    const bool waterOk = waterHasInfo ? true : waterIsObj;
    CHECK(waterOk);
    CHECK(report.get("climateEngine").get("engine").as_string() == "vector");
    CHECK(report.get("climateVector").get("nDomains").as_number() > 0.0);
    CHECK(report.get("overlays").is_object());
    CHECK(report.get("overlays").contains("layers"));
    CHECK(report.get("state").get("schema").as_string() == "planet.state/1");
    CHECK(report.contains("budgets"));
    CHECK(report.get("budgets").contains("schema"));
    CHECK(report.get("budgets").contains("status"));
    CHECK(!report.get("windField").is_null());
    CHECK(!report.get("temperatureField").is_null());
    CHECK(report.get("orbit").is_null());
    CHECK(report.contains("orbitUnavailableReason"));
    CHECK(report.get("orbitUnavailableReason").is_string());

    // fields none
    CHECK(report.contains("fields"));
    CHECK(report.get("fields").is_array());
    CHECK(report.get("fields").as_array().empty());

    // state/latest same content
    const std::string st = readFile(out / "state.t000000.json");
    const std::string latest = readFile(out / "state.latest.json");
    CHECK(st == latest);

    // run-manifest
    const auto manifest = readJson(out / "run-manifest.json");
    CHECK(manifest.get("schema").as_string() == "planet.run/1");
    CHECK(manifest.get("seed").as_string() == "0x5eed");
    CHECK(manifest.get("inputsDigest").as_string().rfind("sha256:", 0) == 0);
    CHECK(manifest.get("fields").is_array());
    CHECK(manifest.get("fields").as_array().empty());

    fs::remove_all(out, ec);
}

TEST_CASE("generate determinism (export none) byte-identical artifacts") {
    const fs::path out1 = fs::temp_directory_path() / "riftfall_test_gen_generate_det1";
    const fs::path out2 = fs::temp_directory_path() / "riftfall_test_gen_generate_det2";
    std::error_code ec;
    fs::remove_all(out1, ec);
    fs::remove_all(out2, ec);

    auto pp = makeSmallParams();
    GenerateOptions opt;
    opt.seed = 0x5eedULL;
    opt.width = 360.0;
    opt.height = 180.0;
    opt.algorithm = "pcg32";
    opt.export_fields = "none";
    opt.field_format = "json";

    (void)generate(out1, pp, opt);
    (void)generate(out2, pp, opt);

    const std::vector<std::string> byteIdentical = {
        "maps/tectonics.svg",
        "maps/plates.geojson",
        "maps/plate-poles.geojson",
        "maps/relief.geojson",
        "maps/coast.geojson",
        "maps/water.geojson",
        "maps/relief-hillshade.geojson",
        "maps/pole-north-relief.geojson",
        "maps/pole-south-relief.geojson",
        "maps/pole-north-hillshade.geojson",
        "maps/pole-south-hillshade.geojson",
        "maps/pole-north-coast.geojson",
        "maps/pole-south-coast.geojson",
        "maps/spin.json",
        "maps/velocity-field.json",
        "maps/velocity-arrows.geojson",
        "state.t000000.json",
        "budget-report.json"
    };
    for (const auto& name : byteIdentical) {
        INFO("mismatch: " << name);
        CHECK(readFile(out1 / name) == readFile(out2 / name));
    }

    // report/run-manifest normalized by out_dir
    const std::string r1 = normalizeOutDir(readFile(out1 / "report.json"), out1);
    const std::string r2 = normalizeOutDir(readFile(out2 / "report.json"), out2);
    CHECK(r1 == r2);
    const std::string m1 = normalizeOutDir(readFile(out1 / "run-manifest.json"), out1);
    const std::string m2 = normalizeOutDir(readFile(out2 / "run-manifest.json"), out2);
    CHECK(m1 == m2);

    fs::remove_all(out1, ec);
    fs::remove_all(out2, ec);
}

TEST_CASE("generate e2e export annual writes field docs and checksums") {
    const fs::path out1 = fs::temp_directory_path() / "riftfall_test_gen_generate_annual1";
    const fs::path out2 = fs::temp_directory_path() / "riftfall_test_gen_generate_annual2";
    std::error_code ec;
    fs::remove_all(out1, ec);
    fs::remove_all(out2, ec);

    auto pp = makeSmallParams();
    // keep 24x12 (valid grid; 12x6 trips grid>=8 constraint)

    GenerateOptions opt;
    opt.seed = 0x5eedULL;
    opt.width = 360.0;
    opt.height = 180.0;
    opt.algorithm = "pcg32";
    opt.export_fields = "annual";
    opt.field_format = "json";

    const auto t0 = std::chrono::steady_clock::now();
    auto res = generate(out1, pp, opt);
    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    INFO("generate(e2e,export=annual) ms=" << ms);
    CHECK(ms < 120000);

    const auto report = readJson(out1 / "report.json");
    REQUIRE(report.contains("fields"));
    REQUIRE(report.get("fields").is_array());
    const auto fieldsVal = report.get("fields");
    const auto& fields = fieldsVal.as_array();
    CHECK(!fields.empty());

    for (const auto& item : fields) {
        CHECK(item.is_object());
        CHECK(item.contains("fieldId"));
        CHECK(item.contains("file"));
        CHECK(item.contains("bytes"));
        CHECK(item.contains("sha256"));
        const std::string file = item.get("file").as_string();
        // file is like "maps/fields/..."
        fs::path p = out1 / fs::path(file);
        INFO("field file missing: " << p.string());
        CHECK(fs::exists(p));
        CHECK(fs::file_size(p) > 0);
        const std::string actual = riftfall::sgm::exporters::sha256File(p);
        CHECK(actual == item.get("sha256").as_string());
    }

    const auto manifest = readJson(out1 / "run-manifest.json");
    CHECK(manifest.get("fields").is_array());
    CHECK(manifest.get("fields").as_array().size() == fields.size());

    // if some fields skipped, reasons must exist for psi/zetaTau; in vector regime skipped may be empty
    if (report.contains("fieldsSkipped")) {
        const auto skippedVal = report.get("fieldsSkipped");
        const auto& skipped = skippedVal.as_array();
        if (!skipped.empty()) {
            CHECK(report.contains("fieldsSkippedReasons"));
        }
    }

    // determinism of field files/sha256
    (void)generate(out2, pp, opt);
    const auto report2 = readJson(out2 / "report.json");
    const auto fields2Val = report2.get("fields");
    const auto& fields2 = fields2Val.as_array();
    REQUIRE(fields2.size() == fields.size());
    for (std::size_t i = 0; i < fields.size(); ++i) {
        CHECK(fields[i].get("fieldId").as_string() == fields2[i].get("fieldId").as_string());
        CHECK(fields[i].get("sha256").as_string() == fields2[i].get("sha256").as_string());
        CHECK(fields[i].get("bytes").as_number() == fields2[i].get("bytes").as_number());
        const std::string rel = fields[i].get("file").as_string();
        CHECK(readFile(out1 / rel) == readFile(out2 / rel));
    }

    fs::remove_all(out1, ec);
    fs::remove_all(out2, ec);
}



