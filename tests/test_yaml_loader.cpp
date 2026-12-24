#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/map_config_loader.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/noise_validator.hpp"
#include "riftfall/sgm/noise/plugin_params_adapter.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/plugins/value.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/noise/yaml_subset.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// W17 / C1 suite: YAML-subset parser -> ParamValue -> MapConfig loader ->
// ParamValue->Params builtin adapter -> compile/evaluate FROM FILES.
// flecs-free, std-only, doctest.

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------
// Fixture discovery (__FILE__-relative with Fix-R13 UNC repair + cwd walk)
// ---------------------------------------------------------------------------

fs::path fixtureRoot() {
    std::vector<fs::path> candidates;
    std::vector<fs::path> fileForms;
    {
        const std::string raw = __FILE__;
        fileForms.push_back(fs::path(raw));
        // MSVC expands a UNC source path (\\server\share\...) in __FILE__ with
        // a single leading backslash; also try the repaired UNC form.
        if (raw.size() > 1 && raw[0] == '\\' && raw[1] != '\\')
            fileForms.push_back(fs::path("\\" + raw));
    }
    for (const auto& file : fileForms) {
        candidates.push_back(file.parent_path() / "fixtures" / "noise");
        candidates.push_back(file.parent_path().parent_path() / "tests" /
                             "fixtures" / "noise");
    }
    {
        std::error_code ec;
        fs::path dir = fs::current_path(ec);
        if (!ec) {
            for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
                candidates.push_back(dir / "tests" / "fixtures" / "noise");
                candidates.push_back(dir / "fixtures" / "noise");
                const fs::path parent = dir.parent_path();
                if (parent == dir) break;
                dir = parent;
            }
        }
    }
    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c / "base_noise_stack.yaml", ec)) return c;
    }
    return candidates.front();
}

fs::path fixturePath(const std::string& rel) { return fixtureRoot() / rel; }

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

bool approxEq(double a, double b, double tol = 1e-9) {
    return std::fabs(a - b) <= tol;
}

// ---------------------------------------------------------------------------
// Parse helpers
// ---------------------------------------------------------------------------

ParamValue mustParse(const std::string& text) {
    auto r = yaml_subset::parseYamlSubset(text);
    REQUIRE(r.ok());
    if (!r.ok()) {
        INFO("parse error: " << r.error());
        return ParamValue();
    }
    return std::move(r).value();
}

std::string mustParseFail(const std::string& text) {
    auto r = yaml_subset::parseYamlSubset(text);
    REQUIRE_FALSE(r.ok());
    return r.ok() ? std::string() : r.error();
}

MapConfig mustCfg(const std::string& yaml) {
    auto r = mapConfigFromParamValue(mustParse(yaml), "<inline>");
    REQUIRE(r.ok());
    if (!r.ok()) {
        INFO("config error: " << r.error());
        return MapConfig();
    }
    return std::move(r).value();
}

std::string mustCfgFail(const std::string& yaml) {
    auto doc = yaml_subset::parseYamlSubset(yaml);
    REQUIRE(doc.ok());
    if (!doc.ok()) return "PARSE: " + doc.error();
    auto r = mapConfigFromParamValue(doc.value(), "<inline>");
    REQUIRE_FALSE(r.ok());
    return r.ok() ? std::string() : r.error();
}

MapConfig fixtureCfg(const std::string& rel) {
    auto r = loadMapConfigFile(fixturePath(rel));
    REQUIRE(r.ok());
    if (!r.ok()) {
        INFO("fixture config error: " << r.error());
        return MapConfig();
    }
    return std::move(r).value();
}

// ---------------------------------------------------------------------------
// Temp dir helper (default resolver / cycle tests)
// ---------------------------------------------------------------------------

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("riftfall_w17_" + tag + "_" + std::to_string(++counter) + "_" +
                std::to_string(static_cast<long long>(stamp)));
        std::error_code ec;
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    void write(const std::string& rel, const std::string& content) const {
        const fs::path p = path / rel;
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary);
        out << content;
    }
};

// ---------------------------------------------------------------------------
// Fake providers for the W6 evaluator (same shapes as the W7 fixture suite)
// ---------------------------------------------------------------------------

struct FakeSeedContext final : MaskContext {
    std::uint64_t plate = 7;
    std::uint64_t plate_motion = 11;
    std::uint64_t chunk = 0;
    std::uint64_t field = 0;
    std::uint64_t region = 0;
    std::uint64_t plateIdAt(const CylCoord&) const override { return plate; }
    std::uint64_t plateMotionHashAt(const CylCoord&) const override { return plate_motion; }
    std::uint64_t chunkCoordHashAt(const CylCoord&) const override { return chunk; }
    std::uint64_t fieldHashAt(std::string_view, const CylCoord&) const override { return field; }
    std::uint64_t regionIdAt(const CylCoord&) const override { return region; }
};

struct FakeSpatialMasks final : SpatialMaskProvider {
    std::uint64_t plate = 0;
    std::string plate_type = "continental";
    double boundary = 0.0;
    double coast = 0.0;
    std::string biome = "ice";
    std::uint64_t chunk = 0;
    double field = 0.0;
    mutable std::string last_target;

    std::uint64_t plateIdAt(const CylCoord&) const override { return plate; }
    std::string plateTypeAt(const CylCoord&) const override { return plate_type; }
    double distanceToBoundary(const CylCoord&, std::string_view target) const override {
        last_target = std::string(target);
        return boundary;
    }
    double distanceToCoast(const CylCoord&) const override { return coast; }
    std::string biomeAt(const CylCoord&) const override { return biome; }
    std::uint64_t chunkCoordHashAt(const CylCoord&) const override { return chunk; }
    double fieldValueAt(std::string_view, const CylCoord&) const override { return field; }
};

struct FakeOrientation final : OrientationProvider {
    double theta = 0.35;
    mutable std::string last_source;
    mutable int calls = 0;
    double orientationAt(const CylCoord&, std::string_view source) const override {
        last_source = std::string(source);
        ++calls;
        return theta;
    }
};

const NoisePlugin* registryFind(std::string_view id) {
    return NoisePluginRegistry::instance().find(id);
}

ValidationContext fixtureValidationContext() {
    ValidationContext ctx;
    ctx.require_plugin_params = true;
    ctx.field_exists = [](std::string_view field) {
        return field == "elevation" || field == "crust";
    };
    ctx.warp_plugin = [](std::string_view type) -> const NoisePlugin* {
        if (type == "curl_warp") return registryFind("curl");
        return nullptr;
    };
    return ctx;
}

CompileOptions europaResolverOptions() {
    CompileOptions opts;
    opts.extends_resolver = [](const std::string& path) -> Result<MapConfig> {
        if (path == "../base/noise_stack.yaml")
            return loadMapConfigFile(fixturePath("base_noise_stack.yaml"));
        return Result<MapConfig>::failure("no such map: " + path);
    };
    return opts;
}

// Extracts CurlParams from the merged curl_warp type through the adapter.
CurlParams curlParamsFromMerged(const MapConfig& merged) {
    CurlParams out;
    for (const auto& t : merged.noise_types) {
        if (t.name != "curl_warp") continue;
        const NoisePlugin* plugin = registryFind(t.plugin);
        if (plugin == nullptr) continue;
        auto parsed = parseBuiltinParams(*plugin, t.params);
        if (parsed.ok() && parsed.value() != nullptr) {
            if (const auto* cp = dynamic_cast<const CurlParams*>(parsed.value().get()))
                out = *cp;
        }
    }
    return out;
}

class MysteryPlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "mystery"; }
    Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return Result<ParamsPtr>::failure("stub");
    }
    Result<void> validate(const Params&) const override {
        return Result<void>::success();
    }
    float evaluate(const Params&, const CylCoord&, std::uint64_t,
                   const OrientationProvider&) const override {
        return 0.0f;
    }
    ParamsPtr default_params() const override {
        return std::make_unique<NoiseParams>();
    }
    StageMask allowed_stages() const noexcept override { return StageMask::Both; }
};

}  // namespace

// ===========================================================================
// YAML subset parser: happy paths
// ===========================================================================

TEST_CASE("yaml: scalar classification (null/bool/int/hex/float/string)") {
    const ParamValue v = mustParse(
        "a: null\n"
        "b: ~\n"
        "c: true\n"
        "d: false\n"
        "e: 42\n"
        "f: -7\n"
        "g: +3\n"
        "h: 0xCAFE\n"
        "i: -0x10\n"
        "j: 1.0\n"
        "k: .5\n"
        "l: 1e-3\n"
        "m: -2.5e2\n"
        "n: hello\n"
        "o: connects_land\n"
        "p: 1.5x\n"
        "q: 0xZZ\n");
    REQUIRE(v.is_map());
    CHECK(v.find("a")->is_null());
    CHECK(v.find("b")->is_null());
    CHECK(v.find("c")->is_bool());
    CHECK(v.find("c")->as_bool());
    CHECK(v.find("d")->is_bool());
    CHECK_FALSE(v.find("d")->as_bool());
    CHECK(v.find("e")->is_number());
    CHECK(v.find("e")->as_number() == 42.0);
    CHECK(v.find("f")->as_number() == -7.0);
    CHECK(v.find("g")->as_number() == 3.0);
    CHECK(v.find("h")->is_number());
    CHECK(v.find("h")->as_number() == 51966.0);
    CHECK(v.find("i")->as_number() == -16.0);
    CHECK(v.find("j")->as_number() == 1.0);
    CHECK(approxEq(v.find("k")->as_number(), 0.5));
    CHECK(approxEq(v.find("l")->as_number(), 1e-3));
    CHECK(approxEq(v.find("m")->as_number(), -250.0));
    CHECK(v.find("n")->is_string());
    CHECK(v.find("n")->as_string() == "hello");
    CHECK(v.find("o")->as_string() == "connects_land");
    // Not number grammars: plain strings.
    CHECK(v.find("p")->is_string());
    CHECK(v.find("p")->as_string() == "1.5x");
    CHECK(v.find("q")->is_string());
    CHECK(v.find("q")->as_string() == "0xZZ");
}

TEST_CASE("yaml: quoted scalars and escapes") {
    const ParamValue v = mustParse(
        "d: \"hello \\\"world\\\"\\nline\\t\\r\\\\end\"\n"
        "s: 'it''s fine'\n"
        "es: \"\"\n"
        "ss: ''\n"
        "numstr: \"123\"\n"
        "boolstr: 'true'\n"
        "hashq: \"a # b\"\n");
    CHECK(v.find("d")->as_string() == "hello \"world\"\nline\t\r\\end");
    CHECK(v.find("s")->as_string() == "it's fine");
    CHECK(v.find("es")->is_string());
    CHECK(v.find("es")->as_string().empty());
    CHECK(v.find("ss")->is_string());
    CHECK(v.find("ss")->as_string().empty());
    CHECK(v.find("numstr")->is_string());
    CHECK(v.find("numstr")->as_string() == "123");
    CHECK(v.find("boolstr")->as_string() == "true");
    CHECK(v.find("hashq")->as_string() == "a # b");
}

TEST_CASE("yaml: block mapping with nesting, inline comments, empty values") {
    const ParamValue v = mustParse(
        "root:\n"
        "  a: 1          # trailing comment\n"
        "  b:\n"
        "    c: two\n"
        "    d:\n"
        "      e: 3.5\n"
        "  empty:\n"
        "  nullval: null\n"
        "top: end # comment\n");
    REQUIRE(v.is_map());
    const ParamValue* root = v.find("root");
    REQUIRE(root != nullptr);
    REQUIRE(root->is_map());
    CHECK(root->find("a")->as_number() == 1.0);
    const ParamValue* b = root->find("b");
    REQUIRE(b != nullptr);
    REQUIRE(b->is_map());
    CHECK(b->find("c")->as_string() == "two");
    const ParamValue* d = b->find("d");
    REQUIRE(d != nullptr);
    REQUIRE(d->is_map());
    CHECK(approxEq(d->find("e")->as_number(), 3.5));
    CHECK(root->find("empty")->is_null());
    CHECK(root->find("nullval")->is_null());
    CHECK(v.find("top")->as_string() == "end");
}

TEST_CASE("yaml: empty and comment-only documents; '---'; CRLF and BOM") {
    CHECK(mustParse("").is_null());
    CHECK(mustParse("\n\n  \n").is_null());
    CHECK(mustParse("# only a comment\n# another\n").is_null());
    CHECK(mustParse("---\n").is_null());
    CHECK(mustParse("---\n# comment\na: 1\n").find("a")->as_number() == 1.0);
    CHECK(mustParse("--- {a: 1, b: [2, 3]}").find("a")->as_number() == 1.0);
    // CRLF line endings.
    const ParamValue crlf = mustParse("a:\r\n  b: 2\r\n");
    CHECK(crlf.find("a")->find("b")->as_number() == 2.0);
    // UTF-8 BOM.
    const ParamValue bom = mustParse("\xEF\xBB\xBF" "k: v\n");
    CHECK(bom.find("k")->as_string() == "v");
}

TEST_CASE("yaml: block sequences (scalars, inline map items, nested lists, empty)") {
    const ParamValue v = mustParse(
        "list:\n"
        "  - one\n"
        "  - 2\n"
        "  - true\n"
        "  - \n"
        "  - key: value\n"
        "    other: 3\n"
        "  - - nested_a\n"
        "    - nested_b\n"
        "  - { inline: map }\n"
        "  - [inline, seq]\n"
        "after: ok\n");
    const ParamValue* l = v.find("list");
    REQUIRE(l != nullptr);
    REQUIRE(l->is_sequence());
    const auto& s = l->as_sequence();
    REQUIRE(s.size() == 8);
    CHECK(s[0].as_string() == "one");
    CHECK(s[1].as_number() == 2.0);
    CHECK(s[2].is_bool());
    CHECK(s[3].is_null());
    REQUIRE(s[4].is_map());
    CHECK(s[4].find("key")->as_string() == "value");
    CHECK(s[4].find("other")->as_number() == 3.0);
    REQUIRE(s[5].is_sequence());
    REQUIRE(s[5].as_sequence().size() == 2);
    CHECK(s[5].as_sequence()[0].as_string() == "nested_a");
    CHECK(s[5].as_sequence()[1].as_string() == "nested_b");
    CHECK(s[6].is_map());
    CHECK(s[6].find("inline")->as_string() == "map");
    CHECK(s[7].is_sequence());
    CHECK(s[7].as_sequence()[1].as_string() == "seq");
    CHECK(v.find("after")->as_string() == "ok");
}

