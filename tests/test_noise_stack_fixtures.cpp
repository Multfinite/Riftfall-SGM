#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/noise_validator.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/plugins/value.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// End-to-end fixture suite (P0 W7): tests/fixtures/noise/*.yaml as canonical
// data + exact C++ MapConfig equivalents through the full W4/W5/W6 pipeline.
//
// There is deliberately NO YAML parser here (yaml-cpp/fkYAML are absent in the
// std-only build; the C1/B1 adapter lands later). Fixture files are checked
// only for literal string invariants (drift check) via ifstream; the semantic
// checks run on C++ configs that reproduce the fixtures line by line,
// including the recorded errata (terrace min/max; europa_detail = perlin Both).

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

namespace {

// ---------------------------------------------------------------------------
// Fixture paths/files (no YAML parsing)
// ---------------------------------------------------------------------------

namespace fs = std::filesystem;

// Directory of argv[0], captured in main() below (empty until then).
fs::path gArgv0Dir;

fs::path fixtureRoot() {
    std::vector<fs::path> candidates;
    // (a) __FILE__-relative: tests/test_noise_stack_fixtures.cpp ->
    //     tests/fixtures/noise (normal layout), plus a nested-copy fallback.
    // MSVC expands a UNC source path (\\server\share\...) in __FILE__ with a
    // single leading backslash (\server\share\...), which std::filesystem
    // treats as root-relative on the current drive. When the raw string starts
    // with exactly one backslash (a POSIX path never does), also try the
    // repaired UNC form with the restored leading backslash.
    std::vector<fs::path> fileForms;
    {
        const std::string raw = __FILE__;
        fileForms.push_back(fs::path(raw));
        if (raw.size() > 1 && raw[0] == '\\' && raw[1] != '\\') {
            fileForms.push_back(fs::path("\\" + raw));
        }
    }
    for (const auto& file : fileForms) {
        candidates.push_back(file.parent_path() / "fixtures" / "noise");
        candidates.push_back(file.parent_path().parent_path() / "tests" / "fixtures" / "noise");
    }
    // (b) walk upward from the current working directory (root launch,
    //     tests/, or a build/exe directory nested under the repo root).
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
    // (c) walk upward from the executable directory (argv[0]); also covers
    //     running the binary from a build dir via an absolute path.
    if (!gArgv0Dir.empty()) {
        fs::path dir = gArgv0Dir;
        for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
            candidates.push_back(dir / "tests" / "fixtures" / "noise");
            candidates.push_back(dir / "fixtures" / "noise");
            const fs::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c / "base_noise_stack.yaml", ec)) return c;
    }
    return candidates.front();
}

std::string readFixture(const std::string& rel) {
    const fs::path p = fixtureRoot() / rel;
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool fileExists(const std::string& rel) {
    std::error_code ec;
    return fs::exists(fixtureRoot() / rel, ec);
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

int countOccurrences(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return 0;
    int n = 0;
    std::size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

// Count lines whose first non-blank characters equal `prefix` (comment- and
// indentation-independent: comments start with '#', so they never match).
int countTrimmedPrefixLines(const std::string& text, const std::string& prefix) {
    std::istringstream in(text);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        const std::size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;
        if (line.compare(b, prefix.size(), prefix) == 0) ++n;
    }
    return n;
}

// Top-level key at column 0 (e.g. the §6.3 `noise_stack:` wrapper).
bool hasTopLevelKey(const std::string& text, const std::string& key) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(key, 0) == 0) return true;
    }
    return false;
}

// Remove YAML comments ('#' to end of line; fixture values never contain '#')
// so count/negative invariants ignore prose in comments.
std::string stripComments(const std::string& text) {
    std::istringstream in(text);
    std::ostringstream out;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        out << line << '\n';
    }
    return out.str();
}

// Literal string drift check: every listed token must appear in the text.
void expectContainsAll(const std::string& text, const std::vector<std::string>& needles) {
    for (const auto& n : needles) {
        const bool found = contains(text, n);
        INFO("expected fixture token missing: [" << n << "]");
        CHECK(found);
    }
}

// ---------------------------------------------------------------------------
// AST builders
// ---------------------------------------------------------------------------

ParamValue pmap(std::initializer_list<std::pair<std::string, ParamValue>> items) {
    ParamValue::Map m;
    for (const auto& kv : items) m.emplace(kv.first, kv.second);
    return ParamValue::map(std::move(m));
}

ParamValue pnum(double v) { return ParamValue::number(v); }
ParamValue pstr(std::string v) { return ParamValue::string(std::move(v)); }

NoiseTypeSpec makeType(std::string name, std::string plugin, ParamValue params) {
    NoiseTypeSpec t;
    t.name = std::move(name);
    t.plugin = std::move(plugin);
    t.params = std::move(params);
    return t;
}

MaskSpec makeMask(std::string type, ParamValue params = ParamValue::map(),
                  std::string falloff = "") {
    MaskSpec m;
    m.type = std::move(type);
    m.falloff = std::move(falloff);
    m.params = std::move(params);
    return m;
}

PostOpSpec makePost(std::string op, double weight, ParamValue params) {
    PostOpSpec p;
    p.op = std::move(op);
    p.weight = weight;
    p.params = std::move(params);
    return p;
}

