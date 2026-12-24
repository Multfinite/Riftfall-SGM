#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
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
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// yaml-cpp is intentionally absent (C1/B1): noise_plugin.hpp forward-declares
// YAML::Node only. This test-local empty definition provides a complete type
// for fake/real plugin parse_params() P0 stubs (they ignore the node).
namespace YAML {
class Node {};
}  // namespace YAML

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

namespace {

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Builders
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

bool approxEq(double a, double b, double tol = 1e-4) {
    return std::fabs(a - b) <= tol;
}

MaskSpec makeMask(std::string type, ParamValue params = ParamValue::map(),
                  std::string falloff = "") {
    MaskSpec m;
    m.type = std::move(type);
    m.falloff = std::move(falloff);
    m.params = std::move(params);
    return m;
}

PostOpSpec makePost(std::string op, double weight = 1.0,
                    ParamValue params = ParamValue::map()) {
    PostOpSpec p;
    p.op = std::move(op);
    p.weight = weight;
    p.params = std::move(params);
    return p;
}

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

// ---------------------------------------------------------------------------
// Test-local fake plugins (never registered in the global registry)
// ---------------------------------------------------------------------------

struct FakeParams : NoiseParams {
    double value = 0.0;
};

class FakePlugin final : public NoisePlugin {
public:
    explicit FakePlugin(StageMask mask = StageMask::Both) : mask_(mask) {}
    std::string_view id() const noexcept override { return "fake"; }
    StageMask allowed_stages() const noexcept override { return mask_; }
    Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return Result<ParamsPtr>::failure("fake: no yaml adapter");
    }
    Result<void> validate(const Params& p) const override {
        if (dynamic_cast<const FakeParams*>(&p) == nullptr)
            return Result<void>::failure("fake: params type mismatch");
        return Result<void>::success();
    }
    ParamsPtr default_params() const override { return std::make_unique<FakeParams>(); }
    float evaluate(const Params& p, const CylCoord&, std::uint64_t,
                   const OrientationProvider&) const override {
        const auto* fp = dynamic_cast<const FakeParams*>(&p);
        return fp ? static_cast<float>(fp->value) : 0.0f;
    }

private:
    StageMask mask_;
};

ParamsPtr fakeParams(double v) {
    auto p = std::make_unique<FakeParams>();
    p->value = v;
    return p;
}

// Records seed / coordinate / orientation observed by evaluate().
struct ProbeParams : NoiseParams {
    double value = 0.0;
};

class ProbePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "probe"; }
    StageMask allowed_stages() const noexcept override { return StageMask::Both; }
    Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return Result<ParamsPtr>::failure("probe: no yaml adapter");
    }
    Result<void> validate(const Params& p) const override {
        if (dynamic_cast<const ProbeParams*>(&p) == nullptr)
            return Result<void>::failure("probe: params type mismatch");
        return Result<void>::success();
    }
    ParamsPtr default_params() const override {
        return std::make_unique<ProbeParams>();
    }
    float evaluate(const Params& p, const CylCoord& c, std::uint64_t seed,
                   const OrientationProvider& o) const override {
        const auto* pp = dynamic_cast<const ProbeParams*>(&p);
        last_seed = seed;
        last_coord = c;
        const double oo = o.orientationAt(c, "probe_source");
        last_orientation = oo;
        last_orientation_finite = std::isfinite(oo);
        ++calls;
        return pp ? static_cast<float>(pp->value) : 0.0f;
    }
    mutable std::uint64_t last_seed = 0;
    mutable CylCoord last_coord{};
    mutable double last_orientation = 0.0;
    mutable bool last_orientation_finite = false;
    mutable int calls = 0;
};

ParamsPtr probeParams(double v) {
    auto p = std::make_unique<ProbeParams>();
    p->value = v;
    return p;
}

// Domain-warp-only probe plugin: counts evaluate() calls so tests can assert
// that amplitude == 0 skips the warp entirely (Fix-R4 L3).
struct WarpProbeParams : NoiseParams {
    double value = 0.0;
};

class WarpProbePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "warp_probe"; }
    StageMask allowed_stages() const noexcept override {
        return StageMask::DomainWarpOnly;
    }
    Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return Result<ParamsPtr>::failure("warp_probe: no yaml adapter");
    }
    Result<void> validate(const Params& p) const override {
        if (dynamic_cast<const WarpProbeParams*>(&p) == nullptr)
            return Result<void>::failure("warp_probe: params type mismatch");
        return Result<void>::success();
    }
    ParamsPtr default_params() const override {
        return std::make_unique<WarpProbeParams>();
    }
    float evaluate(const Params& p, const CylCoord&, std::uint64_t,
                   const OrientationProvider&) const override {
        ++calls;
        const auto* wp = dynamic_cast<const WarpProbeParams*>(&p);
        return wp ? static_cast<float>(wp->value) : 0.25f;
    }
    mutable int calls = 0;
};

// ---------------------------------------------------------------------------
// Fake seed/mask/orientation providers
// ---------------------------------------------------------------------------

struct FakeMaskContext final : MaskContext {
    std::uint64_t plate = 1;
    bool use_plate_fn = false;
    double plate_boundary_lon = 2.0;
    std::uint64_t chunk = 0;
    std::uint64_t field = 0;
    std::uint64_t region = 0;
    std::uint64_t plateIdAt(const CylCoord& p) const override {
        if (!use_plate_fn) return plate;
        return p.lon < plate_boundary_lon ? 1 : 2;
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
    std::string biome = "desert";
    std::uint64_t chunk = 0;
    double field = 0.0;
    mutable std::string last_target;
    mutable std::string last_field;

    std::uint64_t plateIdAt(const CylCoord&) const override { return plate; }
    std::string plateTypeAt(const CylCoord&) const override { return plate_type; }
    double distanceToBoundary(const CylCoord&, std::string_view target) const override {
        last_target = std::string(target);
        return boundary;
    }
    double distanceToCoast(const CylCoord&) const override { return coast; }
    std::string biomeAt(const CylCoord&) const override { return biome; }
    std::uint64_t chunkCoordHashAt(const CylCoord&) const override { return chunk; }
    double fieldValueAt(std::string_view f, const CylCoord&) const override {
        last_field = std::string(f);
        return field;
    }
};

struct FakeOrientation final : OrientationProvider {
    double value = 0.0;
    mutable std::string last_source;
    mutable int calls = 0;
    double orientationAt(const CylCoord&, std::string_view source) const override {
        last_source = std::string(source);
        ++calls;
        return value;
    }
};

// ---------------------------------------------------------------------------
// Plan/layer builders and evaluation helpers
// ---------------------------------------------------------------------------

CompiledLayer makeLayer(std::string id, const NoisePlugin* plugin, Stage stage,
                        ParamsPtr params, ApplyMode mode, double weight,
                        std::optional<MaskSpec> mask = std::nullopt,
                        std::vector<PostOpSpec> post = {}) {
    CompiledLayer l;
    l.id = std::move(id);
    l.stage = stage;
    l.plugin = plugin;
    l.type_name = "fake_type";
    l.raw_params = ParamValue::map();
    l.params.emplace(std::move(params));
    l.seed_source = SeedSource{};
    l.apply.mode = mode;
    l.apply.weight = weight;
    l.apply.mask = std::move(mask);
    l.post = std::move(post);
    return l;
}

template <typename... Layers>
std::vector<CompiledLayer> layerList(Layers&&... layers) {
    std::vector<CompiledLayer> out;
    out.reserve(sizeof...(layers));
    (out.push_back(std::forward<Layers>(layers)), ...);
    return out;
}

CompiledPlan makePlan(std::uint64_t seed, std::vector<CompiledLayer> layers,
                      std::vector<PostOpSpec> post = {},
                      std::vector<DomainWarpSpec> warps = {}) {
    CompiledPlan p;
    p.map_id = "test";
    p.generator_seed = seed;
    p.layers = std::move(layers);
    p.warps = std::move(warps);
    p.post = std::move(post);
    p.yaml_hash = 0;
    return p;
}

NoiseStackEvaluator mustCreate(CompiledPlan plan, EvaluatorOptions opts = {}) {
    auto ev = NoiseStackEvaluator::create(std::move(plan), std::move(opts));
    REQUIRE(ev.ok());
    return std::move(ev).value();
}

std::string createError(CompiledPlan plan, EvaluatorOptions opts = {}) {
    auto ev = NoiseStackEvaluator::create(std::move(plan), std::move(opts));
    if (ev.ok()) return std::string();
    return ev.error();
}

CylCoord testPoint() {
    CylCoord p;
    p.lon = 0.5;
    p.lat = 0.2;
    p.z = 0.0;
    return p;
}

// Single fake layer with apply.mode Set (weight 1): result = 2 * maskWeight.
double evalSetWithMask(const MaskSpec& mask, const CylCoord& p,
                       const FakeSpatialMasks* provider) {
    FakePlugin fake;
    EvaluatorOptions eo;
    eo.masks = provider;
    auto ev = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(2.0),
                               ApplyMode::Set, 1.0, mask))),
        eo);
    REQUIRE(ev.ok());
    return ev.value().evaluate_bake(p);
}

double evalSet(double lv, double weight,
               std::optional<MaskSpec> mask = std::nullopt) {
    FakePlugin fake;
    auto ev = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(lv),
                               ApplyMode::Set, weight, std::move(mask)))),
        {});
    REQUIRE(ev.ok());
    return ev.value().evaluate_bake(testPoint());
}

double evalTwo(double base, double lv, ApplyMode mode, double weight,
               std::optional<MaskSpec> mask = std::nullopt,
               const FakeSpatialMasks* provider = nullptr) {
    FakePlugin f1;
    FakePlugin f2;
    std::vector<CompiledLayer> layers;
    layers.push_back(makeLayer("base", &f1, Stage::Bake, fakeParams(base),
                               ApplyMode::Set, 1.0));
    layers.push_back(makeLayer("op", &f2, Stage::Bake, fakeParams(lv), mode,
                               weight, std::move(mask)));
    EvaluatorOptions eo;
    eo.masks = provider;
    auto ev = NoiseStackEvaluator::create(makePlan(0, std::move(layers)), eo);
    REQUIRE(ev.ok());
    return ev.value().evaluate_bake(testPoint());
}

double evalPost(double pluginValue, const std::vector<PostOpSpec>& post) {
    FakePlugin fake;
    auto ev = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(pluginValue),
                               ApplyMode::Set, 1.0, std::nullopt, post))),
        {});
    REQUIRE(ev.ok());
    return ev.value().evaluate_bake(testPoint());
}

// ---------------------------------------------------------------------------
// Test parse hook (ParamValue -> public plugin Params structs). Stands in for
// the C1 YAML adapter; never substitutes defaults silently: missing keys keep
// struct defaults only where the plugin's own defaults apply.
// ---------------------------------------------------------------------------

double rawNum(const ParamValue& raw, const char* key, double def) {
    const ParamValue* v = raw.find(key);
    return (v != nullptr && v->is_number()) ? v->as_number() : def;
}

