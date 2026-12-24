#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/plugins/value.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// yaml-cpp is intentionally absent (C1/B1): noise_plugin.hpp forward-declares
// YAML::Node only. This test-local empty definition lets the parse hook test
// call the plugin parse_params() P0 stub (it ignores the node and returns a
// failure stating that the yaml-cpp adapter is pending).
namespace YAML {
class Node {};
} // namespace YAML

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::Result;
using core::Stage;

namespace {

// ---------------------------------------------------------------------------
// Small builders for readable AST literals.
// ---------------------------------------------------------------------------

ParamValue pmap(std::initializer_list<std::pair<std::string, ParamValue>> items) {
    ParamValue::Map m;
    for (const auto& kv : items) m.emplace(kv.first, kv.second);
    return ParamValue::map(std::move(m));
}

ParamValue pseq(std::initializer_list<ParamValue> items) {
    ParamValue::Sequence s;
    for (const auto& v : items) s.push_back(v);
    return ParamValue::sequence(std::move(s));
}

ParamValue pnum(double v) { return ParamValue::number(v); }
ParamValue pstr(std::string v) { return ParamValue::string(std::move(v)); }
ParamValue pbool(bool v) { return ParamValue::boolean(v); }

MaskSpec distanceToBoundaryMask() {
    MaskSpec m;
    m.type = "distance_to_boundary";
    m.falloff = "quadratic";
    m.params = pmap({{"target", pstr("convergent")}, {"max_distance", pnum(800.0)}});
    return m;
}

MaskSpec elevationRangeMask() {
    MaskSpec m;
    m.type = "elevation_range";
    m.params = pmap({{"min", pnum(100.0)}, {"max", pnum(2500.0)}});
    return m;
}

NoiseTypeSpec makeType(std::string name, std::string plugin, ParamValue params) {
    NoiseTypeSpec t;
    t.name = std::move(name);
    t.plugin = std::move(plugin);
    t.params = std::move(params);
    return t;
}

// §6.3 base/noise_stack.yaml example, built directly in C++.
MapConfig makeBaseConfig() {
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
    ridge_boost.apply.mask = distanceToBoundaryMask();

    NoiseLayerSpec micro_detail;
    micro_detail.id = "micro_detail";
    micro_detail.type = "micro_ridges";
    micro_detail.stage = Stage::Runtime;
    micro_detail.seed = 0x200;
    micro_detail.apply.mode = ApplyMode::Add;
    micro_detail.apply.weight = 0.15;
    micro_detail.apply.mask = elevationRangeMask();

    cfg.layers = {base_folds, ridge_boost, micro_detail};

    PostOpSpec terrace;
    terrace.op = "terrace";
    terrace.weight = 0.3;
    terrace.params = pmap({{"steps", pnum(8.0)}});
    PostOpSpec clamp;
    clamp.op = "clamp";
    clamp.weight = 1.0;
    clamp.params = pmap({{"min", pnum(0.0)}, {"max", pnum(4000.0)}});
    cfg.post = {terrace, clamp};
    return cfg;
}

// §6.4 maps/europa.yaml example, built directly in C++.
MapConfig makeEuropaConfig() {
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
    ridge.type = "europa_ice";  // stage/apply left at defaults (bake/add)
    NoiseLayerSpec new_detail;
    new_detail.id = "new_ice_detail";
    new_detail.type = "europa_ice";
    new_detail.stage = Stage::Runtime;
    new_detail.apply.mode = ApplyMode::Add;
    new_detail.apply.weight = 0.05;
    patch.layers = std::vector<NoiseLayerSpec>{ridge, new_detail};
    cfg.override_noise_stack = patch;
    return cfg;
}

NoiseStackCompiler::ExtendsResolver baseResolver(const MapConfig& base) {
    return [base](const std::string& path) -> Result<MapConfig> {
        if (path == "../base/noise_stack.yaml") return Result<MapConfig>::success(base);
        return Result<MapConfig>::failure("no such map: " + path);
    };
}

MapConfig singleLayerConfig(const std::string& type_name, const std::string& plugin,
                            Stage stage, ApplyMode mode = ApplyMode::Set) {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "single";
    cfg.noise_types = {makeType(type_name, plugin, ParamValue::map())};
    NoiseLayerSpec layer;
    layer.id = "only";
    layer.type = type_name;
    layer.stage = stage;
    layer.apply.mode = mode;
    cfg.layers = {layer};
    return cfg;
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

void expectCompileFailure(const MapConfig& cfg,
                          const NoiseStackCompiler::ExtendsResolver& resolver,
                          const std::string& needle, std::uint64_t seed = 7) {
    const auto res = NoiseStackCompiler::compile(cfg, resolver, seed);
    CHECK_FALSE(res.ok());
    if (!res.ok()) {
        INFO("error: " << res.error());
        CHECK(res.error().find(needle) != std::string::npos);
    }
}

void expectCompileFailureOptions(const MapConfig& cfg, const CompileOptions& options,
                                 const std::string& needle,
                                 std::uint64_t seed = 7) {
    const auto res = NoiseStackCompiler::compile(cfg, options, seed);
    CHECK_FALSE(res.ok());
    if (!res.ok()) {
        INFO("error: " << res.error());
        CHECK(res.error().find(needle) != std::string::npos);
    }
}

} // namespace

// ===========================================================================
// 1. ParamValue AST + canonical serialization
// ===========================================================================

TEST_CASE("ast: ParamValue types, accessors, deterministic map order") {
    const ParamValue nullv;
    CHECK(nullv.type() == ParamValue::Type::Null);
    CHECK(nullv.is_null());
    CHECK_FALSE(nullv.is_bool());
    CHECK_FALSE(nullv.contains("a"));
    CHECK(nullv.find("a") == nullptr);

    const ParamValue b = pbool(true);
    CHECK(b.is_bool());
    CHECK(b.as_bool());
    CHECK_FALSE(pbool(false).as_bool());

    const ParamValue n = pnum(2.5);
    CHECK(n.is_number());
    CHECK(n.as_number() == doctest::Approx(2.5));

    const ParamValue s = pstr("connects_land");
    CHECK(s.is_string());
    CHECK(s.as_string() == "connects_land");

    const ParamValue seq = pseq({pnum(1.0), pnum(2.0), pnum(3.0)});
    CHECK(seq.is_sequence());
    CHECK(seq.as_sequence().size() == 3);
    CHECK(seq.as_sequence()[1].as_number() == doctest::Approx(2.0));

    // Map keys are sorted regardless of insertion order.
    ParamValue::Map m1;
    m1.emplace("b", pnum(2.0));
    m1.emplace("a", pnum(1.0));
    m1.emplace("c", pstr("x"));
    const ParamValue map_a = ParamValue::map(m1);

    ParamValue::Map m2;
    m2.emplace("c", pstr("x"));
    m2.emplace("a", pnum(1.0));
    m2.emplace("b", pnum(2.0));
    const ParamValue map_b = ParamValue::map(m2);

    CHECK(map_a.is_map());
    CHECK(map_a == map_b);
    REQUIRE(map_a.as_map().size() == 3);
    CHECK(map_a.as_map().begin()->first == "a");
    CHECK(map_a.as_map().rbegin()->first == "c");

    // find / contains / operator[]
    CHECK(map_a.contains("b"));
    CHECK_FALSE(map_a.contains("zzz"));
    REQUIRE(map_a.find("b") != nullptr);
    CHECK(map_a.find("b")->as_number() == doctest::Approx(2.0));
    CHECK(map_a.find("zzz") == nullptr);

    ParamValue built;
    built["frequency"] = pnum(0.02);
    built["orientation"]["source"] = pstr("from_plates");
    CHECK(built.is_map());
    CHECK(built.find("frequency")->as_number() == doctest::Approx(0.02));
    REQUIRE(built.find("orientation") != nullptr);
    CHECK(built.find("orientation")->find("source")->as_string() == "from_plates");
}

TEST_CASE("ast: canonical ParamValue serialization format [G] param-canon/1") {
    CHECK(canonical_serialize(ParamValue::null()) == "N;");
    CHECK(canonical_serialize(pbool(true)) == "B1;");
    CHECK(canonical_serialize(pbool(false)) == "B0;");
    CHECK(canonical_serialize(pnum(0.02)) == "D0.02;");
    CHECK(canonical_serialize(pnum(2.5)) == "D2.5;");
    CHECK(canonical_serialize(pnum(800.0)) == "D800;");
    CHECK(canonical_serialize(pstr("abc")) == "S3:abc;");
    CHECK(canonical_serialize(pstr("a:b")) == "S3:a:b;");
    CHECK(canonical_serialize(pstr("")) == "S0:;");

    // -0.0 is normalized to 0 (hash stability).
    CHECK(canonical_number_text(-0.0) == "0");
    CHECK(canonical_number_text(0.0) == "0");
    CHECK(canonical_serialize(pnum(-0.0)) == canonical_serialize(pnum(0.0)));

    // Non-finite numbers have stable tags.
    CHECK(canonical_number_text(std::numeric_limits<double>::quiet_NaN()) == "nan");
    CHECK(canonical_number_text(std::numeric_limits<double>::infinity()) == "inf");
    CHECK(canonical_number_text(-std::numeric_limits<double>::infinity()) == "-inf");

    CHECK(canonical_serialize(pseq({ParamValue::null(), pnum(1.0)})) ==
          "L2:[N;D1;]");
    CHECK(canonical_serialize(pseq({})) == "L0:[]");

    ParamValue::Map m;
    m.emplace("b", pnum(2.0));
    m.emplace("a", pnum(1.0));
    CHECK(canonical_serialize(ParamValue::map(m)) == "M2{S1:a;D1;S1:b;D2;}");

    // Key insertion order independence at the ParamValue level.
    ParamValue::Map m_rev;
    m_rev.emplace("a", pnum(1.0));
    m_rev.emplace("b", pnum(2.0));
    CHECK(canonical_serialize(ParamValue::map(m_rev)) ==
          canonical_serialize(ParamValue::map(m)));

    // Nested map/sequence are prefix-free and stable.
    const ParamValue nested = pmap({{"orientation",
                                     pmap({{"source", pstr("connects_land")},
                                           {"fallback", pnum(0.0)}})},
                                    {"frequency", pnum(0.02)}});
    CHECK(canonical_serialize(nested) ==
          "M2{S9:frequency;D0.02;S11:orientation;M2{S8:fallback;D0;S6:source;"
          "S13:connects_land;}}");
}

TEST_CASE("ast: enum string helpers (§6.3/§6.5/§6.6)") {
    CHECK(stage_to_string(Stage::Bake) == "bake");
    CHECK(stage_to_string(Stage::Runtime) == "runtime");
    CHECK(parse_stage("bake") == Stage::Bake);
    CHECK(parse_stage("runtime") == Stage::Runtime);
    CHECK_FALSE(parse_stage("both").has_value());

    const ApplyMode all_modes[] = {ApplyMode::Set,   ApplyMode::Add,
                                   ApplyMode::Mul,   ApplyMode::Blend,
                                   ApplyMode::Max,   ApplyMode::Min,
                                   ApplyMode::Overlay};
    for (ApplyMode mode : all_modes) {
        const auto parsed = parse_apply_mode(apply_mode_to_string(mode));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == mode);
    }
    CHECK(parse_apply_mode("set") == ApplyMode::Set);
    CHECK(parse_apply_mode("add") == ApplyMode::Add);
    CHECK(parse_apply_mode("mul") == ApplyMode::Mul);
    CHECK(parse_apply_mode("blend") == ApplyMode::Blend);
    CHECK(parse_apply_mode("max") == ApplyMode::Max);
    CHECK(parse_apply_mode("min") == ApplyMode::Min);
    CHECK(parse_apply_mode("overlay") == ApplyMode::Overlay);
    CHECK_FALSE(parse_apply_mode("merge").has_value());