// Exact C++ equivalent of tests/fixtures/noise/base_noise_stack.yaml
// (spec §6.3 with the recorded terrace min/max errata, Fix-R4 M1).
MapConfig baseConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "base";

    cfg.noise_types = {
        makeType("fold_gabor", "gabor",
                 pmap({{"frequency", pnum(0.02)},
                       {"anisotropy", pnum(2.5)},
                       {"orientation",
                        pmap({{"source", pstr("connects_land")},
                              {"fallback", pnum(0.0)}})}})),
        makeType("micro_ridges", "ridged_simplex",
                 pmap({{"frequency", pnum(0.01)},
                       {"octaves", pnum(5.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
        makeType("curl_warp", "curl",
                 pmap({{"frequency", pnum(0.005)}, {"amplitude", pnum(50.0)}})),
    };

    DomainWarpSpec warp;
    warp.type = "curl_warp";
    cfg.domain_warp = {warp};

    NoiseLayerSpec base_folds;
    base_folds.id = "base_folds";
    base_folds.type = "fold_gabor";
    base_folds.stage = Stage::Bake;
    SeedMaskSpec sm;
    sm.type = SeedMaskType::PlateId;
    sm.op = "xor";
    sm.salt = 0xCAFE;
    base_folds.seed_mask = sm;
    base_folds.apply.mode = ApplyMode::Set;
    base_folds.apply.weight = 1.0;

    NoiseLayerSpec ridge_boost;
    ridge_boost.id = "ridge_boost";
    ridge_boost.type = "fold_gabor";
    ridge_boost.stage = Stage::Bake;
    ridge_boost.params = pmap({{"anisotropy", pnum(3.0)}});
    ridge_boost.seed = 0x100;
    ridge_boost.apply.mode = ApplyMode::Add;
    ridge_boost.apply.weight = 0.6;
    ridge_boost.apply.mask =
        makeMask("distance_to_boundary",
                 pmap({{"target", pstr("convergent")},
                       {"max_distance", pnum(800.0)}}),
                 "quadratic");

    NoiseLayerSpec micro_detail;
    micro_detail.id = "micro_detail";
    micro_detail.type = "micro_ridges";
    micro_detail.stage = Stage::Runtime;
    micro_detail.seed = 0x200;
    micro_detail.apply.mode = ApplyMode::Add;
    micro_detail.apply.weight = 0.15;
    micro_detail.apply.mask =
        makeMask("elevation_range",
                 pmap({{"min", pnum(100.0)}, {"max", pnum(2500.0)}}));

    cfg.layers = {base_folds, ridge_boost, micro_detail};

    // terrace requires explicit height range (no [0,1] default, Fix-R4 M1).
    cfg.post = {makePost("terrace", 0.3,
                         pmap({{"steps", pnum(8.0)},
                               {"min", pnum(0.0)},
                               {"max", pnum(4000.0)}})),
                makePost("clamp", 1.0,
                         pmap({{"min", pnum(0.0)}, {"max", pnum(4000.0)}}))};
    return cfg;
}

// Exact C++ equivalent of tests/fixtures/noise/europa_noise_stack.yaml
// (spec §6.4 with the recorded errata: runtime detail uses perlin (Both)
// instead of gabor europa_ice (BakeOnly)).
MapConfig europaConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "europa";
    cfg.extends = "../base/noise_stack.yaml";

    cfg.noise_types = {
        makeType("europa_ice", "gabor",
                 pmap({{"frequency", pnum(0.06)},
                       {"anisotropy", pnum(4.0)},
                       {"orientation", pmap({{"source", pstr("from_plates")}})}})),
        makeType("europa_detail", "perlin",
                 pmap({{"frequency", pnum(0.05)},
                       {"octaves", pnum(4.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
    };

    NoiseTypeSpec fold_ovr;
    fold_ovr.name = "fold_gabor";
    fold_ovr.params = pmap({{"frequency", pnum(0.04)}});
    cfg.override_noise_types = {fold_ovr};

    cfg.replace_noise_types = {
        makeType("micro_ridges", "ridged_simplex",
                 pmap({{"frequency", pnum(0.02)},
                       {"octaves", pnum(7.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
    };

    NoiseStackPatch patch;
    NoiseLayerSpec ridge;
    ridge.id = "ridge_boost";
    ridge.type = "europa_ice";  // stage/apply defaults: bake / add weight 1.0
    NoiseLayerSpec new_detail;
    new_detail.id = "new_ice_detail";
    new_detail.type = "europa_detail";
    new_detail.stage = Stage::Runtime;
    new_detail.apply.mode = ApplyMode::Add;
    new_detail.apply.weight = 0.05;
    patch.layers = std::vector<NoiseLayerSpec>{ridge, new_detail};
    cfg.override_noise_stack = patch;
    return cfg;
}

// Original §6.4 spec example verbatim: new_ice_detail uses europa_ice
// (gabor, BakeOnly) at stage runtime -> §6.7 rule 8 violation.
MapConfig europaOriginalSpecConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "europa";
    cfg.extends = "../base/noise_stack.yaml";

    cfg.noise_types = {
        makeType("europa_ice", "gabor",
                 pmap({{"frequency", pnum(0.06)},
                       {"anisotropy", pnum(4.0)},
                       {"orientation", pmap({{"source", pstr("from_plates")}})}})),
    };

    NoiseTypeSpec fold_ovr;
    fold_ovr.name = "fold_gabor";
    fold_ovr.params = pmap({{"frequency", pnum(0.04)}});
    cfg.override_noise_types = {fold_ovr};

    cfg.replace_noise_types = {
        makeType("micro_ridges", "ridged_simplex",
                 pmap({{"frequency", pnum(0.02)},
                       {"octaves", pnum(7.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
    };

    NoiseStackPatch patch;
    NoiseLayerSpec ridge;
    ridge.id = "ridge_boost";
    ridge.type = "europa_ice";
    NoiseLayerSpec new_detail;
    new_detail.id = "new_ice_detail";
    new_detail.type = "europa_ice";  // spec example: gabor at runtime (rule 8)
    new_detail.stage = Stage::Runtime;
    new_detail.apply.mode = ApplyMode::Add;
    new_detail.apply.weight = 0.05;
    patch.layers = std::vector<NoiseLayerSpec>{ridge, new_detail};
    cfg.override_noise_stack = patch;
    return cfg;
}

// ---------------------------------------------------------------------------
// Invalid fixture C++ equivalents (one rule violation each)
// ---------------------------------------------------------------------------

// invalid/gabor_runtime.yaml — rule 8 (gabor BakeOnly at stage runtime).
MapConfig invalidGaborRuntimeConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "invalid_gabor_runtime";
    cfg.noise_types = {
        makeType("gabor_type", "gabor",
                 pmap({{"frequency", pnum(0.02)}, {"anisotropy", pnum(2.5)}})),
    };
    NoiseLayerSpec layer;
    layer.id = "only_gabor";
    layer.type = "gabor_type";
    layer.stage = Stage::Runtime;
    layer.apply.mode = ApplyMode::Set;
    cfg.layers = {layer};
    return cfg;
}

// invalid/seed_and_seed_mask.yaml — rule 5 (seed XOR seed_mask).
MapConfig invalidSeedAndSeedMaskConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "invalid_seed_and_seed_mask";
    cfg.noise_types = {
        makeType("value_type", "value",
                 pmap({{"frequency", pnum(0.01)},
                       {"octaves", pnum(3.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
    };
    NoiseLayerSpec layer;
    layer.id = "both_seeds";
    layer.type = "value_type";
    layer.stage = Stage::Bake;
    layer.seed = 0x100;
    SeedMaskSpec sm;
    sm.type = SeedMaskType::PlateId;
    sm.op = "xor";
    sm.salt = 0xCAFE;
    layer.seed_mask = sm;
    layer.apply.mode = ApplyMode::Set;
    cfg.layers = {layer};
    return cfg;
}

// invalid/duplicate_layer_id.yaml — rule 11 (unique layer ids).
MapConfig invalidDuplicateLayerIdConfig() {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "invalid_duplicate_layer_id";
    cfg.noise_types = {
        makeType("perlin_type", "perlin",
                 pmap({{"frequency", pnum(0.05)},
                       {"octaves", pnum(4.0)},
                       {"lacunarity", pnum(2.0)},
                       {"gain", pnum(0.5)}})),
    };
    NoiseLayerSpec first;
    first.id = "dup";
    first.type = "perlin_type";
    first.stage = Stage::Bake;
    first.apply.mode = ApplyMode::Set;
    NoiseLayerSpec second;
    second.id = "dup";
    second.type = "perlin_type";
    second.stage = Stage::Runtime;
    second.apply.mode = ApplyMode::Add;
    second.apply.weight = 0.1;
    cfg.layers = {first, second};
    return cfg;
}

// ---------------------------------------------------------------------------
// Resolver / parse hook / validation context (stand-ins for C1/B1)
// ---------------------------------------------------------------------------

NoiseStackCompiler::ExtendsResolver baseResolver() {
    return [](const std::string& path) -> Result<MapConfig> {
        if (path == "../base/noise_stack.yaml")
            return Result<MapConfig>::success(baseConfig());
        return Result<MapConfig>::failure("no such map: " + path);
    };
}

double rawNum(const ParamValue& raw, const char* key, double def) {
    const ParamValue* v = raw.find(key);
    return (v != nullptr && v->is_number()) ? v->as_number() : def;
}

// Test-local parse hook: ParamValue -> public plugin Params structs (same
// stand-in as W6 tests; the real YAML parse_params lands in C1/B1). Missing
// keys keep the plugin struct's own defaults.
Result<ParamsPtr> fixtureParseParams(const NoisePlugin& plugin, const ParamValue& raw) {
    const std::string_view id = plugin.id();
    if (id == "gabor") {
        auto p = std::make_unique<GaborParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->anisotropy = rawNum(raw, "anisotropy", p->anisotropy);
        if (const ParamValue* o = raw.find("orientation"); o && o->is_map()) {
            if (const ParamValue* s = o->find("source"); s && s->is_string())
                p->orientation.source = s->as_string();
            if (const ParamValue* f = o->find("fallback"); f && f->is_number())
                p->orientation.fallback = f->as_number();
        }
        p->sigma = rawNum(raw, "sigma", p->sigma);
        p->phase = rawNum(raw, "phase", p->phase);
        return Result<ParamsPtr>::success(std::move(p));
    }
    if (id == "ridged_simplex") {
        auto p = std::make_unique<RidgedSimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Result<ParamsPtr>::success(std::move(p));
    }
    if (id == "simplex") {
        auto p = std::make_unique<SimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Result<ParamsPtr>::success(std::move(p));
    }
    if (id == "perlin") {
        auto p = std::make_unique<PerlinParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Result<ParamsPtr>::success(std::move(p));
    }
    if (id == "value") {
        auto p = std::make_unique<ValueParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Result<ParamsPtr>::success(std::move(p));
    }
    if (id == "curl") {
        auto p = std::make_unique<CurlParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->amplitude = rawNum(raw, "amplitude", p->amplitude);
        return Result<ParamsPtr>::success(std::move(p));
    }
    return Result<ParamsPtr>::failure("fixture parse hook: unknown plugin '" +
                                      std::string(id) + "'");
}

CompileOptions fixtureCompileOptions() {
    CompileOptions opts;
    opts.extends_resolver = baseResolver();
    opts.parse_params = fixtureParseParams;  // strict: allow_params_parse_failure=false
    return opts;
}

CompileOptions fixtureCompileOptionsNoExtends() {
    CompileOptions opts;
    opts.parse_params = fixtureParseParams;
    return opts;
}

const NoisePlugin* registryFind(std::string_view id) {
    return NoisePluginRegistry::instance().find(id);
}

ValidationContext fixtureValidationContext() {
    ValidationContext ctx;
    ctx.require_plugin_params = true;
    ctx.field_exists = [](std::string_view field) {
        // Fake flecs field-existence predicate: only the known fake fields.
        return field == "elevation" || field == "crust";
    };
    ctx.warp_plugin = [](std::string_view type) -> const NoisePlugin* {
        if (type == "curl_warp") return registryFind("curl");
        return nullptr;
    };
    return ctx;
}

const NoiseTypeSpec* findType(const MapConfig& cfg, const std::string& name) {
    for (const auto& t : cfg.noise_types)
        if (t.name == name) return &t;
    return nullptr;
}

const NoiseLayerSpec* findLayerSpec(const MapConfig& cfg, const std::string& id) {
    for (const auto& l : cfg.layers)
        if (l.id == id) return &l;
    return nullptr;
}

bool approxEq(double a, double b, double tol = 1e-4) {
    return std::fabs(a - b) <= tol;
}

// ---------------------------------------------------------------------------
// Fake providers for W6 evaluation
// ---------------------------------------------------------------------------

struct FakeSeedContext final : MaskContext {
    std::uint64_t plate = 7;
    std::uint64_t plate_motion = 11;
    std::uint64_t chunk = 0;
    std::uint64_t field = 0;
    std::uint64_t region = 0;
    std::uint64_t plateIdAt(const CylCoord&) const override { return plate; }
    std::uint64_t plateMotionHashAt(const CylCoord&) const override {
        return plate_motion;
    }
    std::uint64_t chunkCoordHashAt(const CylCoord&) const override { return chunk; }
    std::uint64_t fieldHashAt(std::string_view, const CylCoord&) const override {
        return field;
    }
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
    double fieldValueAt(std::string_view, const CylCoord&) const override {
        return field;
    }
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

EvaluatorOptions makeWarpOptions(const CurlParams& cp, double amplitude,
                                 const MaskContext* seedCtx = nullptr,
                                 const SpatialMaskProvider* masks = nullptr,
                                 const OrientationProvider* orient = nullptr) {
    EvaluatorOptions eo;
    ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = registryFind("curl");
    rw.params = &cp;
    rw.amplitude = amplitude;
    eo.resolved_warps = {rw};
    eo.seed_ctx = seedCtx;
    eo.masks = masks;
    eo.orientation = orient;
    return eo;
}

// Parses the merged curl_warp type params through the same hook as layers.
CurlParams curParamsFromMerged(const MapConfig& merged) {
    CurlParams out;
    const NoiseTypeSpec* t = findType(merged, "curl_warp");
    if (t == nullptr) return out;
    const NoisePlugin* plugin = registryFind(t->plugin);
    if (plugin == nullptr) return out;
    auto parsed = fixtureParseParams(*plugin, t->params);
    if (parsed.ok() && parsed.value() != nullptr) {
        if (const auto* cp = dynamic_cast<const CurlParams*>(parsed.value().get()))
            out = *cp;
    }
    return out;
}

double bakeAt(const NoiseStackEvaluator& ev, double lon, double lat) {
    return static_cast<double>(ev.evaluate_bake(CylCoord{lon, lat, 0.0}));
}

double sumAbsBakeDifference(const NoiseStackEvaluator& a, const NoiseStackEvaluator& b) {
    const double lons[] = {0.2, 1.1, 2.7, 4.9};
    const double lats[] = {-0.6, 0.1, 1.0};
    double sum = 0.0;
    for (double lon : lons)
        for (double lat : lats)
            sum += std::fabs(bakeAt(a, lon, lat) - bakeAt(b, lon, lat));
    return sum;
}

}  // namespace

// ===========================================================================
// Fixture files: existence + literal invariants (no YAML parsing)
// ===========================================================================

TEST_CASE("fixtures: base_noise_stack.yaml exists and matches §6.3 + errata tokens") {
    REQUIRE(fileExists("base_noise_stack.yaml"));
    const std::string text = readFixture("base_noise_stack.yaml");
    REQUIRE_FALSE(text.empty());

    // Basic text sanity (YAML style, no tabs, newline-terminated).
    CHECK(text.find('\t') == std::string::npos);
    CHECK(text.back() == '\n');
    CHECK(contains(text, "noise_stack:"));

    expectContainsAll(text, {
        "version: 2",
        "map_id: base",
        "noise_types:",
        "fold_gabor:",
        "plugin: gabor",
        "frequency: 0.02",
        "anisotropy: 2.5",
        "orientation: { source: connects_land, fallback: 0.0 }",
        "micro_ridges:",
        "plugin: ridged_simplex",
        "frequency: 0.01",
        "octaves: 5",
        "lacunarity: 2.0",
        "gain: 0.5",
        "curl_warp:",
        "plugin: curl",
        "frequency: 0.005",
        "amplitude: 50.0",
        "domain_warp:",
        "type: curl_warp",
    });

    expectContainsAll(text, {
        "id: base_folds",
        "type: fold_gabor",
        "stage: bake",
        "seed_mask: { type: plate_id, op: xor, salt: 0xCAFE }",
        "apply: { mode: set }",
        "id: ridge_boost",
        "params: { anisotropy: 3.0 }",
        "seed: 0x100",
        "mode: add",
        "weight: 0.6",
        "type: distance_to_boundary",
        "target: convergent",
        "max_distance: 800",
        "falloff: quadratic",
        "id: micro_detail",
        "type: micro_ridges",
        "stage: runtime",
        "seed: 0x200",
        "weight: 0.15",
        "mask: { type: elevation_range, min: 100, max: 2500 }",
    });

    expectContainsAll(text, {
        "post:",
        "op: terrace",
        "steps: 8",
        "weight: 0.3",
        "min: 0",
        "max: 4000",
        "op: clamp",
    });

    // Errata: terrace min/max are present in the fixture (Fix-R4 M1).
    // Search after `post:` so the errata comment at the top of the file (which
    // quotes the bare spec line) is not matched.
    const std::size_t post_pos = text.find("post:");
    REQUIRE(post_pos != std::string::npos);
    const std::size_t terrace_pos = text.find("op: terrace", post_pos);
    REQUIRE(terrace_pos != std::string::npos);
    const std::string terrace_line = text.substr(terrace_pos, 96);
    CHECK(contains(terrace_line, "min: 0"));
    CHECK(contains(terrace_line, "max: 4000"));
    CHECK(countOccurrences(text, "max: 4000") >= 2);  // terrace + clamp
    CHECK(contains(text, "Fix-R4"));
    CHECK(contains(text, "ERRATA"));
    CHECK(contains(text, "errata"));
}

TEST_CASE("fixtures: europa_noise_stack.yaml exists and matches §6.4 + errata tokens") {
    REQUIRE(fileExists("europa_noise_stack.yaml"));
    const std::string text = readFixture("europa_noise_stack.yaml");
    REQUIRE_FALSE(text.empty());

    CHECK(text.find('\t') == std::string::npos);
    CHECK(text.back() == '\n');
    // §6.4 top-level form: no leading `noise_stack:` wrapper key.
    CHECK_FALSE(contains(text, "\nnoise_stack:"));

    expectContainsAll(text, {
        "extends: ../base/noise_stack.yaml",
        "map_id: europa",
        "europa_ice:",
        "plugin: gabor",
        "frequency: 0.06",
        "anisotropy: 4.0",
        "orientation: { source: from_plates }",
        "europa_detail:",
        "plugin: perlin",
        "frequency: 0.05",
        "octaves: 4",
        "override_noise_types:",
        "fold_gabor:",
        "params: { frequency: 0.04 }",
        "replace_noise_types:",
        "micro_ridges:",
        "frequency: 0.02",
        "octaves: 7",
        "lacunarity: 2.0",
        "gain: 0.5",
        "override_noise_stack:",
        "id: ridge_boost",
        "type: europa_ice",
        "id: new_ice_detail",
        "type: europa_detail",
        "stage: runtime",
        "apply: { mode: add, weight: 0.05 }",
    });

    // Errata: new_ice_detail uses europa_detail (perlin Both), not europa_ice.
    const std::size_t new_pos = text.find("id: new_ice_detail");
    REQUIRE(new_pos != std::string::npos);
    const std::string tail = text.substr(new_pos);
    CHECK(contains(tail, "type: europa_detail"));
    CHECK(contains(tail, "stage: runtime"));
    CHECK_FALSE(contains(tail, "europa_ice"));
    CHECK(contains(text, "Both"));
    CHECK(contains(text, "ERRATA"));
}

TEST_CASE("fixtures: invalid/*.yaml exist, one rule each, expected keys") {
    REQUIRE(fileExists("invalid/gabor_runtime.yaml"));
    REQUIRE(fileExists("invalid/seed_and_seed_mask.yaml"));
    REQUIRE(fileExists("invalid/duplicate_layer_id.yaml"));

    const std::string gabor = readFixture("invalid/gabor_runtime.yaml");
    REQUIRE_FALSE(gabor.empty());
    CHECK(gabor.find('\t') == std::string::npos);
    expectContainsAll(gabor, {
        "rule 8",
        "map_id: invalid_gabor_runtime",
        "gabor_type:",
        "plugin: gabor",
        "id: only_gabor",
        "stage: runtime",
        "mode: set",
    });

    const std::string both = readFixture("invalid/seed_and_seed_mask.yaml");
    REQUIRE_FALSE(both.empty());
    CHECK(both.find('\t') == std::string::npos);
    expectContainsAll(both, {
        "rule 5",
        "map_id: invalid_seed_and_seed_mask",
        "value_type:",
        "plugin: value",
        "id: both_seeds",
        "seed: 0x100",
        "seed_mask: { type: plate_id, op: xor, salt: 0xCAFE }",
        "stage: bake",
    });

    const std::string dup = readFixture("invalid/duplicate_layer_id.yaml");
    REQUIRE_FALSE(dup.empty());
    CHECK(dup.find('\t') == std::string::npos);
    expectContainsAll(dup, {
        "rule 11",
        "map_id: invalid_duplicate_layer_id",
        "perlin_type:",
        "plugin: perlin",
        "id: dup",
        "mode: set",
        "mode: add",
    });
    CHECK(countOccurrences(dup, "id: dup") == 2);

    // Comment-independent count invariants + key parameter tokens per
    // invalid fixture (stripComments removes '#' prose, so counts cannot be
    // satisfied by comments).
    const std::string gabor_code = stripComments(gabor);
    CHECK(countTrimmedPrefixLines(gabor_code, "- id:") == 1);
    CHECK(countTrimmedPrefixLines(gabor_code, "- id: only_gabor") == 1);
    CHECK(hasTopLevelKey(gabor_code, "noise_stack:"));
    CHECK(countTrimmedPrefixLines(gabor_code, "noise_stack:") == 1);
    CHECK(countTrimmedPrefixLines(gabor_code, "stage: runtime") == 1);
    expectContainsAll(gabor_code, {
        "version: 2",
        "params: { frequency: 0.02, anisotropy: 2.5 }",
    });

    const std::string both_code = stripComments(both);
    CHECK(countTrimmedPrefixLines(both_code, "- id:") == 1);
    CHECK(countTrimmedPrefixLines(both_code, "- id: both_seeds") == 1);
    CHECK(hasTopLevelKey(both_code, "noise_stack:"));
    CHECK(countTrimmedPrefixLines(both_code, "noise_stack:") == 1);
    expectContainsAll(both_code, {
        "version: 2",
        "params: { frequency: 0.01, octaves: 3, lacunarity: 2.0, gain: 0.5 }",
        "seed: 0x100",
        "seed_mask: { type: plate_id, op: xor, salt: 0xCAFE }",
    });

    const std::string dup_code = stripComments(dup);
    CHECK(countTrimmedPrefixLines(dup_code, "- id:") == 2);
    CHECK(countTrimmedPrefixLines(dup_code, "- id: dup") == 2);
    CHECK(hasTopLevelKey(dup_code, "noise_stack:"));
    CHECK(countTrimmedPrefixLines(dup_code, "noise_stack:") == 1);
    expectContainsAll(dup_code, {
        "version: 2",
        "params: { frequency: 0.05, octaves: 4, lacunarity: 2.0, gain: 0.5 }",
        "weight: 0.1",
        "mode: set",
        "mode: add",
    });
}

TEST_CASE("fixtures: README documents purpose, errata and C1/B1 adapter role") {
    REQUIRE(fileExists("README.md"));
    const std::string text = readFixture("README.md");
    REQUIRE_FALSE(text.empty());
    expectContainsAll(text, {
        "base_noise_stack.yaml",
        "europa_noise_stack.yaml",
        "invalid/gabor_runtime.yaml",
        "invalid/seed_and_seed_mask.yaml",
        "invalid/duplicate_layer_id.yaml",
        "terrace",
        "min",
        "max",
        "europa_detail",
        "perlin",
        "Both",
        "gabor",
        "BakeOnly",
        "rule 8",
        "rule 5",
        "rule 11",
        "yaml-cpp",
        "C1",
        "B1",
        "extends: ../base/noise_stack.yaml",
        "не парсят",
    });
}

TEST_CASE("fixtures: every builder token appears in the matching YAML (drift cross-check)") {
    const std::string base_text = readFixture("base_noise_stack.yaml");
    REQUIRE_FALSE(base_text.empty());

    const MapConfig base = baseConfig();
    for (const auto& t : base.noise_types) {
        INFO("base type " << t.name);
        CHECK(contains(base_text, t.name + ":"));
        CHECK(contains(base_text, "plugin: " + t.plugin));
    }
    for (const auto& l : base.layers) {
        INFO("base layer " << l.id);
        CHECK(contains(base_text, "id: " + l.id));
        CHECK(contains(base_text, "type: " + l.type));
    }
    for (const auto& p : base.post) {
        INFO("base post " << p.op);
        CHECK(contains(base_text, "op: " + p.op));
    }
    for (const auto& w : base.domain_warp) {
        CHECK(contains(base_text, "type: " + w.type));
    }

    const std::string europa_text = readFixture("europa_noise_stack.yaml");
    REQUIRE_FALSE(europa_text.empty());
    const MapConfig europa = europaConfig();
    for (const auto& t : europa.noise_types) {
        INFO("europa type " << t.name);
        CHECK(contains(europa_text, t.name + ":"));
        CHECK(contains(europa_text, "plugin: " + t.plugin));
    }
    for (const auto& t : europa.override_noise_types) {
        CHECK(contains(europa_text, t.name + ":"));
    }
    for (const auto& t : europa.replace_noise_types) {
        CHECK(contains(europa_text, t.name + ":"));
    }
    REQUIRE(europa.override_noise_stack.has_value());
    REQUIRE(europa.override_noise_stack->layers.has_value());
    for (const auto& l : *europa.override_noise_stack->layers) {
        INFO("europa override layer " << l.id);
        CHECK(contains(europa_text, "id: " + l.id));
        CHECK(contains(europa_text, "type: " + l.type));
    }
    REQUIRE(europa.extends.has_value());
    CHECK(contains(europa_text, "extends: " + *europa.extends));

    // --- Comment-independent count invariants (R9 P3-1/P3-2) --------------
    // Comments are stripped before counting, so prose cannot satisfy counts.
    const std::string base_code = stripComments(base_text);
    const std::string europa_code = stripComments(europa_text);

    // base has exactly 3 layers (base_folds, ridge_boost, micro_detail) and
    // the §6.3 top-level `noise_stack:` wrapper exactly once.
    CHECK(countTrimmedPrefixLines(base_code, "- id:") == 3);
    CHECK(countTrimmedPrefixLines(base_code, "- id: base_folds") == 1);
    CHECK(countTrimmedPrefixLines(base_code, "- id: ridge_boost") == 1);
    CHECK(countTrimmedPrefixLines(base_code, "- id: micro_detail") == 1);
    CHECK(hasTopLevelKey(base_code, "noise_stack:"));
    CHECK(countTrimmedPrefixLines(base_code, "noise_stack:") == 1);

    // europa override_noise_stack has exactly 2 layers and NO `noise_stack:`
    // wrapper (§6.4 top-level form).
    CHECK(countTrimmedPrefixLines(europa_code, "- id:") == 2);
    CHECK(countTrimmedPrefixLines(europa_code, "- id: ridge_boost") == 1);
    CHECK(countTrimmedPrefixLines(europa_code, "- id: new_ice_detail") == 1);
    CHECK_FALSE(hasTopLevelKey(europa_code, "noise_stack:"));
    CHECK(countTrimmedPrefixLines(europa_code, "noise_stack:") == 0);

    // Exactly one runtime layer in europa: new_ice_detail (perlin
    // europa_detail). gabor/europa_ice is only the bake override
    // ridge_boost, so no uncommented gabor line carries a runtime stage.
    CHECK(countTrimmedPrefixLines(europa_code, "plugin: gabor") == 1);
    CHECK(countTrimmedPrefixLines(europa_code, "stage: runtime") == 1);
    const std::size_t code_new_pos = europa_code.find("id: new_ice_detail");
    REQUIRE(code_new_pos != std::string::npos);
    const std::string code_new_tail = europa_code.substr(code_new_pos);
    CHECK(contains(code_new_tail, "type: europa_detail"));
    CHECK(contains(code_new_tail, "stage: runtime"));
    CHECK_FALSE(contains(code_new_tail, "europa_ice"));
    CHECK_FALSE(contains(code_new_tail, "gabor"));
    const std::size_t code_ridge_pos = europa_code.find("id: ridge_boost");
    REQUIRE(code_ridge_pos != std::string::npos);
    REQUIRE(code_ridge_pos < code_new_pos);
    const std::string code_ridge_block =
        europa_code.substr(code_ridge_pos, code_new_pos - code_ridge_pos);
    CHECK(contains(code_ridge_block, "type: europa_ice"));
    CHECK_FALSE(contains(code_ridge_block, "stage: runtime"));
    {
        bool gabor_on_runtime_line = false;
        std::istringstream in(europa_code);
        std::string line;
        while (std::getline(in, line)) {
            if (contains(line, "gabor") && contains(line, "stage: runtime")) {
                gabor_on_runtime_line = true;
            }
        }
        INFO("no uncommented gabor line may carry stage: runtime");
        CHECK_FALSE(gabor_on_runtime_line);
    }
}

// ===========================================================================
// Base fixture: compile + plan structure
// ===========================================================================

TEST_CASE("base: compile ok (strict parse hook), plan structure, seeds, masks, post, warp") {
    auto compiled = NoiseStackCompiler::compile(baseConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());
    const CompiledPlan& plan = compiled.value();

    CHECK(plan.map_id == "base");
    CHECK(plan.generator_seed == 0xBEEF);
    CHECK(plan.yaml_hash != 0);
    REQUIRE(plan.layers.size() == 3);

    // Layer order / stages / types / plugins.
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

    // Raw merged params: ridge_boost overrides anisotropy but keeps type keys.
    const ParamValue& ridge_raw = plan.layers[1].raw_params;
    REQUIRE(ridge_raw.is_map());
    const ParamValue* aniso = ridge_raw.find("anisotropy");
    REQUIRE(aniso != nullptr);
    CHECK(aniso->is_number());
    CHECK(approxEq(aniso->as_number(), 3.0));
    const ParamValue* freq = ridge_raw.find("frequency");
    REQUIRE(freq != nullptr);
    CHECK(approxEq(freq->as_number(), 0.02));
    const ParamValue* orient = ridge_raw.find("orientation");
    REQUIRE(orient != nullptr);
    REQUIRE(orient->is_map());
    const ParamValue* osrc = orient->find("source");
    REQUIRE(osrc != nullptr);
    CHECK(osrc->as_string() == "connects_land");
    const ParamValue* ofb = orient->find("fallback");
    REQUIRE(ofb != nullptr);
    CHECK(approxEq(ofb->as_number(), 0.0));

    // Parsed params populated by the strict hook.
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
    CHECK(approxEq(g0->orientation.fallback, 0.0));
    CHECK(approxEq(g1->frequency, 0.02));
    CHECK(approxEq(g1->anisotropy, 3.0));
    CHECK(g1->orientation.source == "connects_land");
    CHECK(approxEq(rs->frequency, 0.01));
    CHECK(rs->octaves == 5);
    CHECK(approxEq(rs->lacunarity, 2.0));
    CHECK(approxEq(rs->gain, 0.5));

    // Seeds (§6.5): seed_mask plate_id xor 0xCAFE; constants 0x100 / 0x200.
    CHECK(plan.layers[0].seed_source.kind == SeedSourceKind::Mask);
    CHECK(plan.layers[0].seed_source.mask.type == SeedMaskType::PlateId);
    CHECK(plan.layers[0].seed_source.mask.op == "xor");
    CHECK(plan.layers[0].seed_source.mask.salt == 0xCAFE);
    CHECK(plan.layers[1].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[1].seed_source.constant == 0x100);
    CHECK(plan.layers[2].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[2].seed_source.constant == 0x200);

    // Apply modes / weights / masks.
    CHECK(plan.layers[0].apply.mode == ApplyMode::Set);
    CHECK(approxEq(plan.layers[0].apply.weight, 1.0));
    CHECK_FALSE(plan.layers[0].apply.mask.has_value());
    CHECK(plan.layers[1].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[1].apply.weight, 0.6));
    REQUIRE(plan.layers[1].apply.mask.has_value());
    const MaskSpec& m1 = *plan.layers[1].apply.mask;
    CHECK(m1.type == "distance_to_boundary");
    CHECK(m1.falloff == "quadratic");
    REQUIRE(m1.params.is_map());
    CHECK(m1.params.find("target") != nullptr);
    CHECK(m1.params.find("target")->as_string() == "convergent");
    CHECK(m1.params.find("max_distance") != nullptr);
    CHECK(approxEq(m1.params.find("max_distance")->as_number(), 800.0));
    CHECK(plan.layers[2].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[2].apply.weight, 0.15));
    REQUIRE(plan.layers[2].apply.mask.has_value());
    const MaskSpec& m2 = *plan.layers[2].apply.mask;
    CHECK(m2.type == "elevation_range");
    CHECK(m2.falloff.empty());
    CHECK(approxEq(m2.params.find("min")->as_number(), 100.0));
    CHECK(approxEq(m2.params.find("max")->as_number(), 2500.0));

    // Post stack [terrace(min 0, max 4000, steps 8, weight 0.3), clamp(0,4000)].
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(approxEq(plan.post[0].weight, 0.3));
    CHECK(approxEq(plan.post[0].params.find("steps")->as_number(), 8.0));
    CHECK(approxEq(plan.post[0].params.find("min")->as_number(), 0.0));
    CHECK(approxEq(plan.post[0].params.find("max")->as_number(), 4000.0));
    CHECK(plan.post[1].op == "clamp");
    CHECK(approxEq(plan.post[1].weight, 1.0));
    CHECK(approxEq(plan.post[1].params.find("min")->as_number(), 0.0));
    CHECK(approxEq(plan.post[1].params.find("max")->as_number(), 4000.0));

    // Domain warp [curl_warp].
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");
}

TEST_CASE("base: merge/validate_merged/validate_config/validate_plan pass with fake ctx") {
    const MapConfig base = baseConfig();

    auto merged = NoiseStackCompiler::merge(base, fixtureCompileOptions());
    REQUIRE(merged.ok());
    CHECK(merged.value().map_id == "base");
    CHECK_FALSE(merged.value().extends.has_value());
    REQUIRE(merged.value().noise_types.size() == 3);
    // Merged type table is sorted by name: curl_warp, fold_gabor, micro_ridges.
    CHECK(merged.value().noise_types[0].name == "curl_warp");
    CHECK(merged.value().noise_types[1].name == "fold_gabor");
    CHECK(merged.value().noise_types[2].name == "micro_ridges");

    const ValidationContext ctx = fixtureValidationContext();
    auto vm = validate_merged(merged.value(), ctx);
    CHECK(vm.ok());
    if (!vm.ok()) INFO("validate_merged: " << vm.error());

    auto vc = validate_config(base, fixtureCompileOptions(), ctx);
    CHECK(vc.ok());
    if (!vc.ok()) INFO("validate_config: " << vc.error());

    auto compiled = NoiseStackCompiler::compile(base, fixtureCompileOptions(), 42);
    REQUIRE(compiled.ok());
    auto vp = validate_plan(compiled.value(), ctx);
    CHECK(vp.ok());
    if (!vp.ok()) INFO("validate_plan: " << vp.error());

    // The strict parse hook is required for validate_plan(require_plugin_params):
    // compiling WITHOUT the hook leaves params empty and must be caught.
    CompileOptions no_hook;
    auto compiled_no_hook = NoiseStackCompiler::compile(base, no_hook, 42);
    REQUIRE(compiled_no_hook.ok());
    auto vp_no_hook = validate_plan(compiled_no_hook.value(), ctx);
    CHECK_FALSE(vp_no_hook.ok());
    if (!vp_no_hook.ok()) {
        CHECK(contains(vp_no_hook.error(), "params are not parsed"));
    }
}

// ===========================================================================
// Base fixture: evaluator
// ===========================================================================

TEST_CASE("base: evaluator create/evaluate finite, deterministic, B16, post, runtime masked") {
    auto merged = NoiseStackCompiler::merge(baseConfig(), fixtureCompileOptions());
    REQUIRE(merged.ok());
    const CurlParams cp = curParamsFromMerged(merged.value());
    CHECK(approxEq(cp.frequency, 0.005));
    CHECK(approxEq(cp.amplitude, 50.0));

    auto compiled = NoiseStackCompiler::compile(baseConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());

    FakeSeedContext seedCtx;
    FakeSpatialMasks masks;
    masks.boundary = 0.0;  // quadratic falloff at d=0 => mask weight 1
    FakeOrientation orient;
    EvaluatorOptions eo = makeWarpOptions(cp, cp.amplitude, &seedCtx, &masks, &orient);

    auto created = NoiseStackEvaluator::create(std::move(compiled.value()), eo);
    REQUIRE(created.ok());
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
            // B16: bake + runtime == full up to final float rounding.
            CHECK(approxEq(static_cast<double>(bake1) + static_cast<double>(rt1),
                       static_cast<double>(full1), 1e-5));
            // §6.3 runtime layer micro_detail is masked by elevation_range
            // 100..2500 over the current stack value cur in [-1.6, 1.6] (< 100)
            // with no RBF terrain height in this synthetic fixture => masked out.
            CHECK(rt1 == 0.0f);
            CHECK(full1 == bake1);
        }
    }

    // stack.post applied once on final height (terrace 8 steps over 0..4000,
    // weight 0.3 -> lerp, then clamp 0..4000).
    // 600 -> staircase floor(0.15*8)/8*4000 = 500 -> lerp(600,500,0.3) = 570.
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(600.0f)), 570.0, 1e-3));
    // 2700 -> floor(0.675*8)=5 -> 2500 -> lerp = 2640.
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(2700.0f)), 2640.0, 1e-3));
    // -100 -> terrace(-100) = -500 -> lerp = -220 -> clamp = 0.
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(-100.0f)), 0.0, 1e-3));
    // 5000 -> terrace = 5000 -> lerp = 5000 -> clamp = 4000.
    CHECK(approxEq(static_cast<double>(ev.apply_stack_post(5000.0f)), 4000.0, 1e-3));

    // Orientation source comes from the fixture (connects_land).
    CHECK(orient.last_source == "connects_land");
    CHECK(masks.last_target == "convergent");
}

TEST_CASE("base: evaluator seed, mask, warp amplitude and generator_seed sensitivity") {
    auto merged = NoiseStackCompiler::merge(baseConfig(), fixtureCompileOptions());
    REQUIRE(merged.ok());
    const CurlParams cp = curParamsFromMerged(merged.value());

    auto makeEval = [&](MapConfig cfg, std::uint64_t gen_seed,
                        const CurlParams& curl, double amplitude,
                        const MaskContext* seedCtx, const SpatialMaskProvider* masks) {
        auto compiled = NoiseStackCompiler::compile(cfg, fixtureCompileOptions(), gen_seed);
        REQUIRE(compiled.ok());
        EvaluatorOptions eo = makeWarpOptions(curl, amplitude, seedCtx, masks, nullptr);
        auto created = NoiseStackEvaluator::create(std::move(compiled.value()), eo);
        REQUIRE(created.ok());
        return std::move(created.value());
    };

    FakeSeedContext seed7;
    seed7.plate = 7;
    FakeSeedContext seed8;
    seed8.plate = 8;

    // Same seed/mask => identical output.
    NoiseStackEvaluator ev_same_a =
        makeEval(baseConfig(), 0xBEEF, cp, cp.amplitude, &seed7, nullptr);
    NoiseStackEvaluator ev_same_b =
        makeEval(baseConfig(), 0xBEEF, cp, cp.amplitude, &seed7, nullptr);
    CHECK(sumAbsBakeDifference(ev_same_a, ev_same_b) == 0.0);

    // plate_id seed mask: different plate => different gabor seed => output changes.
    NoiseStackEvaluator ev_plate8 =
        makeEval(baseConfig(), 0xBEEF, cp, cp.amplitude, &seed8, nullptr);
    CHECK(sumAbsBakeDifference(ev_same_a, ev_plate8) > 1e-6);

    // generator_seed changes the stack output (constant seeds XOR gen seed).
    NoiseStackEvaluator ev_gen2 =
        makeEval(baseConfig(), 2, cp, cp.amplitude, &seed7, nullptr);
    CHECK(sumAbsBakeDifference(ev_same_a, ev_gen2) > 1e-6);

    // Constant layer seed changes the Gabor seed of ridge_boost only.
    {
        MapConfig cfg = baseConfig();
        REQUIRE(cfg.layers.size() == 3);
        cfg.layers[1].seed = 0x101;  // was 0x100
        NoiseStackEvaluator ev_seed =
            makeEval(cfg, 0xBEEF, cp, cp.amplitude, &seed7, nullptr);
        CHECK(sumAbsBakeDifference(ev_same_a, ev_seed) > 1e-6);
    }

    // distance_to_boundary mask drives ridge_boost (quadratic falloff:
    // d=800=max => weight 0; d=0 => weight 1).
    FakeSpatialMasks masked_out;
    masked_out.boundary = 800.0;
    NoiseStackEvaluator ev_masked =
        makeEval(baseConfig(), 0xBEEF, cp, cp.amplitude, &seed7, &masked_out);
    CHECK(sumAbsBakeDifference(ev_same_a, ev_masked) > 1e-6);
    CHECK(masked_out.last_target == "convergent");

    // Domain warp resolved from the base curl_warp params: amplitude 0 is a
    // pure no-op; nonzero amplitude changes the sampled coordinate.
    NoiseStackEvaluator ev_nowarp =
        makeEval(baseConfig(), 0xBEEF, cp, 0.0, &seed7, nullptr);
    CHECK(sumAbsBakeDifference(ev_same_a, ev_nowarp) > 1e-6);
}

// ===========================================================================
// Europa fixture: merge + compile + validate + evaluate
// ===========================================================================

TEST_CASE("europa: merge extends base — types, overrides, replace, layers order") {
    const MapConfig europa = europaConfig();
    auto merged = NoiseStackCompiler::merge(europa, fixtureCompileOptions());
    REQUIRE(merged.ok());
    const MapConfig& m = merged.value();

    CHECK(m.version == 2);
    CHECK(m.map_id == "europa");
    CHECK_FALSE(m.extends.has_value());
    CHECK(m.override_noise_types.empty());
    CHECK(m.replace_noise_types.empty());
    CHECK_FALSE(m.override_noise_stack.has_value());

    // Types: base 3 + europa_ice + europa_detail = 5, sorted by name.
    REQUIRE(m.noise_types.size() == 5);
    CHECK(m.noise_types[0].name == "curl_warp");
    CHECK(m.noise_types[1].name == "europa_detail");
    CHECK(m.noise_types[2].name == "europa_ice");
    CHECK(m.noise_types[3].name == "fold_gabor");
    CHECK(m.noise_types[4].name == "micro_ridges");

    // fold_gabor: frequency 0.04 (override merge) + anisotropy/orientation kept.
    const NoiseTypeSpec* fold = findType(m, "fold_gabor");
    REQUIRE(fold != nullptr);
    CHECK(fold->plugin == "gabor");
    REQUIRE(fold->params.is_map());
    CHECK(approxEq(fold->params.find("frequency")->as_number(), 0.04));
    CHECK(approxEq(fold->params.find("anisotropy")->as_number(), 2.5));
    const ParamValue* orient = fold->params.find("orientation");
    REQUIRE(orient != nullptr);
    REQUIRE(orient->is_map());
    CHECK(orient->find("source")->as_string() == "connects_land");
    CHECK(approxEq(orient->find("fallback")->as_number(), 0.0));

    // micro_ridges: full replacement — octaves 7, frequency 0.02, gain 0.5.
    const NoiseTypeSpec* ridges = findType(m, "micro_ridges");
    REQUIRE(ridges != nullptr);
    CHECK(ridges->plugin == "ridged_simplex");
    CHECK(approxEq(ridges->params.find("frequency")->as_number(), 0.02));
    CHECK(approxEq(ridges->params.find("octaves")->as_number(), 7.0));
    CHECK(approxEq(ridges->params.find("lacunarity")->as_number(), 2.0));
    CHECK(approxEq(ridges->params.find("gain")->as_number(), 0.5));

    // europa_ice: gabor 0.06 / 4.0, orientation source from_plates.
    const NoiseTypeSpec* ice = findType(m, "europa_ice");
    REQUIRE(ice != nullptr);
    CHECK(ice->plugin == "gabor");
    CHECK(approxEq(ice->params.find("frequency")->as_number(), 0.06));
    CHECK(approxEq(ice->params.find("anisotropy")->as_number(), 4.0));
    const ParamValue* ice_orient = ice->params.find("orientation");
    REQUIRE(ice_orient != nullptr);
    REQUIRE(ice_orient->is_map());
    CHECK(ice_orient->find("source")->as_string() == "from_plates");

    // europa_detail: perlin (Both) 0.05 / 4 octaves (errata replacement).
    const NoiseTypeSpec* detail = findType(m, "europa_detail");
    REQUIRE(detail != nullptr);
    CHECK(detail->plugin == "perlin");
    CHECK(approxEq(detail->params.find("frequency")->as_number(), 0.05));
    CHECK(approxEq(detail->params.find("octaves")->as_number(), 4.0));
    CHECK(approxEq(detail->params.find("lacunarity")->as_number(), 2.0));
    CHECK(approxEq(detail->params.find("gain")->as_number(), 0.5));

    // curl_warp untouched by europa.
    const NoiseTypeSpec* curl = findType(m, "curl_warp");
    REQUIRE(curl != nullptr);
    CHECK(curl->plugin == "curl");
    CHECK(approxEq(curl->params.find("frequency")->as_number(), 0.005));
    CHECK(approxEq(curl->params.find("amplitude")->as_number(), 50.0));

    // Layers: base_folds, ridge_boost (replaced in place), micro_detail,
    // new_ice_detail (appended).
    REQUIRE(m.layers.size() == 4);
    CHECK(m.layers[0].id == "base_folds");
    CHECK(m.layers[1].id == "ridge_boost");
    CHECK(m.layers[2].id == "micro_detail");
    CHECK(m.layers[3].id == "new_ice_detail");
    const NoiseLayerSpec* merged_ridge = findLayerSpec(m, "ridge_boost");
    REQUIRE(merged_ridge != nullptr);
    CHECK(merged_ridge->type == "europa_ice");
    CHECK(m.layers[1].type == "europa_ice");
    CHECK(m.layers[1].stage == Stage::Bake);
    CHECK(m.layers[1].apply.mode == ApplyMode::Add);
    CHECK(approxEq(m.layers[1].apply.weight, 1.0));
    CHECK_FALSE(m.layers[1].seed.has_value());
    CHECK_FALSE(m.layers[1].seed_mask.has_value());
    CHECK(m.layers[3].type == "europa_detail");
    CHECK(m.layers[3].stage == Stage::Runtime);
    CHECK(m.layers[3].apply.mode == ApplyMode::Add);
    CHECK(approxEq(m.layers[3].apply.weight, 0.05));

    // Warp and post inherited from base.
    REQUIRE(m.domain_warp.size() == 1);
    CHECK(m.domain_warp[0].type == "curl_warp");
    REQUIRE(m.post.size() == 2);
    CHECK(m.post[0].op == "terrace");
    CHECK(m.post[1].op == "clamp");
}

TEST_CASE("europa: compile ok — rule 8 passes (perlin Both at runtime), params parsed") {
    auto compiled = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());
    const CompiledPlan& plan = compiled.value();

    CHECK(plan.map_id == "europa");
    CHECK(plan.yaml_hash != 0);
    REQUIRE(plan.layers.size() == 4);
    CHECK(plan.layers[0].id == "base_folds");
    CHECK(plan.layers[1].id == "ridge_boost");
    CHECK(plan.layers[2].id == "micro_detail");
    CHECK(plan.layers[3].id == "new_ice_detail");
    CHECK(plan.layers[0].stage == Stage::Bake);
    CHECK(plan.layers[1].stage == Stage::Bake);
    CHECK(plan.layers[2].stage == Stage::Runtime);
    CHECK(plan.layers[3].stage == Stage::Runtime);
    REQUIRE(plan.layers[0].plugin != nullptr);
    REQUIRE(plan.layers[1].plugin != nullptr);
    REQUIRE(plan.layers[2].plugin != nullptr);
    REQUIRE(plan.layers[3].plugin != nullptr);
    CHECK(plan.layers[0].plugin->id() == "gabor");
    CHECK(plan.layers[1].plugin->id() == "gabor");
    CHECK(plan.layers[2].plugin->id() == "ridged_simplex");
    CHECK(plan.layers[3].plugin->id() == "perlin");

    // Rule 8: perlin is allowed at runtime (Both).
    CHECK(plan.layers[3].plugin->allowed_stages().contains(plan.layers[3].stage));
    CHECK(plan.layers[3].plugin->allowed_stages().contains_warp() == false);
    CHECK(plan.layers[0].plugin->allowed_stages().contains(Stage::Runtime) == false);

    // Apply modes/weights/masks.
    CHECK(plan.layers[0].apply.mode == ApplyMode::Set);
    CHECK(plan.layers[1].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[1].apply.weight, 1.0));
    CHECK_FALSE(plan.layers[1].apply.mask.has_value());
    CHECK(approxEq(plan.layers[2].apply.weight, 0.15));
    REQUIRE(plan.layers[2].apply.mask.has_value());
    CHECK(plan.layers[2].apply.mask->type == "elevation_range");
    CHECK(plan.layers[3].apply.mode == ApplyMode::Add);
    CHECK(approxEq(plan.layers[3].apply.weight, 0.05));
    CHECK_FALSE(plan.layers[3].apply.mask.has_value());

    // Seeds: base_folds plate_id mask; ridge_boost/ new_ice_detail default
    // PassThrough (override replaces the whole layer); micro_detail 0x200.
    CHECK(plan.layers[0].seed_source.kind == SeedSourceKind::Mask);
    CHECK(plan.layers[0].seed_source.mask.type == SeedMaskType::PlateId);
    CHECK(plan.layers[0].seed_source.mask.salt == 0xCAFE);
    CHECK(plan.layers[1].seed_source.kind == SeedSourceKind::PassThrough);
    CHECK(plan.layers[2].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[2].seed_source.constant == 0x200);
    CHECK(plan.layers[3].seed_source.kind == SeedSourceKind::PassThrough);

    // Parsed params through the strict hook.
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
    CHECK(approxEq(g0->frequency, 0.04));            // override merge
    CHECK(approxEq(g0->anisotropy, 2.5));            // base preserved
    CHECK(g0->orientation.source == "connects_land");
    CHECK(approxEq(g1->frequency, 0.06));
    CHECK(approxEq(g1->anisotropy, 4.0));
    CHECK(g1->orientation.source == "from_plates");
    CHECK(approxEq(g1->orientation.fallback, 0.0));  // struct default
    CHECK(approxEq(rs->frequency, 0.02));
    CHECK(rs->octaves == 7);
    CHECK(approxEq(rs->lacunarity, 2.0));
    CHECK(approxEq(rs->gain, 0.5));
    CHECK(approxEq(pl->frequency, 0.05));
    CHECK(pl->octaves == 4);
    CHECK(approxEq(pl->lacunarity, 2.0));
    CHECK(approxEq(pl->gain, 0.5));

    // Warp/post inherited from base.
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(plan.post[1].op == "clamp");
}

TEST_CASE("europa: validate ok, hash differs from base, compile deterministic") {
    const ValidationContext ctx = fixtureValidationContext();

    auto merged = NoiseStackCompiler::merge(europaConfig(), fixtureCompileOptions());
    REQUIRE(merged.ok());
    auto vc = validate_config(europaConfig(), fixtureCompileOptions(), ctx);
    CHECK(vc.ok());
    if (!vc.ok()) INFO("validate_config: " << vc.error());
    auto vm = validate_merged(merged.value(), ctx);
    CHECK(vm.ok());
    if (!vm.ok()) INFO("validate_merged: " << vm.error());

    auto c1 = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    auto c2 = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(c1.ok());
    REQUIRE(c2.ok());
    auto vp = validate_plan(c1.value(), ctx);
    CHECK(vp.ok());
    if (!vp.ok()) INFO("validate_plan: " << vp.error());

    CHECK(c1.value().yaml_hash == c2.value().yaml_hash);
    CHECK(c1.value().yaml_hash != 0);
    auto merged2 = NoiseStackCompiler::merge(europaConfig(), fixtureCompileOptions());
    REQUIRE(merged2.ok());
    CHECK(NoiseStackCompiler::canonical_config_string(merged.value()) ==
          NoiseStackCompiler::canonical_config_string(merged2.value()));

    auto base_c = NoiseStackCompiler::compile(baseConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(base_c.ok());
    CHECK(c1.value().yaml_hash != base_c.value().yaml_hash);
    CHECK(c1.value().map_id == "europa");
    CHECK(base_c.value().map_id == "base");
}

TEST_CASE("europa: evaluator uses base curl_warp params, finite/deterministic, B16, runtime active") {
    auto merged = NoiseStackCompiler::merge(europaConfig(), fixtureCompileOptions());
    REQUIRE(merged.ok());
    // europa does not override curl_warp: resolved warp params are base's.
    const CurlParams cp = curParamsFromMerged(merged.value());
    CHECK(approxEq(cp.frequency, 0.005));
    CHECK(approxEq(cp.amplitude, 50.0));

    auto compiled = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());

    FakeSeedContext seedCtx;
    FakeSpatialMasks masks;
    masks.boundary = 0.0;
    FakeOrientation orient;
    EvaluatorOptions eo = makeWarpOptions(cp, cp.amplitude, &seedCtx, &masks, &orient);

    auto created = NoiseStackEvaluator::create(std::move(compiled.value()), eo);
    REQUIRE(created.ok());
    const NoiseStackEvaluator& ev = created.value();
    CHECK(ev.layer_count() == 4);
    CHECK(ev.warp_count() == 1);
    CHECK(ev.plan().map_id == "europa");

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
            // Determinism: repeat evaluation on the same point is bit-equal.
            CHECK(bake == ev.evaluate_bake(p));
            CHECK(rt == ev.evaluate_runtime(p));
            CHECK(full == ev.evaluate_full_stack(p));
            // B16: bake + runtime == full up to float rounding.
            CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                       static_cast<double>(full), 1e-5));
            // new_ice_detail (perlin, add 0.05, unmasked) is active at runtime.
            if (std::fabs(static_cast<double>(rt)) > 1e-6) ++runtime_nonzero;
            CHECK(std::isfinite(ev.apply_stack_post(full)));
        }
    }
    CHECK(runtime_nonzero > 0);

    // Orientation source for europa_ice (ridge_boost) is from_plates.
    CHECK(orient.last_source == "from_plates");
    CHECK(orient.calls > 0);

    // Different generator_seed changes the europa output.
    auto compiled2 = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 7);
    REQUIRE(compiled2.ok());
    EvaluatorOptions eo2 = makeWarpOptions(cp, cp.amplitude, &seedCtx, &masks, &orient);
    auto created2 = NoiseStackEvaluator::create(std::move(compiled2.value()), eo2);
    REQUIRE(created2.ok());
    CHECK(sumAbsBakeDifference(ev, created2.value()) > 1e-6);
}