Result<ParamsPtr> testParseParams(const NoisePlugin& plugin, const ParamValue& raw) {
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
    if (id == "ridged_simplex" || id == "simplex" || id == "perlin" ||
        id == "value") {
        // All four share the same public field layout.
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
    if (id == "fake") {
        auto p = std::make_unique<FakeParams>();
        p->value = rawNum(raw, "value", 0.0);
        return Result<ParamsPtr>::success(std::move(p));
    }
    return Result<ParamsPtr>::failure("test hook: unknown plugin '" +
                                      std::string(id) + "'");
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
    MaskSpec boundary = makeMask("distance_to_boundary",
                                 pmap({{"target", pstr("convergent")},
                                       {"max_distance", pnum(800.0)}}),
                                 "quadratic");
    ridge_boost.apply.mask = boundary;

    NoiseLayerSpec micro_detail;
    micro_detail.id = "micro_detail";
    micro_detail.type = "micro_ridges";
    micro_detail.stage = Stage::Runtime;
    micro_detail.seed = 0x200;
    micro_detail.apply.mode = ApplyMode::Add;
    micro_detail.apply.weight = 0.15;
    micro_detail.apply.mask = makeMask("elevation_range",
                                       pmap({{"min", pnum(100.0)},
                                             {"max", pnum(2500.0)}}));

    cfg.layers = {base_folds, ridge_boost, micro_detail};

    // §6.3 example range is mandatory (spec errata [G], Fix-R4 M1): terrace
    // works on height values 0..4000, so min/max must be explicit.
    cfg.post = {makePost("terrace", 0.3,
                         pmap({{"steps", pnum(8.0)}, {"min", pnum(0.0)},
                               {"max", pnum(4000.0)}})),
                makePost("clamp", 1.0,
                         pmap({{"min", pnum(0.0)}, {"max", pnum(4000.0)}}))};
    return cfg;
}

CompileOptions testCompileOptions() {
    CompileOptions opts;
    opts.parse_params = testParseParams;
    return opts;
}

ValidationContext testValidationContext() {
    ValidationContext ctx;
    ctx.require_plugin_params = true;
    ctx.warp_plugin = [](std::string_view type) -> const NoisePlugin* {
        if (type == "curl_warp") return regFind("curl");
        return nullptr;
    };
    return ctx;
}

EvaluatorOptions baseWarpOptions(const CurlParams& curlParams, double amplitude) {
    EvaluatorOptions eo;
    ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = regFind("curl");
    rw.params = &curlParams;
    rw.amplitude = amplitude;
    eo.resolved_warps = {rw};
    return eo;
}

// ===========================================================================
// End-to-end
// ===========================================================================

TEST_CASE("evaluator e2e: 6.3 base compiles, validates, evaluates deterministically") {
    auto compiled = NoiseStackCompiler::compile(makeBaseConfig(), testCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());
    CompiledPlan& plan = compiled.value();

    auto validated = validate_plan(plan, testValidationContext());
    REQUIRE(validated.ok());

    CurlParams curlParams;
    curlParams.frequency = 0.005;
    curlParams.amplitude = 50.0;
    EvaluatorOptions eo = baseWarpOptions(curlParams, curlParams.amplitude);

    auto created = NoiseStackEvaluator::create(std::move(plan), eo);
    REQUIRE(created.ok());
    const NoiseStackEvaluator& ev = created.value();
    CHECK(ev.layer_count() == 3);
    CHECK(ev.warp_count() == 1);

    const CylCoord p{1.0, 0.4, 0.0};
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
    // B16 holds up to final float rounding: runtime is full - bake computed
    // in double, each contribution is rounded to float separately.
    CHECK(approxEq(static_cast<double>(bake1) + static_cast<double>(rt1),
               static_cast<double>(full1), 1e-5));
    CHECK(std::isfinite(ev.apply_stack_post(full1)));
    CHECK(ev.plan().map_id == "base");
}

TEST_CASE("evaluator e2e: tier masks work at more points (B16 across grid)") {
    auto cfg = makeBaseConfig();
    // Activate the runtime detail layer in the synthetic range.
    cfg.layers[2].apply.mask = makeMask("elevation_range",
                                        pmap({{"min", pnum(-10.0)},
                                              {"max", pnum(10.0)}}));
    auto compiled = NoiseStackCompiler::compile(cfg, testCompileOptions(), 0xBEEF);
    REQUIRE(compiled.ok());
    CurlParams curlParams;
    EvaluatorOptions eo = baseWarpOptions(curlParams, 25.0);
    auto created = NoiseStackEvaluator::create(std::move(compiled.value()), eo);
    REQUIRE(created.ok());
    const auto& ev = created.value();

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
            // B16 up to final float rounding of bake/runtime/full.
            CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                       static_cast<double>(full), 1e-4));
            if (std::fabs(static_cast<double>(rt)) > 1e-6) ++runtime_nonzero;
        }
    }
    CHECK(runtime_nonzero > 0);
}

TEST_CASE("evaluator e2e: generator_seed changes stack output") {
    auto c1 = NoiseStackCompiler::compile(makeBaseConfig(), testCompileOptions(), 1);
    auto c2 = NoiseStackCompiler::compile(makeBaseConfig(), testCompileOptions(), 2);
    REQUIRE(c1.ok());
    REQUIRE(c2.ok());
    CurlParams cp;
    auto e1 = NoiseStackEvaluator::create(std::move(c1.value()), baseWarpOptions(cp, cp.amplitude));
    auto e2 = NoiseStackEvaluator::create(std::move(c2.value()), baseWarpOptions(cp, cp.amplitude));
    REQUIRE(e1.ok());
    REQUIRE(e2.ok());
    const CylCoord p{1.0, 0.4, 0.0};
    const float a = e1.value().evaluate_bake(p);
    const float b = e2.value().evaluate_bake(p);
    CHECK(std::isfinite(a));
    CHECK(std::isfinite(b));
    CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) > 1e-6);
}

TEST_CASE("evaluator: constant layer seed changes gabor output") {
    auto cfg = makeBaseConfig();
    cfg.layers[1].seed = 0x100;
    auto c1 = NoiseStackCompiler::compile(cfg, testCompileOptions(), 99);
    REQUIRE(c1.ok());
    cfg.layers[1].seed = 0x200;
    auto c2 = NoiseStackCompiler::compile(cfg, testCompileOptions(), 99);
    REQUIRE(c2.ok());
    CurlParams cp;
    auto e1 = NoiseStackEvaluator::create(std::move(c1.value()), baseWarpOptions(cp, 0.0));
    auto e2 = NoiseStackEvaluator::create(std::move(c2.value()), baseWarpOptions(cp, 0.0));
    REQUIRE(e1.ok());
    REQUIRE(e2.ok());
    const CylCoord p{1.0, 0.4, 0.0};
    CHECK(e1.value().evaluate_bake(p) != e2.value().evaluate_bake(p));
}

// ===========================================================================
// Domain warp
// ===========================================================================

TEST_CASE("evaluator warp: curl warp changes output; amplitude 0 equals no warp") {
    auto withWarpCfg = makeBaseConfig();
    auto noWarpCfg = makeBaseConfig();
    noWarpCfg.domain_warp.clear();

    auto cWarp = NoiseStackCompiler::compile(withWarpCfg, testCompileOptions(), 0xBEEF);
    auto cWarpZero = NoiseStackCompiler::compile(withWarpCfg, testCompileOptions(), 0xBEEF);
    auto cNo = NoiseStackCompiler::compile(noWarpCfg, testCompileOptions(), 0xBEEF);
    REQUIRE(cWarp.ok());
    REQUIRE(cWarpZero.ok());
    REQUIRE(cNo.ok());

    CurlParams curlParams;
    curlParams.frequency = 0.005;
    curlParams.amplitude = 50.0;

    auto eWarp = NoiseStackEvaluator::create(std::move(cWarp.value()),
                                             baseWarpOptions(curlParams, 50.0));
    auto eZero = NoiseStackEvaluator::create(std::move(cWarpZero.value()),
                                             baseWarpOptions(curlParams, 0.0));
    auto eNo = NoiseStackEvaluator::create(std::move(cNo.value()), {});
    REQUIRE(eWarp.ok());
    REQUIRE(eZero.ok());
    REQUIRE(eNo.ok());
    CHECK(eWarp.value().warp_count() == 1);
    CHECK(eNo.value().warp_count() == 0);

    const double lons[] = {0.3, 1.0, 2.0, 4.0};
    const double lats[] = {-0.5, 0.2, 0.9};
    int changed = 0;
    for (double lon : lons) {
        for (double lat : lats) {
            const CylCoord p{lon, lat, 0.0};
            const float vWarp = eWarp.value().evaluate_bake(p);
            const float vZero = eZero.value().evaluate_bake(p);
            const float vNo = eNo.value().evaluate_bake(p);
            CHECK(std::isfinite(vWarp));
            // amplitude 0 is a pure no-op: the plugin is not called and the
            // coordinate is left untouched (evaluator warp loop skips it)
            CHECK(approxEq(vZero, vNo, 1e-6));
            if (std::fabs(static_cast<double>(vWarp) - static_cast<double>(vNo)) > 1e-5)
                ++changed;
        }
    }
    CHECK(changed > 0);
}

TEST_CASE("evaluator warp: deterministic and keeps lon in [0, 2pi), lat clamped") {
    ProbePlugin probe;
    DomainWarpSpec w;
    w.type = "curl_warp";
    auto plan = makePlan(7, layerList(makeLayer("probe", &probe, Stage::Bake,
                                       probeParams(1.0), ApplyMode::Set, 1.0)),
                         {}, {w});
    CurlParams cp;
    cp.frequency = 0.005;
    cp.amplitude = 200.0;  // large but bounded by displacement clamp
    auto ev = mustCreate(std::move(plan), baseWarpOptions(cp, 200.0));

    int changed = 0;
    for (double lon : {0.001, 0.5, 1.5, 3.0, 6.28}) {
        for (double lat : {-1.5, 0.0, 1.5}) {
            const CylCoord p{lon, lat, 0.0};
            (void)ev.evaluate_bake(p);
            const CylCoord c1 = probe.last_coord;
            CHECK(c1.lon >= 0.0);
            CHECK(c1.lon < 2.0 * kPi);
            CHECK(c1.lat >= -kPi / 2.0 - 1e-12);
            CHECK(c1.lat <= kPi / 2.0 + 1e-12);
            CHECK(c1.z == 0.0);
            CHECK(std::isfinite(c1.lon));
            CHECK(std::isfinite(c1.lat));
            if (c1.lon != p.lon || c1.lat != p.lat) ++changed;
            (void)ev.evaluate_bake(p);
            CHECK(probe.last_coord.lon == c1.lon);
            CHECK(probe.last_coord.lat == c1.lat);
        }
    }
    CHECK(changed > 0);
}

TEST_CASE("evaluator warp: amplitude 0 skips warp plugin and preserves coordinates") {
    ProbePlugin layerProbe;
    WarpProbePlugin warpProbe;
    WarpProbeParams wp;
    wp.value = 0.5;

    DomainWarpSpec w;
    w.type = "warp_probe";
    auto plan = makePlan(0, layerList(makeLayer("probe", &layerProbe, Stage::Bake,
                                       probeParams(1.0), ApplyMode::Set, 1.0)),
                         {}, {w});

    EvaluatorOptions eo;
    ResolvedWarp rw;
    rw.type = "warp_probe";
    rw.plugin = &warpProbe;
    rw.params = &wp;
    rw.amplitude = 0.0;
    eo.resolved_warps = {rw};
    auto ev = mustCreate(std::move(plan), eo);

    // Non-canonical lon: amplitude 0 must neither call the warp plugin nor
    // wrap/clamp the coordinate passed to layers.
    const CylCoord p{7.0, 0.2, 0.0};
    (void)ev.evaluate_bake(p);
    CHECK(warpProbe.calls == 0);
    CHECK(layerProbe.last_coord.lon == 7.0);
    CHECK(layerProbe.last_coord.lat == 0.2);
    CHECK(layerProbe.last_coord.z == 0.0);
}

TEST_CASE("evaluator warp: curl seam at lon 0/2pi is continuous and not saturated") {
    ProbePlugin probe;
    DomainWarpSpec w;
    w.type = "curl_warp";
    auto plan = makePlan(7, layerList(makeLayer("probe", &probe, Stage::Bake,
                                       probeParams(1.0), ApplyMode::Set, 1.0)),
                         {}, {w});
    CurlParams cp;
    cp.frequency = 0.005;
    cp.amplitude = 50.0;
    auto ev = mustCreate(std::move(plan), baseWarpOptions(cp, 50.0));

    const double twoPi = 2.0 * kPi;
    const double eps = 1e-6;
    auto wrapSigned = [&](double d) {
        d = std::fmod(d, twoPi);
        if (d > kPi) d -= twoPi;
        if (d < -kPi) d += twoPi;
        return d;
    };

    for (double lat : {0.0, 0.4, -0.7}) {
        // Exactly at the seam: lon 0 and 2pi map to the same warped point.
        (void)ev.evaluate_bake(CylCoord{0.0, lat, 0.0});
        const CylCoord c0 = probe.last_coord;
        (void)ev.evaluate_bake(CylCoord{twoPi, lat, 0.0});
        const CylCoord c2 = probe.last_coord;
        CHECK(c0.lon >= 0.0);
        CHECK(c0.lon < twoPi);
        CHECK(c2.lon >= 0.0);
        CHECK(c2.lon < twoPi);
        CHECK(std::fabs(c0.lon - c2.lon) < 1e-5);
        CHECK(std::fabs(c0.lat - c2.lat) < 1e-5);

        // Approaching the seam from both sides stays continuous.
        (void)ev.evaluate_bake(CylCoord{eps, lat, 0.0});
        const CylCoord ca = probe.last_coord;
        (void)ev.evaluate_bake(CylCoord{twoPi - eps, lat, 0.0});
        const CylCoord cb = probe.last_coord;
        const double seam_dlon = std::fabs(wrapSigned(ca.lon - cb.lon));
        CHECK(seam_dlon < 1e-3);
        CHECK(std::fabs(ca.lat - cb.lat) < 1e-3);

        // Displacement is bounded but strictly below the +-0.5 rad clamp:
        // the seam does not saturate into a full-clamp band.
        const double dispLonA = wrapSigned(ca.lon - eps);
        const double dispLonB = wrapSigned(cb.lon - (twoPi - eps));
        const double dispLatA = ca.lat - lat;
        const double dispLatB = cb.lat - lat;
        CHECK(std::fabs(dispLonA) < 0.49);
        CHECK(std::fabs(dispLonB) < 0.49);
        CHECK(std::fabs(dispLatA) < 0.49);
        CHECK(std::fabs(dispLatB) < 0.49);
        CHECK(std::fabs(dispLonA - dispLonB) < 1e-3);
    }
}