    const SeedMaskType all_seed_types[] = {
        SeedMaskType::Default, SeedMaskType::PlateId, SeedMaskType::PlateMotion,
        SeedMaskType::ChunkCoord, SeedMaskType::Field, SeedMaskType::Region};
    for (SeedMaskType t : all_seed_types) {
        const auto parsed = parse_seed_mask_type(seed_mask_type_to_string(t));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == t);
    }
    CHECK(parse_seed_mask_type("plate_id") == SeedMaskType::PlateId);
    CHECK(parse_seed_mask_type("chunk_coord") == SeedMaskType::ChunkCoord);
    CHECK_FALSE(parse_seed_mask_type("nope").has_value());
}

// ===========================================================================
// 2. Base §6.3 compile
// ===========================================================================

TEST_CASE("compiler: base §6.3 compiles with merged params, seeds, masks, post") {
    const MapConfig base = makeBaseConfig();
    const auto res = NoiseStackCompiler::compile(base, NoiseStackCompiler::ExtendsResolver{}, 7);
    REQUIRE(res.ok());
    const CompiledPlan& plan = res.value();

    CHECK(plan.map_id == "base");
    CHECK(plan.generator_seed == 7);
    REQUIRE(plan.layers.size() == 3);

    const auto& l0 = plan.layers[0];
    const auto& l1 = plan.layers[1];
    const auto& l2 = plan.layers[2];

    // ids and order preserved.
    CHECK(l0.id == "base_folds");
    CHECK(l1.id == "ridge_boost");
    CHECK(l2.id == "micro_detail");

    // stages.
    CHECK(l0.stage == Stage::Bake);
    CHECK(l1.stage == Stage::Bake);
    CHECK(l2.stage == Stage::Runtime);

    // type names and plugin pointers.
    CHECK(l0.type_name == "fold_gabor");
    CHECK(l1.type_name == "fold_gabor");
    CHECK(l2.type_name == "micro_ridges");
    REQUIRE(l0.plugin != nullptr);
    REQUIRE(l1.plugin != nullptr);
    REQUIRE(l2.plugin != nullptr);
    CHECK(l0.plugin->id() == "gabor");
    CHECK(l1.plugin->id() == "gabor");
    CHECK(l2.plugin->id() == "ridged_simplex");
    CHECK(l0.plugin == NoisePluginRegistry::instance().find("gabor"));
    CHECK(l2.plugin == NoisePluginRegistry::instance().find("ridged_simplex"));

    // P0: parsed params empty (no parse hook), raw params preserved for C1.
    CHECK_FALSE(l0.params.has_value());
    CHECK_FALSE(l1.params.has_value());
    CHECK_FALSE(l2.params.has_value());

    // base_folds raw params = type params.
    REQUIRE(l0.raw_params.find("frequency") != nullptr);
    CHECK(l0.raw_params.find("frequency")->as_number() == doctest::Approx(0.02));
    CHECK(l0.raw_params.find("anisotropy")->as_number() == doctest::Approx(2.5));
    REQUIRE(l0.raw_params.find("orientation") != nullptr);
    CHECK(l0.raw_params.find("orientation")->find("source")->as_string() == "connects_land");
    CHECK(l0.raw_params.find("orientation")->find("fallback")->as_number() ==
          doctest::Approx(0.0));

    // ridge_boost: recursive merge of layer.params over type params.
    CHECK(l1.raw_params.find("frequency")->as_number() == doctest::Approx(0.02));
    CHECK(l1.raw_params.find("anisotropy")->as_number() == doctest::Approx(3.0));
    REQUIRE(l1.raw_params.find("orientation") != nullptr);
    CHECK(l1.raw_params.find("orientation")->find("source")->as_string() == "connects_land");
    CHECK(l1.raw_params.find("orientation")->find("fallback")->as_number() ==
          doctest::Approx(0.0));

    // micro_detail raw params = type micro_ridges params.
    CHECK(l2.raw_params.find("frequency")->as_number() == doctest::Approx(0.01));
    CHECK(l2.raw_params.find("octaves")->as_number() == doctest::Approx(5.0));
    CHECK(l2.raw_params.find("lacunarity")->as_number() == doctest::Approx(2.0));
    CHECK(l2.raw_params.find("gain")->as_number() == doctest::Approx(0.5));

    // Seeds §6.5: base_folds = Mask(plate_id xor 0xCAFE), others constant.
    CHECK(l0.seed_source.kind == SeedSourceKind::Mask);
    CHECK(l0.seed_source.mask.type == SeedMaskType::PlateId);
    CHECK(l0.seed_source.mask.op == "xor");
    CHECK(l0.seed_source.mask.salt == 0xCAFE);

    CHECK(l1.seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(l1.seed_source.constant == 0x100);
    CHECK(l2.seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(l2.seed_source.constant == 0x200);

    // Apply specs.
    CHECK(l0.apply.mode == ApplyMode::Set);
    CHECK(l0.apply.weight == doctest::Approx(1.0));
    CHECK_FALSE(l0.apply.mask.has_value());

    CHECK(l1.apply.mode == ApplyMode::Add);
    CHECK(l1.apply.weight == doctest::Approx(0.6));
    REQUIRE(l1.apply.mask.has_value());
    CHECK(l1.apply.mask->type == "distance_to_boundary");
    CHECK(l1.apply.mask->falloff == "quadratic");
    REQUIRE(l1.apply.mask->params.find("target") != nullptr);
    CHECK(l1.apply.mask->params.find("target")->as_string() == "convergent");
    CHECK(l1.apply.mask->params.find("max_distance")->as_number() ==
          doctest::Approx(800.0));

    CHECK(l2.apply.mode == ApplyMode::Add);
    CHECK(l2.apply.weight == doctest::Approx(0.15));
    REQUIRE(l2.apply.mask.has_value());
    CHECK(l2.apply.mask->type == "elevation_range");
    CHECK(l2.apply.mask->params.find("min")->as_number() == doctest::Approx(100.0));
    CHECK(l2.apply.mask->params.find("max")->as_number() == doctest::Approx(2500.0));

    // warps.
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");

    // stack post (order preserved).
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(plan.post[0].weight == doctest::Approx(0.3));
    CHECK(plan.post[0].params.find("steps")->as_number() == doctest::Approx(8.0));
    CHECK(plan.post[1].op == "clamp");
    CHECK(plan.post[1].weight == doctest::Approx(1.0));
    CHECK(plan.post[1].params.find("min")->as_number() == doctest::Approx(0.0));
    CHECK(plan.post[1].params.find("max")->as_number() == doctest::Approx(4000.0));
}

TEST_CASE("compiler: params_mode_replace full replacement vs partial merge") {
    // Partial merge keeps type keys; replace drops them.
    MapConfig cfg = singleLayerConfig("t", "simplex", Stage::Runtime);
    cfg.noise_types[0].params = pmap({{"frequency", pnum(0.5)}, {"octaves", pnum(4.0)}});
    cfg.layers[0].params = pmap({{"frequency", pnum(0.9)}});

    auto merged_res = NoiseStackCompiler::compile(cfg, 1);
    REQUIRE(merged_res.ok());
    const auto& partial = merged_res.value().layers[0].raw_params;
    CHECK(partial.find("frequency")->as_number() == doctest::Approx(0.9));
    CHECK(partial.find("octaves")->as_number() == doctest::Approx(4.0));
    CHECK(partial.as_map().size() == 2);

    MapConfig rep = cfg;
    rep.layers[0].params_mode_replace = true;
    auto rep_res = NoiseStackCompiler::compile(rep, 1);
    REQUIRE(rep_res.ok());
    const auto& replaced = rep_res.value().layers[0].raw_params;
    CHECK(replaced.find("frequency")->as_number() == doctest::Approx(0.9));
    CHECK(replaced.find("octaves") == nullptr);
    CHECK(replaced.as_map().size() == 1);

    // Rule 10: params_mode_replace requires explicit params.
    MapConfig missing = cfg;
    missing.layers[0].params.reset();
    missing.layers[0].params_mode_replace = true;
    expectCompileFailure(missing, NoiseStackCompiler::ExtendsResolver{},
                         "params_mode_replace requires explicit params");

    MapConfig null_params = cfg;
    null_params.layers[0].params = ParamValue::null();
    null_params.layers[0].params_mode_replace = true;
    expectCompileFailure(null_params, NoiseStackCompiler::ExtendsResolver{},
                         "params_mode_replace requires explicit params");
}

// ===========================================================================
// 3. §6.4 extends: merge order, override, replace, stack-by-id
// ===========================================================================

TEST_CASE("merge: europa extends base — noise_types/override/replace/stack-by-id") {
    const MapConfig base = makeBaseConfig();
    const MapConfig europa = makeEuropaConfig();
    const auto resolved = NoiseStackCompiler::merge(europa, baseResolver(base));
    REQUIRE(resolved.ok());
    const MapConfig& m = resolved.value();

    // Identity and cleared operations.
    CHECK(m.map_id == "europa");
    CHECK(m.version == 2);
    CHECK_FALSE(m.extends.has_value());
    CHECK(m.override_noise_types.empty());
    CHECK(m.replace_noise_types.empty());
    CHECK_FALSE(m.override_noise_stack.has_value());
    CHECK_FALSE(m.replace_noise_stack.has_value());

    // Types after merge: base 3 + europa_ice = 4, sorted by name.
    REQUIRE(m.noise_types.size() == 4);
    CHECK(m.noise_types[0].name == "curl_warp");
    CHECK(m.noise_types[1].name == "europa_ice");
    CHECK(m.noise_types[2].name == "fold_gabor");
    CHECK(m.noise_types[3].name == "micro_ridges");

    // override_noise_types: recursive merge keeps anisotropy + orientation.
    const NoiseTypeSpec* fold = findType(m, "fold_gabor");
    REQUIRE(fold != nullptr);
    CHECK(fold->plugin == "gabor");
    CHECK(fold->params.find("frequency")->as_number() == doctest::Approx(0.04));
    CHECK(fold->params.find("anisotropy")->as_number() == doctest::Approx(2.5));
    REQUIRE(fold->params.find("orientation") != nullptr);
    CHECK(fold->params.find("orientation")->find("source")->as_string() == "connects_land");
    CHECK(fold->params.find("orientation")->find("fallback")->as_number() ==
          doctest::Approx(0.0));

    // replace_noise_types: full replacement of micro_ridges.
    const NoiseTypeSpec* micro = findType(m, "micro_ridges");
    REQUIRE(micro != nullptr);
    CHECK(micro->plugin == "ridged_simplex");
    REQUIRE(micro->params.as_map().size() == 4);
    CHECK(micro->params.find("frequency")->as_number() == doctest::Approx(0.02));
    CHECK(micro->params.find("octaves")->as_number() == doctest::Approx(7.0));
    CHECK(micro->params.find("lacunarity")->as_number() == doctest::Approx(2.0));
    CHECK(micro->params.find("gain")->as_number() == doctest::Approx(0.5));

    // noise_types addition.
    const NoiseTypeSpec* ice = findType(m, "europa_ice");
    REQUIRE(ice != nullptr);
    CHECK(ice->plugin == "gabor");
    CHECK(ice->params.find("frequency")->as_number() == doctest::Approx(0.06));
    CHECK(ice->params.find("anisotropy")->as_number() == doctest::Approx(4.0));
    CHECK(ice->params.find("orientation")->find("source")->as_string() == "from_plates");

    // curl_warp untouched.
    const NoiseTypeSpec* curl = findType(m, "curl_warp");
    REQUIRE(curl != nullptr);
    CHECK(curl->plugin == "curl");
    CHECK(curl->params.find("amplitude")->as_number() == doctest::Approx(50.0));

    // override_noise_stack.layers: replace by id in place, new appended.
    REQUIRE(m.layers.size() == 4);
    CHECK(m.layers[0].id == "base_folds");
    CHECK(m.layers[1].id == "ridge_boost");
    CHECK(m.layers[2].id == "micro_detail");
    CHECK(m.layers[3].id == "new_ice_detail");

    const NoiseLayerSpec* ridge = findLayerSpec(m, "ridge_boost");
    REQUIRE(ridge != nullptr);
    CHECK(ridge->type == "europa_ice");
    CHECK(ridge->stage == Stage::Bake);  // default of the replacement layer
    CHECK_FALSE(ridge->seed.has_value());
    CHECK_FALSE(ridge->seed_mask.has_value());
    CHECK(ridge->apply.mode == ApplyMode::Add);
    CHECK(ridge->apply.weight == doctest::Approx(1.0));

    const NoiseLayerSpec* detail = findLayerSpec(m, "new_ice_detail");
    REQUIRE(detail != nullptr);
    CHECK(detail->type == "europa_ice");
    CHECK(detail->stage == Stage::Runtime);
    CHECK(detail->apply.mode == ApplyMode::Add);
    CHECK(detail->apply.weight == doctest::Approx(0.05));

    // Stack lists not mentioned by the override patch are retained.
    REQUIRE(m.domain_warp.size() == 1);
    CHECK(m.domain_warp[0].type == "curl_warp");
    REQUIRE(m.post.size() == 2);
    CHECK(m.post[0].op == "terrace");
    CHECK(m.post[1].op == "clamp");
}

TEST_CASE("merge: §6.4 europa layer new_ice_detail (gabor @ runtime) is rejected by rule 8") {
    // Spec finding: §6.4 uses europa_ice (plugin gabor, §6.2 BakeOnly) for
    // new_ice_detail stage: runtime; §6.2/Q7 + §6.7 rule 8 reject gabor at
    // runtime. The merge is valid; compile must fail at the stage gate.
    const MapConfig base = makeBaseConfig();
    const MapConfig europa = makeEuropaConfig();
    expectCompileFailure(europa, baseResolver(base), "not allowed at stage 'runtime'");
}

TEST_CASE("compile: europa extends base with Both plugin variant compiles") {
    const MapConfig base = makeBaseConfig();
    MapConfig europa = makeEuropaConfig();
    europa.noise_types[0].plugin = "simplex";  // Both: allowed at bake and runtime
    const auto res = NoiseStackCompiler::compile(europa, baseResolver(base), 42);
    REQUIRE(res.ok());
    const CompiledPlan& plan = res.value();

    CHECK(plan.map_id == "europa");
    CHECK(plan.generator_seed == 42);
    REQUIRE(plan.layers.size() == 4);

    // base_folds: overridden type fold_gabor (frequency 0.04) keeps rest.
    const auto& l0 = plan.layers[0];
    CHECK(l0.id == "base_folds");
    CHECK(l0.type_name == "fold_gabor");
    CHECK(l0.plugin->id() == "gabor");
    CHECK(l0.raw_params.find("frequency")->as_number() == doctest::Approx(0.04));
    CHECK(l0.raw_params.find("anisotropy")->as_number() == doctest::Approx(2.5));
    CHECK(l0.raw_params.find("orientation")->find("source")->as_string() == "connects_land");
    CHECK(l0.seed_source.kind == SeedSourceKind::Mask);
    CHECK(l0.seed_source.mask.type == SeedMaskType::PlateId);
    CHECK(l0.seed_source.mask.salt == 0xCAFE);

    // ridge_boost: replaced in place with europa_ice, defaults for omitted.
    const auto& l1 = plan.layers[1];
    CHECK(l1.id == "ridge_boost");
    CHECK(l1.type_name == "europa_ice");
    CHECK(l1.plugin->id() == "simplex");
    CHECK(l1.stage == Stage::Bake);
    CHECK(l1.raw_params.find("frequency")->as_number() == doctest::Approx(0.06));
    CHECK(l1.raw_params.find("anisotropy")->as_number() == doctest::Approx(4.0));
    CHECK(l1.raw_params.find("orientation")->find("source")->as_string() == "from_plates");
    CHECK(l1.seed_source.kind == SeedSourceKind::PassThrough);
    CHECK(l1.apply.mode == ApplyMode::Add);
    CHECK(l1.apply.weight == doctest::Approx(1.0));
    CHECK_FALSE(l1.apply.mask.has_value());

    // micro_detail: replaced type micro_ridges (frequency 0.02, octaves 7).
    const auto& l2 = plan.layers[2];
    CHECK(l2.id == "micro_detail");
    CHECK(l2.type_name == "micro_ridges");
    CHECK(l2.plugin->id() == "ridged_simplex");
    CHECK(l2.stage == Stage::Runtime);
    CHECK(l2.raw_params.find("frequency")->as_number() == doctest::Approx(0.02));
    CHECK(l2.raw_params.find("octaves")->as_number() == doctest::Approx(7.0));
    CHECK(l2.seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(l2.seed_source.constant == 0x200);

    // new_ice_detail appended at the end.
    const auto& l3 = plan.layers[3];
    CHECK(l3.id == "new_ice_detail");
    CHECK(l3.type_name == "europa_ice");
    CHECK(l3.plugin->id() == "simplex");
    CHECK(l3.stage == Stage::Runtime);
    CHECK(l3.raw_params.find("frequency")->as_number() == doctest::Approx(0.06));
    CHECK(l3.apply.mode == ApplyMode::Add);
    CHECK(l3.apply.weight == doctest::Approx(0.05));
    CHECK(l3.seed_source.kind == SeedSourceKind::PassThrough);

    // warps/post inherited from base.
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(plan.post[1].op == "clamp");
}

TEST_CASE("merge: multi-level extends chain accumulates override order") {
    MapConfig base = makeBaseConfig();

    MapConfig mid;
    mid.map_id = "mid";
    mid.extends = "base.yaml";
    NoiseTypeSpec mid_ovr;
    mid_ovr.name = "fold_gabor";
    mid_ovr.params = pmap({{"frequency", pnum(0.03)}});
    mid.override_noise_types = {mid_ovr};

    MapConfig top;
    top.map_id = "top";
    top.extends = "mid.yaml";
    NoiseTypeSpec top_ovr;
    top_ovr.name = "fold_gabor";
    top_ovr.params = pmap({{"anisotropy", pnum(4.5)}});
    top.override_noise_types = {top_ovr};

    const NoiseStackCompiler::ExtendsResolver resolver =
        [base, mid](const std::string& path) -> Result<MapConfig> {
        if (path == "base.yaml") return Result<MapConfig>::success(base);
        if (path == "mid.yaml") return Result<MapConfig>::success(mid);
        return Result<MapConfig>::failure("no such map: " + path);
    };

    const auto res = NoiseStackCompiler::compile(top, resolver, 5);
    REQUIRE(res.ok());
    const CompiledPlan& plan = res.value();
    CHECK(plan.map_id == "top");
    REQUIRE(plan.layers.size() == 3);

    // base -> mid (frequency 0.03) -> top (anisotropy 4.5), merged in order.
    const auto& base_folds = plan.layers[0];
    CHECK(base_folds.raw_params.find("frequency")->as_number() == doctest::Approx(0.03));
    CHECK(base_folds.raw_params.find("anisotropy")->as_number() == doctest::Approx(4.5));
    CHECK(base_folds.raw_params.find("orientation")->find("source")->as_string() ==
          "connects_land");

    // Layer params still override merged type params.
    const auto& ridge = plan.layers[1];
    CHECK(ridge.raw_params.find("frequency")->as_number() == doctest::Approx(0.03));
    CHECK(ridge.raw_params.find("anisotropy")->as_number() == doctest::Approx(3.0));
}

TEST_CASE("merge: override_noise_stack domain_warp/post replacement and replace_noise_stack") {
    const MapConfig base = makeBaseConfig();

    MapConfig patch_cfg;
    patch_cfg.map_id = "patched";
    patch_cfg.extends = "../base/noise_stack.yaml";
    NoiseStackPatch patch;
    DomainWarpSpec w;
    w.type = "curl_warp";
    patch.domain_warp = std::vector<DomainWarpSpec>{w, w};  // replaces 1-item base
    PostOpSpec p;
    p.op = "abs";
    p.weight = 1.0;
    patch.post = std::vector<PostOpSpec>{p};  // replaces base post
    patch_cfg.override_noise_stack = patch;

    MapConfig merged;
    {
        const auto res = NoiseStackCompiler::merge(patch_cfg, baseResolver(base));
        REQUIRE(res.ok());
        merged = res.value();
    }
    CHECK(merged.domain_warp.size() == 2);
    REQUIRE(merged.post.size() == 1);
    CHECK(merged.post[0].op == "abs");
    CHECK(merged.layers.size() == 3);  // layers untouched (patch absent)

    // replace_noise_stack.layers replaces the whole stack.
    MapConfig repl_cfg;
    repl_cfg.map_id = "replaced";
    repl_cfg.extends = "../base/noise_stack.yaml";
    NoiseStackPatch repl;
    NoiseLayerSpec only;
    only.id = "only_runtime";
    only.type = "curl_warp";  // replaced below via replace_noise_types
    only.stage = Stage::Runtime;
    only.apply.mode = ApplyMode::Set;
    repl.layers = std::vector<NoiseLayerSpec>{only};
    repl.domain_warp = std::vector<DomainWarpSpec>{};  // clear base warps
    repl_cfg.replace_noise_stack = repl;
    // The base curl_warp type is DomainWarpOnly, so this compiles only if the
    // layer plugin allows runtime; swap the type via replace_noise_types too.
    repl_cfg.replace_noise_types = {
        makeType("curl_warp", "simplex", pmap({{"frequency", pnum(0.1)}}))};

    const auto res = NoiseStackCompiler::compile(repl_cfg, baseResolver(base), 3);
    REQUIRE(res.ok());
    REQUIRE(res.value().layers.size() == 1);
    CHECK(res.value().layers[0].id == "only_runtime");
    CHECK(res.value().layers[0].plugin->id() == "simplex");
    CHECK(res.value().warps.empty());  // replace_noise_stack cleared base warps
}

// ===========================================================================
// 4. Failure modes (§6.4/§6.5/§6.7 rules)
// ===========================================================================

TEST_CASE("fail: extends cycles, missing resolver and missing file") {
    const MapConfig base = makeBaseConfig();

    // Missing resolver.
    expectCompileFailure(makeEuropaConfig(), NoiseStackCompiler::ExtendsResolver{},
                         "resolver is not configured");

    // Missing file (resolver returns failure).
    const NoiseStackCompiler::ExtendsResolver failing =
        [](const std::string& path) -> Result<MapConfig> {
        return Result<MapConfig>::failure("file not found: " + path);
    };
    expectCompileFailure(makeEuropaConfig(), failing, "failed to resolve extends");

    // Two-node cycle a -> b -> a.
    MapConfig a;
    a.map_id = "a";
    a.extends = "b.yaml";
    a.layers = base.layers;
    a.noise_types = base.noise_types;
    MapConfig b;
    b.map_id = "b";
    b.extends = "a.yaml";
    const NoiseStackCompiler::ExtendsResolver cyc =
        [a, b](const std::string& path) -> Result<MapConfig> {
        if (path == "a.yaml") return Result<MapConfig>::success(a);
        if (path == "b.yaml") return Result<MapConfig>::success(b);
        return Result<MapConfig>::failure("no such map: " + path);
    };
    expectCompileFailure(a, cyc, "extends cycle");

    // Self cycle a -> a.
    MapConfig self;
    self.map_id = "self";
    self.extends = "self.yaml";
    self.layers = base.layers;
    self.noise_types = base.noise_types;
    const NoiseStackCompiler::ExtendsResolver self_res =
        [self](const std::string& path) -> Result<MapConfig> {
        if (path == "self.yaml") return Result<MapConfig>::success(self);
        return Result<MapConfig>::failure("no such map: " + path);
    };
    expectCompileFailure(self, self_res, "extends cycle");

    // Empty extends path.
    MapConfig empty_ext;
    empty_ext.map_id = "e";
    empty_ext.extends = "";
    empty_ext.layers = base.layers;
    empty_ext.noise_types = base.noise_types;
    expectCompileFailure(empty_ext, baseResolver(base), "extends path is empty");
}

TEST_CASE("fail: layer type/plugin/id/stage validation (§6.7 rules)") {
    const NoiseStackCompiler::ExtendsResolver none{};

    // Rule 4: unknown type_name.
    {
        MapConfig cfg = makeBaseConfig();
        cfg.layers[1].type = "does_not_exist";
        expectCompileFailure(cfg, none, "unknown noise type");
    }

    // Unknown plugin.
    {
        MapConfig cfg = makeBaseConfig();
        cfg.noise_types[0].plugin = "no_such_plugin";
        expectCompileFailure(cfg, none, "unknown noise plugin 'no_such_plugin'");
    }

    // Rule 11: duplicate layer id.
    {
        MapConfig cfg = makeBaseConfig();
        cfg.layers[1].id = "base_folds";
        expectCompileFailure(cfg, none, "duplicate layer id");
    }

    // Rule 1: version must be 2.
    {
        MapConfig cfg = makeBaseConfig();
        cfg.version = 3;
        expectCompileFailure(cfg, none, "version must be 2");
    }

    // Rule 2: layers non-empty; first Set; Set only first.
    {
        MapConfig cfg;
        cfg.map_id = "no_layers";
        expectCompileFailure(cfg, none, "has no layers");
    }
    {
        MapConfig cfg = makeBaseConfig();
        cfg.layers[0].apply.mode = ApplyMode::Add;
        expectCompileFailure(cfg, none, "first layer must use apply.mode set");
    }
    {
        MapConfig cfg = makeBaseConfig();
        cfg.layers[1].apply.mode = ApplyMode::Set;
        expectCompileFailure(cfg, none, "only on the first layer");
    }

    // Rule 3: bake after runtime.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        NoiseLayerSpec bake_after;
        bake_after.id = "late_bake";
        bake_after.type = "simplex_t";
        bake_after.stage = Stage::Bake;
        bake_after.apply.mode = ApplyMode::Add;
        cfg.layers.push_back(bake_after);
        expectCompileFailure(cfg, none, "stage bake must precede all runtime layers");
    }

    // Rule 8: plugin allowed_stages.
    {
        // curl is DomainWarpOnly -> rejected as any layer.
        MapConfig cfg = singleLayerConfig("curl_warp", "curl", Stage::Bake);
        expectCompileFailure(cfg, none, "not allowed at stage");
    }
    {
        // gabor is BakeOnly -> rejected at runtime.
        MapConfig cfg = singleLayerConfig("gabor_t", "gabor", Stage::Runtime);
        expectCompileFailure(cfg, none, "not allowed at stage 'runtime'");
    }
    {
        // simplex is Both -> runtime ok.
        const MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        const auto res = NoiseStackCompiler::compile(cfg, none, 1);
        REQUIRE(res.ok());
        REQUIRE(res.value().layers.size() == 1);
        CHECK(res.value().layers[0].stage == Stage::Runtime);
        CHECK(res.value().layers[0].plugin->id() == "simplex");
        CHECK(res.value().layers[0].seed_source.kind == SeedSourceKind::PassThrough);
        CHECK(res.value().layers[0].apply.mode == ApplyMode::Set);
    }
}

TEST_CASE("fail: domain_warp capability (rule 9)") {
    const NoiseStackCompiler::ExtendsResolver none{};

    // curl warp type in domain_warp -> ok (also covered by base).
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Bake);
        cfg.noise_types.push_back(makeType("curl_warp", "curl", pmap({{"frequency", pnum(0.005)}})));
        DomainWarpSpec w;
        w.type = "curl_warp";
        cfg.domain_warp = {w};
        const auto res = NoiseStackCompiler::compile(cfg, none, 1);
        REQUIRE(res.ok());
        REQUIRE(res.value().warps.size() == 1);
        CHECK(res.value().warps[0].type == "curl_warp");
    }
    // gabor in domain_warp -> failure (contains_warp() == false).
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Bake);
        cfg.noise_types.push_back(makeType("bad_warp", "gabor", ParamValue::map()));
        DomainWarpSpec w;
        w.type = "bad_warp";
        cfg.domain_warp = {w};
        expectCompileFailure(cfg, none, "not allowed as domain warp");
    }
    // Unknown type in domain_warp -> failure.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Bake);
        DomainWarpSpec w;
        w.type = "ghost_warp";
        cfg.domain_warp = {w};
        expectCompileFailure(cfg, none, "domain_warp: unknown noise type");
    }
    // simplex in domain_warp -> failure (Both has no warp bit).
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Bake);
        DomainWarpSpec w;
        w.type = "simplex_t";
        cfg.domain_warp = {w};
        expectCompileFailure(cfg, none, "not allowed as domain warp");
    }
}