// ---------------------------------------------------------------------------
// Europa control: isolate the new_ice_detail runtime contribution (R9 P3-3)
// ---------------------------------------------------------------------------

TEST_CASE("europa: runtime contribution is isolated to new_ice_detail (control without it)") {
    // Control = europaConfig() with new_ice_detail removed from the
    // override_noise_stack patch (same base + ridge_boost bake layers,
    // same micro_detail runtime layer that is masked out in the synthetic
    // range). So control full == bake, and europa differs from control only
    // by the new_ice_detail runtime layer.
    MapConfig control = europaConfig();
    REQUIRE(control.override_noise_stack.has_value());
    REQUIRE(control.override_noise_stack->layers.has_value());
    {
        std::vector<NoiseLayerSpec> kept;
        for (const auto& l : *control.override_noise_stack->layers) {
            if (l.id != "new_ice_detail") kept.push_back(l);
        }
        REQUIRE(kept.size() == 1u);
        CHECK(kept[0].id == "ridge_boost");
        control.override_noise_stack->layers = std::move(kept);
    }

    auto merged_control = NoiseStackCompiler::merge(control, fixtureCompileOptions());
    REQUIRE(merged_control.ok());
    REQUIRE(merged_control.value().layers.size() == 3u);
    for (const auto& l : merged_control.value().layers) {
        CHECK(l.id != "new_ice_detail");
    }

    auto merged_europa = NoiseStackCompiler::merge(europaConfig(), fixtureCompileOptions());
    REQUIRE(merged_europa.ok());
    REQUIRE(merged_europa.value().layers.size() == 4u);
    REQUIRE(merged_europa.value().layers[3].id == "new_ice_detail");

    const CurlParams cp = curParamsFromMerged(merged_europa.value());
    CHECK(approxEq(cp.frequency, 0.005));
    CHECK(approxEq(cp.amplitude, 50.0));

    FakeSeedContext seedCtx;
    FakeSpatialMasks masks;
    masks.boundary = 0.0;
    FakeOrientation orient;
    EvaluatorOptions eo = makeWarpOptions(cp, cp.amplitude, &seedCtx, &masks, &orient);

    auto ctrl_compiled = NoiseStackCompiler::compile(control, fixtureCompileOptions(), 0xBEEF);
    REQUIRE(ctrl_compiled.ok());
    auto ctrl_created = NoiseStackEvaluator::create(std::move(ctrl_compiled.value()), eo);
    REQUIRE(ctrl_created.ok());
    const NoiseStackEvaluator& ctrl = ctrl_created.value();

    auto europa_compiled = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    REQUIRE(europa_compiled.ok());
    auto europa_created = NoiseStackEvaluator::create(std::move(europa_compiled.value()), eo);
    REQUIRE(europa_created.ok());
    const NoiseStackEvaluator& ev = europa_created.value();

    CHECK(ctrl.layer_count() == 3u);
    CHECK(ctrl.warp_count() == 1u);
    CHECK(ev.layer_count() == 4u);
    CHECK(ev.warp_count() == 1u);

    int detail_nonzero = 0;
    int full_differs = 0;
    const double lons[] = {0.2, 1.1, 2.7, 4.9};
    const double lats[] = {-0.6, 0.1, 1.0};
    for (double lon : lons) {
        for (double lat : lats) {
            const CylCoord p{lon, lat, 0.0};
            const float c_bake = ctrl.evaluate_bake(p);
            const float c_rt = ctrl.evaluate_runtime(p);
            const float c_full = ctrl.evaluate_full_stack(p);

            const float e_bake = ev.evaluate_bake(p);
            const float e_rt = ev.evaluate_runtime(p);
            const float e_full = ev.evaluate_full_stack(p);

            // Control: no runtime layer in the platform range (micro_detail
            // is masked out as in the base fixture) => runtime == 0 and
            // full == bake exactly.
            CHECK(c_rt == 0.0f);
            CHECK(c_full == c_bake);

            // Same base + ridge_boost bake layers => identical bake height.
            CHECK(e_bake == c_bake);

            // B16: bake + runtime == full (up to final float rounding).
            CHECK(approxEq(static_cast<double>(e_bake) + static_cast<double>(e_rt),
                           static_cast<double>(e_full), 1e-5));
            // The runtime contribution equals full(europa) - full(control),
            // i.e. it is exactly the new_ice_detail layer.
            CHECK(approxEq(static_cast<double>(e_rt),
                           static_cast<double>(e_full) - static_cast<double>(c_full),
                           1e-5));
            if (std::fabs(static_cast<double>(e_rt)) > 1e-6) ++detail_nonzero;
            if (e_full != c_full) ++full_differs;
        }
    }
    CHECK(detail_nonzero > 0);
    CHECK(full_differs > 0);
}