TEST_CASE("evaluator seam: base stack evaluate_bake periodic/continuous across lon 0/2pi (W19 F1)") {
    const double twoPi = 2.0 * kPi;
    const double eps = 1e-6;
    auto checkSeam = [&](const NoiseStackEvaluator& ev, const char* what) {
        for (double lat : {0.0, 0.4, -0.7, 1.2}) {
            INFO(what << " lat=" << lat);
            const float at0 = ev.evaluate_bake(CylCoord{0.0, lat, 0.0});
            const float at2pi = ev.evaluate_bake(CylCoord{twoPi, lat, 0.0});
            CHECK(std::isfinite(at0));
            CHECK(std::isfinite(at2pi));
            // Seam: lon = 0 and lon = 2*pi evaluate the same periodic field.
            CHECK(std::fabs(static_cast<double>(at0) -
                            static_cast<double>(at2pi)) <= 1e-4);
            // No jump approaching the seam from either side.
            const float right = ev.evaluate_bake(CylCoord{eps, lat, 0.0});
            const float left = ev.evaluate_bake(CylCoord{twoPi - eps, lat, 0.0});
            CHECK(std::fabs(static_cast<double>(right) -
                            static_cast<double>(at0)) <= 1e-3);
            CHECK(std::fabs(static_cast<double>(left) -
                            static_cast<double>(at2pi)) <= 1e-3);
            CHECK(std::fabs(static_cast<double>(right) -
                            static_cast<double>(left)) <= 1e-3);
        }
    };

    // §6.3 base fixture (gabor + ridged_simplex, curl domain warp resolved).
    {
        auto compiled =
            NoiseStackCompiler::compile(makeBaseConfig(), testCompileOptions(), 0xBEEF);
        REQUIRE(compiled.ok());
        CurlParams curlParams;
        auto created = NoiseStackEvaluator::create(
            std::move(compiled.value()),
            baseWarpOptions(curlParams, curlParams.amplitude));
        REQUIRE(created.ok());
        checkSeam(created.value(), "base+curl-warp");
    }
    // Noise-only stack (domain_warp removed): isolates the plugin kernels.
    {
        auto cfg = makeBaseConfig();
        cfg.domain_warp.clear();
        auto compiled =
            NoiseStackCompiler::compile(cfg, testCompileOptions(), 0xBEEF);
        REQUIRE(compiled.ok());
        auto created = NoiseStackEvaluator::create(std::move(compiled.value()), {});
        REQUIRE(created.ok());
        checkSeam(created.value(), "base-noise-only");
    }
}

TEST_CASE("evaluator warp: resolve_warp callback and resolution failures") {
    DomainWarpSpec w;
    w.type = "curl_warp";

    FakePlugin fake;
    auto makeLayers = [&]() {
        return layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                                   ApplyMode::Set, 1.0));
    };

    CurlParams cp;
    const NoisePlugin* curl = regFind("curl");

    // Callback success.
    {
        EvaluatorOptions eo;
        eo.resolve_warp = [&](std::string_view type) -> Result<ResolvedWarp> {
            if (type != "curl_warp")
                return Result<ResolvedWarp>::failure("unknown warp type");
            ResolvedWarp rw;
            rw.type = std::string(type);
            rw.plugin = curl;
            rw.params = &cp;
            rw.amplitude = 10.0;
            return Result<ResolvedWarp>::success(rw);
        };
        auto ev = NoiseStackEvaluator::create(makePlan(0, makeLayers(), {}, {w}), eo);
        REQUIRE(ev.ok());
        CHECK(ev.value().warp_count() == 1);
    }
    // Callback failure propagates.
    {
        EvaluatorOptions eo;
        eo.resolve_warp = [](std::string_view) -> Result<ResolvedWarp> {
            return Result<ResolvedWarp>::failure("boom");
        };
        const std::string err =
            createError(makePlan(0, makeLayers(), {}, {w}), eo);
        CHECK(err.find("boom") != std::string::npos);
        CHECK(err.find("curl_warp") != std::string::npos);
    }
    // No resolver / no matching entry.
    {
        const std::string err = createError(makePlan(0, makeLayers(), {}, {w}), {});
        CHECK(err.find("no resolved warp") != std::string::npos);
    }
    // Null plugin.
    {
        EvaluatorOptions eo;
        ResolvedWarp rw;
        rw.type = "curl_warp";
        rw.plugin = nullptr;
        rw.params = &cp;
        rw.amplitude = 1.0;
        eo.resolved_warps = {rw};
        CHECK(createError(makePlan(0, makeLayers(), {}, {w}), eo).find(
                  "plugin is null") != std::string::npos);
    }
    // Null params.
    {
        EvaluatorOptions eo;
        ResolvedWarp rw;
        rw.type = "curl_warp";
        rw.plugin = curl;
        rw.params = nullptr;
        rw.amplitude = 1.0;
        eo.resolved_warps = {rw};
        CHECK(createError(makePlan(0, makeLayers(), {}, {w}), eo).find(
                  "params are null") != std::string::npos);
    }
    // Non-warp plugin (gabor: BakeOnly, contains_warp() == false).
    {
        EvaluatorOptions eo;
        ResolvedWarp rw;
        rw.type = "curl_warp";
        rw.plugin = regFind("gabor");
        const GaborParams gp;
        rw.params = &gp;
        rw.amplitude = 1.0;
        eo.resolved_warps = {rw};
        CHECK(createError(makePlan(0, makeLayers(), {}, {w}), eo).find(
                  "not allowed as domain warp") != std::string::npos);
    }
    // Non-finite amplitude.
    {
        EvaluatorOptions eo;
        ResolvedWarp rw;
        rw.type = "curl_warp";
        rw.plugin = curl;
        rw.params = &cp;
        rw.amplitude = std::numeric_limits<double>::quiet_NaN();
        eo.resolved_warps = {rw};
        CHECK(createError(makePlan(0, makeLayers(), {}, {w}), eo).find(
                  "amplitude must be finite") != std::string::npos);
    }
    // Empty plan.warps needs no resolution.
    {
        auto ev = NoiseStackEvaluator::create(makePlan(0, makeLayers()), {});
        REQUIRE(ev.ok());
        CHECK(ev.value().warp_count() == 0);
    }
}

TEST_CASE("evaluator warp: seed_mask resolved at original point, noise sampled at warped point") {
    ProbePlugin probe;
    DomainWarpSpec w;
    w.type = "curl_warp";
    auto layer = makeLayer("probe", &probe, Stage::Bake, probeParams(1.0),
                           ApplyMode::Set, 1.0);
    layer.seed_source.kind = SeedSourceKind::Mask;
    layer.seed_source.mask.type = SeedMaskType::PlateId;
    layer.seed_source.mask.op = "xor";
    layer.seed_source.mask.salt = 0xCAFE;
    auto plan = makePlan(0x1234, layerList(std::move(layer)), {}, {w});

    FakeMaskContext ctx;
    ctx.use_plate_fn = true;
    ctx.plate_boundary_lon = 2.0;  // lon 1.0 -> plate 1

    CurlParams cp;
    cp.frequency = 0.005;
    cp.amplitude = 200.0;
    EvaluatorOptions eo = baseWarpOptions(cp, 200.0);
    eo.seed_ctx = &ctx;
    auto ev = mustCreate(std::move(plan), eo);

    (void)ev.evaluate_bake(CylCoord{1.0, 0.3, 0.0});
    const std::uint64_t expected =
        0x1234 ^ (std::uint64_t{1} ^ std::uint64_t{0xCAFE});
    CHECK(probe.last_seed == expected);
}

// ===========================================================================
// Seed routing
// ===========================================================================

TEST_CASE("evaluator seeds: pass-through, constant, mask, sentinel") {
    ProbePlugin probe;
    auto makeProbePlan = [&](SeedSource src, std::uint64_t gen) {
        auto layer = makeLayer("probe", &probe, Stage::Bake, probeParams(1.0),
                               ApplyMode::Set, 1.0);
        layer.seed_source = std::move(src);
        return makePlan(gen, layerList(std::move(layer)));
    };

    // Pass-through.
    {
        auto ev = mustCreate(makeProbePlan(SeedSource{}, 0x1234));
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == 0x1234);
    }
    // Constant seed: generator_seed XOR constant.
    {
        SeedSource src;
        src.kind = SeedSourceKind::ConstantSeed;
        src.constant = 0x100;
        auto ev = mustCreate(makeProbePlan(src, 0x1234));
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == (0x1234u ^ 0x100u));
    }
    // Mask plate_id XOR salt with fake MaskContext.
    {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = SeedMaskType::PlateId;
        src.mask.op = "xor";
        src.mask.salt = 0xCAFE;
        auto plan = makeProbePlan(src, 0x1234);
        FakeMaskContext ctx;
        ctx.plate = 5;
        EvaluatorOptions eo;
        eo.seed_ctx = &ctx;
        auto ev = mustCreate(std::move(plan), eo);
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == (0x1234u ^ (5u ^ 0xCAFEu)));
    }
    // Null MaskContext => pass-through sentinel.
    {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = SeedMaskType::PlateId;
        src.mask.op = "xor";
        src.mask.salt = 0xCAFE;
        auto ev = mustCreate(makeProbePlan(src, 0x1234), {});
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == 0x1234);
    }
    // MaskContext returning NO_SEED_MASK => pass-through.
    {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = SeedMaskType::PlateId;
        src.mask.op = "mul";
        src.mask.salt = 0x77;
        FakeMaskContext ctx;
        ctx.plate = NO_SEED_MASK;
        EvaluatorOptions eo;
        eo.seed_ctx = &ctx;
        auto ev = mustCreate(makeProbePlan(src, 0x1234), eo);
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == 0x1234);
    }
    // generator_seed changes the resolved seed.
    {
        auto ev = mustCreate(makeProbePlan(SeedSource{}, 0x9999));
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == 0x9999);
        CHECK(probe.last_seed != 0x1234);
    }
    // Mask op add/mul combine generator_seed with mask.
    {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = SeedMaskType::PlateId;
        src.mask.op = "add";
        src.mask.salt = 2;
        FakeMaskContext ctx;
        ctx.plate = 3;
        EvaluatorOptions eo;
        eo.seed_ctx = &ctx;
        auto ev = mustCreate(makeProbePlan(src, 1000), eo);
        (void)ev.evaluate_bake(testPoint());
        CHECK(probe.last_seed == (1000u + (3u ^ 2u)));
    }
}

TEST_CASE("evaluator seeds: plate_id discontinuity at original geological position") {
    ProbePlugin probe;
    auto layer = makeLayer("probe", &probe, Stage::Bake, probeParams(1.0),
                           ApplyMode::Set, 1.0);
    layer.seed_source.kind = SeedSourceKind::Mask;
    layer.seed_source.mask.type = SeedMaskType::PlateId;
    layer.seed_source.mask.op = "xor";
    layer.seed_source.mask.salt = 0;
    auto plan = makePlan(0, layerList(std::move(layer)));

    FakeMaskContext ctx;
    ctx.use_plate_fn = true;
    ctx.plate_boundary_lon = 1.0;  // < 1.0 -> plate 1, >= 1.0 -> plate 2
    EvaluatorOptions eo;
    eo.seed_ctx = &ctx;
    auto ev = mustCreate(std::move(plan), eo);

    (void)ev.evaluate_bake(CylCoord{0.5, 0.0, 0.0});
    CHECK(probe.last_seed == 1u);
    (void)ev.evaluate_bake(CylCoord{0.999, 0.0, 0.0});
    CHECK(probe.last_seed == 1u);
    (void)ev.evaluate_bake(CylCoord{1.0, 0.0, 0.0});
    CHECK(probe.last_seed == 2u);
    (void)ev.evaluate_bake(CylCoord{2.5, 0.0, 0.0});
    CHECK(probe.last_seed == 2u);
}