TEST_CASE("fail: seed and seed_mask constraints (§6.5, rules 5-7)") {
    const NoiseStackCompiler::ExtendsResolver none{};

    // seed XOR seed_mask.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        cfg.layers[0].seed = 0x10;
        SeedMaskSpec sm;
        sm.type = SeedMaskType::PlateId;
        cfg.layers[0].seed_mask = sm;
        expectCompileFailure(cfg, none, "seed and seed_mask are mutually exclusive");
    }

    // chunk_coord seed_mask forbidden on bake, allowed on runtime.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Bake);
        SeedMaskSpec sm;
        sm.type = SeedMaskType::ChunkCoord;
        sm.op = "xor";
        cfg.layers[0].seed_mask = sm;
        expectCompileFailure(cfg, none, "chunk_coord is forbidden on stage bake");
    }
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        SeedMaskSpec sm;
        sm.type = SeedMaskType::ChunkCoord;
        sm.op = "add";
        sm.salt = 99;
        cfg.layers[0].seed_mask = sm;
        const auto res = NoiseStackCompiler::compile(cfg, none, 1);
        REQUIRE(res.ok());
        const SeedSource& src = res.value().layers[0].seed_source;
        CHECK(src.kind == SeedSourceKind::Mask);
        CHECK(src.mask.type == SeedMaskType::ChunkCoord);
        CHECK(src.mask.op == "add");
        CHECK(src.mask.salt == 99);
    }

    // field seed_mask requires non-empty field name.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        SeedMaskSpec sm;
        sm.type = SeedMaskType::Field;
        cfg.layers[0].seed_mask = sm;
        expectCompileFailure(cfg, none, "requires a non-empty field name");
    }
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        SeedMaskSpec sm;
        sm.type = SeedMaskType::Field;
        sm.field = "moisture";
        sm.op = "mul";
        cfg.layers[0].seed_mask = sm;
        const auto res = NoiseStackCompiler::compile(cfg, none, 1);
        REQUIRE(res.ok());
        CHECK(res.value().layers[0].seed_source.kind == SeedSourceKind::Mask);
        CHECK(res.value().layers[0].seed_source.mask.type == SeedMaskType::Field);
        CHECK(res.value().layers[0].seed_source.mask.field == "moisture");
        CHECK(res.value().layers[0].seed_source.mask.op == "mul");
    }

    // Unknown seed_mask op rejected.
    {
        MapConfig cfg = singleLayerConfig("simplex_t", "simplex", Stage::Runtime);
        SeedMaskSpec sm;
        sm.type = SeedMaskType::PlateId;
        sm.op = "pow";
        cfg.layers[0].seed_mask = sm;
        expectCompileFailure(cfg, none, "seed_mask op must be xor|add|mul");
    }
}