// ===========================================================================
// Spec errata: original §6.4 (europa_ice = gabor at runtime) fails rule 8
// ===========================================================================

TEST_CASE("spec errata: original §6.4 europa_ice at runtime fails compile/validate (rule 8)") {
    const MapConfig original = europaOriginalSpecConfig();

    // Merge succeeds: the problem is not merging but stage capability.
    auto merged = NoiseStackCompiler::merge(original, fixtureCompileOptions());
    REQUIRE(merged.ok());
    REQUIRE(merged.value().layers.size() == 4);
    CHECK(merged.value().layers[3].id == "new_ice_detail");
    CHECK(merged.value().layers[3].type == "europa_ice");
    CHECK(merged.value().layers[3].stage == Stage::Runtime);

    // Compile fails with rule 8 diagnostic.
    auto compiled = NoiseStackCompiler::compile(original, fixtureCompileOptions(), 0xBEEF);
    CHECK_FALSE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        CHECK(contains(compiled.error(), "new_ice_detail"));
        CHECK(contains(compiled.error(), "gabor"));
        CHECK(contains(compiled.error(), "not allowed"));
        CHECK(contains(compiled.error(), "stage"));
        CHECK(contains(compiled.error(), "runtime"));
        CHECK(contains(compiled.error(), "not allowed at stage 'runtime'"));
    }

    const ValidationContext ctx = fixtureValidationContext();
    auto vm = validate_merged(merged.value(), ctx);
    CHECK_FALSE(vm.ok());
    if (!vm.ok()) {
        INFO("validate_merged error: " << vm.error());
        CHECK(contains(vm.error(), "rule 8"));
        CHECK(contains(vm.error(), "not allowed at stage 'runtime'"));
    }
    auto vc = validate_config(original, fixtureCompileOptions(), ctx);
    CHECK_FALSE(vc.ok());
    if (!vc.ok()) {
        INFO("validate_config error: " << vc.error());
        CHECK(contains(vc.error(), "rule 8"));
        CHECK(contains(vc.error(), "not allowed at stage 'runtime'"));
    }

    // Confirmation that the fixture correction (perlin Both) is justified:
    auto fixed = NoiseStackCompiler::compile(europaConfig(), fixtureCompileOptions(), 0xBEEF);
    CHECK(fixed.ok());
}