TEST_CASE("evaluator seeds: create rejects invalid seed_mask op") {
    ProbePlugin probe;
    auto makeMaskPlan = [&](const std::string& op) {
        auto layer = makeLayer("probe", &probe, Stage::Bake, probeParams(1.0),
                               ApplyMode::Set, 1.0);
        layer.seed_source.kind = SeedSourceKind::Mask;
        layer.seed_source.mask.type = SeedMaskType::PlateId;
        layer.seed_source.mask.op = op;
        layer.seed_source.mask.salt = 0xCAFE;
        return makePlan(0, layerList(std::move(layer)));
    };

    const std::string err = createError(makeMaskPlan("bogus"));
    CHECK(err.find("seed_mask op") != std::string::npos);
    CHECK(err.find("bogus") != std::string::npos);
    CHECK(createError(makeMaskPlan("")).find("seed_mask op") != std::string::npos);

    for (const char* op : {"xor", "add", "mul"}) {
        auto ev = NoiseStackEvaluator::create(makeMaskPlan(op));
        CHECK(ev.ok());
    }
}

// ===========================================================================
// OrientationProvider
// ===========================================================================

TEST_CASE("evaluator orientation: default provider returns non-finite (plugin fallback)") {
    ProbePlugin probe;
    auto ev = mustCreate(makePlan(0, layerList(makeLayer("probe", &probe, Stage::Bake,
                                                probeParams(1.0), ApplyMode::Set, 1.0))));
    (void)ev.evaluate_bake(testPoint());
    CHECK(probe.calls == 1);
    CHECK_FALSE(probe.last_orientation_finite);
}

TEST_CASE("evaluator orientation: fake provider value and source forwarded") {
    ProbePlugin probe;
    FakeOrientation orient;
    orient.value = 0.75;
    EvaluatorOptions eo;
    eo.orientation = &orient;
    auto ev = mustCreate(makePlan(0, layerList(makeLayer("probe", &probe, Stage::Bake,
                                                probeParams(1.0), ApplyMode::Set, 1.0))),
                         eo);
    (void)ev.evaluate_bake(testPoint());
    CHECK(approxEq(probe.last_orientation, 0.75, 1e-12));
    CHECK(orient.last_source == "probe_source");
    CHECK(orient.calls == 1);
}

TEST_CASE("evaluator orientation: gabor anisotropic source changes value, NaN uses fallback") {
    MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "gabor_only";
    cfg.noise_types = {makeType(
        "fold_gabor", "gabor",
        pmap({{"frequency", pnum(0.02)},
              {"anisotropy", pnum(2.5)},
              {"orientation", pmap({{"source", pstr("connects_land")},
                                    {"fallback", pnum(0.4)}})}}))};
    NoiseLayerSpec layer;
    layer.id = "base_folds";
    layer.type = "fold_gabor";
    layer.stage = Stage::Bake;
    layer.apply.mode = ApplyMode::Set;
    cfg.layers = {layer};

    auto compileGabor = [&]() {
        return NoiseStackCompiler::compile(cfg, testCompileOptions(), 7);
    };

    const CylCoord p{0.4, 0.3, 0.0};

    FakeOrientation o0;
    o0.value = 0.0;
    EvaluatorOptions eo0;
    eo0.orientation = &o0;
    auto c0 = compileGabor();
    REQUIRE(c0.ok());
    auto ev0 = NoiseStackEvaluator::create(std::move(c0.value()), eo0);
    REQUIRE(ev0.ok());

    FakeOrientation o1;
    o1.value = 1.0;
    EvaluatorOptions eo1;
    eo1.orientation = &o1;
    auto c1 = compileGabor();
    REQUIRE(c1.ok());
    auto ev1 = NoiseStackEvaluator::create(std::move(c1.value()), eo1);
    REQUIRE(ev1.ok());

    FakeOrientation oFb;
    oFb.value = 0.4;  // configured fallback
    EvaluatorOptions eoFb;
    eoFb.orientation = &oFb;
    auto cFb = compileGabor();
    REQUIRE(cFb.ok());
    auto evFb = NoiseStackEvaluator::create(std::move(cFb.value()), eoFb);
    REQUIRE(evFb.ok());

    FakeOrientation oNaN;
    oNaN.value = std::numeric_limits<double>::quiet_NaN();
    EvaluatorOptions eoNaN;
    eoNaN.orientation = &oNaN;
    auto cNaN = compileGabor();
    REQUIRE(cNaN.ok());
    auto evNaN = NoiseStackEvaluator::create(std::move(cNaN.value()), eoNaN);
    REQUIRE(evNaN.ok());

    auto cDef = compileGabor();
    REQUIRE(cDef.ok());
    auto evDefault = NoiseStackEvaluator::create(std::move(cDef.value()), {});
    REQUIRE(evDefault.ok());

    const float v0 = ev0.value().evaluate_bake(p);
    const float v1 = ev1.value().evaluate_bake(p);
    const float vFb = evFb.value().evaluate_bake(p);
    const float vNaN = evNaN.value().evaluate_bake(p);
    const float vDef = evDefault.value().evaluate_bake(p);
    CHECK(std::isfinite(v0));
    CHECK(std::isfinite(v1));
    CHECK(std::fabs(static_cast<double>(v0) - static_cast<double>(v1)) > 1e-3);
    CHECK(vNaN == vFb);
    CHECK(vDef == vFb);
    CHECK(o0.last_source == "connects_land");
    CHECK(o1.calls >= 1);
}

// ===========================================================================
// apply.mode formulas
// ===========================================================================

TEST_CASE("evaluator apply set: weight 0/0.5/1 and mask scaling") {
    CHECK(approxEq(evalSet(4.0, 1.0), 4.0));
    CHECK(approxEq(evalSet(4.0, 0.0), 0.0));
    CHECK(approxEq(evalSet(4.0, 0.5), 2.0));
    MaskSpec half = makeMask("plate_id", pmap({{"plate_id", pnum(1.0)}}));
    FakeSpatialMasks sp;
    sp.plate = 1;
    CHECK(approxEq(evalSetWithMask(half, testPoint(), &sp), 2.0));  // 2 * 1
    sp.plate = 2;
    CHECK(approxEq(evalSetWithMask(half, testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator apply add: weight and mask") {
    CHECK(approxEq(evalTwo(1.0, 2.0, ApplyMode::Add, 0.0), 1.0));
    CHECK(approxEq(evalTwo(1.0, 2.0, ApplyMode::Add, 0.5), 2.0));
    CHECK(approxEq(evalTwo(1.0, 2.0, ApplyMode::Add, 1.0), 3.0));
    FakeSpatialMasks sp;
    sp.coast = 100.0;
    MaskSpec m = makeMask("distance_to_coast", pmap({{"max_distance", pnum(200.0)}}),
                          "linear");
    // mask = 0.5, weight 1 => cur = 1 + 0.5 * 2 = 2
    CHECK(approxEq(evalTwo(1.0, 2.0, ApplyMode::Add, 1.0, m, &sp), 2.0));
    sp.coast = 0.0;  // mask 1 => cur = 3
    CHECK(approxEq(evalTwo(1.0, 2.0, ApplyMode::Add, 1.0, m, &sp), 3.0));
}

TEST_CASE("evaluator apply mul: lerp(1, lv, w)") {
    CHECK(approxEq(evalTwo(4.0, 2.0, ApplyMode::Mul, 0.0), 4.0));
    CHECK(approxEq(evalTwo(4.0, 2.0, ApplyMode::Mul, 0.5), 6.0));
    CHECK(approxEq(evalTwo(4.0, 2.0, ApplyMode::Mul, 1.0), 8.0));
    MaskSpec m = makeMask("plate_id", pmap({{"plate_id", pnum(1.0)}}));
    FakeSpatialMasks sp;
    sp.plate = 1;
    // mask 1, weight 0.25 => 4 * (0.75 + 0.25*2) = 5
    CHECK(approxEq(evalTwo(4.0, 2.0, ApplyMode::Mul, 0.25, m, &sp), 5.0));
    sp.plate = 0;  // mask 0 => unchanged 4
    CHECK(approxEq(evalTwo(4.0, 2.0, ApplyMode::Mul, 1.0, m, &sp), 4.0));
}

TEST_CASE("evaluator apply blend: lerp(cur, lv, w)") {
    CHECK(approxEq(evalTwo(1.0, 3.0, ApplyMode::Blend, 0.0), 1.0));
    CHECK(approxEq(evalTwo(1.0, 3.0, ApplyMode::Blend, 0.5), 2.0));
    CHECK(approxEq(evalTwo(1.0, 3.0, ApplyMode::Blend, 1.0), 3.0));
}

TEST_CASE("evaluator apply max: lerp(cur, max(cur, lv), w)") {
    CHECK(approxEq(evalTwo(1.0, 5.0, ApplyMode::Max, 0.0), 1.0));
    CHECK(approxEq(evalTwo(1.0, 5.0, ApplyMode::Max, 0.5), 3.0));
    CHECK(approxEq(evalTwo(1.0, 5.0, ApplyMode::Max, 1.0), 5.0));
    CHECK(approxEq(evalTwo(5.0, 1.0, ApplyMode::Max, 0.5), 5.0));
    CHECK(approxEq(evalTwo(5.0, 1.0, ApplyMode::Max, 1.0), 5.0));
}

TEST_CASE("evaluator apply min: lerp(cur, min(cur, lv), w)") {
    CHECK(approxEq(evalTwo(5.0, 1.0, ApplyMode::Min, 0.0), 5.0));
    CHECK(approxEq(evalTwo(5.0, 1.0, ApplyMode::Min, 0.5), 3.0));
    CHECK(approxEq(evalTwo(5.0, 1.0, ApplyMode::Min, 1.0), 1.0));
    CHECK(approxEq(evalTwo(1.0, 5.0, ApplyMode::Min, 1.0), 1.0));
}

TEST_CASE("evaluator apply overlay: classic formula with weight lerp") {
    // base < 0.5 branch: 2 * 0.25 * 0.8 = 0.4
    CHECK(approxEq(evalTwo(0.25, 0.8, ApplyMode::Overlay, 0.0), 0.25));
    CHECK(approxEq(evalTwo(0.25, 0.8, ApplyMode::Overlay, 0.5), 0.325));
    CHECK(approxEq(evalTwo(0.25, 0.8, ApplyMode::Overlay, 1.0), 0.4));
    // base >= 0.5 branch: 1 - 2 * 0.25 * 0.8 = 0.6
    CHECK(approxEq(evalTwo(0.75, 0.2, ApplyMode::Overlay, 1.0), 0.6));
    CHECK(approxEq(evalTwo(0.75, 0.2, ApplyMode::Overlay, 0.5), 0.675));
    CHECK(approxEq(evalTwo(0.75, 0.2, ApplyMode::Overlay, 0.0), 0.75));
}

// ===========================================================================
// Post ops
// ===========================================================================

TEST_CASE("evaluator post invert: -x with weight lerp") {
    CHECK(approxEq(evalPost(3.0, {makePost("invert", 1.0)}), -3.0));
    CHECK(approxEq(evalPost(3.0, {makePost("invert", 0.0)}), 3.0));
    CHECK(approxEq(evalPost(3.0, {makePost("invert", 0.5)}), 0.0));
}

TEST_CASE("evaluator post abs: |x| with weight lerp") {
    CHECK(approxEq(evalPost(-2.0, {makePost("abs", 1.0)}), 2.0));
    CHECK(approxEq(evalPost(-2.0, {makePost("abs", 0.0)}), -2.0));
    CHECK(approxEq(evalPost(-2.0, {makePost("abs", 0.5)}), 0.0));
    CHECK(approxEq(evalPost(2.0, {makePost("abs", 1.0)}), 2.0));
}

TEST_CASE("evaluator post ridge: 1 - |x| with weight lerp") {
    CHECK(approxEq(evalPost(0.25, {makePost("ridge", 1.0)}), 0.75));
    CHECK(approxEq(evalPost(-2.0, {makePost("ridge", 1.0)}), -1.0));
    CHECK(approxEq(evalPost(0.25, {makePost("ridge", 0.0)}), 0.25));
    CHECK(approxEq(evalPost(0.25, {makePost("ridge", 0.5)}), 0.5));
}

TEST_CASE("evaluator post pow: sign-preserving power") {
    auto p2 = makePost("pow", 1.0, pmap({{"exponent", pnum(2.0)}}));
    auto p2h = makePost("pow", 0.5, pmap({{"exponent", pnum(2.0)}}));
    CHECK(approxEq(evalPost(3.0, {p2}), 9.0));
    CHECK(approxEq(evalPost(-3.0, {p2}), -9.0));
    CHECK(approxEq(evalPost(0.0, {p2}), 0.0));
    CHECK(approxEq(evalPost(3.0, {p2h}), 6.0));
}

TEST_CASE("evaluator post clamp: min/max and weight lerp") {
    auto cl = makePost("clamp", 1.0, pmap({{"min", pnum(-1.0)}, {"max", pnum(1.0)}}));
    auto clh = makePost("clamp", 0.5, pmap({{"min", pnum(-1.0)}, {"max", pnum(1.0)}}));
    CHECK(approxEq(evalPost(5.0, {cl}), 1.0));
    CHECK(approxEq(evalPost(0.5, {cl}), 0.5));
    CHECK(approxEq(evalPost(-5.0, {cl}), -1.0));
    CHECK(approxEq(evalPost(5.0, {clh}), 3.0));
}

TEST_CASE("evaluator post terrace: range mandatory, height-scale steps visible") {
    // Explicit unitary range (former default [0,1], now mandatory).
    auto t4 = makePost("terrace", 1.0,
                       pmap({{"steps", pnum(4.0)}, {"min", pnum(0.0)},
                             {"max", pnum(1.0)}}));
    auto t4h = makePost("terrace", 0.5,
                        pmap({{"steps", pnum(4.0)}, {"min", pnum(0.0)},
                              {"max", pnum(1.0)}}));
    CHECK(approxEq(evalPost(0.6, {t4}), 0.5));
    CHECK(approxEq(evalPost(0.3, {t4}), 0.25));
    CHECK(approxEq(evalPost(1.0, {t4}), 1.0));
    CHECK(approxEq(evalPost(0.0, {t4}), 0.0));
    CHECK(approxEq(evalPost(0.6, {t4h}), 0.55));

    auto tr = makePost("terrace", 1.0,
                       pmap({{"steps", pnum(5.0)}, {"min", pnum(0.0)},
                             {"max", pnum(10.0)}}));
    CHECK(approxEq(evalPost(7.0, {tr}), 6.0));
    CHECK(approxEq(evalPost(3.0, {tr}), 2.0));
    CHECK(approxEq(evalPost(10.0, {tr}), 10.0));

    // §6.3 height-scale terrace: steps 8 over 0..4000 => 500 m steps. Two
    // nearby heights inside one step collapse to the same terrace value, while
    // the op is visibly active (|x - terraced| is order 100, not inert).
    auto ht = makePost("terrace", 1.0,
                       pmap({{"steps", pnum(8.0)}, {"min", pnum(0.0)},
                             {"max", pnum(4000.0)}}));
    CHECK(approxEq(evalPost(600.0, {ht}), 500.0));
    CHECK(approxEq(evalPost(620.0, {ht}), 500.0));
    CHECK(approxEq(evalPost(900.0, {ht}), 500.0));
    CHECK(approxEq(evalPost(1000.0, {ht}), 1000.0));
    CHECK(std::fabs(evalPost(600.0, {ht}) - 600.0) > 50.0);

    // Weighted 0.3 form from §6.3 example (lerp keeps the step visible).
    auto htw = makePost("terrace", 0.3,
                        pmap({{"steps", pnum(8.0)}, {"min", pnum(0.0)},
                              {"max", pnum(4000.0)}}));
    CHECK(approxEq(evalPost(600.0, {htw}), 600.0 * 0.7 + 500.0 * 0.3));
    CHECK(approxEq(evalPost(620.0, {htw}), 620.0 * 0.7 + 500.0 * 0.3));
    CHECK(std::fabs(evalPost(600.0, {htw}) - 600.0) > 20.0);

    // Same terrace as stack.post on final heights: plateau at 500 for both
    // 600 and 620, next step at 1000.
    FakePlugin fake;
    auto ev = mustCreate(makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                               ApplyMode::Set, 1.0)),
        {makePost("terrace", 1.0, pmap({{"steps", pnum(8.0)}, {"min", pnum(0.0)},
                                        {"max", pnum(4000.0)}}))}));
    CHECK(approxEq(ev.apply_stack_post(600.0f), 500.0, 1e-3));
    CHECK(approxEq(ev.apply_stack_post(620.0f), 500.0, 1e-3));
    CHECK(approxEq(ev.apply_stack_post(1000.0f), 1000.0, 1e-3));
}