TEST_CASE("yaml: sequence of mappings with continuation keys and deep nesting") {
    const ParamValue v = mustParse(
        "layers:\n"
        "  - id: first\n"
        "    type: t1\n"
        "    apply:\n"
        "      mode: set\n"
        "      mask:\n"
        "        type: all\n"
        "        children:\n"
        "          - type: plate_id\n"
        "            plate_id: 3\n"
        "          - type: biome\n"
        "            biome: ice\n"
        "  - id: second\n"
        "    type: t2\n");
    const ParamValue* layers = v.find("layers");
    REQUIRE(layers != nullptr);
    REQUIRE(layers->is_sequence());
    REQUIRE(layers->as_sequence().size() == 2);
    const ParamValue& first = layers->as_sequence()[0];
    CHECK(first.find("id")->as_string() == "first");
    CHECK(first.find("apply")->find("mode")->as_string() == "set");
    const ParamValue* mask = first.find("apply")->find("mask");
    REQUIRE(mask != nullptr);
    CHECK(mask->find("type")->as_string() == "all");
    REQUIRE(mask->find("children")->is_sequence());
    REQUIRE(mask->find("children")->as_sequence().size() == 2);
    CHECK(mask->find("children")->as_sequence()[0].find("plate_id")->as_number() == 3.0);
    CHECK(mask->find("children")->as_sequence()[1].find("biome")->as_string() == "ice");
    CHECK(layers->as_sequence()[1].find("id")->as_string() == "second");
}

TEST_CASE("yaml: flow mappings and sequences (nested, mixed into block)") {
    const ParamValue v = mustParse(
        "f1: { a: 1, b: two, c: [1, 2, 3], d: { x: 0.5, y: true } }\n"
        "f2: [ {type: curl_warp}, [a, b], 4 ]\n"
        "block:\n"
        "  - { op: terrace, steps: 8, weight: 0.3 }\n"
        "  - [1, {k: v}]\n");
    const ParamValue* f1 = v.find("f1");
    REQUIRE(f1 != nullptr);
    REQUIRE(f1->is_map());
    CHECK(f1->find("a")->as_number() == 1.0);
    CHECK(f1->find("b")->as_string() == "two");
    REQUIRE(f1->find("c")->is_sequence());
    CHECK(f1->find("c")->as_sequence().size() == 3);
    CHECK(f1->find("d")->find("x")->as_number() == 0.5);
    CHECK(f1->find("d")->find("y")->is_bool());

    const ParamValue* f2 = v.find("f2");
    REQUIRE(f2 != nullptr);
    REQUIRE(f2->is_sequence());
    CHECK(f2->as_sequence()[0].find("type")->as_string() == "curl_warp");
    CHECK(f2->as_sequence()[1].as_sequence()[1].as_string() == "b");
    CHECK(f2->as_sequence()[2].as_number() == 4.0);

    const ParamValue* block = v.find("block");
    REQUIRE(block != nullptr);
    REQUIRE(block->is_sequence());
    CHECK(block->as_sequence()[0].find("op")->as_string() == "terrace");
    CHECK(block->as_sequence()[0].find("steps")->as_number() == 8.0);
    CHECK(block->as_sequence()[1].as_sequence()[1].find("k")->as_string() == "v");
}

TEST_CASE("yaml: flow trailing commas, empty collections, null values, quotes") {
    const ParamValue v = mustParse(
        "a: [1, 2, ]\n"
        "b: {x: 1, }\n"
        "c: []\n"
        "d: {}\n"
        "e: {n: , m: 2}\n"
        "f: [\"a, b\", 'c]d', {k: \"v: w\"}]\n");
    CHECK(v.find("a")->as_sequence().size() == 2);
    CHECK(v.find("b")->as_map().size() == 1);
    CHECK(v.find("c")->is_sequence());
    CHECK(v.find("c")->as_sequence().empty());
    CHECK(v.find("d")->is_map());
    CHECK(v.find("d")->as_map().empty());
    CHECK(v.find("e")->find("n")->is_null());
    CHECK(v.find("e")->find("m")->as_number() == 2.0);
    CHECK(v.find("f")->as_sequence()[0].as_string() == "a, b");
    CHECK(v.find("f")->as_sequence()[1].as_string() == "c]d");
    CHECK(v.find("f")->as_sequence()[2].find("k")->as_string() == "v: w");
}

TEST_CASE("yaml: comment rules ('#' only at start or after whitespace; inside quotes)") {
    const ParamValue v = mustParse(
        "# leading\n"
        "a: x#y\n"
        "b: x # comment\n"
        "c: \"has # inside\" # outside\n"
        "d: 'also # inside'\n"
        "e: [1, 2] # flow comment\n"
        "f:\n"
        "  # nested comment\n"
        "  g: 1\n");
    CHECK(v.find("a")->as_string() == "x#y");
    CHECK(v.find("b")->as_string() == "x");
    CHECK(v.find("c")->as_string() == "has # inside");
    CHECK(v.find("d")->as_string() == "also # inside");
    CHECK(v.find("e")->as_sequence()[1].as_number() == 2.0);
    CHECK(v.find("f")->find("g")->as_number() == 1.0);
}

TEST_CASE("yaml: deterministic parse and sorted map keys (order-independent)") {
    const ParamValue a = mustParse("b: 2\na: 1\nc: { z: 1, y: 2 }\n");
    const ParamValue b = mustParse("c:\n  x: [1]\n");
    const ParamValue a2 = mustParse("b: 2\na: 1\nc: { z: 1, y: 2 }\n");
    CHECK(a == a2);
    CHECK(canonical_serialize(a) == canonical_serialize(a2));
    // ParamValue::Map keys are sorted bytewise: a, b, c.
    const auto& keys = a.as_map();
    auto it = keys.begin();
    CHECK(it->first == "a");
    ++it;
    CHECK(it->first == "b");
    ++it;
    CHECK(it->first == "c");
    // Flag/comment changes do not change the parsed value.
    const ParamValue c = mustParse("# c\nb: 2 # b\na: 1\nc: { z: 1, y: 2 }\n");
    CHECK(a == c);
    CHECK(b.find("c")->find("x")->as_sequence()[0].as_number() == 1.0);
}

// ===========================================================================
// YAML subset parser: errors (line numbers)
// ===========================================================================

TEST_CASE("yaml: error — tab in indentation") {
    const std::string e1 = mustParseFail("a:\n\tb: 1\n");
    CHECK(contains(e1, "line 2"));
    CHECK(contains(e1, "tab"));
    const std::string e2 = mustParseFail("a: 1\n \tb: 2\n");
    CHECK(contains(e2, "line 2"));
    CHECK(contains(e2, "tab"));
    // Tabs inside quoted content are fine.
    const ParamValue ok = mustParse("a: \"x\ty\"\n");
    CHECK(ok.find("a")->as_string() == "x\ty");
}