// ===========================================================================
// Invalid fixture equivalents: compile + validate fail with informative errors
// ===========================================================================

TEST_CASE("invalid/gabor_runtime: rule 8 — gabor at stage runtime rejected") {
    const MapConfig cfg = invalidGaborRuntimeConfig();
    const CompileOptions opts = fixtureCompileOptionsNoExtends();

    auto compiled = NoiseStackCompiler::compile(cfg, opts, 1);
    CHECK_FALSE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        CHECK(contains(compiled.error(), "only_gabor"));
        CHECK(contains(compiled.error(), "gabor"));
        CHECK(contains(compiled.error(), "not allowed"));
        CHECK(contains(compiled.error(), "not allowed at stage 'runtime'"));
    }

    const ValidationContext ctx = fixtureValidationContext();
    auto merged = NoiseStackCompiler::merge(cfg, opts);
    REQUIRE(merged.ok());
    auto vm = validate_merged(merged.value(), ctx);
    CHECK_FALSE(vm.ok());
    if (!vm.ok()) {
        INFO("validate_merged error: " << vm.error());
        CHECK(contains(vm.error(), "rule 8"));
        CHECK(contains(vm.error(), "not allowed at stage 'runtime'"));
    }
    auto vc = validate_config(cfg, opts, ctx);
    CHECK_FALSE(vc.ok());
    if (!vc.ok()) {
        CHECK(contains(vc.error(), "rule 8"));
        CHECK(contains(vc.error(), "not allowed at stage 'runtime'"));
    }
}