TEST_CASE("fail: noise_types merge errors (duplicate / override unknown)") {
    const MapConfig base = makeBaseConfig();
    const NoiseStackCompiler::ExtendsResolver none{};

    // Duplicate type inside one config.
    {
        MapConfig cfg = base;
        cfg.noise_types.push_back(base.noise_types[0]);
        expectCompileFailure(cfg, none, "duplicate noise type definition: 'fold_gabor'");
    }

    // Duplicate type in child noise_types over parent.
    {
        MapConfig child;
        child.map_id = "child";
        child.extends = "../base/noise_stack.yaml";
        child.noise_types = {makeType("fold_gabor", "gabor", ParamValue::map())};
        expectCompileFailure(child, baseResolver(base),
                             "duplicate noise type definition: 'fold_gabor'");
    }

    // override_noise_types for a missing type.
    {
        MapConfig cfg = base;
        NoiseTypeSpec o;
        o.name = "ghost_type";
        o.params = pmap({{"x", pnum(1.0)}});
        cfg.override_noise_types = {o};
        expectCompileFailure(cfg, none, "override_noise_types: unknown noise type 'ghost_type'");
    }

    // replace_noise_types adds an unknown name (upsert).
    {
        MapConfig cfg = singleLayerConfig("fresh", "simplex", Stage::Bake);
        cfg.replace_noise_types = {
            makeType("fresh", "simplex", pmap({{"frequency", pnum(0.33)}}))};
        const auto res = NoiseStackCompiler::compile(cfg, none, 1);
        REQUIRE(res.ok());
        CHECK(res.value().layers[0].raw_params.find("frequency")->as_number() ==
              doctest::Approx(0.33));
    }
}