TEST_CASE("yaml: error — duplicate keys in block and flow") {
    const std::string e1 = mustParseFail("a: 1\nb: 2\na: 3\n");
    CHECK(contains(e1, "line 3"));
    CHECK(contains(e1, "duplicate key 'a'"));
    const std::string e2 = mustParseFail("m: { x: 1, x: 2 }\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "duplicate key 'x'"));
    const std::string e3 = mustParseFail("l:\n  - id: a\n    id: b\n");
    CHECK(contains(e3, "line 3"));
    CHECK(contains(e3, "duplicate key 'id'"));
}

TEST_CASE("yaml: error — inconsistent indentation") {
    const std::string e1 = mustParseFail("a:\n   b: 1\n  c: 2\n");
    CHECK(contains(e1, "line 3"));
    CHECK(contains(e1, "indentation"));
    const std::string e2 = mustParseFail("a: 1\n  b: 2\n");
    CHECK(contains(e2, "line 2"));
    CHECK(contains(e2, "indented"));
    const std::string e3 = mustParseFail("a:\n  b: 1\n    c: 2\n");
    CHECK(contains(e3, "line 3"));
    const std::string e4 = mustParseFail("  a: 1\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, "column 0"));
    // Indentless sequence under a key is not in the subset.
    const std::string e5 = mustParseFail("a:\n- x\n");
    CHECK(contains(e5, "line 2"));
}

TEST_CASE("yaml: error — unclosed flow collections") {
    const std::string e1 = mustParseFail("a: { x: 1\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "unclosed flow mapping"));
    const std::string e2 = mustParseFail("a:\n  - [1, 2\n");
    CHECK(contains(e2, "line 2"));
    CHECK(contains(e2, "unclosed flow sequence"));
    const std::string e3 = mustParseFail("a: [1, {k: v}\n");
    CHECK(contains(e3, "unclosed"));
    const std::string e4 = mustParseFail("m: { a 1 }\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, ":"));
    // `[1 2]` is a valid single plain scalar "1 2" in YAML flow.
    const ParamValue plainInFlow = mustParse("a: [1 2]\n");
    CHECK(plainInFlow.find("a")->as_sequence()[0].as_string() == "1 2");
    const std::string e5 = mustParseFail("a: [\"x\" y]\n");
    CHECK(contains(e5, "line 1"));
    CHECK(contains(e5, "expected ',' or ']'"));
}

TEST_CASE("yaml: error — unclosed quotes and bad escapes") {
    const std::string e1 = mustParseFail("a: \"unterminated\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "unclosed double-quoted string"));
    const std::string e2 = mustParseFail("a: 'unterminated\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "unclosed single-quoted string"));
    const std::string e3 = mustParseFail("a: \"bad \\q escape\"\n");
    CHECK(contains(e3, "line 1"));
    CHECK(contains(e3, "escape"));
    const std::string e4 = mustParseFail("m: { k: \"oops }\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, "unclosed double-quoted string"));
    const std::string e5 = mustParseFail("a:\n  b: 'x''\n");
    CHECK(contains(e5, "line 2"));
    CHECK(contains(e5, "unclosed single-quoted string"));
}

TEST_CASE("yaml: error — anchors, aliases, tags, block scalars") {
    const std::string e1 = mustParseFail("a: &anchor 1\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "anchor"));
    const std::string e2 = mustParseFail("a: *alias\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "anchor"));
    const std::string e3 = mustParseFail("a: !!str 1\n");
    CHECK(contains(e3, "line 1"));
    CHECK(contains(e3, "tag"));
    const std::string e4 = mustParseFail("a: |\n  text\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, "block scalar"));
    const std::string e5 = mustParseFail("a: >\n  text\n");
    CHECK(contains(e5, "line 1"));
    CHECK(contains(e5, "block scalar"));
    const std::string e6 = mustParseFail("a: [&x 1]\n");
    CHECK(contains(e6, "line 1"));
    CHECK(contains(e6, "anchor"));
    const std::string e7 = mustParseFail("a: { !t k: 1 }\n");
    CHECK(contains(e7, "line 1"));
    CHECK(contains(e7, "tag"));
}

TEST_CASE("yaml: error — trailing garbage after quoted/flow values") {
    const std::string e1 = mustParseFail("a: \"x\" garbage\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "trailing content"));
    const std::string e2 = mustParseFail("a: {x: 1} y\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "trailing content"));
    const std::string e3 = mustParseFail("a:\n  - [1, 2] # ok\n  - [3]z\n");
    CHECK(contains(e3, "line 3"));
    CHECK(contains(e3, "trailing content"));
    const std::string e4 = mustParseFail("a: 'q' extra\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, "trailing content"));
}

TEST_CASE("yaml: error — plain scalar mapping value and explicit keys") {
    const std::string e1 = mustParseFail("a: b: c\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "mapping values"));
    const std::string e2 = mustParseFail("m: { a: b: c }\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "mapping values"));
    const std::string e3 = mustParseFail("? a\n: b\n");
    CHECK(contains(e3, "line 1"));
    CHECK(contains(e3, "explicit keys"));
    const std::string e4 = mustParseFail(": value\n");
    CHECK(contains(e4, "line 1"));
    CHECK(contains(e4, "empty mapping key"));
    const std::string e5 = mustParseFail("a: - b\n");
    CHECK(contains(e5, "line 1"));
    CHECK(contains(e5, "sequence indicator"));
}

TEST_CASE("yaml: error — integer overflow and non-finite/overflow floats") {
    const std::string e1 = mustParseFail("a: 99999999999999999999999999\n");
    CHECK(contains(e1, "line 1"));
    CHECK(contains(e1, "out of range"));
    const std::string e2 = mustParseFail("a: 0xFFFFFFFFFFFFFFFFF\n");
    CHECK(contains(e2, "line 1"));
    CHECK(contains(e2, "out of range"));
    const std::string e3 = mustParseFail("a: 1e999\n");
    CHECK(contains(e3, "line 1"));
    CHECK(contains(e3, "out of range"));
    // .inf / .nan are not numbers in this subset: plain strings.
    const ParamValue v = mustParse("a: .inf\nb: .nan\n");
    CHECK(v.find("a")->is_string());
    CHECK(v.find("b")->is_string());
}

TEST_CASE("yaml: error — sequence/mapping mixing, missing separator, late '---'") {
    const std::string e1 = mustParseFail("a:\n  - x\n  b: 1\n");
    CHECK(contains(e1, "line 3"));
    const std::string e2 = mustParseFail("m:\n  a: 1\n  - x\n");
    CHECK(contains(e2, "line 3"));
    CHECK(contains(e2, "sequence item"));
    // A bare scalar document is valid YAML (the MapConfig loader rejects it
    // separately as "top-level document must be a mapping").
    const ParamValue scalarDoc = mustParse("just a scalar\n");
    CHECK(scalarDoc.is_string());
    CHECK(scalarDoc.as_string() == "just a scalar");
    const std::string e4 = mustParseFail("a: 1\n---\nb: 2\n");
    CHECK(contains(e4, "line 2"));
    CHECK(contains(e4, "'---'"));
    const std::string e5 = mustParseFail("a: 1\nb\n");
    CHECK(contains(e5, "line 2"));
    CHECK(contains(e5, "key: value"));
    const std::string e6 = mustParseFail("a: 1\n  ---\n");
    CHECK(contains(e6, "line 2"));
    CHECK(contains(e6, "'---'"));
}

// ===========================================================================
// File IO
// ===========================================================================

TEST_CASE("yaml: loadYamlFile missing file failure and fixture load") {
    auto missing = yaml_subset::loadYamlFile(std::string("no/such/file_w17.yaml"));
    CHECK_FALSE(missing.ok());
    if (!missing.ok()) {
        CHECK(contains(missing.error(), "cannot open file"));
        CHECK(contains(missing.error(), "file_w17.yaml"));
    }
    auto missingPath = yaml_subset::loadYamlFile(fs::path("no/such/file_w17_path.yaml"));
    CHECK_FALSE(missingPath.ok());
    if (!missingPath.ok()) CHECK(contains(missingPath.error(), "cannot open file"));

    auto base = yaml_subset::loadYamlFile(fixturePath("base_noise_stack.yaml"));
    REQUIRE(base.ok());
    if (!base.ok()) INFO("base load error: " << base.error());
    if (base.ok()) {
        CHECK(base.value().is_map());
        CHECK(base.value().find("noise_stack") != nullptr);
    }
    auto baseStr = yaml_subset::loadYamlFile(fixturePath("base_noise_stack.yaml").string());
    REQUIRE(baseStr.ok());
    if (base.ok() && baseStr.ok()) CHECK(base.value() == baseStr.value());
}

// ===========================================================================
// MapConfig loader: fixtures
// ===========================================================================

TEST_CASE("config: base fixture loads into ParamValue (wrapper shape)") {
    auto doc = yaml_subset::loadYamlFile(fixturePath("base_noise_stack.yaml"));
    REQUIRE(doc.ok());
    if (!doc.ok()) {
        INFO(doc.error());
        return;
    }
    const ParamValue& root = doc.value();
    REQUIRE(root.is_map());
    CHECK(root.as_map().size() == 1);
    const ParamValue* ns = root.find("noise_stack");
    REQUIRE(ns != nullptr);
    REQUIRE(ns->is_map());
    CHECK(ns->find("version")->as_number() == 2.0);
    CHECK(ns->find("map_id")->as_string() == "base");

    const ParamValue* types = ns->find("noise_types");
    REQUIRE(types != nullptr);
    REQUIRE(types->is_map());
    CHECK(types->as_map().size() == 3);
    const ParamValue* fold = types->find("fold_gabor");
    REQUIRE(fold != nullptr);
    CHECK(fold->find("plugin")->as_string() == "gabor");
    const ParamValue* fp = fold->find("params");
    REQUIRE(fp != nullptr);
    CHECK(approxEq(fp->find("frequency")->as_number(), 0.02));
    CHECK(approxEq(fp->find("anisotropy")->as_number(), 2.5));
    const ParamValue* orient = fp->find("orientation");
    REQUIRE(orient != nullptr);
    CHECK(orient->find("source")->as_string() == "connects_land");
    CHECK(orient->find("fallback")->as_number() == 0.0);
    const ParamValue* ridges = types->find("micro_ridges");
    REQUIRE(ridges != nullptr);
    CHECK(ridges->find("plugin")->as_string() == "ridged_simplex");
    CHECK(ridges->find("params")->find("octaves")->as_number() == 5.0);
    const ParamValue* curl = types->find("curl_warp");
    REQUIRE(curl != nullptr);
    CHECK(curl->find("plugin")->as_string() == "curl");
    CHECK(approxEq(curl->find("params")->find("amplitude")->as_number(), 50.0));

    const ParamValue* warp = ns->find("domain_warp");
    REQUIRE(warp != nullptr);
    REQUIRE(warp->is_sequence());
    REQUIRE(warp->as_sequence().size() == 1);
    CHECK(warp->as_sequence()[0].find("type")->as_string() == "curl_warp");

    const ParamValue* layers = ns->find("layers");
    REQUIRE(layers != nullptr);
    REQUIRE(layers->is_sequence());
    REQUIRE(layers->as_sequence().size() == 3);
    const ParamValue& l0 = layers->as_sequence()[0];
    CHECK(l0.find("id")->as_string() == "base_folds");
    CHECK(l0.find("stage")->as_string() == "bake");
    const ParamValue* sm = l0.find("seed_mask");
    REQUIRE(sm != nullptr);
    CHECK(sm->find("type")->as_string() == "plate_id");
    CHECK(sm->find("op")->as_string() == "xor");
    CHECK(sm->find("salt")->as_number() == 51966.0);  // 0xCAFE
    const ParamValue& l1 = layers->as_sequence()[1];
    CHECK(l1.find("seed")->as_number() == 256.0);  // 0x100
    const ParamValue* mask1 = l1.find("apply")->find("mask");
    REQUIRE(mask1 != nullptr);
    CHECK(mask1->find("type")->as_string() == "distance_to_boundary");
    CHECK(mask1->find("target")->as_string() == "convergent");
    CHECK(mask1->find("max_distance")->as_number() == 800.0);
    CHECK(mask1->find("falloff")->as_string() == "quadratic");
    const ParamValue& l2 = layers->as_sequence()[2];
    CHECK(l2.find("id")->as_string() == "micro_detail");
    CHECK(l2.find("stage")->as_string() == "runtime");
    CHECK(l2.find("seed")->as_number() == 512.0);  // 0x200
    const ParamValue* post = ns->find("post");
    REQUIRE(post != nullptr);
    REQUIRE(post->is_sequence());
    REQUIRE(post->as_sequence().size() == 2);
    CHECK(post->as_sequence()[0].find("op")->as_string() == "terrace");
    CHECK(post->as_sequence()[0].find("steps")->as_number() == 8.0);
    CHECK(post->as_sequence()[0].find("weight")->as_number() == 0.3);
    CHECK(post->as_sequence()[1].find("op")->as_string() == "clamp");
}

TEST_CASE("config: base fixture MapConfig exact fields") {
    const MapConfig cfg = fixtureCfg("base_noise_stack.yaml");
    CHECK(cfg.version == 2);
    CHECK(cfg.map_id == "base");
    CHECK_FALSE(cfg.extends.has_value());
    CHECK(cfg.override_noise_types.empty());
    CHECK(cfg.replace_noise_types.empty());
    CHECK_FALSE(cfg.override_noise_stack.has_value());
    CHECK_FALSE(cfg.replace_noise_stack.has_value());

    // Types sorted by name (std::map): curl_warp, fold_gabor, micro_ridges.
    REQUIRE(cfg.noise_types.size() == 3);
    CHECK(cfg.noise_types[0].name == "curl_warp");
    CHECK(cfg.noise_types[0].plugin == "curl");
    CHECK(approxEq(cfg.noise_types[0].params.find("frequency")->as_number(), 0.005));
    CHECK(approxEq(cfg.noise_types[0].params.find("amplitude")->as_number(), 50.0));
    CHECK(cfg.noise_types[1].name == "fold_gabor");
    CHECK(cfg.noise_types[1].plugin == "gabor");
    CHECK(approxEq(cfg.noise_types[1].params.find("frequency")->as_number(), 0.02));
    CHECK(approxEq(cfg.noise_types[1].params.find("anisotropy")->as_number(), 2.5));
    CHECK(cfg.noise_types[1].params.find("orientation")->find("source")->as_string() ==
          "connects_land");
    CHECK(cfg.noise_types[2].name == "micro_ridges");
    CHECK(cfg.noise_types[2].plugin == "ridged_simplex");
    CHECK(cfg.noise_types[2].params.find("octaves")->as_number() == 5.0);

    REQUIRE(cfg.domain_warp.size() == 1);
    CHECK(cfg.domain_warp[0].type == "curl_warp");

    REQUIRE(cfg.layers.size() == 3);
    // base_folds: bake / set / seed_mask plate_id xor 0xCAFE / no params.
    CHECK(cfg.layers[0].id == "base_folds");
    CHECK(cfg.layers[0].type == "fold_gabor");
    CHECK(cfg.layers[0].stage == Stage::Bake);
    CHECK_FALSE(cfg.layers[0].seed.has_value());
    REQUIRE(cfg.layers[0].seed_mask.has_value());
    CHECK(cfg.layers[0].seed_mask->type == SeedMaskType::PlateId);
    CHECK(cfg.layers[0].seed_mask->op == "xor");
    CHECK(cfg.layers[0].seed_mask->salt == 0xCAFE);
    CHECK(cfg.layers[0].seed_mask->field.empty());
    CHECK_FALSE(cfg.layers[0].params.has_value());
    CHECK_FALSE(cfg.layers[0].params_mode_replace);
    CHECK(cfg.layers[0].apply.mode == ApplyMode::Set);
    CHECK(cfg.layers[0].apply.weight == 1.0);
    CHECK_FALSE(cfg.layers[0].apply.mask.has_value());
    CHECK(cfg.layers[0].post.empty());

    // ridge_boost: bake / add 0.6 / params anisotropy 3.0 / seed 0x100 /
    // distance_to_boundary target convergent max_distance 800 falloff quadratic.
    CHECK(cfg.layers[1].id == "ridge_boost");
    CHECK(cfg.layers[1].type == "fold_gabor");
    CHECK(cfg.layers[1].stage == Stage::Bake);
    REQUIRE(cfg.layers[1].seed.has_value());
    CHECK(*cfg.layers[1].seed == 0x100);
    REQUIRE(cfg.layers[1].params.has_value());
    CHECK(approxEq(cfg.layers[1].params->find("anisotropy")->as_number(), 3.0));
    CHECK(cfg.layers[1].params->as_map().size() == 1);
    CHECK(cfg.layers[1].apply.mode == ApplyMode::Add);
    CHECK(approxEq(cfg.layers[1].apply.weight, 0.6));
    REQUIRE(cfg.layers[1].apply.mask.has_value());
    const MaskSpec& m1 = *cfg.layers[1].apply.mask;
    CHECK(m1.type == "distance_to_boundary");
    CHECK(m1.falloff == "quadratic");
    CHECK(m1.children.empty());
    CHECK(m1.params.find("target")->as_string() == "convergent");
    CHECK(m1.params.find("max_distance")->as_number() == 800.0);

    // micro_detail: runtime / add 0.15 / seed 0x200 / elevation_range 100..2500.
    CHECK(cfg.layers[2].id == "micro_detail");
    CHECK(cfg.layers[2].type == "micro_ridges");
    CHECK(cfg.layers[2].stage == Stage::Runtime);
    REQUIRE(cfg.layers[2].seed.has_value());
    CHECK(*cfg.layers[2].seed == 0x200);
    CHECK(cfg.layers[2].apply.mode == ApplyMode::Add);
    CHECK(approxEq(cfg.layers[2].apply.weight, 0.15));
    REQUIRE(cfg.layers[2].apply.mask.has_value());
    const MaskSpec& m2 = *cfg.layers[2].apply.mask;
    CHECK(m2.type == "elevation_range");
    CHECK(m2.falloff.empty());
    CHECK(m2.params.find("min")->as_number() == 100.0);
    CHECK(m2.params.find("max")->as_number() == 2500.0);

    // post: terrace(8, weight 0.3, 0..4000) + clamp(0..4000).
    REQUIRE(cfg.post.size() == 2);
    CHECK(cfg.post[0].op == "terrace");
    CHECK(approxEq(cfg.post[0].weight, 0.3));
    CHECK(cfg.post[0].params.find("steps")->as_number() == 8.0);
    CHECK(cfg.post[0].params.find("min")->as_number() == 0.0);
    CHECK(cfg.post[0].params.find("max")->as_number() == 4000.0);
    CHECK(cfg.post[0].params.find("weight") == nullptr);
    CHECK(cfg.post[1].op == "clamp");
    CHECK(cfg.post[1].weight == 1.0);
    CHECK(cfg.post[1].params.find("min")->as_number() == 0.0);
    CHECK(cfg.post[1].params.find("max")->as_number() == 4000.0);
}

TEST_CASE("config: europa fixture MapConfig exact fields (top-level shape)") {
    const MapConfig cfg = fixtureCfg("europa_noise_stack.yaml");
    CHECK(cfg.version == 2);  // default when omitted [G]
    CHECK(cfg.map_id == "europa");
    REQUIRE(cfg.extends.has_value());
    CHECK(*cfg.extends == "../base/noise_stack.yaml");
    CHECK(cfg.layers.empty());
    CHECK(cfg.post.empty());
    CHECK(cfg.domain_warp.empty());
    CHECK_FALSE(cfg.replace_noise_stack.has_value());

    // noise_types sorted by name: europa_detail, europa_ice.
    REQUIRE(cfg.noise_types.size() == 2);
    CHECK(cfg.noise_types[0].name == "europa_detail");
    CHECK(cfg.noise_types[0].plugin == "perlin");
    CHECK(approxEq(cfg.noise_types[0].params.find("frequency")->as_number(), 0.05));
    CHECK(cfg.noise_types[0].params.find("octaves")->as_number() == 4.0);
    CHECK(cfg.noise_types[1].name == "europa_ice");
    CHECK(cfg.noise_types[1].plugin == "gabor");
    CHECK(approxEq(cfg.noise_types[1].params.find("frequency")->as_number(), 0.06));
    CHECK(approxEq(cfg.noise_types[1].params.find("anisotropy")->as_number(), 4.0));
    CHECK(cfg.noise_types[1].params.find("orientation")->find("source")->as_string() ==
          "from_plates");
    CHECK(cfg.noise_types[1].params.find("orientation")->find("fallback") == nullptr);

    // override_noise_types: fold_gabor params only (plugin omitted => "").
    REQUIRE(cfg.override_noise_types.size() == 1);
    CHECK(cfg.override_noise_types[0].name == "fold_gabor");
    CHECK(cfg.override_noise_types[0].plugin.empty());
    CHECK(approxEq(cfg.override_noise_types[0].params.find("frequency")->as_number(), 0.04));

    // replace_noise_types: micro_ridges full replacement.
    REQUIRE(cfg.replace_noise_types.size() == 1);
    CHECK(cfg.replace_noise_types[0].name == "micro_ridges");
    CHECK(cfg.replace_noise_types[0].plugin == "ridged_simplex");
    CHECK(approxEq(cfg.replace_noise_types[0].params.find("frequency")->as_number(), 0.02));
    CHECK(cfg.replace_noise_types[0].params.find("octaves")->as_number() == 7.0);

    // override_noise_stack.layers: ridge_boost (defaults) + new_ice_detail.
    REQUIRE(cfg.override_noise_stack.has_value());
    const NoiseStackPatch& patch = *cfg.override_noise_stack;
    REQUIRE(patch.layers.has_value());
    CHECK_FALSE(patch.domain_warp.has_value());
    CHECK_FALSE(patch.post.has_value());
    REQUIRE(patch.layers->size() == 2);
    const NoiseLayerSpec& ridge = (*patch.layers)[0];
    CHECK(ridge.id == "ridge_boost");
    CHECK(ridge.type == "europa_ice");
    CHECK(ridge.stage == Stage::Bake);  // default
    CHECK(ridge.apply.mode == ApplyMode::Add);
    CHECK(ridge.apply.weight == 1.0);
    CHECK_FALSE(ridge.apply.mask.has_value());
    CHECK_FALSE(ridge.seed.has_value());
    CHECK_FALSE(ridge.seed_mask.has_value());
    const NoiseLayerSpec& detail = (*patch.layers)[1];
    CHECK(detail.id == "new_ice_detail");
    CHECK(detail.type == "europa_detail");
    CHECK(detail.stage == Stage::Runtime);
    CHECK(detail.apply.mode == ApplyMode::Add);
    CHECK(approxEq(detail.apply.weight, 0.05));
}

TEST_CASE("config: invalid fixtures parse/load as valid MapConfig") {
    for (const char* rel : {"invalid/gabor_runtime.yaml",
                            "invalid/seed_and_seed_mask.yaml",
                            "invalid/duplicate_layer_id.yaml"}) {
        INFO(rel);
        auto doc = yaml_subset::loadYamlFile(fixturePath(rel));
        REQUIRE(doc.ok());
        auto cfg = loadMapConfigFile(fixturePath(rel));
        REQUIRE(cfg.ok());
        if (cfg.ok()) {
            CHECK(cfg.value().version == 2);
            CHECK_FALSE(cfg.value().map_id.empty());
            CHECK_FALSE(cfg.value().layers.empty());
        }
    }
    const MapConfig g = fixtureCfg("invalid/gabor_runtime.yaml");
    CHECK(g.layers.size() == 1);
    CHECK(g.layers[0].stage == Stage::Runtime);
    const MapConfig both = fixtureCfg("invalid/seed_and_seed_mask.yaml");
    REQUIRE(both.layers.size() == 1);
    CHECK(both.layers[0].seed.has_value());
    CHECK(both.layers[0].seed_mask.has_value());
    const MapConfig dup = fixtureCfg("invalid/duplicate_layer_id.yaml");
    REQUIRE(dup.layers.size() == 2);
    CHECK(dup.layers[0].id == "dup");
    CHECK(dup.layers[1].id == "dup");
}

// ===========================================================================
// MapConfig loader: shapes and field rules
// ===========================================================================

TEST_CASE("config: wrapper vs top-level; noise_stack validation") {
    const MapConfig top = mustCfg("map_id: top\nversion: 2\n");
    CHECK(top.map_id == "top");
    CHECK(top.version == 2);
    const MapConfig wrapped = mustCfg("noise_stack:\n  map_id: wrapped\n  version: 2\n");
    CHECK(wrapped.map_id == "wrapped");
    CHECK(wrapped.version == 2);

    const std::string e1 = mustCfgFail("noise_stack: 5\n");
    CHECK(contains(e1, "noise_stack"));
    CHECK(contains(e1, "expected a mapping"));
    const std::string e2 = mustCfgFail("noise_stack:\n  map_id: a\nextra: 1\n");
    CHECK(contains(e2, "'extra'"));
    CHECK(contains(e2, "noise_stack"));
    // Top-level document must be a mapping.
    auto doc = yaml_subset::parseYamlSubset("- 1\n- 2\n");
    REQUIRE(doc.ok());
    auto r = mapConfigFromParamValue(doc.value(), "src.yaml");
    CHECK_FALSE(r.ok());
    if (!r.ok()) CHECK(contains(r.error(), "top-level document must be a mapping"));
}

TEST_CASE("config: stage default bake; seed_mask defaults and uint64 conversion") {
    const MapConfig cfg = mustCfg(
        "map_id: m\n"
        "noise_types:\n"
        "  t:\n"
        "    plugin: perlin\n"
        "layers:\n"
        "  - id: a\n"
        "    type: t\n"
        "  - id: b\n"
        "    type: t\n"
        "    stage: runtime\n"
        "    seed_mask: { type: plate_motion }\n"
        "  - id: c\n"
        "    type: t\n"
        "    seed_mask: { type: field, field: crust, op: add, salt: 0x10 }\n"
        "  - id: d\n"
        "    type: t\n"
        "    seed: 0x100\n"
        "    seed_mask: null\n");
    REQUIRE(cfg.layers.size() == 4);
    CHECK(cfg.layers[0].stage == Stage::Bake);
    CHECK(cfg.layers[1].stage == Stage::Runtime);
    REQUIRE(cfg.layers[1].seed_mask.has_value());
    CHECK(cfg.layers[1].seed_mask->type == SeedMaskType::PlateMotion);
    CHECK(cfg.layers[1].seed_mask->op == "xor");
    CHECK(cfg.layers[1].seed_mask->salt == 0);
    CHECK(cfg.layers[1].seed_mask->field.empty());
    REQUIRE(cfg.layers[2].seed_mask.has_value());
    CHECK(cfg.layers[2].seed_mask->type == SeedMaskType::Field);
    CHECK(cfg.layers[2].seed_mask->field == "crust");
    CHECK(cfg.layers[2].seed_mask->op == "add");
    CHECK(cfg.layers[2].seed_mask->salt == 0x10);
    CHECK(cfg.layers[3].seed.has_value());
    CHECK(*cfg.layers[3].seed == 0x100);
    CHECK_FALSE(cfg.layers[3].seed_mask.has_value());  // null == not set
    // Default apply spec.
    CHECK(cfg.layers[0].apply.mode == ApplyMode::Add);
    CHECK(cfg.layers[0].apply.weight == 1.0);
    CHECK_FALSE(cfg.layers[0].apply.mask.has_value());
}

TEST_CASE("config: params_mode forms (params_mode + params_mode_replace + conflicts)") {
    const MapConfig replace = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params: { frequency: 0.1 }\n"
        "    params_mode: replace\n");
    CHECK(replace.layers[0].params_mode_replace);
    REQUIRE(replace.layers[0].params.has_value());

    const MapConfig merge = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params: { frequency: 0.1 }\n"
        "    params_mode: merge\n");
    CHECK_FALSE(merge.layers[0].params_mode_replace);

    const MapConfig boolTrue = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode_replace: true\n");
    CHECK(boolTrue.layers[0].params_mode_replace);

    const MapConfig boolFalse = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode_replace: false\n");
    CHECK_FALSE(boolFalse.layers[0].params_mode_replace);

    const MapConfig consistent = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params: { frequency: 0.1 }\n"
        "    params_mode: replace\n    params_mode_replace: true\n");
    CHECK(consistent.layers[0].params_mode_replace);

    const std::string e1 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode: replace\n"
        "    params_mode_replace: false\n");
    CHECK(contains(e1, "conflicting params_mode"));
    const std::string e2 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode: bogus\n");
    CHECK(contains(e2, "params_mode"));
    CHECK(contains(e2, "bogus"));
    const std::string e3 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode: 1\n");
    CHECK(contains(e3, "params_mode"));
    CHECK(contains(e3, "expected a string"));
    const std::string e4 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    params_mode_replace: 1\n");
    CHECK(contains(e4, "params_mode_replace"));
    CHECK(contains(e4, "expected a boolean"));
}

TEST_CASE("config: mask parsing — primitive params/falloff and composite forms") {
    const MapConfig cfg = mustCfg(
        "map_id: m\n"
        "noise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n"
        "  - id: l0\n    type: t\n    apply:\n"
        "      mode: set\n"
        "      weight: 0.5\n"
        "      mask:\n"
        "        type: distance_to_boundary\n"
        "        target: convergent\n"
        "        max_distance: 800\n"
        "        falloff: quadratic\n"
        "  - id: l1\n    type: t\n    apply:\n"
        "      mask: { type: blend, children: [{type: plate_id, plate_id: 2},"
        " {type: biome, biome: ice}], weight: 0.25 }\n"
        "  - id: l2\n    type: t\n    apply:\n"
        "      mask: { all: [{type: plate_id, id: 1}, {type: elevation_range, min: 0, max: 10}] }\n"
        "  - id: l3\n    type: t\n    apply:\n"
        "      mask: { any: [{not: {type: plate_type, types: [oceanic]}}] }\n"
        "  - id: l4\n    type: t\n    apply:\n"
        "      mask:\n"
        "        type: not\n"
        "        masks: [{ type: biome, biomes: [ice, ocean] }]\n");
    REQUIRE(cfg.layers.size() == 5);

    const MaskSpec& m0 = *cfg.layers[0].apply.mask;
    CHECK(approxEq(cfg.layers[0].apply.weight, 0.5));
    CHECK(m0.type == "distance_to_boundary");
    CHECK(m0.falloff == "quadratic");
    CHECK(m0.params.find("target")->as_string() == "convergent");
    CHECK(m0.params.find("max_distance")->as_number() == 800.0);
    CHECK(m0.params.find("type") == nullptr);
    CHECK(m0.children.empty());

    // Explicit composite form {type: blend, children: [...], weight: 0.25}.
    const MaskSpec& m1 = *cfg.layers[1].apply.mask;
    CHECK(m1.type == "blend");
    CHECK(m1.falloff.empty());
    REQUIRE(m1.children.size() == 2);
    CHECK(m1.children[0].type == "plate_id");
    CHECK(m1.children[0].params.find("plate_id")->as_number() == 2.0);
    CHECK(m1.children[1].type == "biome");
    CHECK(m1.children[1].params.find("biome")->as_string() == "ice");
    CHECK(approxEq(m1.params.find("weight")->as_number(), 0.25));

    // Shorthand form {all: [...]}.
    const MaskSpec& m2 = *cfg.layers[2].apply.mask;
    CHECK(m2.type == "all");
    REQUIRE(m2.children.size() == 2);
    CHECK(m2.children[0].type == "plate_id");
    CHECK(m2.children[0].params.find("id")->as_number() == 1.0);
    CHECK(m2.children[1].type == "elevation_range");
    CHECK(m2.children[1].params.find("max")->as_number() == 10.0);
    CHECK(m2.params.is_map());
    CHECK(m2.params.as_map().empty());

    // Nested shorthand: {any: [{not: {...}}]}.
    const MaskSpec& m3 = *cfg.layers[3].apply.mask;
    CHECK(m3.type == "any");
    REQUIRE(m3.children.size() == 1);
    CHECK(m3.children[0].type == "not");
    REQUIRE(m3.children[0].children.size() == 1);
    CHECK(m3.children[0].children[0].type == "plate_type");
    // [G] `type` is the structural mask-type key, so a single plate_type
    // candidate must be expressed via `types: [..]` in YAML.
    CHECK(m3.children[0].children[0].params.find("types")->as_sequence()[0].as_string() ==
          "oceanic");

    // `masks` alias + `type: not` sequence form; biomes sequence kept.
    const MaskSpec& m4 = *cfg.layers[4].apply.mask;
    CHECK(m4.type == "not");
    REQUIRE(m4.children.size() == 1);
    CHECK(m4.children[0].type == "biome");
    REQUIRE(m4.children[0].params.find("biomes")->is_sequence());
    CHECK(m4.children[0].params.find("biomes")->as_sequence()[1].as_string() == "ocean");
}

TEST_CASE("config: mask parsing — errors and unknown mask type passthrough") {
    // Unknown mask type is preserved verbatim (W6 create() rejects it later).
    const MapConfig cfg = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    apply:\n      mode: set\n"
        "      mask: { type: mystery_mask, foo: 1, falloff: linear }\n");
    REQUIRE(cfg.layers[0].apply.mask.has_value());
    CHECK(cfg.layers[0].apply.mask->type == "mystery_mask");
    CHECK(cfg.layers[0].apply.mask->falloff == "linear");
    CHECK(cfg.layers[0].apply.mask->params.find("foo")->as_number() == 1.0);

    const std::string pre =
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    apply:\n      mode: set\n      mask: ";

    const std::string e1 = mustCfgFail(pre + "{ falloff: linear }\n");
    CHECK(contains(e1, "requires a 'type'"));
    const std::string e2 = mustCfgFail(pre + "{ type: plate_id, children: [{type: biome}] }\n");
    CHECK(contains(e2, "does not take children"));
    const std::string e3 = mustCfgFail(
        pre + "{ type: all, children: [{type: biome}], masks: [{type: biome}] }\n");
    CHECK(contains(e3, "both 'children' and 'masks'"));
    const std::string e4 = mustCfgFail(pre + "{ type: all, all: [{type: biome}] }\n");
    CHECK(contains(e4, "mixes 'type'"));
    const std::string e5 = mustCfgFail(pre + "{ all: [{type: biome}], any: [{type: biome}] }\n");
    CHECK(contains(e5, "more than one composite shorthand"));
    const std::string e6 = mustCfgFail(pre + "{ type: all, children: {type: biome} }\n");
    CHECK(contains(e6, "sequence of masks"));
    const std::string e7 = mustCfgFail(pre + "{ type: 5 }\n");
    CHECK(contains(e7, "expected a string"));
    const std::string e8 = mustCfgFail(pre + "{ type: plate_id, falloff: 3 }\n");
    CHECK(contains(e8, "falloff"));
    const std::string e9 = mustCfgFail(pre + "{ type: all, children: [5] }\n");
    CHECK(contains(e9, "children[0]"));
    CHECK(contains(e9, "mask must be a mapping"));
    // NOT errors: `not` accepts a single nested mask mapping.
    const MapConfig notSingle = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    apply:\n      mode: set\n"
        "      mask: { type: not, children: { type: biome, biome: ice } }\n");
    REQUIRE(notSingle.layers[0].apply.mask.has_value());
    REQUIRE(notSingle.layers[0].apply.mask->children.size() == 1);
    CHECK(notSingle.layers[0].apply.mask->children[0].type == "biome");
}

TEST_CASE("config: post ops — params map, weight default, errors") {
    const MapConfig cfg = mustCfg(
        "map_id: m\n"
        "post:\n"
        "  - { op: terrace, steps: 8, weight: 0.3, min: 0, max: 4000 }\n"
        "  - { op: clamp, min: 0, max: 4000 }\n"
        "  - { op: pow, exponent: 2.5, weight: 1.0 }\n"
        "  - { op: bump, center: 100, width: 10, amplitude: 2 }\n"
        "  - { op: smoothstep, edge0: 0, edge1: 1 }\n"
        "  - { op: scale, factor: 0.5 }\n"
        "  - { op: bias, bias: -1 }\n"
        "  - { op: ridge, weight: 0.0 }\n");
    REQUIRE(cfg.post.size() == 8);
    CHECK(cfg.post[0].op == "terrace");
    CHECK(approxEq(cfg.post[0].weight, 0.3));
    CHECK(cfg.post[0].params.find("steps")->as_number() == 8.0);
    CHECK(cfg.post[0].params.find("min")->as_number() == 0.0);
    CHECK(cfg.post[0].params.find("max")->as_number() == 4000.0);
    CHECK(cfg.post[0].params.find("op") == nullptr);
    CHECK(cfg.post[0].params.find("weight") == nullptr);
    CHECK(cfg.post[1].op == "clamp");
    CHECK(cfg.post[1].weight == 1.0);
    CHECK(approxEq(cfg.post[2].params.find("exponent")->as_number(), 2.5));
    CHECK(approxEq(cfg.post[3].params.find("amplitude")->as_number(), 2.0));
    CHECK(cfg.post[4].params.find("edge1")->as_number() == 1.0);
    CHECK(cfg.post[5].params.find("factor")->as_number() == 0.5);
    CHECK(cfg.post[6].params.find("bias")->as_number() == -1.0);
    CHECK(cfg.post[7].op == "ridge");
    CHECK(cfg.post[7].weight == 0.0);
    CHECK(cfg.post[7].params.as_map().empty());

    const std::string e1 = mustCfgFail("map_id: m\npost:\n  - { weight: 0.5 }\n");
    CHECK(contains(e1, "requires an 'op'"));
    const std::string e2 = mustCfgFail("map_id: m\npost:\n  - { op: clamp, weight: x }\n");
    CHECK(contains(e2, "weight"));
    CHECK(contains(e2, "expected a number"));
    const std::string e3 = mustCfgFail("map_id: m\npost:\n  - { op: 7 }\n");
    CHECK(contains(e3, "op"));
    const std::string e4 = mustCfgFail("map_id: m\npost:\n  - 5\n");
    CHECK(contains(e4, "post[0]"));
    const std::string e5 = mustCfgFail("map_id: m\npost: { op: clamp }\n");
    CHECK(contains(e5, "post must be a sequence"));
    const std::string e6 = mustCfgFail("map_id: m\npost:\n  - { op: '', weight: 0.5 }\n");
    CHECK(contains(e6, "non-empty"));
}

TEST_CASE("config: layer post, apply and layer errors") {
    const MapConfig cfg = mustCfg(
        "map_id: m\n"
        "noise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n"
        "  - id: a\n"
        "    type: t\n"
        "    apply: { mode: overlay, weight: 0.75 }\n"
        "    post:\n"
        "      - { op: abs, weight: 0.5 }\n"
        "      - { op: clamp, min: -1, max: 1 }\n");
    REQUIRE(cfg.layers.size() == 1);
    CHECK(cfg.layers[0].apply.mode == ApplyMode::Overlay);
    CHECK(approxEq(cfg.layers[0].apply.weight, 0.75));
    REQUIRE(cfg.layers[0].post.size() == 2);
    CHECK(cfg.layers[0].post[0].op == "abs");
    CHECK(approxEq(cfg.layers[0].post[0].weight, 0.5));
    CHECK(cfg.layers[0].post[1].op == "clamp");
    CHECK(cfg.layers[0].post[1].params.find("max")->as_number() == 1.0);

    const std::string base =
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\nlayers:\n  - id: a\n    type: t\n";
    const std::string e1 = mustCfgFail(base + "    stage: midnight\n");
    CHECK(contains(e1, "layers[0].stage"));
    CHECK(contains(e1, "unknown stage"));
    const std::string e2 = mustCfgFail(base + "    apply: { mode: zzz }\n");
    CHECK(contains(e2, "apply.mode"));
    CHECK(contains(e2, "unknown apply mode"));
    const std::string e3 = mustCfgFail(base + "    apply: { weight: true }\n");
    CHECK(contains(e3, "apply.weight"));
    const std::string e4 = mustCfgFail(base + "    params: [1, 2]\n");
    CHECK(contains(e4, "params"));
    CHECK(contains(e4, "must be a mapping"));
    const std::string e5 = mustCfgFail(base + "    bogus: 1\n");
    CHECK(contains(e5, "layers[0]"));
    CHECK(contains(e5, "unknown key 'bogus'"));
    const std::string e6 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\nlayers:\n  - type: t\n");
    CHECK(contains(e6, "requires an 'id'"));
    const std::string e7 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\nlayers:\n  - id: a\n");
    CHECK(contains(e7, "requires a 'type'"));
    const std::string e8 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: ''\n    type: t\n");
    CHECK(contains(e8, "id"));
    const std::string e9 = mustCfgFail(base + "    post: 5\n");
    CHECK(contains(e9, "post must be a sequence"));
    const std::string e10 = mustCfgFail(base + "    apply: { mask: 3 }\n");
    CHECK(contains(e10, "mask must be a mapping"));
    // Apply mode names round-trip for every supported mode.
    for (const char* mode : {"set", "add", "mul", "blend", "max", "min", "overlay"}) {
        const std::string y = base + "    apply: { mode: " + mode + " }\n";
        const MapConfig c = mustCfg(y);
        REQUIRE(c.layers.size() == 1);
        CHECK(std::string(apply_mode_to_string(c.layers[0].apply.mode)) == mode);
    }
}

TEST_CASE("config: strict unknown keys at every section with paths") {
    const std::string e1 = mustCfgFail("map_id: m\nbogus_top: 1\n");
    CHECK(contains(e1, "unknown top-level key 'bogus_top'"));

    const std::string e2 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n    bogus: 1\n");
    CHECK(contains(e2, "noise_types.t"));
    CHECK(contains(e2, "unknown key 'bogus'"));
    const std::string e3 = mustCfgFail(
        "map_id: m\noverride_noise_types:\n  t:\n    bogus: 1\n");
    CHECK(contains(e3, "override_noise_types.t"));
    const std::string e4 = mustCfgFail(
        "map_id: m\nlayers:\n  - id: a\n    type: t\n    apply: { bogus: 1 }\n");
    CHECK(contains(e4, "layers[0].apply"));
    CHECK(contains(e4, "unknown key 'bogus'"));
    const std::string e5 = mustCfgFail(
        "map_id: m\nlayers:\n  - id: a\n    type: t\n"
        "    seed_mask: { type: plate_id, bogus: 1 }\n");
    CHECK(contains(e5, "layers[0].seed_mask"));
    CHECK(contains(e5, "unknown key 'bogus'"));
    const std::string e6 = mustCfgFail(
        "map_id: m\noverride_noise_stack:\n  bogus: []\n");
    CHECK(contains(e6, "override_noise_stack"));
    CHECK(contains(e6, "unknown key 'bogus'"));
    const std::string e7 = mustCfgFail(
        "map_id: m\ndomain_warp:\n  - { type: w, bogus: 1 }\n");
    CHECK(contains(e7, "domain_warp[0]"));
    CHECK(contains(e7, "unknown key 'bogus'"));
    const std::string e8 = mustCfgFail(
        "map_id: m\nlayers:\n  - id: a\n    type: t\n"
        "    apply: { mask: { type: biome, falloff: linear, children: [] } }\n");
    CHECK(contains(e8, "layers[0].apply.mask"));
    CHECK(contains(e8, "does not take children"));
}

TEST_CASE("config: wrong types and number range errors") {
    const std::string e1 = mustCfgFail("version: 2.5\nmap_id: m\n");
    CHECK(contains(e1, "version"));
    CHECK(contains(e1, "integer"));
    const std::string e2 = mustCfgFail("version: two\n");
    CHECK(contains(e2, "version"));
    const std::string e3 = mustCfgFail("map_id: 5\n");
    CHECK(contains(e3, "map_id"));
    const std::string e4 = mustCfgFail("map_id: m\nextends: 5\n");
    CHECK(contains(e4, "extends"));
    const std::string e5 = mustCfgFail("map_id: m\nnoise_types: [a]\n");
    CHECK(contains(e5, "noise_types"));
    CHECK(contains(e5, "mapping of noise types"));
    const std::string e6 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n    params: 5\n");
    CHECK(contains(e6, "params must be a mapping"));
    const std::string e7 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\nlayers: {}\n");
    CHECK(contains(e7, "layers must be a sequence"));
    const std::string e8 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    apply: { weight: .inf }\n");
    // .inf is a plain string, so the loader rejects it as a non-number.
    CHECK(contains(e8, "apply.weight"));
    const std::string e9 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed: -1\n");
    CHECK(contains(e9, "seed"));
    CHECK(contains(e9, "uint64"));
    const std::string e10 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed: 1.5\n");
    CHECK(contains(e10, "integer"));
    const std::string e11 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed: 1e30\n");
    CHECK(contains(e11, "uint64"));
    const std::string e12 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed_mask: { type: unknown_kind }\n");
    CHECK(contains(e12, "seed_mask.type"));
    CHECK(contains(e12, "unknown seed_mask type"));
    const std::string e13 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed_mask: { op: xor }\n");
    CHECK(contains(e13, "seed_mask"));
    CHECK(contains(e13, "requires a 'type'"));
    const std::string e14 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n    seed: 0x200\n"
        "    seed_mask: [1]\n");
    CHECK(contains(e14, "seed_mask"));
    CHECK(contains(e14, "must be a mapping"));
}

TEST_CASE("config: override/replace patches — absence vs empty vs null") {
    const MapConfig absent = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n"
        "layers:\n  - id: a\n    type: t\n");
    CHECK_FALSE(absent.override_noise_stack.has_value());
    CHECK_FALSE(absent.replace_noise_stack.has_value());

    const MapConfig emptyPatch = mustCfg("map_id: m\noverride_noise_stack: {}\n");
    REQUIRE(emptyPatch.override_noise_stack.has_value());
    CHECK_FALSE(emptyPatch.override_noise_stack->layers.has_value());
    CHECK_FALSE(emptyPatch.override_noise_stack->domain_warp.has_value());
    CHECK_FALSE(emptyPatch.override_noise_stack->post.has_value());

    const MapConfig emptyLists = mustCfg(
        "map_id: m\n"
        "replace_noise_stack:\n"
        "  layers: []\n"
        "  domain_warp: []\n"
        "  post: []\n");
    REQUIRE(emptyLists.replace_noise_stack.has_value());
    REQUIRE(emptyLists.replace_noise_stack->layers.has_value());
    CHECK(emptyLists.replace_noise_stack->layers->empty());
    REQUIRE(emptyLists.replace_noise_stack->domain_warp.has_value());
    CHECK(emptyLists.replace_noise_stack->domain_warp->empty());
    REQUIRE(emptyLists.replace_noise_stack->post.has_value());
    CHECK(emptyLists.replace_noise_stack->post->empty());

    const MapConfig nullList = mustCfg(
        "map_id: m\noverride_noise_stack:\n  layers:\n");
    REQUIRE(nullList.override_noise_stack.has_value());
    CHECK_FALSE(nullList.override_noise_stack->layers.has_value());  // null == absent

    const MapConfig full = mustCfg(
        "map_id: m\n"
        "override_noise_stack:\n"
        "  layers:\n"
        "    - { id: a, type: t, stage: bake, apply: { mode: set } }\n"
        "  domain_warp:\n"
        "    - { type: w }\n"
        "  post:\n"
        "    - { op: clamp, min: 0, max: 1 }\n");
    REQUIRE(full.override_noise_stack.has_value());
    REQUIRE(full.override_noise_stack->layers.has_value());
    CHECK(full.override_noise_stack->layers->size() == 1);
    REQUIRE(full.override_noise_stack->domain_warp.has_value());
    CHECK((*full.override_noise_stack->domain_warp)[0].type == "w");
    REQUIRE(full.override_noise_stack->post.has_value());
    CHECK((*full.override_noise_stack->post)[0].op == "clamp");

    const std::string e1 = mustCfgFail(
        "map_id: m\noverride_noise_stack:\n  layers:\n    - { id: a, type: t, bogus: 1 }\n");
    CHECK(contains(e1, "override_noise_stack.layers[0]"));
    CHECK(contains(e1, "unknown key 'bogus'"));
    const std::string e2 = mustCfgFail("map_id: m\nreplace_noise_stack: 5\n");
    CHECK(contains(e2, "replace_noise_stack"));
    CHECK(contains(e2, "must be a mapping"));
}

TEST_CASE("config: noise types plugin requirements and domain_warp errors") {
    const std::string e1 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    params: { frequency: 0.1 }\n");
    CHECK(contains(e1, "noise_types.t"));
    CHECK(contains(e1, "plugin"));
    const std::string e2 = mustCfgFail(
        "map_id: m\nreplace_noise_types:\n  t:\n    params: {}\n");
    CHECK(contains(e2, "replace_noise_types.t"));
    CHECK(contains(e2, "plugin"));
    const std::string e3 = mustCfgFail(
        "map_id: m\nnoise_types:\n  t:\n    plugin: ''\n");
    CHECK(contains(e3, "plugin"));
    // override_noise_types may omit plugin.
    const MapConfig ovr = mustCfg(
        "map_id: m\noverride_noise_types:\n  fold_gabor:\n    params: { frequency: 0.04 }\n");
    REQUIRE(ovr.override_noise_types.size() == 1);
    CHECK(ovr.override_noise_types[0].plugin.empty());
    // params null / absent => empty map.
    const MapConfig nul = mustCfg(
        "map_id: m\nnoise_types:\n  t:\n    plugin: perlin\n    params:\n");
    CHECK(nul.noise_types[0].params.is_map());
    CHECK(nul.noise_types[0].params.as_map().empty());

    const std::string d1 = mustCfgFail("map_id: m\ndomain_warp: { type: w }\n");
    CHECK(contains(d1, "domain_warp must be a sequence"));
    const std::string d2 = mustCfgFail("map_id: m\ndomain_warp:\n  - curl_warp\n");
    CHECK(contains(d2, "domain_warp[0]"));
    const std::string d3 = mustCfgFail("map_id: m\ndomain_warp:\n  - { type: '' }\n");
    CHECK(contains(d3, "non-empty 'type'"));
    const std::string d4 = mustCfgFail("map_id: m\ndomain_warp:\n  - { type: 5 }\n");
    CHECK(contains(d4, "domain_warp[0].type"));
}

// ===========================================================================
// Builtin params adapter
// ===========================================================================

TEST_CASE("adapter: gabor params exact (fixture values, defaults, sigma/phase)") {
    const NoisePlugin* gabor = registryFind("gabor");
    REQUIRE(gabor != nullptr);

    // From the base fixture type params: frequency 0.02, anisotropy 2.5,
    // orientation {source: connects_land, fallback: 0.0}.
    {
        const ParamValue raw = mustParse(
            "{ frequency: 0.02, anisotropy: 2.5,"
            " orientation: { source: connects_land, fallback: 0.0 } }");
        auto parsed = parseBuiltinParams(*gabor, raw);
        REQUIRE(parsed.ok());
        if (!parsed.ok()) {
            INFO(parsed.error());
            return;
        }
        REQUIRE(parsed.value() != nullptr);
        const auto* gp = dynamic_cast<const GaborParams*>(parsed.value().get());
        REQUIRE(gp != nullptr);
        CHECK(approxEq(gp->frequency, 0.02));
        CHECK(approxEq(gp->anisotropy, 2.5));
        CHECK(gp->orientation.source == "connects_land");
        CHECK(gp->orientation.fallback == 0.0);
        CHECK(approxEq(gp->sigma, 0.5));  // struct default
        CHECK(gp->phase == 0.0);
        CHECK(gabor->validate(*gp).ok());
    }

    // Empty map => struct defaults.
    {
        auto parsed = parseBuiltinParams(*gabor, mustParse("{}"));
        REQUIRE(parsed.ok());
        const auto* gp = dynamic_cast<const GaborParams*>(parsed.value().get());
        REQUIRE(gp != nullptr);
        CHECK(approxEq(gp->frequency, 2.0));
        CHECK(approxEq(gp->anisotropy, 1.0));
        CHECK(gp->orientation.source == "default");
        CHECK(gp->orientation.fallback == 0.0);
        CHECK(gabor->validate(*gp).ok());
    }

    // Explicit sigma/phase and orientation without fallback.
    {
        const ParamValue raw = mustParse(
            "{ frequency: 0.5, anisotropy: 2.0, sigma: 0.75, phase: 0.25,"
            " orientation: { source: from_plates } }");
        auto parsed = parseBuiltinParams(*gabor, raw);
        REQUIRE(parsed.ok());
        const auto* gp = dynamic_cast<const GaborParams*>(parsed.value().get());
        REQUIRE(gp != nullptr);
        CHECK(approxEq(gp->frequency, 0.5));
        CHECK(approxEq(gp->anisotropy, 2.0));
        CHECK(approxEq(gp->sigma, 0.75));
        CHECK(approxEq(gp->phase, 0.25));
        CHECK(gp->orientation.source == "from_plates");
        CHECK(gp->orientation.fallback == 0.0);
        CHECK(gabor->validate(*gp).ok());
    }

    // Europa fixture ice params: frequency 0.06, anisotropy 4.0.
    {
        const ParamValue raw = mustParse(
            "{ frequency: 0.06, anisotropy: 4.0, orientation: { source: from_plates } }");
        auto parsed = parseBuiltinParams(*gabor, raw);
        REQUIRE(parsed.ok());
        const auto* gp = dynamic_cast<const GaborParams*>(parsed.value().get());
        REQUIRE(gp != nullptr);
        CHECK(approxEq(gp->frequency, 0.06));
        CHECK(approxEq(gp->anisotropy, 4.0));
        CHECK(gp->orientation.source == "from_plates");
        CHECK(gabor->validate(*gp).ok());
    }

    // Adapter accepts out-of-range values; plugin.validate rejects them.
    {
        auto parsed = parseBuiltinParams(*gabor, mustParse("{ frequency: -1.0 }"));
        REQUIRE(parsed.ok());
        CHECK_FALSE(gabor->validate(*parsed.value()).ok());
    }
}

TEST_CASE("adapter: fbm plugins (simplex/value/perlin/ridged_simplex) + validation") {
    for (const char* id : {"simplex", "value", "perlin", "ridged_simplex"}) {
        INFO(id);
        const NoisePlugin* plugin = registryFind(id);
        REQUIRE(plugin != nullptr);
        // Empty map => struct defaults; valid per plugin.validate.
        auto def = parseBuiltinParams(*plugin, mustParse("{}"));
        REQUIRE(def.ok());
        REQUIRE(def.value() != nullptr);
        CHECK(plugin->validate(*def.value()).ok());
        const ParamValue raw = mustParse(
            "{ frequency: 0.03, octaves: 6, lacunarity: 2.5, gain: 0.4 }");
        auto parsed = parseBuiltinParams(*plugin, raw);
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value() != nullptr);
        CHECK(plugin->validate(*parsed.value()).ok());
        if (std::string_view(id) == "simplex") {
            const auto* p = dynamic_cast<const SimplexParams*>(parsed.value().get());
            REQUIRE(p != nullptr);
            CHECK(approxEq(p->frequency, 0.03));
            CHECK(p->octaves == 6);
            CHECK(approxEq(p->lacunarity, 2.5));
            CHECK(approxEq(p->gain, 0.4));
        } else if (std::string_view(id) == "value") {
            const auto* p = dynamic_cast<const ValueParams*>(parsed.value().get());
            REQUIRE(p != nullptr);
            CHECK(p->octaves == 6);
            CHECK(approxEq(p->frequency, 0.03));
        } else if (std::string_view(id) == "perlin") {
            const auto* p = dynamic_cast<const PerlinParams*>(parsed.value().get());
            REQUIRE(p != nullptr);
            CHECK(p->octaves == 6);
            CHECK(approxEq(p->gain, 0.4));
        } else {
            const auto* p = dynamic_cast<const RidgedSimplexParams*>(parsed.value().get());
            REQUIRE(p != nullptr);
            CHECK(p->octaves == 6);
            CHECK(approxEq(p->lacunarity, 2.5));
        }
    }

    // Fixture params: ridged 0.01/5/2.0/0.5, perlin 0.05/4/2.0/0.5.
    {
        const NoisePlugin* ridged = registryFind("ridged_simplex");
        auto r = parseBuiltinParams(
            *ridged, mustParse("{ frequency: 0.01, octaves: 5, lacunarity: 2.0, gain: 0.5 }"));
        REQUIRE(r.ok());
        const auto* rp = dynamic_cast<const RidgedSimplexParams*>(r.value().get());
        REQUIRE(rp != nullptr);
        CHECK(approxEq(rp->frequency, 0.01));
        CHECK(rp->octaves == 5);
        CHECK(approxEq(rp->lacunarity, 2.0));
        CHECK(approxEq(rp->gain, 0.5));
        CHECK(ridged->validate(*rp).ok());
    }
    {
        const NoisePlugin* perlin = registryFind("perlin");
        auto r = parseBuiltinParams(
            *perlin, mustParse("{ frequency: 0.05, octaves: 4, lacunarity: 2.0, gain: 0.5 }"));
        REQUIRE(r.ok());
        const auto* pp = dynamic_cast<const PerlinParams*>(r.value().get());
        REQUIRE(pp != nullptr);
        CHECK(approxEq(pp->frequency, 0.05));
        CHECK(pp->octaves == 4);
        CHECK(perlin->validate(*pp).ok());
    }
    // Defaults are the documented struct defaults (verified via fresh structs).
    {
        const NoisePlugin* perlin = registryFind("perlin");
        auto r = parseBuiltinParams(*perlin, mustParse("{}"));
        REQUIRE(r.ok());
        const auto* pp = dynamic_cast<const PerlinParams*>(r.value().get());
        REQUIRE(pp != nullptr);
        CHECK(approxEq(pp->frequency, 1.0));
        CHECK(pp->octaves == 3);
        CHECK(approxEq(pp->lacunarity, 2.0));
        CHECK(approxEq(pp->gain, 0.5));
    }
    // Out-of-range values fail plugin.validate after the adapter.
    {
        const NoisePlugin* perlin = registryFind("perlin");
        auto r = parseBuiltinParams(*perlin, mustParse("{ gain: 2.0 }"));
        REQUIRE(r.ok());
        CHECK_FALSE(perlin->validate(*r.value()).ok());
    }
}

TEST_CASE("adapter: curl params and validation") {
    const NoisePlugin* curl = registryFind("curl");
    REQUIRE(curl != nullptr);
    {
        auto r = parseBuiltinParams(*curl, mustParse("{ frequency: 0.005, amplitude: 50.0 }"));
        REQUIRE(r.ok());
        REQUIRE(r.value() != nullptr);
        const auto* cp = dynamic_cast<const CurlParams*>(r.value().get());
        REQUIRE(cp != nullptr);
        CHECK(approxEq(cp->frequency, 0.005));
        CHECK(approxEq(cp->amplitude, 50.0));
        CHECK(curl->validate(*cp).ok());
    }
    {
        auto r = parseBuiltinParams(*curl, mustParse("{}"));
        REQUIRE(r.ok());
        const auto* cp = dynamic_cast<const CurlParams*>(r.value().get());
        REQUIRE(cp != nullptr);
        CHECK(approxEq(cp->frequency, 0.005));
        CHECK(approxEq(cp->amplitude, 50.0));
        CHECK(curl->validate(*cp).ok());
    }
    {
        // amplitude sign is unrestricted; frequency <= 0 fails validate.
        auto r = parseBuiltinParams(*curl, mustParse("{ amplitude: -10.0 }"));
        REQUIRE(r.ok());
        CHECK(curl->validate(*r.value()).ok());
        auto bad = parseBuiltinParams(*curl, mustParse("{ frequency: 0.0 }"));
        REQUIRE(bad.ok());
        CHECK_FALSE(curl->validate(*bad.value()).ok());
    }
}

TEST_CASE("adapter: errors — unknown plugin/key/type/orientation/non-map") {
    // Unknown plugin id.
    {
        MysteryPlugin mystery;
        auto r = parseBuiltinParams(mystery, mustParse("{}"));
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            CHECK(contains(r.error(), "no builtin param adapter for plugin 'mystery'"));
        }
    }
    const NoisePlugin* gabor = registryFind("gabor");
    const NoisePlugin* perlin = registryFind("perlin");
    const NoisePlugin* curl = registryFind("curl");
    REQUIRE(gabor != nullptr);
    REQUIRE(perlin != nullptr);
    REQUIRE(curl != nullptr);

    auto expectFail = [](const NoisePlugin& plugin, const ParamValue& raw,
                         const std::string& needle) {
        auto r = parseBuiltinParams(plugin, raw);
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            INFO("error: " << r.error());
            CHECK(contains(r.error(), needle));
        }
    };

    // Unknown keys (strict).
    expectFail(*gabor, mustParse("{ frequency: 0.1, bogus: 1 }"), "unknown param 'bogus'");
    expectFail(*gabor, mustParse("{ frequency: 0.1, bogus: 1 }"), "plugin 'gabor'");
    expectFail(*perlin, mustParse("{ unknown_key: 1 }"), "unknown param 'unknown_key'");
    expectFail(*curl, mustParse("{ amplitude: 1, warp: 2 }"), "unknown param 'warp'");
    expectFail(*gabor, mustParse("{ orientation: { source: x, extra: 1 } }"),
               "unknown param 'orientation.extra'");

    // Wrong types.
    expectFail(*gabor, mustParse("{ frequency: nope }"), "must be a number");
    expectFail(*gabor, mustParse("{ frequency: true }"), "must be a number");
    expectFail(*gabor, mustParse("{ anisotropy: [1] }"), "must be a number");
    expectFail(*gabor, mustParse("{ sigma: null }"), "must be a number");
    expectFail(*gabor, mustParse("{ phase: {} }"), "must be a number");
    expectFail(*gabor, mustParse("{ orientation: 3 }"), "must be a mapping");
    expectFail(*gabor, mustParse("{ orientation: { source: 5 } }"),
               "orientation.source' must be a string");
    expectFail(*gabor, mustParse("{ orientation: { fallback: x } }"),
               "orientation.fallback' must be a number");
    expectFail(*perlin, mustParse("{ octaves: nope }"), "must be an integer");
    expectFail(*perlin, mustParse("{ octaves: 4.5 }"), "must be an integer");
    expectFail(*perlin, mustParse("{ octaves: true }"), "must be an integer");
    expectFail(*perlin, mustParse("{ octaves: 1e12 }"), "out of int range");
    expectFail(*perlin, mustParse("{ lacunarity: x }"), "must be a number");
    expectFail(*curl, mustParse("{ amplitude: x }"), "must be a number");

    // raw must be a map (null / scalar / sequence).
    expectFail(*gabor, ParamValue::null(), "params must be a mapping");
    expectFail(*gabor, ParamValue::string("x"), "params must be a mapping");
    expectFail(*gabor, ParamValue::sequence(), "params must be a mapping");
    expectFail(*gabor, ParamValue::number(1.0), "params must be a mapping");
    // Unknown plugin with non-map raw still reports the mapping requirement.
    {
        MysteryPlugin mystery;
        expectFail(mystery, ParamValue::string("x"), "params must be a mapping");
    }
    // A valid raw from the base fixture works for all plugin ids in the file.
    CHECK(parseBuiltinParams(*registryFind("ridged_simplex"),
                             mustParse("{ frequency: 0.01, octaves: 5, lacunarity: 2.0, gain: 0.5 }"))
              .ok());
    CHECK(parseBuiltinParams(*registryFind("value"), mustParse("{}")).ok());
    CHECK(parseBuiltinParams(*registryFind("simplex"), mustParse("{}")).ok());
}

// ===========================================================================
// End-to-end from files (M1 criterion)
// ===========================================================================

TEST_CASE("e2e files: base fixture compileMapFile -> plan, hash parity, validate") {
    auto c1 = compileMapFile(fixturePath("base_noise_stack.yaml"), 0xBEEF);
    REQUIRE(c1.ok());
    if (!c1.ok()) {
        INFO("compile error: " << c1.error());
        return;
    }
    const CompiledPlan& plan = c1.value();
    CHECK(plan.map_id == "base");
    CHECK(plan.generator_seed == 0xBEEF);
    CHECK(plan.yaml_hash != 0);
    // Parity with the W7 C++ equivalent (canonical W4 hash).
    CHECK(plan.yaml_hash == 13179052084106546286ULL);
    REQUIRE(plan.layers.size() == 3);
    CHECK(plan.layers[0].id == "base_folds");
    CHECK(plan.layers[1].id == "ridge_boost");
    CHECK(plan.layers[2].id == "micro_detail");
    CHECK(plan.layers[0].stage == Stage::Bake);
    CHECK(plan.layers[1].stage == Stage::Bake);
    CHECK(plan.layers[2].stage == Stage::Runtime);
    CHECK(plan.layers[0].type_name == "fold_gabor");
    CHECK(plan.layers[1].type_name == "fold_gabor");
    CHECK(plan.layers[2].type_name == "micro_ridges");
    REQUIRE(plan.layers[0].plugin != nullptr);
    REQUIRE(plan.layers[1].plugin != nullptr);
    REQUIRE(plan.layers[2].plugin != nullptr);
    CHECK(plan.layers[0].plugin->id() == "gabor");
    CHECK(plan.layers[1].plugin->id() == "gabor");
    CHECK(plan.layers[2].plugin->id() == "ridged_simplex");

    // Default parse hook (parseBuiltinParams) populated params.
    REQUIRE(plan.layers[0].params.has_value());
    REQUIRE(plan.layers[1].params.has_value());
    REQUIRE(plan.layers[2].params.has_value());
    const auto* g0 = dynamic_cast<const GaborParams*>(plan.layers[0].params->get());
    const auto* g1 = dynamic_cast<const GaborParams*>(plan.layers[1].params->get());
    const auto* rs = dynamic_cast<const RidgedSimplexParams*>(plan.layers[2].params->get());
    REQUIRE(g0 != nullptr);
    REQUIRE(g1 != nullptr);
    REQUIRE(rs != nullptr);
    CHECK(approxEq(g0->frequency, 0.02));
    CHECK(approxEq(g0->anisotropy, 2.5));
    CHECK(g0->orientation.source == "connects_land");
    CHECK(approxEq(g1->frequency, 0.02));
    CHECK(approxEq(g1->anisotropy, 3.0));  // layer params merged
    CHECK(rs->octaves == 5);
    CHECK(approxEq(rs->frequency, 0.01));

    // Seeds / masks / apply.
    CHECK(plan.layers[0].seed_source.kind == SeedSourceKind::Mask);
    CHECK(plan.layers[0].seed_source.mask.type == SeedMaskType::PlateId);
    CHECK(plan.layers[0].seed_source.mask.salt == 0xCAFE);
    CHECK(plan.layers[1].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[1].seed_source.constant == 0x100);
    CHECK(plan.layers[2].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[2].seed_source.constant == 0x200);
    CHECK(plan.layers[0].apply.mode == ApplyMode::Set);
    CHECK(plan.layers[1].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[1].apply.weight, 0.6));
    REQUIRE(plan.layers[1].apply.mask.has_value());
    CHECK(plan.layers[1].apply.mask->params.find("target")->as_string() == "convergent");
    REQUIRE(plan.layers[2].apply.mask.has_value());
    CHECK(plan.layers[2].apply.mask->type == "elevation_range");
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");

    // Deterministic across repeated file compiles.
    auto c2 = compileMapFile(fixturePath("base_noise_stack.yaml"), 0xBEEF);
    REQUIRE(c2.ok());
    CHECK(c2.value().yaml_hash == plan.yaml_hash);
    CHECK(NoiseStackCompiler::canonical_config_string(
              [&]() {
                  auto m = NoiseStackCompiler::merge(fixtureCfg("base_noise_stack.yaml"),
                                                     CompileOptions{});
                  return m.value();
              }()) ==
          NoiseStackCompiler::canonical_config_string(
              [&]() {
                  auto m = NoiseStackCompiler::merge(fixtureCfg("base_noise_stack.yaml"),
                                                     CompileOptions{});
                  return m.value();
              }()));

    // Validation: compile options with the builtin adapter, then validate_plan.
    CompileOptions opts;
    opts.parse_params = parseBuiltinParams;
    auto cfg = loadMapConfigFile(fixturePath("base_noise_stack.yaml"));
    REQUIRE(cfg.ok());
    auto merged = NoiseStackCompiler::merge(cfg.value(), opts);
    REQUIRE(merged.ok());
    CHECK(merged.value().noise_types.size() == 3);
    CHECK(NoiseStackCompiler::hash_config(merged.value()) == plan.yaml_hash);

    auto vp = validate_plan(plan, fixtureValidationContext());
    CHECK(vp.ok());
    if (!vp.ok()) INFO("validate_plan: " << vp.error());
    auto vc = validate_config(cfg.value(), opts, fixtureValidationContext());
    CHECK(vc.ok());
    if (!vc.ok()) INFO("validate_config: " << vc.error());
}

TEST_CASE("e2e files: base plan evaluator (warp from loaded params, finite/deterministic, post)") {
    auto cfg = loadMapConfigFile(fixturePath("base_noise_stack.yaml"));
    REQUIRE(cfg.ok());
    CompileOptions opts;
    auto merged = NoiseStackCompiler::merge(cfg.value(), opts);
    REQUIRE(merged.ok());
    const CurlParams cp = curlParamsFromMerged(merged.value());
    CHECK(approxEq(cp.frequency, 0.005));
    CHECK(approxEq(cp.amplitude, 50.0));

    auto compiled = compileMapFile(fixturePath("base_noise_stack.yaml"), 0xBEEF);
    REQUIRE(compiled.ok());
    if (!compiled.ok()) return;

    FakeSeedContext seedCtx;
    FakeSpatialMasks masks;
    masks.boundary = 0.0;
    FakeOrientation orient;
    EvaluatorOptions eo;
    ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = registryFind("curl");
    rw.params = &cp;
    rw.amplitude = cp.amplitude;
    eo.resolved_warps = {rw};
    eo.seed_ctx = &seedCtx;
    eo.masks = &masks;
    eo.orientation = &orient;

    auto created = NoiseStackEvaluator::create(std::move(compiled).value(), eo);
    REQUIRE(created.ok());
    if (!created.ok()) {
        INFO("create error: " << created.error());
        return;
    }
    const NoiseStackEvaluator& ev = created.value();
    CHECK(ev.layer_count() == 3);
    CHECK(ev.warp_count() == 1);
    CHECK(ev.plan().map_id == "base");

    const double lons[] = {0.2, 1.0, 2.7, 4.9};
    const double lats[] = {-0.6, 0.1, 0.4, 1.0};
    for (double lon : lons) {
        for (double lat : lats) {
            const CylCoord p{lon, lat, 0.0};
            const float bake1 = ev.evaluate_bake(p);
            const float bake2 = ev.evaluate_bake(p);
            const float rt1 = ev.evaluate_runtime(p);
            const float rt2 = ev.evaluate_runtime(p);
            const float full1 = ev.evaluate_full_stack(p);
            const float full2 = ev.evaluate_full_stack(p);
            CHECK(std::isfinite(bake1));
            CHECK(std::isfinite(rt1));
            CHECK(std::isfinite(full1));
            CHECK(bake1 == bake2);
            CHECK(rt1 == rt2);
            CHECK(full1 == full2);
            CHECK(approxEq(static_cast<double>(bake1) + static_cast<double>(rt1),
                           static_cast<double>(full1), 1e-5));
            // micro_detail is masked out by elevation_range 100..2500.
            CHECK(rt1 == 0.0f);
            CHECK(full1 == bake1);
        }
    }
    // stack.post: terrace 8 steps over 0..4000 (weight 0.3), then clamp.
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(600.0f)), 570.0, 1e-3));
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(2700.0f)), 2640.0, 1e-3));
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(-100.0f)), 0.0, 1e-3));
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(5000.0f)), 4000.0, 1e-3));
    CHECK(orient.last_source == "connects_land");
    CHECK(masks.last_target == "convergent");
}