TEST_CASE("invalid/seed_and_seed_mask: rule 5 — seed and seed_mask both set rejected") {
    const MapConfig cfg = invalidSeedAndSeedMaskConfig();
    const CompileOptions opts = fixtureCompileOptionsNoExtends();

    auto compiled = NoiseStackCompiler::compile(cfg, opts, 1);
    CHECK_FALSE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        CHECK(contains(compiled.error(), "both_seeds"));
        CHECK(contains(compiled.error(), "seed and seed_mask"));
        CHECK(contains(compiled.error(), "mutually exclusive"));
    }

    const ValidationContext ctx = fixtureValidationContext();
    auto merged = NoiseStackCompiler::merge(cfg, opts);
    REQUIRE(merged.ok());
    // Merge keeps both fields on the layer spec (rule 5 is validator/compiler).
    REQUIRE(merged.value().layers.size() == 1);
    CHECK(merged.value().layers[0].seed.has_value());
    CHECK(merged.value().layers[0].seed_mask.has_value());
    auto vm = validate_merged(merged.value(), ctx);
    CHECK_FALSE(vm.ok());
    if (!vm.ok()) {
        INFO("validate_merged error: " << vm.error());
        CHECK(contains(vm.error(), "rule 5"));
        CHECK(contains(vm.error(), "seed and seed_mask are mutually exclusive"));
    }
    auto vc = validate_config(cfg, opts, ctx);
    CHECK_FALSE(vc.ok());
    if (!vc.ok()) {
        CHECK(contains(vc.error(), "rule 5"));
        CHECK(contains(vc.error(), "mutually exclusive"));
    }
}