TEST_CASE("evaluator post bump: gaussian with amplitude and weight") {
    auto b = makePost("bump", 1.0, pmap({{"center", pnum(0.0)}, {"width", pnum(1.0)}}));
    auto bh = makePost("bump", 0.5, pmap({{"center", pnum(0.0)}, {"width", pnum(1.0)}}));
    CHECK(approxEq(evalPost(0.0, {b}), 1.0));
    CHECK(approxEq(evalPost(1.0, {b}), 1.0 + std::exp(-0.5)));
    CHECK(approxEq(evalPost(0.0, {bh}), 0.5));
    auto ba = makePost("bump", 1.0, pmap({{"center", pnum(0.0)}, {"width", pnum(1.0)},
                                          {"amplitude", pnum(2.0)}}));
    CHECK(approxEq(evalPost(0.0, {ba}), 2.0));
}

TEST_CASE("evaluator post smoothstep: edge0/edge1 and min/max alias") {
    auto ss = makePost("smoothstep", 1.0, pmap({{"edge0", pnum(0.0)}, {"edge1", pnum(2.0)}}));
    auto ssh = makePost("smoothstep", 0.5, pmap({{"edge0", pnum(0.0)}, {"edge1", pnum(2.0)}}));
    auto ssa = makePost("smoothstep", 1.0, pmap({{"min", pnum(0.0)}, {"max", pnum(2.0)}}));
    CHECK(approxEq(evalPost(0.0, {ss}), 0.0));
    CHECK(approxEq(evalPost(1.0, {ss}), 0.5));
    CHECK(approxEq(evalPost(2.0, {ss}), 1.0));
    CHECK(approxEq(evalPost(-1.0, {ss}), 0.0));
    CHECK(approxEq(evalPost(3.0, {ss}), 1.0));
    CHECK(approxEq(evalPost(2.0, {ssh}), 1.5));
    CHECK(approxEq(evalPost(1.0, {ssa}), 0.5));
}

TEST_CASE("evaluator post scale and bias") {
    CHECK(approxEq(evalPost(3.0, {makePost("scale", 1.0, pmap({{"factor", pnum(2.0)}}))}), 6.0));
    CHECK(approxEq(evalPost(3.0, {makePost("scale", 0.5, pmap({{"factor", pnum(2.0)}}))}), 4.5));
    CHECK(approxEq(evalPost(3.0, {makePost("scale", 1.0, pmap({{"factor", pnum(0.0)}}))}), 0.0));
    CHECK(approxEq(evalPost(3.0, {makePost("bias", 1.0, pmap({{"bias", pnum(2.0)}}))}), 5.0));
    CHECK(approxEq(evalPost(3.0, {makePost("bias", 0.5, pmap({{"bias", pnum(2.0)}}))}), 4.0));
    CHECK(approxEq(evalPost(3.0, {makePost("bias", 0.0, pmap({{"bias", pnum(2.0)}}))}), 3.0));
}

TEST_CASE("evaluator post: weight 0 identity / weight 0.5 midpoint for all 10 ops") {
    struct Case {
        const char* op;
        ParamValue params;
        double x;
    };
    const Case cases[] = {
        {"invert", ParamValue::map(), 2.0},
        {"abs", ParamValue::map(), -2.0},
        {"ridge", ParamValue::map(), 0.25},
        {"pow", pmap({{"exponent", pnum(2.0)}}), 2.0},
        {"clamp", pmap({{"min", pnum(0.0)}, {"max", pnum(1.0)}}), 5.0},
        {"terrace", pmap({{"steps", pnum(4.0)}, {"min", pnum(0.0)},
                          {"max", pnum(1.0)}}), 0.6},
        {"bump", pmap({{"center", pnum(0.0)}, {"width", pnum(1.0)}}), 0.0},
        {"smoothstep", pmap({{"edge0", pnum(0.0)}, {"edge1", pnum(2.0)}}), 1.5},
        {"scale", pmap({{"factor", pnum(3.0)}}), 2.0},
        {"bias", pmap({{"bias", pnum(1.5)}}), 2.0},
    };
    for (const auto& c : cases) {
        const double v0 = evalPost(c.x, {makePost(c.op, 0.0, c.params)});
        const double v1 = evalPost(c.x, {makePost(c.op, 1.0, c.params)});
        const double vh = evalPost(c.x, {makePost(c.op, 0.5, c.params)});
        CHECK(approxEq(v0, c.x, 1e-6));
        CHECK(approxEq(vh, 0.5 * (c.x + v1), 1e-5));
    }
}

// ===========================================================================
// Masks
// ===========================================================================