TEST_CASE("e2e files: europa fixture compile with resolver -> 4 layers, hash parity") {
    const CompileOptions opts = europaResolverOptions();
    auto compiled = compileMapFile(fixturePath("europa_noise_stack.yaml"), 0xBEEF, opts);
    REQUIRE(compiled.ok());
    if (!compiled.ok()) {
        INFO("europa compile error: " << compiled.error());
        return;
    }
    const CompiledPlan& plan = compiled.value();
    CHECK(plan.map_id == "europa");
    CHECK(plan.generator_seed == 0xBEEF);
    CHECK(plan.yaml_hash != 0);
    CHECK(plan.yaml_hash == 17667576664730709265ULL);  // parity with W7 equivalent
    REQUIRE(plan.layers.size() == 4);
    CHECK(plan.layers[0].id == "base_folds");
    CHECK(plan.layers[1].id == "ridge_boost");
    CHECK(plan.layers[2].id == "micro_detail");
    CHECK(plan.layers[3].id == "new_ice_detail");
    CHECK(plan.layers[0].stage == Stage::Bake);
    CHECK(plan.layers[1].stage == Stage::Bake);
    CHECK(plan.layers[2].stage == Stage::Runtime);
    CHECK(plan.layers[3].stage == Stage::Runtime);
    REQUIRE(plan.layers[3].plugin != nullptr);
    CHECK(plan.layers[0].plugin->id() == "gabor");
    CHECK(plan.layers[1].plugin->id() == "gabor");
    CHECK(plan.layers[2].plugin->id() == "ridged_simplex");
    CHECK(plan.layers[3].plugin->id() == "perlin");
    CHECK(plan.layers[1].type_name == "europa_ice");
    CHECK(plan.layers[3].type_name == "europa_detail");
    CHECK(plan.layers[0].apply.mode == ApplyMode::Set);
    CHECK(plan.layers[1].apply.mode == ApplyMode::Add);
    CHECK(plan.layers[1].apply.weight == 1.0);
    CHECK_FALSE(plan.layers[1].apply.mask.has_value());
    CHECK(plan.layers[3].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[3].apply.weight, 0.05));
    CHECK(plan.layers[1].seed_source.kind == SeedSourceKind::PassThrough);
    CHECK(plan.layers[3].seed_source.kind == SeedSourceKind::PassThrough);

    // Parsed params reflect override/replace merges.
    REQUIRE(plan.layers[0].params.has_value());
    REQUIRE(plan.layers[1].params.has_value());
    REQUIRE(plan.layers[2].params.has_value());
    REQUIRE(plan.layers[3].params.has_value());
    const auto* g0 = dynamic_cast<const GaborParams*>(plan.layers[0].params->get());
    const auto* g1 = dynamic_cast<const GaborParams*>(plan.layers[1].params->get());
    const auto* rs = dynamic_cast<const RidgedSimplexParams*>(plan.layers[2].params->get());
    const auto* pl = dynamic_cast<const PerlinParams*>(plan.layers[3].params->get());
    REQUIRE(g0 != nullptr);
    REQUIRE(g1 != nullptr);
    REQUIRE(rs != nullptr);
    REQUIRE(pl != nullptr);
    CHECK(approxEq(g0->frequency, 0.04));  // override merge
    CHECK(approxEq(g0->anisotropy, 2.5));  // base preserved
    CHECK(g0->orientation.source == "connects_land");
    CHECK(approxEq(g1->frequency, 0.06));
    CHECK(approxEq(g1->anisotropy, 4.0));
    CHECK(g1->orientation.source == "from_plates");
    CHECK(approxEq(rs->frequency, 0.02));
    CHECK(rs->octaves == 7);  // replace
    CHECK(approxEq(rs->lacunarity, 2.0));
    CHECK(approxEq(rs->gain, 0.5));
    CHECK(approxEq(pl->frequency, 0.05));
    CHECK(pl->octaves == 4);

    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(plan.post[1].op == "clamp");

    // Merged MapConfig: 5 types sorted, overrides applied.
    auto europaCfg = loadMapConfigFile(fixturePath("europa_noise_stack.yaml"));
    REQUIRE(europaCfg.ok());
    auto merged = NoiseStackCompiler::merge(europaCfg.value(), opts);
    REQUIRE(merged.ok());
    const MapConfig& m = merged.value();
    REQUIRE(m.noise_types.size() == 5);
    CHECK(m.noise_types[0].name == "curl_warp");
    CHECK(m.noise_types[1].name == "europa_detail");
    CHECK(m.noise_types[2].name == "europa_ice");
    CHECK(m.noise_types[3].name == "fold_gabor");
    CHECK(m.noise_types[4].name == "micro_ridges");
    CHECK(approxEq(m.noise_types[3].params.find("frequency")->as_number(), 0.04));
    CHECK(m.noise_types[4].params.find("octaves")->as_number() == 7.0);
    CHECK(NoiseStackCompiler::hash_config(m) == plan.yaml_hash);

    // Validation (W5): validate_plan + validate_config with resolver options.
    CompileOptions fullOpts = opts;
    fullOpts.parse_params = parseBuiltinParams;
    auto vp = validate_plan(plan, fixtureValidationContext());
    CHECK(vp.ok());
    if (!vp.ok()) INFO("validate_plan: " << vp.error());
    auto vc = validate_config(europaCfg.value(), fullOpts, fixtureValidationContext());
    CHECK(vc.ok());
    if (!vc.ok()) INFO("validate_config: " << vc.error());
    auto vm = validate_merged(m, fixtureValidationContext());
    CHECK(vm.ok());
    if (!vm.ok()) INFO("validate_merged: " << vm.error());

    // Hash differs from base; repeated compile deterministic.
    auto base = compileMapFile(fixturePath("base_noise_stack.yaml"), 0xBEEF);
    REQUIRE(base.ok());
    CHECK(plan.yaml_hash != base.value().yaml_hash);
    auto again = compileMapFile(fixturePath("europa_noise_stack.yaml"), 0xBEEF, opts);
    REQUIRE(again.ok());
    CHECK(again.value().yaml_hash == plan.yaml_hash);

    // Evaluator smoke: finite/deterministic, runtime contribution nonzero.
    const CurlParams cp = curlParamsFromMerged(m);
    FakeSeedContext seedCtx;
    FakeSpatialMasks masks;
    masks.boundary = 0.0;
    FakeOrientation orient;
    EvaluatorOptions eo;
    ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = registryFind("curl");
    rw.params = &cp;
    rw.amplitude = cp.amplitude;
    eo.resolved_warps = {rw};
    eo.seed_ctx = &seedCtx;
    eo.masks = &masks;
    eo.orientation = &orient;
    auto created = NoiseStackEvaluator::create(std::move(compiled).value(), eo);
    REQUIRE(created.ok());
    if (created.ok()) {
        const NoiseStackEvaluator& ev = created.value();
        CHECK(ev.layer_count() == 4);
        int runtime_nonzero = 0;
        const double lons[] = {0.2, 1.1, 2.7, 4.9};
        const double lats[] = {-0.6, 0.1, 1.0};
        for (double lon : lons) {
            for (double lat : lats) {
                const CylCoord p{lon, lat, 0.0};
                const float bake = ev.evaluate_bake(p);
                const float rt = ev.evaluate_runtime(p);
                const float full = ev.evaluate_full_stack(p);
                CHECK(std::isfinite(bake));
                CHECK(std::isfinite(rt));
                CHECK(std::isfinite(full));
                CHECK(bake == ev.evaluate_bake(p));
                CHECK(rt == ev.evaluate_runtime(p));
                CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                               static_cast<double>(full), 1e-5));
                if (std::fabs(static_cast<double>(rt)) > 1e-6) ++runtime_nonzero;
            }
        }
        CHECK(runtime_nonzero > 0);
        CHECK(orient.last_source == "from_plates");
    }
}