TEST_CASE("parse hook: P0 stub failure keeps params empty, raw preserved; success validates") {
    const MapConfig base = makeBaseConfig();

    // 1) Hook calls the real plugin parse_params() stub (fails without yaml-cpp).
    {
        struct State {
            int calls = 0;
            std::string last_error;
        };
        auto state = std::make_shared<State>();
        CompileOptions opt;
        opt.parse_params = [state](const NoisePlugin& plugin,
                                   const ParamValue&) -> Result<ParamsPtr> {
            YAML::Node node;
            auto parsed = plugin.parse_params(node);
            state->calls++;
            if (!parsed.ok()) state->last_error = parsed.error();
            return parsed;
        };
        const auto res = NoiseStackCompiler::compile(base, opt, 7);
        REQUIRE(res.ok());
        CHECK(state->calls == 3);
        CHECK(state->last_error.find("yaml-cpp adapter (C1/B1)") != std::string::npos);
        for (const auto& layer : res.value().layers) {
            CHECK_FALSE(layer.params.has_value());
            CHECK(layer.raw_params.is_map());
            CHECK_FALSE(layer.raw_params.as_map().empty());
        }
        // Raw params are still the merged ones.
        CHECK(res.value().layers[1].raw_params.find("anisotropy")->as_number() ==
              doctest::Approx(3.0));
    }

    // 2) Successful parse + plugin validate path.
    {
        CompileOptions opt;
        opt.parse_params = [](const NoisePlugin& plugin,
                              const ParamValue&) -> Result<ParamsPtr> {
            if (plugin.id() == "gabor") {
                auto p = std::make_unique<GaborParams>();
                p->frequency = 0.5;
                p->anisotropy = 1.0;
                return Result<ParamsPtr>::success(std::move(p));
            }
            return Result<ParamsPtr>::failure("no parser for this test plugin");
        };
        const auto res = NoiseStackCompiler::compile(base, opt, 7);
        REQUIRE(res.ok());
        REQUIRE(res.value().layers[0].params.has_value());
        const auto* gp = dynamic_cast<const GaborParams*>(res.value().layers[0].params->get());
        REQUIRE(gp != nullptr);
        CHECK(gp->frequency == doctest::Approx(0.5));
        REQUIRE(res.value().layers[1].params.has_value());
        const auto* gp2 = dynamic_cast<const GaborParams*>(res.value().layers[1].params->get());
        REQUIRE(gp2 != nullptr);
        CHECK(gp2->anisotropy == doctest::Approx(1.0));
        // Plugin without a parser in the hook keeps params empty.
        CHECK_FALSE(res.value().layers[2].params.has_value());
    }

    // 3) parse success + plugin validate failure fails compilation.
    {
        CompileOptions opt;
        opt.parse_params = [](const NoisePlugin&,
                              const ParamValue&) -> Result<ParamsPtr> {
            auto p = std::make_unique<GaborParams>();
            p->frequency = -1.0;  // invalid per GaborPlugin::validate
            return Result<ParamsPtr>::success(std::move(p));
        };
        expectCompileFailureOptions(base, opt, "validate failed");
    }
}