TEST_CASE("evaluator masks: none and plate_id") {
    FakeSpatialMasks sp;
    sp.plate = 7;
    CHECK(approxEq(evalSetWithMask(makeMask("none"), testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(makeMask("plate_id", pmap({{"plate_id", pnum(7.0)}})),
                               testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(makeMask("plate_id", pmap({{"plate_id", pnum(8.0)}})),
                               testPoint(), &sp), 0.0));
    CHECK(approxEq(evalSetWithMask(makeMask("plate_id", pmap({{"id", pnum(7.0)}})),
                               testPoint(), &sp), 2.0));
}

TEST_CASE("evaluator masks: plate_type single and sequence") {
    FakeSpatialMasks sp;
    sp.plate_type = "oceanic";
    CHECK(approxEq(evalSetWithMask(makeMask("plate_type", pmap({{"type", pstr("oceanic")}})),
                               testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(makeMask("plate_type", pmap({{"type", pstr("continental")}})),
                               testPoint(), &sp), 0.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("plate_type",
                            pmap({{"types", pseq({pstr("a"), pstr("oceanic")})}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("plate_type", pmap({{"types", pseq({pstr("a"), pstr("b")})}})),
                   testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: distance_to_boundary and all four falloffs") {
    FakeSpatialMasks sp;
    sp.boundary = 400.0;
    auto weightAt = [&](const char* falloff) {
        MaskSpec m = makeMask("distance_to_boundary",
                              pmap({{"target", pstr("convergent")},
                                    {"max_distance", pnum(800.0)}}),
                              falloff);
        return evalSetWithMask(m, testPoint(), &sp) / 2.0;
    };
    CHECK(approxEq(weightAt("linear"), 0.5));
    CHECK(approxEq(weightAt("quadratic"), 0.25));
    CHECK(approxEq(weightAt("smoothstep"), 0.5));
    CHECK(approxEq(weightAt("exp"), 0.119202922022, 1e-6));
    CHECK(sp.last_target == "convergent");

    // Edges: d=0 -> 1, d>=max -> 0, negative -> clamp to 1, NaN -> 0.
    sp.boundary = 0.0;
    CHECK(approxEq(weightAt("linear"), 1.0));
    sp.boundary = 800.0;
    CHECK(approxEq(weightAt("linear"), 0.0));
    sp.boundary = 2000.0;
    CHECK(approxEq(weightAt("linear"), 0.0));
    sp.boundary = -100.0;
    CHECK(approxEq(weightAt("linear"), 1.0));
    sp.boundary = std::numeric_limits<double>::quiet_NaN();
    CHECK(approxEq(weightAt("linear"), 0.0));

    // Default target is "any"; empty falloff defaults to linear.
    sp.boundary = 400.0;
    MaskSpec m = makeMask("distance_to_boundary", pmap({{"max_distance", pnum(800.0)}}));
    CHECK(approxEq(evalSetWithMask(m, testPoint(), &sp) / 2.0, 0.5));
    CHECK(sp.last_target == "any");
}

TEST_CASE("evaluator masks: distance_to_coast") {
    FakeSpatialMasks sp;
    sp.coast = 100.0;
    CHECK(approxEq(evalSetWithMask(
                   makeMask("distance_to_coast", pmap({{"max_distance", pnum(200.0)}}),
                            "linear"),
                   testPoint(), &sp), 1.0));  // mask 0.5 * lv 2
    CHECK(approxEq(evalSetWithMask(
                   makeMask("distance_to_coast", pmap({{"max_distance", pnum(200.0)}}),
                            "quadratic"),
                   testPoint(), &sp), 0.5));  // mask 0.25 * 2
    sp.coast = std::numeric_limits<double>::infinity();
    CHECK(approxEq(evalSetWithMask(
                   makeMask("distance_to_coast", pmap({{"max_distance", pnum(200.0)}})),
                   testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: elevation_range uses current accumulated value") {
    FakePlugin f1;
    FakePlugin f2;
    MaskSpec m = makeMask("elevation_range",
                          pmap({{"min", pnum(100.0)}, {"max", pnum(1000.0)}}));
    {
        auto ev = NoiseStackEvaluator::create(
            makePlan(0, layerList(makeLayer("base", &f1, Stage::Bake, fakeParams(500.0),
                                   ApplyMode::Set, 1.0),
                         makeLayer("detail", &f2, Stage::Bake, fakeParams(10.0),
                                   ApplyMode::Add, 1.0, m))),
            {});
        REQUIRE(ev.ok());
        CHECK(approxEq(ev.value().evaluate_bake(testPoint()), 510.0));
    }
    MaskSpec m_out = makeMask("elevation_range",
                              pmap({{"min", pnum(600.0)}, {"max", pnum(1000.0)}}));
    {
        auto ev = NoiseStackEvaluator::create(
            makePlan(0, layerList(makeLayer("base", &f1, Stage::Bake, fakeParams(500.0),
                                   ApplyMode::Set, 1.0),
                         makeLayer("detail", &f2, Stage::Bake, fakeParams(10.0),
                                   ApplyMode::Add, 1.0, m_out))),
            {});
        REQUIRE(ev.ok());
        CHECK(approxEq(ev.value().evaluate_bake(testPoint()), 500.0));
    }
    // On the first layer cur == 0: range 0..0 passes, range 1..2 does not.
    FakeSpatialMasks sp;
    CHECK(approxEq(evalSetWithMask(
                   makeMask("elevation_range", pmap({{"min", pnum(0.0)},
                                                     {"max", pnum(0.0)}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("elevation_range", pmap({{"min", pnum(1.0)},
                                                     {"max", pnum(2.0)}})),
                   testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: latitude in degrees, inclusive bounds") {
    FakeSpatialMasks sp;
    MaskSpec m = makeMask("latitude", pmap({{"min", pnum(20.0)}, {"max", pnum(40.0)}}));
    CylCoord p = testPoint();
    p.lat = 30.0 * kPi / 180.0;
    CHECK(approxEq(evalSetWithMask(m, p, &sp), 2.0));
    p.lat = 20.0 * kPi / 180.0;
    CHECK(approxEq(evalSetWithMask(m, p, &sp), 2.0));
    p.lat = 40.0 * kPi / 180.0;
    CHECK(approxEq(evalSetWithMask(m, p, &sp), 2.0));
    p.lat = 50.0 * kPi / 180.0;
    CHECK(approxEq(evalSetWithMask(m, p, &sp), 0.0));
    p.lat = -30.0 * kPi / 180.0;
    CHECK(approxEq(evalSetWithMask(m, p, &sp), 0.0));
}

TEST_CASE("evaluator masks: biome single and sequence") {
    FakeSpatialMasks sp;
    sp.biome = "desert";
    CHECK(approxEq(evalSetWithMask(makeMask("biome", pmap({{"biome", pstr("desert")}})),
                               testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(makeMask("biome", pmap({{"biome", pstr("tundra")}})),
                               testPoint(), &sp), 0.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("biome", pmap({{"biomes", pseq({pstr("tundra"), pstr("desert")})}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("biome", pmap({{"biomes", pseq({pstr("tundra"), pstr("taiga")})}})),
                   testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: chunk_coord hash number and string") {
    FakeSpatialMasks sp;
    sp.chunk = 3735928559ULL;  // 0xDEADBEEF
    CHECK(approxEq(evalSetWithMask(
                   makeMask("chunk_coord", pmap({{"hash", pnum(3735928559.0)}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("chunk_coord", pmap({{"hash", pstr("3735928559")}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(makeMask("chunk_coord", pmap({{"hash", pnum(123.0)}})),
                               testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: field name, nonzero and range variants") {
    FakeSpatialMasks sp;
    sp.field = 5.0;
    CHECK(approxEq(evalSetWithMask(makeMask("field", pmap({{"name", pstr("elev")}})),
                               testPoint(), &sp), 2.0));
    CHECK(sp.last_field == "elev");
    sp.field = 0.0;
    CHECK(approxEq(evalSetWithMask(makeMask("field", pmap({{"field", pstr("elev2")}})),
                               testPoint(), &sp), 0.0));
    CHECK(sp.last_field == "elev2");
    sp.field = 5.0;
    CHECK(approxEq(evalSetWithMask(
                   makeMask("field", pmap({{"name", pstr("elev")},
                                           {"min", pnum(3.0)}, {"max", pnum(6.0)}})),
                   testPoint(), &sp), 2.0));
    CHECK(approxEq(evalSetWithMask(
                   makeMask("field", pmap({{"name", pstr("elev")},
                                           {"min", pnum(6.0)}, {"max", pnum(10.0)}})),
                   testPoint(), &sp), 0.0));
    sp.field = std::numeric_limits<double>::quiet_NaN();
    CHECK(approxEq(evalSetWithMask(makeMask("field", pmap({{"name", pstr("elev")}})),
                               testPoint(), &sp), 0.0));
}

TEST_CASE("evaluator masks: composites all/any/not/blend") {
    FakeSpatialMasks sp;
    sp.coast = 100.0;
    sp.plate_type = "continental";
    sp.plate = 9;

    MaskSpec frac = makeMask("distance_to_coast",
                             pmap({{"max_distance", pnum(200.0)}}), "linear");  // 0.5
    MaskSpec one = makeMask("plate_type", pmap({{"type", pstr("continental")}}));  // 1
    MaskSpec zero = makeMask("plate_id", pmap({{"plate_id", pnum(1.0)}}));  // 0

    auto weight = [&](const MaskSpec& m) {
        return evalSetWithMask(m, testPoint(), &sp) / 2.0;
    };

    MaskSpec all;
    all.type = "all";
    all.children = {frac, one};
    CHECK(approxEq(weight(all), 0.5));

    MaskSpec any;
    any.type = "any";
    any.children = {frac, one};
    CHECK(approxEq(weight(any), 1.0));

    MaskSpec any2;
    any2.type = "any";
    any2.children = {frac, zero};
    CHECK(approxEq(weight(any2), 0.5));

    MaskSpec notOne;
    notOne.type = "not";
    notOne.children = {one};
    CHECK(approxEq(weight(notOne), 0.0));

    MaskSpec notZero;
    notZero.type = "not";
    notZero.children = {zero};
    CHECK(approxEq(weight(notZero), 1.0));

    MaskSpec blend;
    blend.type = "blend";
    blend.children = {frac, one};
    CHECK(approxEq(weight(blend), 0.75));  // default weight 0.5
    blend.params = pmap({{"weight", pnum(0.25)}});
    CHECK(approxEq(weight(blend), 0.625));
    blend.params = pmap({{"weight", pnum(0.0)}});
    CHECK(approxEq(weight(blend), 0.5));
    blend.params = pmap({{"weight", pnum(1.0)}});
    CHECK(approxEq(weight(blend), 1.0));

    // Nested: all(plate_type match, not(plate_id wrong)) == 1.
    MaskSpec nested;
    nested.type = "all";
    nested.children = {one, notZero};
    CHECK(approxEq(weight(nested), 1.0));

    // all with 3 children multiplies fractional weights: 0.5 * 0.5 * 1 = 0.25
    MaskSpec all3;
    all3.type = "all";
    all3.children = {frac, frac, one};
    CHECK(approxEq(weight(all3), 0.25));
}

TEST_CASE("evaluator masks: layer weight multiplies mask weight") {
    MaskSpec m = makeMask("distance_to_coast",
                          pmap({{"max_distance", pnum(200.0)}}), "linear");  // 0.5
    FakeSpatialMasks sp;
    sp.coast = 100.0;
    FakePlugin f1;
    FakePlugin f2;
    EvaluatorOptions eo;
    eo.masks = &sp;
    auto ev = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("base", &f1, Stage::Bake, fakeParams(1.0),
                               ApplyMode::Set, 1.0),
                     makeLayer("detail", &f2, Stage::Bake, fakeParams(2.0),
                               ApplyMode::Add, 0.5, m))),
        eo);
    REQUIRE(ev.ok());
    // effective = 0.5 * 0.5 = 0.25 => 1 + 0.25 * 2 = 1.5
    CHECK(approxEq(ev.value().evaluate_bake(testPoint()), 1.5));
}

// ===========================================================================
// layer.post -> apply order, post chains, stack.post
// ===========================================================================

TEST_CASE("evaluator order: layer.post runs before apply.mode") {
    FakePlugin f1;
    FakePlugin f2;
    auto ev = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("base", &f1, Stage::Bake, fakeParams(1.0),
                               ApplyMode::Set, 1.0),
                     makeLayer("op", &f2, Stage::Bake, fakeParams(2.0),
                               ApplyMode::Add, 1.0, std::nullopt,
                               {makePost("scale", 1.0, pmap({{"factor", pnum(3.0)}}))}))),
        {});
    REQUIRE(ev.ok());
    // post(2) = 6, then add to base: 1 + 6 = 7 (if post were after apply: 9)
    CHECK(approxEq(ev.value().evaluate_bake(testPoint()), 7.0));
}

TEST_CASE("evaluator order: layer.post chain preserves declaration order") {
    // bias 1 then scale 3 on value 2: (2 + 1) * 3 = 9; + base 1 = 10
    FakePlugin f1;
    FakePlugin f2;
    auto ev1 = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("base", &f1, Stage::Bake, fakeParams(1.0),
                               ApplyMode::Set, 1.0),
                     makeLayer("op", &f2, Stage::Bake, fakeParams(2.0),
                               ApplyMode::Add, 1.0, std::nullopt,
                               {makePost("bias", 1.0, pmap({{"bias", pnum(1.0)}})),
                                makePost("scale", 1.0, pmap({{"factor", pnum(3.0)}}))}))),
        {});
    REQUIRE(ev1.ok());
    CHECK(approxEq(ev1.value().evaluate_bake(testPoint()), 10.0));

    // scale 3 then bias 1 on value 2: 2 * 3 + 1 = 7; + base 1 = 8
    FakePlugin f3;
    FakePlugin f4;
    auto ev2 = NoiseStackEvaluator::create(
        makePlan(0, layerList(makeLayer("base", &f3, Stage::Bake, fakeParams(1.0),
                               ApplyMode::Set, 1.0),
                     makeLayer("op", &f4, Stage::Bake, fakeParams(2.0),
                               ApplyMode::Add, 1.0, std::nullopt,
                               {makePost("scale", 1.0, pmap({{"factor", pnum(3.0)}})),
                                makePost("bias", 1.0, pmap({{"bias", pnum(1.0)}}))}))),
        {});
    REQUIRE(ev2.ok());
    CHECK(approxEq(ev2.value().evaluate_bake(testPoint()), 8.0));
}

TEST_CASE("evaluator stack.post: not applied by evaluate_*, apply_stack_post applies once") {
    FakePlugin fake;
    auto plan = makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.5), ApplyMode::Set, 1.0)),
        {makePost("scale", 1.0, pmap({{"factor", pnum(2.0)}}))});
    auto ev = mustCreate(std::move(plan));
    const float bake = ev.evaluate_bake(testPoint());
    CHECK(approxEq(bake, 1.5, 1e-6));
    CHECK(approxEq(ev.apply_stack_post(1.5f), 3.0, 1e-6));  // once => 3, twice would be 6
    const float h = bake + 0.5f + ev.evaluate_runtime(testPoint());  // 2.0
    CHECK(approxEq(h, 2.0, 1e-6));
    CHECK(approxEq(ev.apply_stack_post(h), 4.0, 1e-6));
}

TEST_CASE("evaluator stack.post: operation order and weight") {
    FakePlugin fake;
    auto makeEv = [&](std::vector<PostOpSpec> post) {
        return mustCreate(makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set, 1.0)),
            std::move(post)));
    };
    // scale 2 then clamp [0,5]: h=1 -> 2; h=3 -> clamp(6)=5.
    auto evA = makeEv({makePost("scale", 1.0, pmap({{"factor", pnum(2.0)}})),
                       makePost("clamp", 1.0, pmap({{"min", pnum(0.0)}, {"max", pnum(5.0)}}))});
    CHECK(approxEq(evA.apply_stack_post(1.0f), 2.0, 1e-6));
    CHECK(approxEq(evA.apply_stack_post(3.0f), 5.0, 1e-6));

    // clamp [0,5] then scale 2: h=3 -> 3 -> 6.
    auto evB = makeEv({makePost("clamp", 1.0, pmap({{"min", pnum(0.0)}, {"max", pnum(5.0)}})),
                       makePost("scale", 1.0, pmap({{"factor", pnum(2.0)}}))});
    CHECK(approxEq(evB.apply_stack_post(3.0f), 6.0, 1e-6));
    CHECK(approxEq(evB.apply_stack_post(7.0f), 10.0, 1e-6));

    // weight on stack.post op: scale 2 weight 0.5 on h=1 -> 1.5.
    auto evC = makeEv({makePost("scale", 0.5, pmap({{"factor", pnum(2.0)}}))});
    CHECK(approxEq(evC.apply_stack_post(1.0f), 1.5, 1e-6));
}

// ===========================================================================
// B16 with runtime layers of different modes
// ===========================================================================

TEST_CASE("evaluator B16: runtime add layer") {
    FakePlugin b1;
    FakePlugin b2;
    FakePlugin r;
    auto ev = mustCreate(makePlan(
        0, layerList(makeLayer("b1", &b1, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0),
            makeLayer("b2", &b2, Stage::Bake, fakeParams(1.0), ApplyMode::Add, 1.0),
            makeLayer("r", &r, Stage::Runtime, fakeParams(3.0), ApplyMode::Add, 1.0))));
    const float bake = ev.evaluate_bake(testPoint());
    const float full = ev.evaluate_full_stack(testPoint());
    const float rt = ev.evaluate_runtime(testPoint());
    CHECK(approxEq(bake, 3.0, 1e-6));
    CHECK(approxEq(full, 6.0, 1e-6));
    CHECK(approxEq(rt, 3.0, 1e-6));
    CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
               static_cast<double>(full), 1e-5));
}

TEST_CASE("evaluator B16: runtime mul layer (depends on bake base)") {
    FakePlugin b;
    FakePlugin r;
    auto ev = mustCreate(makePlan(
        0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0),
            makeLayer("r", &r, Stage::Runtime, fakeParams(3.0), ApplyMode::Mul, 1.0))));
    const float bake = ev.evaluate_bake(testPoint());
    const float full = ev.evaluate_full_stack(testPoint());
    const float rt = ev.evaluate_runtime(testPoint());
    CHECK(approxEq(bake, 2.0, 1e-6));
    CHECK(approxEq(full, 6.0, 1e-6));
    CHECK(approxEq(rt, 4.0, 1e-6));
    CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
               static_cast<double>(full), 1e-5));
}

TEST_CASE("evaluator B16: runtime blend and max layers") {
    {
        FakePlugin b;
        FakePlugin r;
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0),
                makeLayer("r", &r, Stage::Runtime, fakeParams(5.0), ApplyMode::Blend, 0.5))));
        const float bake = ev.evaluate_bake(testPoint());
        const float full = ev.evaluate_full_stack(testPoint());
        const float rt = ev.evaluate_runtime(testPoint());
        CHECK(approxEq(bake, 2.0, 1e-6));
        CHECK(approxEq(full, 3.5, 1e-6));
        CHECK(approxEq(rt, 1.5, 1e-6));
        CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                   static_cast<double>(full), 1e-5));
    }
    {
        FakePlugin b;
        FakePlugin r;
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0),
                makeLayer("r", &r, Stage::Runtime, fakeParams(5.0), ApplyMode::Max, 1.0))));
        const float bake = ev.evaluate_bake(testPoint());
        const float full = ev.evaluate_full_stack(testPoint());
        const float rt = ev.evaluate_runtime(testPoint());
        CHECK(approxEq(bake, 2.0, 1e-6));
        CHECK(approxEq(full, 5.0, 1e-6));
        CHECK(approxEq(rt, 3.0, 1e-6));
        CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                   static_cast<double>(full), 1e-5));
    }
    {
        FakePlugin b;
        FakePlugin r;
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(5.0), ApplyMode::Set, 1.0),
                makeLayer("r", &r, Stage::Runtime, fakeParams(1.0), ApplyMode::Min, 1.0))));
        const float bake = ev.evaluate_bake(testPoint());
        const float full = ev.evaluate_full_stack(testPoint());
        const float rt = ev.evaluate_runtime(testPoint());
        CHECK(approxEq(bake, 5.0, 1e-6));
        CHECK(approxEq(full, 1.0, 1e-6));
        CHECK(approxEq(rt, -4.0, 1e-6));
        CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                   static_cast<double>(full), 1e-5));
    }
    {
        FakePlugin b;
        FakePlugin r;
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(0.25), ApplyMode::Set, 1.0),
                makeLayer("r", &r, Stage::Runtime, fakeParams(0.8), ApplyMode::Overlay, 1.0))));
        const float bake = ev.evaluate_bake(testPoint());
        const float full = ev.evaluate_full_stack(testPoint());
        const float rt = ev.evaluate_runtime(testPoint());
        CHECK(approxEq(bake, 0.25, 1e-6));
        CHECK(approxEq(full, 0.4, 1e-6));
        CHECK(approxEq(rt, 0.15, 1e-6));
        CHECK(approxEq(static_cast<double>(bake) + static_cast<double>(rt),
                   static_cast<double>(full), 1e-5));
    }
}