TEST_CASE("e2e files: default relative resolver in a temp dir (child extends base)") {
    TempDir dir("resolve");
    dir.write("base.yaml",
              "version: 2\n"
              "map_id: tmp_base\n"
              "noise_types:\n"
              "  base_detail:\n"
              "    plugin: perlin\n"
              "    params: { frequency: 0.1, octaves: 3, lacunarity: 2.0, gain: 0.5 }\n"
              "layers:\n"
              "  - id: base_layer\n"
              "    type: base_detail\n"
              "    stage: bake\n"
              "    apply: { mode: set }\n");
    dir.write("child.yaml",
              "extends: base.yaml\n"
              "map_id: tmp_child\n"
              "override_noise_stack:\n"
              "  layers:\n"
              "    - id: child_detail\n"
              "      type: base_detail\n"
              "      stage: runtime\n"
              "      apply: { mode: add, weight: 0.2 }\n");
    auto compiled = compileMapFile(dir.path / "child.yaml", 7);
    REQUIRE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        return;
    }
    const CompiledPlan& plan = compiled.value();
    CHECK(plan.map_id == "tmp_child");
    CHECK(plan.generator_seed == 7);
    REQUIRE(plan.layers.size() == 2);
    CHECK(plan.layers[0].id == "base_layer");
    CHECK(plan.layers[0].stage == Stage::Bake);
    CHECK(plan.layers[1].id == "child_detail");
    CHECK(plan.layers[1].stage == Stage::Runtime);
    CHECK(approxEq(plan.layers[1].apply.weight, 0.2));
    REQUIRE(plan.layers[1].params.has_value());
    const auto* pp = dynamic_cast<const PerlinParams*>(plan.layers[1].params->get());
    REQUIRE(pp != nullptr);
    CHECK(approxEq(pp->frequency, 0.1));  // inherited type params through the adapter
    CHECK(plan.layers[1].plugin->id() == "perlin");
    // Deterministic.
    auto again = compileMapFile(dir.path / "child.yaml", 7);
    REQUIRE(again.ok());
    CHECK(again.value().yaml_hash == plan.yaml_hash);
    auto vp = validate_plan(plan, fixtureValidationContext());
    CHECK(vp.ok());

    // A child in a subdirectory resolves a relative parent path.
    dir.write("sub/nested.yaml",
              "extends: ../base.yaml\n"
              "map_id: tmp_nested\n"
              "override_noise_stack:\n"
              "  post:\n"
              "    - { op: clamp, min: -1, max: 1 }\n");
    auto nested = compileMapFile(dir.path / "sub" / "nested.yaml", 9);
    REQUIRE(nested.ok());
    if (!nested.ok()) INFO("nested compile error: " << nested.error());
    if (nested.ok()) {
        CHECK(nested.value().map_id == "tmp_nested");
        CHECK(nested.value().layers.size() == 1);
        REQUIRE(nested.value().post.size() == 1);
        CHECK(nested.value().post[0].op == "clamp");
    }
}