// ===========================================================================
// 5. yaml_hash: determinism, sensitivity, canonical format, order independence
// ===========================================================================

TEST_CASE("hash: deterministic, canonical config string, seed-independent") {
    const MapConfig base = makeBaseConfig();

    const auto r1 = NoiseStackCompiler::compile(base, 7);
    const auto r2 = NoiseStackCompiler::compile(base, 7);
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    CHECK(r1.value().yaml_hash == r2.value().yaml_hash);
    CHECK(r1.value().yaml_hash != 0);

    // Same YAML, different generator_seed: yaml_hash same, seed field differs.
    const auto r3 = NoiseStackCompiler::compile(base, 12345);
    REQUIRE(r3.ok());
    CHECK(r3.value().yaml_hash == r1.value().yaml_hash);
    CHECK(r3.value().generator_seed == 12345);
    CHECK(r1.value().generator_seed == 7);

    // hash == fnv1a64(canonical merged config serialization).
    const auto merged = NoiseStackCompiler::merge(base, NoiseStackCompiler::ExtendsResolver{});
    REQUIRE(merged.ok());
    const std::string canon1 = NoiseStackCompiler::canonical_config_string(merged.value());
    const std::string canon2 = NoiseStackCompiler::canonical_config_string(merged.value());
    CHECK(canon1 == canon2);
    CHECK(NoiseStackCompiler::hash_config(merged.value()) == fnv1a64(canon1));
    CHECK(r1.value().yaml_hash == NoiseStackCompiler::hash_config(merged.value()));

    // Canonical config is a ParamValue map of 7 sorted keys with format tag.
    CHECK(canon1.rfind("M7{", 0) == 0);
    CHECK(canon1.find("S32:riftfall.noise_stack.canonical/1;") != std::string::npos);
    // Use value prefixes so nested keys (e.g. layer "post") do not match the
    // top-level key entries.
    const std::size_t p_domain = canon1.find("S11:domain_warp;L1:[");
    const std::size_t p_format = canon1.find("S6:format;S32:");
    const std::size_t p_layers = canon1.find("S6:layers;L3:[");
    const std::size_t p_mapid = canon1.find("S6:map_id;S4:base;");
    const std::size_t p_types = canon1.find("S11:noise_types;L3:[");
    const std::size_t p_post = canon1.find("S4:post;L2:[");
    const std::size_t p_version = canon1.find("S7:version;D2;");
    REQUIRE(p_domain != std::string::npos);
    REQUIRE(p_format != std::string::npos);
    REQUIRE(p_layers != std::string::npos);
    REQUIRE(p_mapid != std::string::npos);
    REQUIRE(p_types != std::string::npos);
    REQUIRE(p_post != std::string::npos);
    REQUIRE(p_version != std::string::npos);
    CHECK(p_domain < p_format);
    CHECK(p_format < p_layers);
    CHECK(p_layers < p_mapid);
    CHECK(p_mapid < p_types);
    CHECK(p_types < p_post);
    CHECK(p_post < p_version);

    // Canonical serialization is the ParamValue canonical of the canonical value.
    CHECK(canon1 == canonical_serialize(detail::canonical_config_value(merged.value())));
}