TEST_CASE("evaluator B16: runtime layer masked out contributes zero") {
    FakePlugin b;
    FakePlugin r;
    MaskSpec m = makeMask("plate_id", pmap({{"plate_id", pnum(42.0)}}));
    FakeSpatialMasks sp;
    sp.plate = 1;
    EvaluatorOptions eo;
    eo.masks = &sp;
    auto ev = mustCreate(
        makePlan(0, layerList(makeLayer("b", &b, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0),
                     makeLayer("r", &r, Stage::Runtime, fakeParams(3.0), ApplyMode::Mul,
                               1.0, m))),
        eo);
    CHECK(approxEq(ev.evaluate_bake(testPoint()), 2.0, 1e-6));
    CHECK(approxEq(ev.evaluate_runtime(testPoint()), 0.0, 1e-6));
    CHECK(approxEq(ev.evaluate_full_stack(testPoint()), 2.0, 1e-6));
}

// ===========================================================================
// create() strict validation negatives
// ===========================================================================

TEST_CASE("evaluator create rejects structural problems") {
    FakePlugin fake;
    CHECK(createError(CompiledPlan{}).find("no layers") != std::string::npos);
    {
        auto plan = makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                                           ApplyMode::Set, 1.0)));
        plan.layers[0].plugin = nullptr;
        CHECK(createError(std::move(plan)).find("plugin is null") != std::string::npos);
    }
    {
        auto plan = makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                                           ApplyMode::Set, 1.0)));
        plan.layers[0].type_name.clear();
        CHECK(createError(std::move(plan)).find("type_name is empty") != std::string::npos);
    }
    {
        auto plan = makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                                           ApplyMode::Set, 1.0)));
        plan.layers[0].params.reset();
        const std::string err = createError(std::move(plan));
        CHECK(err.find("params not parsed") != std::string::npos);
    }
    {
        auto plan = makePlan(0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0),
                                           ApplyMode::Set, 1.0)));
        plan.layers[0].params.emplace(ParamsPtr{});
        CHECK(createError(std::move(plan)).find("params not parsed") != std::string::npos);
    }
}

TEST_CASE("evaluator create enforces plugin stage capability and validate()") {
    FakePlugin bakeOnly(StageMask::BakeOnly);
    FakePlugin runtimeOnly(StageMask::RuntimeOnly);
    FakePlugin both(StageMask::Both);

    auto errBakeOnlyAtRuntime = createError(makePlan(
        0, layerList(makeLayer("l", &bakeOnly, Stage::Runtime, fakeParams(1.0),
                      ApplyMode::Set, 1.0))));
    CHECK(errBakeOnlyAtRuntime.find("not allowed at stage 'runtime'") != std::string::npos);

    auto errRuntimeOnlyAtBake = createError(makePlan(
        0, layerList(makeLayer("l", &runtimeOnly, Stage::Bake, fakeParams(1.0),
                      ApplyMode::Set, 1.0))));
    CHECK(errRuntimeOnlyAtBake.find("not allowed at stage 'bake'") != std::string::npos);

    // Both-capable plugin accepted on both stages.
    auto evRuntime = NoiseStackEvaluator::create(makePlan(
        0, layerList(makeLayer("l", &both, Stage::Runtime, fakeParams(2.0), ApplyMode::Set, 1.0))));
    REQUIRE(evRuntime.ok());
    CHECK(approxEq(evRuntime.value().evaluate_runtime(testPoint()), 2.0, 1e-6));
    CHECK(approxEq(evRuntime.value().evaluate_bake(testPoint()), 0.0, 1e-6));

    // DomainWarpOnly curl as a layer is rejected at both stages.
    auto curlLayerPlan = makePlan(
        0, layerList(makeLayer("l", regFind("curl"), Stage::Bake, nullptr, ApplyMode::Set, 1.0)));
    curlLayerPlan.layers[0].params.emplace(ParamsPtr(std::make_unique<CurlParams>()));
    CHECK(createError(std::move(curlLayerPlan)).find("not allowed at stage 'bake'") !=
          std::string::npos);

    // Gabor (BakeOnly) on runtime is rejected.
    auto gaborPlan = makePlan(
        0, layerList(makeLayer("l", regFind("gabor"), Stage::Runtime, nullptr, ApplyMode::Set, 1.0)));
    gaborPlan.layers[0].params.emplace(ParamsPtr(std::make_unique<GaborParams>()));
    CHECK(createError(std::move(gaborPlan)).find("not allowed at stage 'runtime'") !=
          std::string::npos);

    // Wrong params subclass makes plugin.validate fail.
    auto wrongParamsPlan = makePlan(
        0, layerList(makeLayer("l", &both, Stage::Bake, nullptr, ApplyMode::Set, 1.0)));
    wrongParamsPlan.layers[0].params.emplace(ParamsPtr(std::make_unique<GaborParams>()));
    CHECK(createError(std::move(wrongParamsPlan)).find("validate failed") !=
          std::string::npos);
}

TEST_CASE("evaluator create rejects invalid apply.weight") {
    FakePlugin fake;
    for (double w : {1.5, -0.1}) {
        auto err = createError(makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set, w))));
        CHECK(err.find("apply.weight") != std::string::npos);
    }
    auto errNaN = createError(makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                      std::numeric_limits<double>::quiet_NaN()))));
    CHECK(errNaN.find("apply.weight") != std::string::npos);
}

TEST_CASE("evaluator create rejects unknown post op / mask type / falloff") {
    FakePlugin fake;
    // Unknown post in layer.post.
    {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                          1.0, std::nullopt, {makePost("explode", 1.0)})));
        CHECK(createError(std::move(plan)).find("unknown post op 'explode'") !=
              std::string::npos);
    }
    // Unknown post in plan.post.
    {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set, 1.0)),
            {makePost("sparkle", 1.0)});
        CHECK(createError(std::move(plan)).find("unknown post op 'sparkle'") !=
              std::string::npos);
    }
    // Unknown mask type.
    {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                          1.0, makeMask("magic"))));
        CHECK(createError(std::move(plan)).find("unknown mask type 'magic'") !=
              std::string::npos);
    }
    // Unknown falloff on a distance mask and on another mask type.
    {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                          1.0, makeMask("distance_to_boundary",
                                        pmap({{"max_distance", pnum(10.0)}}),
                                        "cubic"))));
        CHECK(createError(std::move(plan)).find("unknown falloff 'cubic'") !=
              std::string::npos);
    }
    {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                          1.0, makeMask("none", ParamValue::map(), "bogus"))));
        CHECK(createError(std::move(plan)).find("unknown falloff 'bogus'") !=
              std::string::npos);
    }
}