TEST_CASE("e2e files: default resolver cycle and missing parent failures") {
    TempDir dir("cycle");
    dir.write("a.yaml", "extends: b.yaml\nmap_id: a\n");
    dir.write("b.yaml", "extends: a.yaml\nmap_id: b\n");
    auto cyc = compileMapFile(dir.path / "a.yaml", 1);
    CHECK_FALSE(cyc.ok());
    if (!cyc.ok()) {
        INFO("cycle error: " << cyc.error());
        CHECK(contains(cyc.error(), "cycle"));
    }
    dir.write("self.yaml", "extends: self.yaml\nmap_id: self\n");
    auto self = compileMapFile(dir.path / "self.yaml", 1);
    CHECK_FALSE(self.ok());
    if (!self.ok()) CHECK(contains(self.error(), "cycle"));

    dir.write("missing.yaml", "extends: nope.yaml\nmap_id: missing\n");
    auto miss = compileMapFile(dir.path / "missing.yaml", 1);
    CHECK_FALSE(miss.ok());
    if (!miss.ok()) {
        CHECK(contains(miss.error(), "failed to resolve extends"));
        CHECK(contains(miss.error(), "cannot open file"));
        CHECK(contains(miss.error(), "nope.yaml"));
    }
    // A caller-provided resolver takes precedence over the default resolver.
    dir.write("base.yaml", "version: 2\nmap_id: custom_base\n");
    dir.write("custom.yaml", "extends: virtual.yaml\nmap_id: custom\n");
    CompileOptions custom;
    custom.extends_resolver = [](const std::string& rel) -> Result<MapConfig> {
        if (rel == "virtual.yaml") {
            MapConfig c;
            c.version = 2;
            c.map_id = "from_virtual";
            return Result<MapConfig>::success(c);
        }
        return Result<MapConfig>::failure("no such map: " + rel);
    };
    auto customRes = compileMapFile(dir.path / "custom.yaml", 1, custom);
    // No layers in either config -> compile fails with "no layers", but the
    // extends resolution itself used the custom resolver (map merges).
    CHECK_FALSE(customRes.ok());
    if (!customRes.ok()) CHECK(contains(customRes.error(), "no layers"));
}