TEST_CASE("invalid/duplicate_layer_id: rule 11 — duplicate layer id rejected") {
    const MapConfig cfg = invalidDuplicateLayerIdConfig();
    const CompileOptions opts = fixtureCompileOptionsNoExtends();

    auto compiled = NoiseStackCompiler::compile(cfg, opts, 1);
    CHECK_FALSE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compile error: " << compiled.error());
        CHECK(contains(compiled.error(), "duplicate layer id"));
        CHECK(contains(compiled.error(), "'dup'"));
    }

    const ValidationContext ctx = fixtureValidationContext();
    auto merged = NoiseStackCompiler::merge(cfg, opts);
    REQUIRE(merged.ok());
    REQUIRE(merged.value().layers.size() == 2);
    auto vm = validate_merged(merged.value(), ctx);
    CHECK_FALSE(vm.ok());
    if (!vm.ok()) {
        INFO("validate_merged error: " << vm.error());
        CHECK(contains(vm.error(), "rule 11"));
        CHECK(contains(vm.error(), "duplicate layer id: 'dup'"));
    }
    auto vc = validate_config(cfg, opts, ctx);
    CHECK_FALSE(vc.ok());
    if (!vc.ok()) {
        CHECK(contains(vc.error(), "rule 11"));
        CHECK(contains(vc.error(), "duplicate layer id: 'dup'"));
    }
}

