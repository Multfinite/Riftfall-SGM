#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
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

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// yaml-cpp is intentionally absent (C1/B1): noise_plugin.hpp forward-declares
// YAML::Node only. This test-local empty definition provides a complete type
// for fake plugin parse_params() stubs (they ignore the node).
// [G] C1/B1: stub type only — never include <yaml-cpp/yaml.h> in this TU.
namespace YAML {
class Node {};
} // namespace YAML

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

namespace {

// ---------------------------------------------------------------------------
// Builders for readable AST literals.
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

const NoisePlugin* regFind(std::string_view id) {
    return NoisePluginRegistry::instance().find(id);
}

// §6.3 base-like config with gabor (BakeOnly) at bake, curl (DomainWarpOnly)
// in domain_warp and value (Both) at runtime. This is intentionally a VALID
// configuration (unlike the §6.4 europa example, which places gabor at
// runtime; that spec inconsistency is covered in test_noise_stack_compiler).
MapConfig validConfig() {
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
        makeType("soft_detail", "value",
                 pmap({{"frequency", pnum(0.01)},
                       {"octaves", pnum(3.0)},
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
    ridge_boost.params = pmap({{"anisotropy", pnum(3.0)}});  // partial override
    ridge_boost.seed = 0x100;
    ridge_boost.apply.mode = ApplyMode::Add;
    ridge_boost.apply.weight = 0.6;

    NoiseLayerSpec runtime_detail;
    runtime_detail.id = "runtime_detail";
    runtime_detail.type = "soft_detail";
    runtime_detail.stage = Stage::Runtime;
    runtime_detail.seed = 0x200;
    runtime_detail.apply.mode = ApplyMode::Add;
    runtime_detail.apply.weight = 0.15;

    cfg.layers = {base_folds, ridge_boost, runtime_detail};

    PostOpSpec terrace;
    terrace.op = "terrace";
    terrace.weight = 0.3;
    terrace.params = pmap({{"steps", pnum(8.0)}});
    cfg.post = {terrace};
    return cfg;
}

MapConfig singleConfig(const std::string& type_name, const std::string& plugin,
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

CompiledLayer manualLayer(std::string id, std::string type,
                          const NoisePlugin* plugin, Stage stage,
                          ApplyMode mode) {
    CompiledLayer layer;
    layer.id = std::move(id);
    layer.type_name = std::move(type);
    layer.plugin = plugin;
    layer.stage = stage;
    layer.apply.mode = mode;
    return layer;
}

CompiledPlan compileValid(std::uint64_t seed = 0xDEADBEEFULL) {
    auto res = NoiseStackCompiler::compile(validConfig(), seed);
    REQUIRE(res.ok());
    return std::move(res).value();
}

MapConfig mergeValid() {
    auto res = NoiseStackCompiler::merge(validConfig(), CompileOptions{});
    REQUIRE(res.ok());
    return std::move(res).value();
}

// Context with a working warp type -> plugin resolver for CompiledPlan.
ValidationContext makeCtx() {
    ValidationContext ctx;
    ctx.warp_plugin = [](std::string_view type_name) -> const NoisePlugin* {
        if (type_name == "curl_warp") return regFind("curl");
        if (type_name == "fold_gabor") return regFind("gabor");
        if (type_name == "soft_detail") return regFind("value");
        return nullptr;
    };
    return ctx;
}

template <typename T>
void expectFail(const Result<T>& res, const std::string& needle) {
    CHECK_FALSE(res.ok());
    CHECK_FALSE(static_cast<bool>(res));
    if (!res.ok()) {
        INFO("error: " << res.error());
        CHECK(res.error().find(needle) != std::string::npos);
    }
}

// ---------------------------------------------------------------------------
// Fake plugin for plugin.validate aggregation tests (B13/B14 harness).
// ---------------------------------------------------------------------------

struct FakeParams : NoiseParams {
    int value = 1;
};

class FakeValidatePlugin final : public NoisePlugin {
public:
    static int validate_calls;

    std::string_view id() const noexcept override { return "fakeplug"; }
    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::Both;
    }
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }
    core::Result<void> validate(const Params& params) const override {
        ++validate_calls;
        const auto* fp = dynamic_cast<const FakeParams*>(&params);
        if (fp == nullptr) {
            return core::Result<void>::failure("wrong params type");
        }
        if (fp->value < 1) {
            return core::Result<void>::failure("value must be >= 1");
        }
        return core::Result<void>::success();
    }
    float evaluate(const Params&, const CylCoord&, std::uint64_t,
                   const OrientationProvider&) const override {
        return 0.0f;
    }
    ParamsPtr default_params() const override {
        return std::make_unique<FakeParams>();
    }
};

int FakeValidatePlugin::validate_calls = 0;

// ---------------------------------------------------------------------------
// MaskContext fake for Appendix B12 seed harness.
// ---------------------------------------------------------------------------

class FixedMaskContext final : public MaskContext {
public:
    std::uint64_t plateIdAt(const CylCoord&) const override { return 0x1234ULL; }
};

// ---------------------------------------------------------------------------
// Compile-time structural invariants (Appendix B9, B13).
// ---------------------------------------------------------------------------

template <typename T>
concept HasSeedMember = requires(const T& t) { t.seed; };
template <typename T>
concept HasPluginMember = requires(const T& t) { t.plugin; };
template <typename T>
concept HasParamsMember = requires(const T& t) { t.params; };

// B9: no `seed` on noise_stack / noise_types level (only on layers).
static_assert(!HasSeedMember<MapConfig>);
static_assert(!HasSeedMember<NoiseTypeSpec>);
static_assert(HasSeedMember<NoiseLayerSpec>);

// B13: `plugin` only in noise_types; layers never define a plugin.
static_assert(!HasPluginMember<NoiseLayerSpec>);
static_assert(HasPluginMember<NoiseTypeSpec>);
static_assert(HasParamsMember<NoiseLayerSpec>);
static_assert(HasParamsMember<NoiseTypeSpec>);

} // namespace

// Fake plugin registered statically (startup only, before any find()).
// Duplicate registration is harmless (registry ignores failures).
REGISTER_NOISE_PLUGIN(FakeValidatePlugin)

// ===========================================================================
// HAPPY PATH
// ===========================================================================

TEST_CASE("validator: valid compiled plan, merged config and config pass") {
    auto res = NoiseStackCompiler::compile(validConfig(), 0xDEADBEEFULL);
    REQUIRE(res.ok());
    const CompiledPlan& plan = res.value();

    CHECK(plan.layers.size() == 3);
    CHECK(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");

    // Default context (no warp resolver, no field callback).
    CHECK(validate_plan(plan).ok());
    CHECK(validate_plugin_params(plan).ok());

    // Full context with type -> plugin resolver.
    CHECK(validate_plan(plan, makeCtx()).ok());

    // Merged config + root config paths.
    MapConfig merged = mergeValid();
    CHECK(validate_merged(merged).ok());
    CHECK(validate_merged(merged, makeCtx()).ok());
    CHECK(validate_config(validConfig()).ok());
    CHECK(validate_config(validConfig(), CompileOptions{}, makeCtx()).ok());

    // Unresolved merge channels are rejected by validate_merged.
    MapConfig unmerged = validConfig();
    unmerged.extends = "../base/noise_stack.yaml";
    expectFail(validate_merged(unmerged), "unresolved merge channels");
}

// ===========================================================================
// RULE 1: version == 2
// ===========================================================================

TEST_CASE("validator: rule 1 version must be 2") {
    MapConfig cfg = validConfig();
    cfg.version = 3;
    expectFail(validate_config(cfg), "rule 1");
    expectFail(validate_merged(cfg), "rule 1");
    expectFail(NoiseStackCompiler::compile(cfg, 1), "version must be 2");

    MapConfig merged = mergeValid();
    merged.version = 1;
    expectFail(validate_merged(merged), "rule 1");
    CHECK(validate_merged(mergeValid()).ok());
}

// ===========================================================================
// RULE 2: layers non-empty; first Set; Set only on first
// ===========================================================================

TEST_CASE("validator: rule 2 layers nonempty and Set placement") {
    // Empty layers (merged config).
    MapConfig empty = singleConfig("soft_detail", "value", Stage::Bake);
    MapConfig empty_merged = empty;
    empty_merged.layers.clear();
    expectFail(validate_merged(empty_merged), "rule 2");
    expectFail(validate_config(empty_merged), "rule 2");
    expectFail(NoiseStackCompiler::compile(empty_merged, 1), "no layers");

    // Empty plan.
    CompiledPlan empty_plan;
    expectFail(validate_plan(empty_plan), "rule 2");

    // First layer not Set.
    MapConfig first_add = validConfig();
    first_add.layers[0].apply.mode = ApplyMode::Add;
    expectFail(validate_config(first_add), "rule 2");
    expectFail(validate_merged(first_add), "rule 2: layer 'base_folds': first layer must use apply.mode set");
    expectFail(NoiseStackCompiler::compile(first_add, 1), "first layer must use apply.mode set");

    // Set on a later layer.
    MapConfig later_set = validConfig();
    later_set.layers[1].apply.mode = ApplyMode::Set;
    expectFail(validate_config(later_set), "rule 2");
    expectFail(validate_merged(later_set), "allowed only on the first layer");
    expectFail(NoiseStackCompiler::compile(later_set, 1), "allowed only on the first layer");

    // Plan-level equivalents.
    {
        CompiledPlan plan = compileValid();
        plan.layers[0].apply.mode = ApplyMode::Add;
        expectFail(validate_plan(plan), "first layer must use apply.mode set");
    }
    {
        CompiledPlan plan = compileValid();
        plan.layers[2].apply.mode = ApplyMode::Set;
        expectFail(validate_plan(plan), "rule 2");
        expectFail(validate_plan(plan), "allowed only on the first layer");
    }
}

// ===========================================================================
// RULE 3: stage Bake before Runtime
// ===========================================================================

TEST_CASE("validator: rule 3 Bake layers precede Runtime layers") {
    MapConfig cfg = validConfig();
    cfg.layers[2].stage = Stage::Bake;  // now bake, bake, bake -> valid
    CHECK(validate_config(cfg).ok());

    // Runtime first, Bake after -> invalid.
    MapConfig bad = singleConfig("soft_detail", "value", Stage::Runtime);
    NoiseLayerSpec bake_after;
    bake_after.id = "bake_after";
    bake_after.type = "soft_detail";
    bake_after.stage = Stage::Bake;
    bake_after.apply.mode = ApplyMode::Add;
    bad.layers.push_back(bake_after);
    expectFail(validate_config(bad), "rule 3");
    expectFail(validate_merged(bad), "rule 3: layer 'bake_after': stage bake must precede all runtime layers");
    expectFail(NoiseStackCompiler::compile(bad, 1), "stage bake must precede");

    // Plan-level: value (Both) at runtime then gabor at bake.
    CompiledPlan plan;
    plan.layers.push_back(
        manualLayer("rt", "soft_detail", regFind("value"), Stage::Runtime, ApplyMode::Set));
    plan.layers.push_back(
        manualLayer("bk", "fold_gabor", regFind("gabor"), Stage::Bake, ApplyMode::Add));
    expectFail(validate_plan(plan), "rule 3");
    expectFail(validate_plan(plan), "stage bake must precede all runtime layers");
}

// ===========================================================================
// RULE 4: type_name exists after merge
// ===========================================================================

TEST_CASE("validator: rule 4 type exists after merge") {
    MapConfig cfg = validConfig();
    cfg.layers[1].type = "missing_type";
    expectFail(validate_config(cfg), "rule 4");
    expectFail(validate_config(cfg), "unknown noise type 'missing_type'");
    expectFail(NoiseStackCompiler::compile(cfg, 1), "unknown noise type");

    // Unknown plugin referenced by an existing type.
    MapConfig bad_plugin = singleConfig("bad_type", "no_such_plugin", Stage::Bake);
    expectFail(validate_config(bad_plugin), "rule 4");
    expectFail(validate_config(bad_plugin), "unknown noise plugin 'no_such_plugin'");
    expectFail(NoiseStackCompiler::compile(bad_plugin, 1), "unknown noise plugin");

    // Duplicate type definitions in a merged config.
    MapConfig dup_types = validConfig();
    dup_types.noise_types.push_back(makeType("fold_gabor", "gabor", ParamValue::map()));
    expectFail(validate_merged(dup_types), "rule 4");
    expectFail(validate_merged(dup_types), "duplicate noise type");

    // Duplicate type definitions in a root config: the merge path is
    // normalized to rule 4 too (same tag/prefix as validate_merged).
    MapConfig dup_root = validConfig();
    dup_root.noise_types.push_back(makeType("fold_gabor", "gabor", ParamValue::map()));
    expectFail(validate_config(dup_root), "rule 4");
    expectFail(validate_config(dup_root), "duplicate noise type");
    expectFail(validate_merged(dup_root), "rule 4");
    expectFail(validate_merged(dup_root), "duplicate noise type");
    expectFail(NoiseStackCompiler::compile(dup_root, 1), "duplicate noise type");

    // Empty type name / empty plugin.
    MapConfig empty_type_name = validConfig();
    empty_type_name.noise_types[0].name.clear();
    expectFail(validate_merged(empty_type_name), "rule 4");
    MapConfig empty_plugin = validConfig();
    empty_plugin.noise_types[0].plugin.clear();
    expectFail(validate_merged(empty_plugin), "rule 4");

    // Plan-level: type_name retained; plugin pointer null -> rule 8.
    {
        CompiledPlan plan = compileValid();
        plan.layers[0].type_name.clear();
        expectFail(validate_plan(plan), "rule 4");
        expectFail(validate_plan(plan), "type_name is empty");
    }
    {
        CompiledPlan plan = compileValid();
        plan.layers[0].plugin = nullptr;
        expectFail(validate_plan(plan), "rule 8");
        expectFail(validate_plan(plan), "plugin is null");
    }
}

// ===========================================================================
// RULE 5: seed XOR seed_mask
// ===========================================================================

TEST_CASE("validator: rule 5 seed and seed_mask are mutually exclusive") {
    // Config-level: both set.
    MapConfig both = singleConfig("soft_detail", "value", Stage::Runtime);
    both.layers[0].seed = 0xCAFE;
    SeedMaskSpec sm;
    sm.type = SeedMaskType::PlateId;
    sm.op = "xor";
    both.layers[0].seed_mask = sm;
    expectFail(validate_config(both), "rule 5");
    expectFail(validate_config(both), "mutually exclusive");
    expectFail(validate_merged(both), "rule 5");
    expectFail(NoiseStackCompiler::compile(both, 1), "mutually exclusive");

    // Each source alone is accepted.
    MapConfig seed_only = both;
    seed_only.layers[0].seed_mask.reset();
    CHECK(validate_config(seed_only).ok());
    MapConfig mask_only = both;
    mask_only.layers[0].seed.reset();
    CHECK(validate_config(mask_only).ok());

    // Plan-level: SeedSource is a variant, exactly one kind after compile.
    CompiledPlan plan = compileValid();
    CHECK(plan.layers[0].seed_source.kind == SeedSourceKind::Mask);
    CHECK(plan.layers[1].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(plan.layers[2].seed_source.kind == SeedSourceKind::ConstantSeed);
    CHECK(validate_plan(plan).ok());
}

TEST_CASE("validator: seed_mask op must be xor|add|mul") {
    // Invalid op in config: all validator paths reject it with the dedicated
    // "seed_mask op:" tag (not rule 5), matching W4 compile.
    MapConfig cfg = singleConfig("soft_detail", "value", Stage::Runtime);
    SeedMaskSpec sm;
    sm.type = SeedMaskType::PlateId;
    sm.op = "bogus";
    cfg.layers[0].seed_mask = sm;

    auto vc = validate_config(cfg);
    expectFail(vc, "seed_mask op:");
    expectFail(vc, "must be xor|add|mul");
    expectFail(vc, "got 'bogus'");
    if (!vc.ok()) CHECK(vc.error().find("rule 5") == std::string::npos);

    auto vm = validate_merged(cfg);
    expectFail(vm, "seed_mask op:");
    expectFail(vm, "must be xor|add|mul");
    if (!vm.ok()) CHECK(vm.error().find("rule 5") == std::string::npos);

    expectFail(NoiseStackCompiler::compile(cfg, 1),
               "seed_mask op must be xor|add|mul");

    // Plan-level: manually built CompiledLayer with a bogus op.
    {
        CompiledPlan plan;
        CompiledLayer layer =
            manualLayer("mask_layer", "t", regFind("value"), Stage::Runtime,
                        ApplyMode::Set);
        layer.seed_source.kind = SeedSourceKind::Mask;
        layer.seed_source.mask = sm;
        plan.layers.push_back(std::move(layer));
        auto vp = validate_plan(plan);
        expectFail(vp, "seed_mask op:");
        expectFail(vp, "must be xor|add|mul");
        expectFail(vp, "got 'bogus'");
        if (!vp.ok()) CHECK(vp.error().find("rule 5") == std::string::npos);
    }

    // Happy path: xor / add / mul accepted by all validators and compile.
    for (const char* op : {"xor", "add", "mul"}) {
        MapConfig ok = singleConfig("soft_detail", "value", Stage::Runtime);
        SeedMaskSpec ok_mask;
        ok_mask.type = SeedMaskType::PlateId;
        ok_mask.op = op;
        ok.layers[0].seed_mask = ok_mask;
        CHECK(validate_config(ok).ok());
        CHECK(validate_merged(ok).ok());
        auto compiled = NoiseStackCompiler::compile(ok, 1);
        REQUIRE(compiled.ok());
        CHECK(validate_plan(compiled.value()).ok());
    }
}

// ===========================================================================
// RULE 6: ChunkCoord => stage != Bake
// ===========================================================================

TEST_CASE("validator: rule 6 chunk_coord seed mask forbidden on bake") {
    MapConfig bake = singleConfig("soft_detail", "value", Stage::Bake);
    SeedMaskSpec sm;
    sm.type = SeedMaskType::ChunkCoord;
    sm.op = "xor";
    sm.salt = 0x77;
    bake.layers[0].seed_mask = sm;
    expectFail(validate_config(bake), "rule 6");
    expectFail(validate_config(bake), "chunk_coord is forbidden on stage bake");
    expectFail(validate_merged(bake), "rule 6");
    expectFail(NoiseStackCompiler::compile(bake, 1), "chunk_coord is forbidden");

    // Runtime is allowed.
    MapConfig runtime = singleConfig("soft_detail", "value", Stage::Runtime);
    runtime.layers[0].seed_mask = sm;
    CHECK(validate_config(runtime).ok());
    auto compiled = NoiseStackCompiler::compile(runtime, 9);
    REQUIRE(compiled.ok());
    CHECK(validate_plan(compiled.value()).ok());

    // Plan-level.
    CompiledPlan plan_bake;
    CompiledLayer layer =
        manualLayer("bake_layer", "t", regFind("value"), Stage::Bake, ApplyMode::Set);
    layer.seed_source.kind = SeedSourceKind::Mask;
    layer.seed_source.mask = sm;
    plan_bake.layers.push_back(std::move(layer));
    expectFail(validate_plan(plan_bake), "rule 6");

    CompiledPlan plan_rt;
    CompiledLayer layer_rt =
        manualLayer("rt_layer", "t", regFind("value"), Stage::Runtime, ApplyMode::Set);
    layer_rt.seed_source.kind = SeedSourceKind::Mask;
    layer_rt.seed_source.mask = sm;
    plan_rt.layers.push_back(std::move(layer_rt));
    CHECK(validate_plan(plan_rt).ok());
}

// ===========================================================================
// RULE 7: Field => non-empty field + injectable field_exists
// ===========================================================================

TEST_CASE("validator: rule 7 field seed mask non-empty and field_exists fake") {
    MapConfig cfg = singleConfig("soft_detail", "value", Stage::Runtime);
    SeedMaskSpec sm;
    sm.type = SeedMaskType::Field;
    sm.op = "xor";
    sm.field = "biome_temperature";
    cfg.layers[0].seed_mask = sm;

    // Empty field -> rule 7 (merged/config + compile).
    MapConfig empty_field = cfg;
    empty_field.layers[0].seed_mask->field.clear();
    expectFail(validate_config(empty_field), "rule 7");
    expectFail(validate_merged(empty_field), "rule 7");
    expectFail(validate_merged(empty_field), "non-empty field name");
    expectFail(NoiseStackCompiler::compile(empty_field, 1), "non-empty field");

    // Non-empty field, no callback -> existence not checkable (documented pass).
    CHECK(validate_config(cfg).ok());
    CHECK(validate_merged(cfg).ok());

    // Fake field_exists: true -> pass, false -> fail, records the field name.
    std::string seen;
    ValidationContext present;
    present.field_exists = [&seen](std::string_view field) {
        seen = std::string(field);
        return true;
    };
    CHECK(validate_config(cfg, CompileOptions{}, present).ok());
    CHECK(seen == "biome_temperature");

    ValidationContext missing;
    missing.field_exists = [](std::string_view field) {
        return field == "some_other_field";
    };
    expectFail(validate_config(cfg, CompileOptions{}, missing), "rule 7");
    expectFail(validate_config(cfg, CompileOptions{}, missing), "does not exist");
    expectFail(validate_merged(cfg, missing), "rule 7");
    expectFail(validate_merged(cfg, missing), "biome_temperature");

    // Compile itself does not consult the callback (it only checks non-empty);
    // the validator catches the missing field on the compiled plan.
    auto compiled = NoiseStackCompiler::compile(cfg, 1);
    REQUIRE(compiled.ok());
    expectFail(validate_plan(compiled.value(), missing), "rule 7");
    CHECK(validate_plan(compiled.value(), present).ok());

    // Plan with Field seed source.
    CompiledPlan plan;
    CompiledLayer layer =
        manualLayer("mask_layer", "t", regFind("value"), Stage::Runtime, ApplyMode::Set);
    layer.seed_source.kind = SeedSourceKind::Mask;
    layer.seed_source.mask = sm;
    plan.layers.push_back(std::move(layer));

    CHECK(validate_plan(plan).ok());
    CHECK(validate_plan(plan, present).ok());
    expectFail(validate_plan(plan, missing), "rule 7");
    expectFail(validate_plan(plan, missing), "does not exist");

    CompiledPlan plan_empty;
    CompiledLayer layer_empty =
        manualLayer("mask_layer", "t", regFind("value"), Stage::Runtime, ApplyMode::Set);
    layer_empty.seed_source.kind = SeedSourceKind::Mask;
    layer_empty.seed_source.mask = sm;
    layer_empty.seed_source.mask.field.clear();
    plan_empty.layers.push_back(std::move(layer_empty));
    expectFail(validate_plan(plan_empty), "rule 7");
    expectFail(validate_plan(plan_empty), "non-empty field name");
}

// ===========================================================================
// RULE 8: plugin non-null and allowed_stages contains stage
// ===========================================================================

TEST_CASE("validator: rule 8 plugin stage gating") {
    // gabor (BakeOnly) at runtime -> rejected.
    MapConfig gabor_rt = singleConfig("fold_gabor", "gabor", Stage::Runtime);
    expectFail(validate_config(gabor_rt), "rule 8");
    expectFail(validate_config(gabor_rt), "not allowed at stage 'runtime'");
    expectFail(validate_merged(gabor_rt), "rule 8");
    expectFail(NoiseStackCompiler::compile(gabor_rt, 1), "not allowed at stage");

    // curl (DomainWarpOnly) used as a layer -> rejected.
    MapConfig curl_layer = singleConfig("curl_warp", "curl", Stage::Bake);
    expectFail(validate_config(curl_layer), "rule 8");
    expectFail(validate_config(curl_layer), "not allowed at stage 'bake'");
    expectFail(validate_merged(curl_layer), "rule 8");

    // gabor at bake is accepted.
    MapConfig gabor_bake = singleConfig("fold_gabor", "gabor", Stage::Bake);
    CHECK(validate_config(gabor_bake).ok());

    // Plan-level gabor at runtime.
    CompiledPlan plan_gabor_rt;
    plan_gabor_rt.layers.push_back(
        manualLayer("g", "fold_gabor", regFind("gabor"), Stage::Runtime, ApplyMode::Set));
    expectFail(validate_plan(plan_gabor_rt), "rule 8");
    expectFail(validate_plan(plan_gabor_rt), "not allowed at stage 'runtime'");

    // Plan-level curl as a layer.
    CompiledPlan plan_curl;
    plan_curl.layers.push_back(
        manualLayer("c", "curl_warp", regFind("curl"), Stage::Bake, ApplyMode::Set));
    expectFail(validate_plan(plan_curl), "rule 8");
    expectFail(validate_plan(plan_curl), "not allowed at stage 'bake'");
}

// ===========================================================================
// RULE 9: domain_warp plugin contains_warp()
// ===========================================================================

TEST_CASE("validator: rule 9 domain_warp contains_warp") {
    // gabor as domain_warp -> fail.
    MapConfig gabor_warp = validConfig();
    gabor_warp.domain_warp = {DomainWarpSpec{"fold_gabor"}};
    expectFail(validate_config(gabor_warp), "rule 9");
    expectFail(validate_config(gabor_warp), "not allowed as domain warp");
    expectFail(validate_merged(gabor_warp), "rule 9");
    expectFail(NoiseStackCompiler::compile(gabor_warp, 1), "not allowed as domain warp");

    // simplex as domain_warp -> fail.
    MapConfig simplex_warp = singleConfig("sim", "simplex", Stage::Bake);
    simplex_warp.domain_warp = {DomainWarpSpec{"sim"}};
    expectFail(validate_config(simplex_warp), "rule 9");
    expectFail(validate_config(simplex_warp), "plugin 'simplex' is not allowed as domain warp");
    expectFail(NoiseStackCompiler::compile(simplex_warp, 1), "not allowed as domain warp");

    // unknown warp type -> fail.
    MapConfig unknown_warp = validConfig();
    unknown_warp.domain_warp = {DomainWarpSpec{"no_such_type"}};
    expectFail(validate_config(unknown_warp), "rule 9");
    expectFail(validate_config(unknown_warp), "unknown noise type");

    // curl warp happy path.
    MapConfig curl_warp = validConfig();
    CHECK(validate_config(curl_warp, CompileOptions{}, makeCtx()).ok());

    // Plan-level: with warp_plugin resolver, gabor warp fails and curl passes.
    {
        CompiledPlan plan = compileValid();
        plan.warps[0].type = "fold_gabor";
        // Without resolver rule 9 is skipped (documented).
        CHECK(validate_plan(plan).ok());
        expectFail(validate_plan(plan, makeCtx()), "rule 9");
        expectFail(validate_plan(plan, makeCtx()), "not allowed as domain warp");
    }
    {
        CompiledPlan plan = compileValid();
        CHECK(validate_plan(plan, makeCtx()).ok());
    }
    {
        CompiledPlan plan = compileValid();
        plan.warps[0].type = "unknown_warp_type";
        expectFail(validate_plan(plan, makeCtx()), "rule 9");
        expectFail(validate_plan(plan, makeCtx()), "unknown noise type");
    }
}

// ===========================================================================
// RULE 10: params_mode_replace => params present
// ===========================================================================

TEST_CASE("validator: rule 10 params_mode_replace requires explicit params") {
    MapConfig missing = validConfig();
    missing.layers[1].params_mode_replace = true;
    missing.layers[1].params.reset();
    expectFail(validate_config(missing), "rule 10");
    expectFail(validate_config(missing), "params_mode_replace requires explicit params");
    expectFail(validate_merged(missing), "rule 10");
    expectFail(NoiseStackCompiler::compile(missing, 1), "params_mode_replace requires explicit params");

    // Explicit null is also rejected.
    MapConfig null_params = validConfig();
    null_params.layers[1].params_mode_replace = true;
    null_params.layers[1].params = ParamValue();  // null
    expectFail(validate_config(null_params), "rule 10");
    expectFail(validate_merged(null_params), "rule 10");

    // Non-map params (number/string/sequence) are not valid params maps:
    // rule 10 requires an explicit non-null MAP.
    for (const ParamValue& bad :
         {pnum(5.0), pstr("frequency: 0.03"),
          ParamValue::sequence({pnum(0.03)})}) {
        MapConfig non_map = validConfig();
        non_map.layers[1].params_mode_replace = true;
        non_map.layers[1].params = bad;
        expectFail(validate_config(non_map), "rule 10");
        expectFail(validate_merged(non_map), "rule 10");
        expectFail(NoiseStackCompiler::compile(non_map, 1),
                   "params_mode_replace requires explicit params");
    }

    // Explicit params present -> pass; full replacement happens at compile.
    MapConfig replace_ok = validConfig();
    replace_ok.layers[1].params_mode_replace = true;
    replace_ok.layers[1].params = pmap({{"frequency", pnum(0.03)}});
    CHECK(validate_config(replace_ok).ok());
    auto compiled = NoiseStackCompiler::compile(replace_ok, 1);
    REQUIRE(compiled.ok());
    CHECK(validate_plan(compiled.value()).ok());
}

// ===========================================================================
// RULE 11: unique layer ids; extends without cycles
// ===========================================================================

TEST_CASE("validator: rule 11 unique ids and extends cycle detection") {
    // Duplicate ids in config.
    MapConfig dup = validConfig();
    dup.layers[2].id = dup.layers[1].id;
    expectFail(validate_config(dup), "rule 11");
    expectFail(validate_config(dup), "duplicate layer id");
    expectFail(validate_merged(dup), "rule 11");
    expectFail(NoiseStackCompiler::compile(dup, 1), "duplicate layer id");

    // Empty id in config.
    MapConfig empty_id = validConfig();
    empty_id.layers[0].id.clear();
    expectFail(validate_config(empty_id), "rule 11");
    expectFail(validate_merged(empty_id), "rule 11");

    // Plan-level duplicate and empty ids.
    {
        CompiledPlan plan = compileValid();
        plan.layers[2].id = plan.layers[1].id;
        expectFail(validate_plan(plan), "rule 11");
        expectFail(validate_plan(plan), "duplicate layer id");
    }
    {
        CompiledPlan plan = compileValid();
        plan.layers[0].id.clear();
        expectFail(validate_plan(plan), "rule 11");
        expectFail(validate_plan(plan), "empty id");
    }

    // Extends cycle detected by validate_config (through W4 merge).
    MapConfig self_cycle = singleConfig("fold_gabor", "gabor", Stage::Bake);
    self_cycle.extends = "self";
    CompileOptions cycle_opts;
    cycle_opts.extends_resolver = [](const std::string&) -> Result<MapConfig> {
        MapConfig parent = singleConfig("fold_gabor", "gabor", Stage::Bake);
        parent.extends = "self";
        return Result<MapConfig>::success(parent);
    };
    expectFail(validate_config(self_cycle, cycle_opts), "rule 11");
    expectFail(validate_config(self_cycle, cycle_opts), "extends cycle");
    expectFail(NoiseStackCompiler::compile(self_cycle, cycle_opts, 1), "extends cycle");

    // Missing resolver for extends -> merge failure, NOT rule 11 (rule 11 is
    // only an extends cycle).
    {
        auto r = validate_config(self_cycle);
        expectFail(r, "merge: extends resolver");
        if (!r.ok()) CHECK(r.error().find("rule 11") == std::string::npos);
    }

    // Empty extends path -> merge failure, not rule 11.
    MapConfig empty_path = singleConfig("fold_gabor", "gabor", Stage::Bake);
    empty_path.extends = "";
    {
        auto r = validate_config(empty_path);
        expectFail(r, "merge: extends path is empty");
        if (!r.ok()) CHECK(r.error().find("rule 11") == std::string::npos);
    }

    // Resolver error -> merge failure, not rule 11.
    MapConfig failing = singleConfig("fold_gabor", "gabor", Stage::Bake);
    failing.extends = "missing";
    CompileOptions failing_opts;
    failing_opts.extends_resolver = [](const std::string& path) -> Result<MapConfig> {
        return Result<MapConfig>::failure("no such map: " + path);
    };
    {
        auto r = validate_config(failing, failing_opts);
        expectFail(r, "merge: failed to resolve extends");
        if (!r.ok()) CHECK(r.error().find("rule 11") == std::string::npos);
    }

    // Happy extends chain: child inherits base layers.
    MapConfig child;
    child.version = 2;
    child.map_id = "child";
    child.extends = "base";
    CompileOptions chain_opts;
    chain_opts.extends_resolver = [](const std::string& path) -> Result<MapConfig> {
        if (path == "base") return Result<MapConfig>::success(validConfig());
        return Result<MapConfig>::failure("no such map: " + path);
    };
    CHECK(validate_config(child, chain_opts, makeCtx()).ok());
    auto compiled_chain = NoiseStackCompiler::compile(child, chain_opts, 5);
    REQUIRE(compiled_chain.ok());
    CHECK(compiled_chain.value().layers.size() == 3);
    CHECK(validate_plan(compiled_chain.value(), makeCtx()).ok());
}

// ===========================================================================
// plugin.validate aggregation
// ===========================================================================

TEST_CASE("validator: plugin.validate aggregation, prefix, wrong type params") {
    const NoisePlugin* fake = regFind("fakeplug");
    const NoisePlugin* gabor = regFind("gabor");
    REQUIRE(fake != nullptr);
    REQUIRE(gabor != nullptr);
    FakeValidatePlugin::validate_calls = 0;

    // Success with correct params type.
    CompiledPlan ok_plan;
    CompiledLayer ok_layer =
        manualLayer("fake_layer", "fake_type", fake, Stage::Bake, ApplyMode::Set);
    ok_layer.params.emplace(std::make_unique<FakeParams>());
    ok_plan.layers.push_back(std::move(ok_layer));
    CHECK(validate_plugin_params(ok_plan).ok());
    CHECK(validate_plan(ok_plan).ok());
    CHECK(FakeValidatePlugin::validate_calls == 2);

    // Failure from plugin.validate (without plugin prefix) gets "<id>: " prefix
    // and layer context.
    CompiledPlan bad_plan;
    CompiledLayer bad_layer =
        manualLayer("fake_layer", "fake_type", fake, Stage::Bake, ApplyMode::Set);
    auto bad_params = std::make_unique<FakeParams>();
    bad_params->value = 0;
    bad_layer.params.emplace(std::move(bad_params));
    bad_plan.layers.push_back(std::move(bad_layer));
    auto bad = validate_plan(bad_plan);
    expectFail(bad, "plugin.validate");
    expectFail(bad, "layer 'fake_layer'");
    expectFail(bad, "fakeplug: value must be >= 1");

    // Wrong params type -> plugin.validate type check, prefixed.
    CompiledPlan wrong_type;
    CompiledLayer wrong_layer =
        manualLayer("wrong_layer", "fake_type", fake, Stage::Bake, ApplyMode::Set);
    wrong_layer.params.emplace(std::make_unique<GaborParams>());
    wrong_type.layers.push_back(std::move(wrong_layer));
    auto wrong = validate_plan(wrong_type);
    expectFail(wrong, "plugin.validate");
    expectFail(wrong, "layer 'wrong_layer'");
    expectFail(wrong, "fakeplug: wrong params type");

    // Builtin gabor with wrong type params: message must not double-prefix.
    CompiledPlan gabor_wrong;
    CompiledLayer gabor_wrong_layer =
        manualLayer("g_layer", "fold_gabor", gabor, Stage::Bake, ApplyMode::Set);
    gabor_wrong_layer.params.emplace(std::make_unique<FakeParams>());
    gabor_wrong.layers.push_back(std::move(gabor_wrong_layer));
    auto gw = validate_plan(gabor_wrong);
    expectFail(gw, "plugin.validate");
    expectFail(gw, "layer 'g_layer'");
    expectFail(gw, "gabor: params type mismatch");
    if (!gw.ok()) {
        CHECK(gw.error().find("gabor: gabor:") == std::string::npos);
    }

    // Builtin gabor with invalid field value (validator, post-compile).
    CompiledPlan gabor_bad_field;
    CompiledLayer gabor_bad_layer =
        manualLayer("g_value", "fold_gabor", gabor, Stage::Bake, ApplyMode::Set);
    auto gp = std::make_unique<GaborParams>();
    gp->frequency = -1.0;
    gabor_bad_layer.params.emplace(std::move(gp));
    gabor_bad_field.layers.push_back(std::move(gabor_bad_layer));
    auto gv = validate_plan(gabor_bad_field);
    expectFail(gv, "plugin.validate");
    expectFail(gv, "layer 'g_value'");
    expectFail(gv, "gabor: frequency must be finite and > 0");

    // Builtin gabor valid params -> pass.
    CompiledPlan gabor_ok;
    CompiledLayer gabor_ok_layer =
        manualLayer("g_ok", "fold_gabor", gabor, Stage::Bake, ApplyMode::Set);
    gabor_ok_layer.params.emplace(std::make_unique<GaborParams>());
    gabor_ok.layers.push_back(std::move(gabor_ok_layer));
    CHECK(validate_plan(gabor_ok).ok());

    // Two layers with params -> plugin.validate called once per layer.
    FakeValidatePlugin::validate_calls = 0;
    CompiledPlan two;
    {
        CompiledLayer a =
            manualLayer("a", "fake_type", fake, Stage::Bake, ApplyMode::Set);
        a.params.emplace(std::make_unique<FakeParams>());
        two.layers.push_back(std::move(a));
        CompiledLayer b =
            manualLayer("b", "fake_type", fake, Stage::Bake, ApplyMode::Add);
        b.params.emplace(std::make_unique<FakeParams>());
        two.layers.push_back(std::move(b));
    }
    CHECK(validate_plugin_params(two).ok());
    CHECK(FakeValidatePlugin::validate_calls == 2);
}

TEST_CASE("validator: plugin.validate with real parse hook and missing params policy") {
    const NoisePlugin* gabor = regFind("gabor");
    REQUIRE(gabor != nullptr);

    // Config: single gabor bake layer with type params frequency.
    MapConfig cfg = singleConfig("fold_gabor", "gabor", Stage::Bake);
    cfg.noise_types[0].params = pmap({{"frequency", pnum(0.02)}});

    CompileOptions hook;
    hook.parse_params = [](const NoisePlugin& plugin,
                           const ParamValue& raw) -> Result<ParamsPtr> {
        if (plugin.id() != "gabor") {
            return Result<ParamsPtr>::failure("unsupported in test hook");
        }
        auto gp = std::make_unique<GaborParams>();
        if (const ParamValue* f = raw.find("frequency");
            f != nullptr && f->is_number()) {
            gp->frequency = f->as_number();
        }
        return Result<ParamsPtr>::success(std::move(gp));
    };

    auto compiled = NoiseStackCompiler::compile(cfg, hook, 11);
    REQUIRE(compiled.ok());
    const CompiledPlan& plan = compiled.value();
    REQUIRE(plan.layers.size() == 1);
    CHECK(plan.layers[0].params.has_value());
    CHECK(validate_plan(plan).ok());
    CHECK(validate_plugin_params(plan).ok());
    ValidationContext require_all;
    require_all.require_plugin_params = true;
    CHECK(validate_plan(plan, require_all).ok());

    // Compile with bad params fails inside compile (W4 hook path).
    MapConfig bad_cfg = cfg;
    bad_cfg.noise_types[0].params = pmap({{"frequency", pnum(-1.0)}});
    auto bad_compiled = NoiseStackCompiler::compile(bad_cfg, hook, 11);
    CHECK_FALSE(bad_compiled.ok());
    if (!bad_compiled.ok()) {
        CHECK(bad_compiled.error().find("validate failed") != std::string::npos);
        CHECK(bad_compiled.error().find("gabor:") != std::string::npos);
    }

    // Without parse hook: params stays empty; validator skips (no defaults
    // substitution) unless require_plugin_params is set.
    auto nohook = NoiseStackCompiler::compile(cfg, CompileOptions{}, 11);
    REQUIRE(nohook.ok());
    CHECK_FALSE(nohook.value().layers[0].params.has_value());
    CHECK(nohook.value().layers[0].raw_params.contains("frequency"));
    CHECK(validate_plan(nohook.value()).ok());
    CHECK(validate_plugin_params(nohook.value()).ok());
    ValidationContext strict;
    strict.require_plugin_params = true;
    auto strict_res = validate_plan(nohook.value(), strict);
    expectFail(strict_res, "plugin.validate");
    expectFail(strict_res,
               "plugin.validate: layer 'only': gabor: params are not parsed "
               "(require_plugin_params)");
    expectFail(strict_res, "params are not parsed");
    expectFail(strict_res, "require_plugin_params");
    if (!strict_res.ok()) {
        CHECK(strict_res.error().find("plugin '") == std::string::npos);
    }
}

// ===========================================================================
// Appendix B noise invariants (B9-B15) harness
// ===========================================================================

TEST_CASE("Annex B9: no seed at noise_stack / noise_types level") {
    // Structural: enforced by the static_asserts above (MapConfig and
    // NoiseTypeSpec have no `seed` member).
    const ParamValue root = detail::canonical_config_value(validConfig());
    CHECK(root.is_map());
    CHECK(root.find("seed") == nullptr);
    const ParamValue* types = root.find("noise_types");
    REQUIRE(types != nullptr);
    REQUIRE(types->is_sequence());
    REQUIRE(!types->as_sequence().empty());
    for (const auto& t : types->as_sequence()) {
        CHECK(t.find("seed") == nullptr);
    }

    // Layer does have seed (only legal place).
    const ParamValue* layers = root.find("layers");
    REQUIRE(layers != nullptr);
    REQUIRE(layers->is_sequence());
    REQUIRE(layers->as_sequence().size() == 3);
    CHECK(layers->as_sequence()[1].contains("seed"));
}

TEST_CASE("Annex B10: seed XOR seed_mask") {
    // Covered by rule 5; explicit harness check on both config-level paths.
    MapConfig both = validConfig();
    both.layers[0].seed = 0x55;
    expectFail(validate_config(both), "rule 5");
    expectFail(validate_merged(both), "mutually exclusive");
    expectFail(NoiseStackCompiler::compile(both, 1), "mutually exclusive");

    MapConfig one = validConfig();
    one.layers[0].seed.reset();
    CHECK(one.layers[0].seed_mask.has_value());
    CHECK(validate_config(one).ok());
}

TEST_CASE("Annex B11: chunk_coord => stage != bake") {
    // Covered by rule 6; explicit harness check both stages.
    MapConfig bake = singleConfig("soft_detail", "value", Stage::Bake);
    SeedMaskSpec sm;
    sm.type = SeedMaskType::ChunkCoord;
    sm.op = "xor";
    bake.layers[0].seed_mask = sm;
    expectFail(validate_config(bake), "rule 6");

    MapConfig rt = singleConfig("soft_detail", "value", Stage::Runtime);
    rt.layers[0].seed_mask = sm;
    CHECK(validate_config(rt).ok());
    auto compiled = NoiseStackCompiler::compile(rt, 3);
    REQUIRE(compiled.ok());
    CHECK(validate_plan(compiled.value()).ok());
}

TEST_CASE("Annex B12: sentinel pass-through and mask combine") {
    const std::uint64_t gen = 0xDEADBEEF12345678ULL;
    const CylCoord p{0.5, 0.25, 0.0};

    // Default (no seed, no seed_mask) -> pass-through generator_seed.
    MapConfig passthrough = singleConfig("soft_detail", "value", Stage::Bake);
    auto c1 = NoiseStackCompiler::compile(passthrough, gen);
    REQUIRE(c1.ok());
    const SeedSource& src1 = c1.value().layers[0].seed_source;
    CHECK(src1.kind == SeedSourceKind::PassThrough);
    SeedResolver r1(c1.value().generator_seed, nullptr);
    CHECK(r1.resolve(src1, p) == gen);

    // Constant seed -> generator_seed XOR constant.
    MapConfig constant = passthrough;
    constant.layers[0].seed = 0x10ULL;
    auto c2 = NoiseStackCompiler::compile(constant, gen);
    REQUIRE(c2.ok());
    const SeedSource& src2 = c2.value().layers[0].seed_source;
    CHECK(src2.kind == SeedSourceKind::ConstantSeed);
    SeedResolver r2(c2.value().generator_seed, nullptr);
    CHECK(r2.resolve(src2, p) == (gen ^ 0x10ULL));

    // seed_mask default -> mask(p) sentinel -> generator_seed.
    MapConfig defmask = passthrough;
    SeedMaskSpec dm;
    dm.type = SeedMaskType::Default;
    dm.op = "xor";
    defmask.layers[0].seed_mask = dm;
    auto c3 = NoiseStackCompiler::compile(defmask, gen);
    REQUIRE(c3.ok());
    const SeedSource& src3 = c3.value().layers[0].seed_source;
    CHECK(src3.kind == SeedSourceKind::Mask);
    SeedResolver r3(c3.value().generator_seed, nullptr);
    CHECK(r3.resolve(src3, p) == gen);

    // plate_id mask with salt -> generator_seed XOR (plate_id(p) XOR salt).
    MapConfig pid = passthrough;
    SeedMaskSpec pm;
    pm.type = SeedMaskType::PlateId;
    pm.op = "xor";
    pm.salt = 0xCAFEULL;
    pid.layers[0].seed_mask = pm;
    auto c4 = NoiseStackCompiler::compile(pid, gen);
    REQUIRE(c4.ok());
    const SeedSource& src4 = c4.value().layers[0].seed_source;
    FixedMaskContext ctx;
    SeedResolver r4(c4.value().generator_seed, &ctx);
    const std::uint64_t expected = gen ^ (0x1234ULL ^ 0xCAFEULL);
    CHECK(r4.resolve(src4, p) == expected);
    CHECK(expected != gen);
}

TEST_CASE("Annex B13: plugin/params only in noise_types, layer params override") {
    // Structural: static_asserts above (NoiseLayerSpec has no plugin member,
    // NoiseTypeSpec does). Layer partial params override is legal.
    MapConfig cfg = validConfig();
    CHECK(cfg.layers[1].params.has_value());
    CHECK(validate_config(cfg).ok());
    auto compiled = NoiseStackCompiler::compile(cfg, 1);
    REQUIRE(compiled.ok());
    const CompiledPlan& plan = compiled.value();
    // Raw params merged from type + partial layer override: frequency from
    // type (0.02), anisotropy from layer override (3.0).
    REQUIRE(plan.layers[1].raw_params.is_map());
    REQUIRE(plan.layers[1].raw_params.find("frequency") != nullptr);
    REQUIRE(plan.layers[1].raw_params.find("anisotropy") != nullptr);
    CHECK(plan.layers[1].raw_params.find("frequency")->as_number() ==
          doctest::Approx(0.02));
    CHECK(plan.layers[1].raw_params.find("anisotropy")->as_number() ==
          doctest::Approx(3.0));
}

TEST_CASE("Annex B14: core does not know plugin fields; plugin.validate does") {
    // Unknown keys in type/layer params are passed through untouched by the
    // validator (core does not parse plugin fields).
    const NoisePlugin* fake = regFind("fakeplug");
    REQUIRE(fake != nullptr);

    MapConfig cfg = singleConfig("fake_type", "fakeplug", Stage::Bake);
    cfg.noise_types[0].params =
        pmap({{"arbitrary_core_unknown_key", pnum(42.0)}});
    cfg.layers[0].params = pmap({{"another_plugin_field", pstr("xyz")}});
    CHECK(validate_config(cfg).ok());  // config validator ignores plugin keys

    // Compile with parse hook producing valid plugin params -> validator ok.
    CompileOptions hook;
    hook.parse_params = [](const NoisePlugin& plugin,
                           const ParamValue&) -> Result<ParamsPtr> {
        if (plugin.id() != "fakeplug") {
            return Result<ParamsPtr>::failure("unsupported");
        }
        return Result<ParamsPtr>::success(std::make_unique<FakeParams>());
    };
    auto compiled = NoiseStackCompiler::compile(cfg, hook, 2);
    REQUIRE(compiled.ok());
    CHECK(validate_plan(compiled.value()).ok());

    // Field-level failure comes from plugin.validate only.
    CompileOptions bad_hook;
    bad_hook.parse_params = [](const NoisePlugin& plugin,
                               const ParamValue&) -> Result<ParamsPtr> {
        if (plugin.id() != "fakeplug") {
            return Result<ParamsPtr>::failure("unsupported");
        }
        auto fp = std::make_unique<FakeParams>();
        fp->value = 0;
        return Result<ParamsPtr>::success(std::move(fp));
    };
    auto bad_compiled = NoiseStackCompiler::compile(cfg, bad_hook, 2);
    CHECK_FALSE(bad_compiled.ok());
    if (!bad_compiled.ok()) {
        CHECK(bad_compiled.error().find("fakeplug") != std::string::npos);
        CHECK(bad_compiled.error().find("value must be >= 1") != std::string::npos);
    }
}

TEST_CASE("Annex B15: allowed_stages checked for every compiled layer") {
    auto compiled = NoiseStackCompiler::compile(validConfig(), 7);
    REQUIRE(compiled.ok());
    const CompiledPlan& plan = compiled.value();
    REQUIRE(!plan.layers.empty());
    for (const auto& layer : plan.layers) {
        REQUIRE(layer.plugin != nullptr);
        CHECK(layer.plugin->allowed_stages().contains(layer.stage));
    }

    // A single disallowed stage fails validation for the specific layer.
    MapConfig cfg = validConfig();
    cfg.layers[2].type = "fold_gabor";  // gabor at runtime (BakeOnly)
    auto v = validate_config(cfg);
    expectFail(v, "rule 8");
    expectFail(v, "runtime_detail");
    expectFail(v, "not allowed at stage 'runtime'");
}