TEST_CASE("e2e files: invalid fixtures compile fail with expected rule messages") {
    {
        auto r = compileMapFile(fixturePath("invalid/gabor_runtime.yaml"), 1);
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            INFO(r.error());
            CHECK(contains(r.error(), "only_gabor"));
            CHECK(contains(r.error(), "not allowed at stage 'runtime'"));
        }
    }
    {
        auto r = compileMapFile(fixturePath("invalid/seed_and_seed_mask.yaml"), 1);
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            INFO(r.error());
            CHECK(contains(r.error(), "both_seeds"));
            CHECK(contains(r.error(), "seed and seed_mask are mutually exclusive"));
        }
    }
    {
        auto r = compileMapFile(fixturePath("invalid/duplicate_layer_id.yaml"), 1);
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            INFO(r.error());
            CHECK(contains(r.error(), "duplicate layer id"));
            CHECK(contains(r.error(), "'dup'"));
        }
    }
    // validate_config also rejects them (W5) with rule numbers.
    {
        auto cfg = loadMapConfigFile(fixturePath("invalid/gabor_runtime.yaml"));
        REQUIRE(cfg.ok());
        auto vc = validate_config(cfg.value(), CompileOptions{}, fixtureValidationContext());
        CHECK_FALSE(vc.ok());
        if (!vc.ok()) CHECK(contains(vc.error(), "rule 8"));
    }
    {
        auto cfg = loadMapConfigFile(fixturePath("invalid/seed_and_seed_mask.yaml"));
        REQUIRE(cfg.ok());
        auto vc = validate_config(cfg.value(), CompileOptions{}, fixtureValidationContext());
        CHECK_FALSE(vc.ok());
        if (!vc.ok()) CHECK(contains(vc.error(), "rule 5"));
    }
    {
        auto cfg = loadMapConfigFile(fixturePath("invalid/duplicate_layer_id.yaml"));
        REQUIRE(cfg.ok());
        auto vc = validate_config(cfg.value(), CompileOptions{}, fixtureValidationContext());
        CHECK_FALSE(vc.ok());
        if (!vc.ok()) CHECK(contains(vc.error(), "rule 11"));
    }
}