// ===========================================================================
// Determinism + yaml_hash sensitivity
// ===========================================================================

TEST_CASE("determinism: compile twice equal; yaml_hash sensitive; generator_seed separate") {
    const CompileOptions opts = fixtureCompileOptions();

    auto b1 = NoiseStackCompiler::compile(baseConfig(), opts, 0xBEEF);
    auto b2 = NoiseStackCompiler::compile(baseConfig(), opts, 0xBEEF);
    REQUIRE(b1.ok());
    REQUIRE(b2.ok());
    CHECK(b1.value().yaml_hash == b2.value().yaml_hash);
    CHECK(b1.value().yaml_hash != 0);
    CHECK(b1.value().generator_seed == 0xBEEF);
    CHECK(b1.value().generator_seed == b2.value().generator_seed);

    // generator_seed is NOT part of yaml_hash (spec §4.3/§6.5).
    auto b_seed = NoiseStackCompiler::compile(baseConfig(), opts, 99);
    REQUIRE(b_seed.ok());
    CHECK(b_seed.value().yaml_hash == b1.value().yaml_hash);
    CHECK(b_seed.value().generator_seed == 99);
    CHECK(b_seed.value().generator_seed != b1.value().generator_seed);

    // Any param change changes yaml_hash.
    {
        MapConfig cfg = baseConfig();
        cfg.layers[1].params = pmap({{"anisotropy", pnum(3.5)}});
        auto c = NoiseStackCompiler::compile(cfg, opts, 0xBEEF);
        REQUIRE(c.ok());
        CHECK(c.value().yaml_hash != b1.value().yaml_hash);
    }
    {
        MapConfig cfg = baseConfig();
        cfg.layers[1].seed = 0x101;
        auto c = NoiseStackCompiler::compile(cfg, opts, 0xBEEF);
        REQUIRE(c.ok());
        CHECK(c.value().yaml_hash != b1.value().yaml_hash);
    }
    {
        MapConfig cfg = baseConfig();
        cfg.post[0].params = pmap({{"steps", pnum(9.0)},
                                   {"min", pnum(0.0)},
                                   {"max", pnum(4000.0)}});
        auto c = NoiseStackCompiler::compile(cfg, opts, 0xBEEF);
        REQUIRE(c.ok());
        CHECK(c.value().yaml_hash != b1.value().yaml_hash);
    }
    {
        MapConfig cfg = baseConfig();
        cfg.layers[2].apply.weight = 0.25;
        auto c = NoiseStackCompiler::compile(cfg, opts, 0xBEEF);
        REQUIRE(c.ok());
        CHECK(c.value().yaml_hash != b1.value().yaml_hash);
    }

    // Europa: repeated compile is deterministic and a detail param tweak
    // changes the hash.
    auto e1 = NoiseStackCompiler::compile(europaConfig(), opts, 0xBEEF);
    auto e2 = NoiseStackCompiler::compile(europaConfig(), opts, 0xBEEF);
    REQUIRE(e1.ok());
    REQUIRE(e2.ok());
    CHECK(e1.value().yaml_hash == e2.value().yaml_hash);
    {
        MapConfig cfg = europaConfig();
        // europa_detail is noise_types[1]; tweak its perlin frequency.
        REQUIRE(cfg.noise_types.size() == 2);
        REQUIRE(cfg.noise_types[1].name == "europa_detail");
        cfg.noise_types[1].params = pmap({{"frequency", pnum(0.051)},
                                          {"octaves", pnum(4.0)},
                                          {"lacunarity", pnum(2.0)},
                                          {"gain", pnum(0.5)}});
        auto c = NoiseStackCompiler::compile(cfg, opts, 0xBEEF);
        REQUIRE(c.ok());
        CHECK(c.value().yaml_hash != e1.value().yaml_hash);
    }
}

// Custom main (instead of DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN) so argv[0] can
// be captured before doctest consumes the arguments; fixtureRoot() uses the
// executable directory as one of its search candidates.
int main(int argc, char** argv) {
    if (argc > 0 && argv[0] != nullptr && argv[0][0] != '\0') {
        std::error_code ec;
        fs::path exe = fs::absolute(fs::path(argv[0]), ec);
        if (!ec) gArgv0Dir = exe.parent_path();
    }
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