TEST_CASE("evaluator create rejects missing/invalid post params") {
    FakePlugin fake;
    auto postErr = [&](const std::string& op, double weight, ParamValue params) {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set,
                          1.0, std::nullopt, {makePost(op, weight, std::move(params))})));
        return createError(std::move(plan));
    };

    CHECK(postErr("pow", 1.0, ParamValue::map()).find("requires numeric param 'exponent'") !=
          std::string::npos);
    CHECK(postErr("pow", 1.0, pmap({{"exponent", pnum(0.0)}})).find("must be > 0") !=
          std::string::npos);
    CHECK(postErr("clamp", 1.0, pmap({{"min", pnum(0.0)}})).find("requires numeric param 'max'") !=
          std::string::npos);
    CHECK(postErr("clamp", 1.0, pmap({{"max", pnum(0.0)}})).find("requires numeric param 'min'") !=
          std::string::npos);
    CHECK(postErr("clamp", 1.0, pmap({{"min", pnum(5.0)}, {"max", pnum(1.0)}}))
              .find("'min' must be <= 'max'") != std::string::npos);
    CHECK(postErr("terrace", 1.0, ParamValue::map()).find("requires numeric param 'steps'") !=
          std::string::npos);
    CHECK(postErr("terrace", 1.0, pmap({{"steps", pnum(0.0)}})).find("must be >= 1") !=
          std::string::npos);
    // [G] spec errata: terrace must reject a missing range (no [0,1] default).
    CHECK(postErr("terrace", 1.0, pmap({{"steps", pnum(8.0)}}))
              .find("requires numeric param 'min'") != std::string::npos);
    CHECK(postErr("terrace", 1.0, pmap({{"steps", pnum(8.0)}, {"min", pnum(0.0)}}))
              .find("requires numeric param 'max'") != std::string::npos);
    CHECK(postErr("terrace", 1.0, pmap({{"min", pnum(0.0)}, {"max", pnum(4000.0)}}))
              .find("requires numeric param 'steps'") != std::string::npos);
    CHECK(postErr("terrace", 1.0, pmap({{"steps", pnum(4.0)}, {"min", pnum(5.0)},
                                        {"max", pnum(5.0)}}))
              .find("'max' must be > 'min'") != std::string::npos);
    CHECK(postErr("bump", 1.0, pmap({{"center", pnum(0.0)}})).find("requires numeric param 'width'") !=
          std::string::npos);
    CHECK(postErr("bump", 1.0, pmap({{"width", pnum(1.0)}})).find("requires numeric param 'center'") !=
          std::string::npos);
    CHECK(postErr("bump", 1.0, pmap({{"center", pnum(0.0)}, {"width", pnum(0.0)}}))
              .find("must be > 0") != std::string::npos);
    CHECK(postErr("smoothstep", 1.0, ParamValue::map()).find("edge0") != std::string::npos);
    CHECK(postErr("smoothstep", 1.0, pmap({{"edge0", pnum(1.0)}, {"edge1", pnum(1.0)}}))
              .find("must be <") != std::string::npos);
    CHECK(postErr("scale", 1.0, ParamValue::map()).find("requires numeric param 'factor'") !=
          std::string::npos);
    CHECK(postErr("bias", 1.0, ParamValue::map()).find("requires numeric param 'bias'") !=
          std::string::npos);
    CHECK(postErr("scale", 1.5, pmap({{"factor", pnum(2.0)}})).find("weight") !=
          std::string::npos);
    CHECK(postErr("scale", -0.5, pmap({{"factor", pnum(2.0)}})).find("weight") !=
          std::string::npos);
    CHECK(postErr("scale", 1.0, pmap({{"factor", pstr("x")}})).find("must be a number") !=
          std::string::npos);
}

TEST_CASE("evaluator create rejects missing/invalid mask params and composites") {
    FakePlugin fake;
    auto maskErr = [&](const MaskSpec& m) {
        auto plan = makePlan(
            0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(1.0), ApplyMode::Set, 1.0, m)));
        return createError(std::move(plan));
    };

    CHECK(maskErr(makeMask("plate_id")).find("requires numeric param 'plate_id'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("plate_id", pmap({{"plate_id", pstr("x")}})))
              .find("must be a number") != std::string::npos);
    CHECK(maskErr(makeMask("plate_id", pmap({{"plate_id", pnum(-1.0)}})))
              .find(">= 0") != std::string::npos);
    // Fix-R4 L1: plate_id must be an integer < 2^64 (no UB static_cast).
    CHECK(maskErr(makeMask("plate_id", pmap({{"plate_id", pnum(1e30)}})))
              .find("< 2^64") != std::string::npos);
    CHECK(maskErr(makeMask("plate_id", pmap({{"plate_id", pnum(18446744073709551616.0)}})))
              .find("< 2^64") != std::string::npos);
    CHECK(maskErr(makeMask("plate_id", pmap({{"plate_id", pnum(1.5)}})))
              .find("integer") != std::string::npos);
    CHECK(maskErr(makeMask("plate_type")).find("requires string param 'type'") !=
          std::string::npos);
    // Fix-R4 L6: empty plate_type/biome strings are rejected.
    CHECK(maskErr(makeMask("plate_type", pmap({{"type", pstr("")}})))
              .find("non-empty") != std::string::npos);
    CHECK(maskErr(makeMask("plate_type", pmap({{"types", pseq({pstr("a"), pstr("")})}})))
              .find("non-empty") != std::string::npos);
    CHECK(maskErr(makeMask("biome", pmap({{"biome", pstr("")}})))
              .find("non-empty") != std::string::npos);
    CHECK(maskErr(makeMask("biome", pmap({{"biomes", pseq({pstr("desert"), pstr("")})}})))
              .find("non-empty") != std::string::npos);
    CHECK(maskErr(makeMask("distance_to_boundary")).find("requires numeric param 'max_distance'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("distance_to_boundary", pmap({{"max_distance", pnum(0.0)}})))
              .find("must be > 0") != std::string::npos);
    CHECK(maskErr(makeMask("distance_to_coast")).find("requires numeric param 'max_distance'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("distance_to_coast", pmap({{"max_distance", pnum(-5.0)}})))
              .find("must be > 0") != std::string::npos);
    CHECK(maskErr(makeMask("elevation_range")).find("requires numeric param 'min'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("elevation_range", pmap({{"min", pnum(10.0)}, {"max", pnum(1.0)}})))
              .find("'min' must be <= 'max'") != std::string::npos);
    CHECK(maskErr(makeMask("latitude")).find("requires numeric param 'min'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("latitude", pmap({{"min", pnum(10.0)}, {"max", pnum(1.0)}})))
              .find("'min' must be <= 'max'") != std::string::npos);
    CHECK(maskErr(makeMask("biome")).find("requires string param 'biome'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("chunk_coord")).find("requires param 'hash'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("chunk_coord", pmap({{"hash", pnum(-1.0)}})))
              .find("non-negative") != std::string::npos);
    CHECK(maskErr(makeMask("field")).find("requires string param 'name'") !=
          std::string::npos);
    CHECK(maskErr(makeMask("field", pmap({{"name", pnum(1.0)}})))
              .find("non-empty string") != std::string::npos);
    CHECK(maskErr(makeMask("field", pmap({{"name", pstr("x")}, {"min", pnum(5.0)},
                                          {"max", pnum(1.0)}})))
              .find("'min' must be <= 'max'") != std::string::npos);

    MaskSpec allEmpty;
    allEmpty.type = "all";
    CHECK(maskErr(allEmpty).find("at least one child") != std::string::npos);

    MaskSpec anyEmpty;
    anyEmpty.type = "any";
    CHECK(maskErr(anyEmpty).find("at least one child") != std::string::npos);

    MaskSpec notBad;
    notBad.type = "not";
    CHECK(maskErr(notBad).find("exactly one child") != std::string::npos);
    notBad.children = {makeMask("none"), makeMask("none")};
    CHECK(maskErr(notBad).find("exactly one child") != std::string::npos);

    MaskSpec blendBad;
    blendBad.type = "blend";
    blendBad.children = {makeMask("none")};
    CHECK(maskErr(blendBad).find("exactly two child") != std::string::npos);
    blendBad.children = {makeMask("none"), makeMask("none")};
    blendBad.params = pmap({{"weight", pnum(2.0)}});
    CHECK(maskErr(blendBad).find("param 'weight'") != std::string::npos);
}

// ===========================================================================
// Non-finite handling
// ===========================================================================

TEST_CASE("evaluator non-finite inputs and outputs are finite") {
    FakePlugin fake;
    auto ev = mustCreate(makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(2.0), ApplyMode::Set, 1.0))));

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(ev.evaluate_bake(CylCoord{nan, 0.0, 0.0}) == 0.0f);
    CHECK(ev.evaluate_bake(CylCoord{0.0, inf, 0.0}) == 0.0f);
    CHECK(ev.evaluate_bake(CylCoord{-inf, 0.0, 0.0}) == 0.0f);
    CHECK(ev.evaluate_runtime(CylCoord{nan, 0.0, 0.0}) == 0.0f);
    CHECK(ev.evaluate_full_stack(CylCoord{0.0, nan, 0.0}) == 0.0f);

    // Non-finite z is treated as 0.0 -> finite normal result.
    const float withZ = ev.evaluate_bake(CylCoord{0.5, 0.2, nan});
    CHECK(std::isfinite(withZ));
    CHECK(approxEq(withZ, 2.0, 1e-6));
    CHECK(std::isfinite(ev.evaluate_full_stack(CylCoord{0.5, 0.2, inf})));
    CHECK(std::isfinite(ev.apply_stack_post(std::numeric_limits<float>::quiet_NaN())));
    CHECK(std::isfinite(ev.apply_stack_post(std::numeric_limits<float>::infinity())));
}

TEST_CASE("evaluator non-finite plugin output is treated as 0.0") {
    FakePlugin fakeNan;
    FakePlugin fakeInf;
    FakePlugin fakeOne;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    {
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("l", &fakeNan, Stage::Bake, fakeParams(nan), ApplyMode::Set, 1.0))));
        CHECK(ev.evaluate_bake(testPoint()) == 0.0f);
    }
    {
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("l", &fakeInf, Stage::Bake, fakeParams(inf), ApplyMode::Set, 1.0))));
        CHECK(ev.evaluate_bake(testPoint()) == 0.0f);
    }
    {
        // NaN detail layer leaves the finite base untouched on add.
        auto ev = mustCreate(makePlan(
            0, layerList(makeLayer("b", &fakeOne, Stage::Bake, fakeParams(1.5), ApplyMode::Set, 1.0),
                makeLayer("d", &fakeNan, Stage::Bake, fakeParams(nan), ApplyMode::Add, 1.0))));
        CHECK(approxEq(ev.evaluate_bake(testPoint()), 1.5, 1e-6));
    }
}

TEST_CASE("evaluator post-op non-finite result falls back to input; huge outputs stay finite") {
    // scale by 1e308 on a ~1e30 value: op result inf -> fallback keeps x.
    const double v = evalPost(1e30, {makePost("scale", 1.0, pmap({{"factor", pnum(1e308)}}))});
    CHECK(std::isfinite(v));
    CHECK(approxEq(v, 1e30, 1e24));

    // Clamp op keeps result finite for extreme input.
    const double vc = evalPost(1e30, {makePost("clamp", 1.0,
                                               pmap({{"min", pnum(0.0)}, {"max", pnum(10.0)}}))});
    CHECK(std::isfinite(vc));
    CHECK(approxEq(vc, 10.0, 1e-5));

    // pow with huge exponent overflows op result -> fallback keeps x.
    const double vp = evalPost(1e10, {makePost("pow", 1.0, pmap({{"exponent", pnum(1e9)}}))});
    CHECK(std::isfinite(vp));
    CHECK(approxEq(vp, 1e10, 1e9));
}

TEST_CASE("evaluator finite double above FLT_MAX saturates to +-FLT_MAX") {
    const float maxF = std::numeric_limits<float>::max();
    // 1e30 * 1e10 = 1e40: a finite double that overflows float.
    const float pos = static_cast<float>(evalPost(1e30, {makePost("scale", 1.0, pmap({{"factor", pnum(1e10)}}))}));
    const float neg = static_cast<float>(evalPost(-1e30, {makePost("scale", 1.0, pmap({{"factor", pnum(1e10)}}))}));
    CHECK(pos == maxF);
    CHECK(neg == -maxF);

    // A finite double inside float range is converted normally (not clamped).
    const float inside = static_cast<float>(evalPost(1e30, {makePost("scale", 1.0, pmap({{"factor", pnum(1e8)}}))}));
    CHECK(std::isfinite(inside));
    CHECK(inside == static_cast<float>(1e30 * 1e8));
    CHECK(inside < maxF);

    // Non-finite inputs still map to 0.0f.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    FakePlugin fake;
    auto evInf = mustCreate(makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(inf),
                               ApplyMode::Set, 1.0))));
    CHECK(evInf.evaluate_bake(testPoint()) == 0.0f);
    CHECK(evInf.apply_stack_post(std::numeric_limits<float>::infinity()) == 0.0f);
    auto evNan = mustCreate(makePlan(
        0, layerList(makeLayer("l", &fake, Stage::Bake, fakeParams(nan),
                               ApplyMode::Set, 1.0))));
    CHECK(evNan.evaluate_bake(testPoint()) == 0.0f);
    CHECK(evNan.apply_stack_post(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
}

}  // namespace