TEST_CASE("e2e files: params_mode_replace layer replaces type params") {
    TempDir dir("params_mode");
    dir.write("map.yaml",
              "version: 2\n"
              "map_id: replace_test\n"
              "noise_types:\n"
              "  detail:\n"
              "    plugin: perlin\n"
              "    params: { frequency: 0.05, octaves: 4, lacunarity: 2.0, gain: 0.5 }\n"
              "layers:\n"
              "  - id: replaced\n"
              "    type: detail\n"
              "    params: { frequency: 0.1, octaves: 2, lacunarity: 2.0, gain: 0.5 }\n"
              "    params_mode: replace\n"
              "    apply: { mode: set }\n");
    auto compiled = compileMapFile(dir.path / "map.yaml", 5);
    REQUIRE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        return;
    }
    const CompiledPlan& plan = compiled.value();
    REQUIRE(plan.layers.size() == 1);
    REQUIRE(plan.layers[0].params.has_value());
    const auto* pp = dynamic_cast<const PerlinParams*>(plan.layers[0].params->get());
    REQUIRE(pp != nullptr);
    CHECK(approxEq(pp->frequency, 0.1));
    CHECK(pp->octaves == 2);
    CHECK(plan.layers[0].raw_params.as_map().size() == 4);
    CHECK(approxEq(plan.layers[0].raw_params.find("frequency")->as_number(), 0.1));
    CHECK(plan.layers[0].raw_params.find("octaves")->as_number() == 2.0);

    // Rule 10: params_mode_replace without explicit params fails compile.
    dir.write("bad.yaml",
              "version: 2\n"
              "map_id: bad_replace\n"
              "noise_types:\n"
              "  detail:\n"
              "    plugin: perlin\n"
              "    params: { frequency: 0.05, octaves: 4, lacunarity: 2.0, gain: 0.5 }\n"
              "layers:\n"
              "  - id: nope\n"
              "    type: detail\n"
              "    params_mode_replace: true\n"
              "    apply: { mode: set }\n");
    auto bad = compileMapFile(dir.path / "bad.yaml", 5);
    CHECK_FALSE(bad.ok());
    if (!bad.ok()) {
        CHECK(contains(bad.error(), "params_mode_replace requires explicit params"));
    }
    // Layer without params + params_mode: merge works (type params used).
    dir.write("merge.yaml",
              "version: 2\n"
              "map_id: merge_ok\n"
              "noise_types:\n"
              "  detail:\n"
              "    plugin: perlin\n"
              "    params: { frequency: 0.05, octaves: 4, lacunarity: 2.0, gain: 0.5 }\n"
              "layers:\n"
              "  - id: merged\n"
              "    type: detail\n"
              "    params_mode: merge\n"
              "    apply: { mode: set }\n");
    auto mergedOk = compileMapFile(dir.path / "merge.yaml", 5);
    REQUIRE(mergedOk.ok());
    const auto* mp = dynamic_cast<const PerlinParams*>(
        mergedOk.value().layers[0].params->get());
    REQUIRE(mp != nullptr);
    CHECK(approxEq(mp->frequency, 0.05));
    CHECK(mp->octaves == 4);
}

TEST_CASE("e2e files: builtin adapter hook can be overridden; missing file fails") {
    // Default compile uses the builtin adapter (params populated).
    auto compiled = compileMapFile(fixturePath("base_noise_stack.yaml"), 3);
    REQUIRE(compiled.ok());
    for (const auto& layer : compiled.value().layers) {
        INFO(layer.id);
        CHECK(layer.params.has_value());
    }
    // Caller hook takes precedence: a hook that returns failure makes compile
    // fail (strict, allow_params_parse_failure stays false).
    CompileOptions failing;
    failing.parse_params = [](const NoisePlugin&, const ParamValue&) -> Result<ParamsPtr> {
        return Result<ParamsPtr>::failure("custom hook refuses");
    };
    auto refused = compileMapFile(fixturePath("base_noise_stack.yaml"), 3, failing);
    CHECK_FALSE(refused.ok());
    if (!refused.ok()) CHECK(contains(refused.error(), "custom hook refuses"));
    // Missing file.
    auto missing = compileMapFile(fixturePath("does_not_exist_w17.yaml"), 3);
    CHECK_FALSE(missing.ok());
    if (!missing.ok()) CHECK(contains(missing.error(), "cannot open file"));
    // A malformed YAML file fails with line info through compileMapFile.
    TempDir dir("bad_yaml");
    dir.write("broken.yaml", "noise_stack:\n\tmap_id: x\n");
    auto broken = compileMapFile(dir.path / "broken.yaml", 1);
    CHECK_FALSE(broken.ok());
    if (!broken.ok()) {
        CHECK(contains(broken.error(), "line 2"));
        CHECK(contains(broken.error(), "tab"));
    }
    // A YAML-valid but config-invalid file reports the config path.
    dir.write("unknown_key.yaml", "noise_stack:\n  map_id: x\n  bogus: 1\n");
    auto unknownKey = compileMapFile(dir.path / "unknown_key.yaml", 1);
    CHECK_FALSE(unknownKey.ok());
    if (!unknownKey.ok()) {
        CHECK(contains(unknownKey.error(), "unknown top-level key 'bogus'"));
        CHECK(contains(unknownKey.error(), "unknown_key.yaml"));
    }
}