TEST_CASE("hash: any param/layer/post/warp change changes yaml_hash") {
    const MapConfig base = makeBaseConfig();
    const auto base_res = NoiseStackCompiler::compile(base, 7);
    REQUIRE(base_res.ok());
    const std::uint64_t base_hash = base_res.value().yaml_hash;

    // Type param change.
    {
        MapConfig cfg = base;
        cfg.noise_types[0].params.as_map()["frequency"] = pnum(0.0201);
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Layer params override change.
    {
        MapConfig cfg = base;
        cfg.layers[1].params = pmap({{"anisotropy", pnum(3.1)}});
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Apply weight change.
    {
        MapConfig cfg = base;
        cfg.layers[1].apply.weight = 0.61;
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Mask field change.
    {
        MapConfig cfg = base;
        cfg.layers[1].apply.mask->params.as_map()["max_distance"] = pnum(801.0);
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Layer seed change.
    {
        MapConfig cfg = base;
        cfg.layers[1].seed = 0x101;
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Seed mask salt change.
    {
        MapConfig cfg = base;
        cfg.layers[0].seed_mask->salt = 0xCAFF;
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Layer id change (weights/order same).
    {
        MapConfig cfg = base;
        cfg.layers[2].id = "micro_detail_2";
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Stack post change.
    {
        MapConfig cfg = base;
        cfg.post[0].params.as_map()["steps"] = pnum(9.0);
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Domain warp change.
    {
        MapConfig cfg = base;
        cfg.domain_warp.clear();
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Layer post addition (layer.post lives before apply in the plan).
    {
        MapConfig cfg = base;
        PostOpSpec p;
        p.op = "abs";
        p.weight = 0.5;
        cfg.layers[2].post.push_back(p);
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        REQUIRE(res.value().layers[2].post.size() == 1);
        CHECK(res.value().layers[2].post[0].op == "abs");
        CHECK(res.value().yaml_hash != base_hash);
    }
    // Unused type parameter change still changes yaml_hash (merged YAML hash).
    {
        MapConfig cfg = base;
        NoiseTypeSpec unused = makeType("unused_type", "value", pmap({{"x", pnum(1.0)}}));
        cfg.noise_types.push_back(unused);
        const auto res = NoiseStackCompiler::compile(cfg, 7);
        REQUIRE(res.ok());
        CHECK(res.value().yaml_hash != base_hash);
    }
}

TEST_CASE("hash: insertion-order and type-definition-order independence") {
    const MapConfig base = makeBaseConfig();
    const auto base_res = NoiseStackCompiler::compile(base, 7);
    REQUIRE(base_res.ok());
    const std::uint64_t base_hash = base_res.value().yaml_hash;

    // Rebuild the map params with keys inserted in the opposite order.
    MapConfig reordered = base;
    ParamValue::Map orientation;
    orientation.emplace("fallback", pnum(0.0));
    orientation.emplace("source", pstr("connects_land"));
    ParamValue::Map fold;
    fold.emplace("orientation", ParamValue::map(orientation));
    fold.emplace("anisotropy", pnum(2.5));
    fold.emplace("frequency", pnum(0.02));
    reordered.noise_types[0].params = ParamValue::map(fold);
    reordered.layers[1].params = pmap({{"anisotropy", pnum(3.0)}});
    // Mask params also inserted in reverse.
    ParamValue::Map mask_params;
    mask_params.emplace("max_distance", pnum(800.0));
    mask_params.emplace("target", pstr("convergent"));
    reordered.layers[1].apply.mask->params = ParamValue::map(mask_params);

    const auto re_res = NoiseStackCompiler::compile(reordered, 7);
    REQUIRE(re_res.ok());
    CHECK(re_res.value().yaml_hash == base_hash);

    // noise_types declaration order is irrelevant (types are a name map).
    MapConfig types_reversed = base;
    std::reverse(types_reversed.noise_types.begin(), types_reversed.noise_types.end());
    const auto tr_res = NoiseStackCompiler::compile(types_reversed, 7);
    REQUIRE(tr_res.ok());
    CHECK(tr_res.value().yaml_hash == base_hash);

    // Layer order IS semantic: swapping the two bake layers changes the hash.
    MapConfig layer_swapped = base;
    std::swap(layer_swapped.layers[0], layer_swapped.layers[1]);
    // Keep rule 2 satisfied for compilation: first layer must be Set.
    layer_swapped.layers[0].apply.mode = ApplyMode::Set;
    layer_swapped.layers[1].apply.mode = ApplyMode::Add;
    const auto ls_res = NoiseStackCompiler::compile(layer_swapped, 7);
    REQUIRE(ls_res.ok());
    CHECK(ls_res.value().yaml_hash != base_hash);
}
