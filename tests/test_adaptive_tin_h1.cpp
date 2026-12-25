#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W16: M2/M3 Stage 2 adaptive TIN (density ∝ h1_bake curvature) +
// M2 h1(p) = h_tect(p) + noise_stack(p) integration with real
// PlateTectonics-backed providers (MaskContext / SpatialMaskProvider /
// OrientationProvider).
//
// flecs-free: std-only headers (tin/adaptive, pipeline/h1, noise evaluator
// with builtin plugins, plate tectonics, surface flow graph). No flecs include
// and no CONNECTS/subterranean flow; the end-to-end check uses the W8 surface
// overload buildFlowGraph(tin, seaLevel).

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/pipeline/h1.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_adaptive.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace noise = riftfall::sgm::noise;
namespace plate_ns = riftfall::sgm::plate;
namespace tin_ns = riftfall::sgm::tin;
namespace pipeline = riftfall::sgm::pipeline;

using core::CylCoord;

namespace {

constexpr std::uint64_t kGenSeed = 4242ULL;
constexpr double kPi = core::kPi;
constexpr double kTwoPi = core::kTwoPi;
constexpr double kHalfPi = core::kHalfPi;

bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// ---------------------------------------------------------------------------
// W4 parse hook (same ParamValue -> plugin Params mapping as W6/W7/W12)
// ---------------------------------------------------------------------------

double rawNum(const noise::ParamValue& raw, const char* key, double def) {
    const noise::ParamValue* v = raw.find(key);
    return (v != nullptr && v->is_number()) ? v->as_number() : def;
}

core::Result<noise::ParamsPtr> testParseParams(const noise::NoisePlugin& plugin,
                                               const noise::ParamValue& raw) {
    using Res = core::Result<noise::ParamsPtr>;
    const std::string_view id = plugin.id();
    if (id == "gabor") {
        auto p = std::make_unique<noise::GaborParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->anisotropy = rawNum(raw, "anisotropy", p->anisotropy);
        p->sigma = rawNum(raw, "sigma", p->sigma);
        p->phase = rawNum(raw, "phase", p->phase);
        if (const noise::ParamValue* o = raw.find("orientation"); o && o->is_map()) {
            if (const noise::ParamValue* s = o->find("source"); s && s->is_string())
                p->orientation.source = s->as_string();
            if (const noise::ParamValue* f = o->find("fallback"); f && f->is_number())
                p->orientation.fallback = f->as_number();
        }
        return Res::success(std::move(p));
    }
    if (id == "simplex") {
        auto p = std::make_unique<noise::SimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Res::success(std::move(p));
    }
    if (id == "ridged_simplex") {
        auto p = std::make_unique<noise::RidgedSimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Res::success(std::move(p));
    }
    return Res::failure("test parse hook: unknown plugin '" + std::string(id) + "'");
}

noise::CompileOptions compileOpts() {
    noise::CompileOptions o;
    o.parse_params = testParseParams;
    return o;
}

void addType(noise::MapConfig& cfg, const std::string& name, const std::string& plugin,
             noise::ParamValue params) {
    noise::NoiseTypeSpec t;
    t.name = name;
    t.plugin = plugin;
    t.params = std::move(params);
    cfg.noise_types.push_back(std::move(t));
}

noise::NoiseLayerSpec makeLayer(const std::string& id, const std::string& type,
                                core::Stage stage, noise::ApplyMode mode, double weight) {
    noise::NoiseLayerSpec l;
    l.id = id;
    l.type = type;
    l.stage = stage;
    l.apply.mode = mode;
    l.apply.weight = weight;
    return l;
}

noise::ParamValue simplexParams(double frequency, double octaves) {
    using PV = noise::ParamValue;
    return PV::map({{"frequency", PV::number(frequency)},
                    {"octaves", PV::number(octaves)},
                    {"lacunarity", PV::number(2.0)},
                    {"gain", PV::number(0.5)}});
}

noise::ParamValue ridgedParams(double frequency, double octaves) {
    using PV = noise::ParamValue;
    return PV::map({{"frequency", PV::number(frequency)},
                    {"octaves", PV::number(octaves)},
                    {"lacunarity", PV::number(2.0)},
                    {"gain", PV::number(0.5)}});
}

noise::ParamValue gaborParams(double frequency, double anisotropy,
                              const std::string& source, double fallback) {
    using PV = noise::ParamValue;
    return PV::map({{"frequency", PV::number(frequency)},
                    {"anisotropy", PV::number(anisotropy)},
                    {"orientation", PV::map({{"source", PV::string(source)},
                                             {"fallback", PV::number(fallback)}})},
                    {"sigma", PV::number(0.5)},
                    {"phase", PV::number(0.0)}});
}

// Hard plan: rich noise (base simplex + fold gabor from_plates + runtime ridge
// detail). Used for H1Field semantics / B16 / provider tests.
noise::MapConfig makeHardConfig() {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "w16_hard";
    addType(cfg, "base_simplex", "simplex", simplexParams(1.0, 2.0));
    addType(cfg, "fold_gabor", "gabor", gaborParams(2.0, 1.5, "from_plates", 0.25));
    addType(cfg, "micro_ridged", "ridged_simplex", ridgedParams(3.0, 2.0));
    cfg.layers.push_back(makeLayer("base", "base_simplex", core::Stage::Bake,
                                   noise::ApplyMode::Set, 1.0));
    cfg.layers.push_back(makeLayer("fold", "fold_gabor", core::Stage::Bake,
                                   noise::ApplyMode::Add, 0.4));
    cfg.layers.push_back(makeLayer("detail", "micro_ridged", core::Stage::Runtime,
                                   noise::ApplyMode::Add, 0.2));
    return cfg;
}

// Soft plan: low-frequency noise so h1_bake curvature is dominated by the
// h_tect convergent ridge (used for the adaptive-TIN density property).
noise::MapConfig makeSoftConfig() {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "w16_soft";
    addType(cfg, "base_soft", "simplex", simplexParams(0.25, 1.0));
    addType(cfg, "fold_gabor", "gabor", gaborParams(0.6, 1.0, "from_plates", 0.25));
    addType(cfg, "micro_ridged", "ridged_simplex", ridgedParams(0.4, 1.0));
    cfg.layers.push_back(makeLayer("base", "base_soft", core::Stage::Bake,
                                   noise::ApplyMode::Set, 1.0));
    cfg.layers.push_back(makeLayer("fold", "fold_gabor", core::Stage::Bake,
                                   noise::ApplyMode::Add, 0.2));
    cfg.layers.push_back(makeLayer("detail", "micro_ridged", core::Stage::Runtime,
                                   noise::ApplyMode::Add, 0.1));
    return cfg;
}

// Mask plan: base simplex + additive ridged_simplex bake layer. Its layer
// contribution L(p) is comfortably non-zero on the probe grid, so masked
// evaluation can be checked as base + w * L.
noise::MapConfig makeMaskConfig() {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "w16_mask";
    addType(cfg, "base_simplex", "simplex", simplexParams(1.0, 2.0));
    addType(cfg, "ridged_bake", "ridged_simplex", ridgedParams(2.0, 2.0));
    cfg.layers.push_back(makeLayer("base", "base_simplex", core::Stage::Bake,
                                   noise::ApplyMode::Set, 1.0));
    cfg.layers.push_back(makeLayer("rid", "ridged_bake", core::Stage::Bake,
                                   noise::ApplyMode::Add, 1.0));
    return cfg;
}

noise::MapConfig makeGaborConfig(const std::string& source, double fallback) {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = "w16_gabor";
    addType(cfg, "fold_gabor", "gabor", gaborParams(2.0, 1.5, source, fallback));
    cfg.layers.push_back(makeLayer("fold", "fold_gabor", core::Stage::Bake,
                                   noise::ApplyMode::Set, 1.0));
    return cfg;
}

// W22: compile with an explicit noise generator_seed (same options hook).
noise::CompiledPlan compileSeed(const noise::MapConfig& cfg,
                                std::uint64_t genSeed) {
    auto c = noise::NoiseStackCompiler::compile(cfg, compileOpts(), genSeed);
    REQUIRE(c.ok());
    return std::move(c.value());
}

noise::CompiledPlan compileOk(const noise::MapConfig& cfg) {
    return compileSeed(cfg, kGenSeed);
}

noise::NoiseStackEvaluator createOk(noise::CompiledPlan plan,
                                    noise::EvaluatorOptions opts = {}) {
    auto e = noise::NoiseStackEvaluator::create(std::move(plan), std::move(opts));
    REQUIRE(e.ok());
    return std::move(e.value());
}

plate_ns::PlateTectonics makeTectonics(std::uint32_t n = 6,
                                       std::uint64_t structureSeed = 42) {
    plate_ns::PlateTectonicsConfig cfg;
    cfg.plateCount = n;
    cfg.structureSeed = structureSeed;
    auto r = plate_ns::PlateTectonics::build(cfg);
    REQUIRE(r.ok());
    return std::move(r.value());
}

// W22: bitwise equality of two PlateMaps (plates + boundaries + convergence).
bool samePlateMapExact(const plate_ns::PlateMap& a,
                       const plate_ns::PlateMap& b) {
    if (a.plates.size() != b.plates.size()) return false;
    if (a.boundaries.size() != b.boundaries.size()) return false;
    for (std::size_t i = 0; i < a.plates.size(); ++i) {
        const auto& x = a.plates[i];
        const auto& y = b.plates[i];
        if (x.id != y.id || x.seedLon != y.seedLon || x.seedLat != y.seedLat ||
            x.motionX != y.motionX || x.motionY != y.motionY ||
            x.baseElev != y.baseElev) {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.boundaries.size(); ++i) {
        const auto& x = a.boundaries[i];
        const auto& y = b.boundaries[i];
        if (x.plateA != y.plateA || x.plateB != y.plateB ||
            x.convergence != y.convergence) {
            return false;
        }
        if (x.polyline.size() != y.polyline.size()) return false;
        for (std::size_t k = 0; k < x.polyline.size(); ++k) {
            if (x.polyline[k].lon != y.polyline[k].lon ||
                x.polyline[k].lat != y.polyline[k].lat) {
                return false;
            }
        }
    }
    return true;
}

struct FixedOrientation final : noise::OrientationProvider {
    double theta = 0.0;
    double orientationAt(const CylCoord&, std::string_view) const override {
        return theta;
    }
};

CylCoord gridVertex(std::uint32_t i, std::uint32_t j, std::uint32_t lonBands,
                    std::uint32_t latBands) {
    CylCoord p;
    p.lon = core::wrapLon(kTwoPi * static_cast<double>(i) /
                          static_cast<double>(lonBands));
    p.lat = -kHalfPi + (static_cast<double>(j) + 0.5) * kPi /
                            static_cast<double>(latBands);
    p.z = 0.0;
    return p;
}

double bumpHeight(const CylCoord& p, const CylCoord& center, double sigma) {
    const double d = p.distanceTo(center);
    return std::exp(-(d * d) / (2.0 * sigma * sigma));
}

// Ridge along the seam meridian (lon = 0 / 2*pi): continuous across the seam.
double seamRidgeHeight(const CylCoord& p, double sigma) {
    const double dlon = core::wrapLon(p.lon + kPi) - kPi;
    return std::exp(-(dlon * dlon) / (2.0 * sigma * sigma));
}

bool faceIsCcw(const tin_ns::Tin& tin, const tin_ns::TinFace& f) {
    const CylCoord& a = tin.vertices[f.v0].pos;
    const CylCoord& b = tin.vertices[f.v1].pos;
    const CylCoord& c = tin.vertices[f.v2].pos;
    const double dB = tin_ns::detail::wrapDiffSigned(b.lon - a.lon);
    const double dBC = tin_ns::detail::wrapDiffSigned(c.lon - b.lon);
    // [W24/F9] edge-consistent unwrap for pole fan antipodal longitudes.
    const double dC = dB + dBC;
    const double area2 = dB * (c.lat - a.lat) - dC * (b.lat - a.lat);
    return area2 > 0.0;
}

const plate_ns::PlateBoundary* firstBoundary(const plate_ns::PlateTectonics& tect,
                                             plate_ns::Convergence c) {
    for (const auto& b : tect.boundaries()) {
        if (b.convergence == c) return &b;
    }
    return nullptr;
}

std::size_t countBoundaries(const plate_ns::PlateTectonics& tect,
                            plate_ns::Convergence c) {
    std::size_t n = 0;
    for (const auto& b : tect.boundaries()) {
        if (b.convergence == c) ++n;
    }
    return n;
}

// First deterministic grid point inside `wantPlate` where the additive layer
// contribution |L| exceeds `minAbsL`.
std::optional<CylCoord> findMaskPoint(const plate_ns::PlateTectonics& tect,
                                      const noise::NoiseStackEvaluator& baseEv,
                                      const noise::NoiseStackEvaluator& fullEv,
                                      const pipeline::PlateNoiseContext& ctx,
                                      std::uint32_t wantPlate, double minAbsL) {
    for (int j = 0; j < 16; ++j) {
        for (int i = 0; i < 24; ++i) {
            CylCoord q;
            q.lon = core::wrapLon(kTwoPi * (static_cast<double>(i) + 0.3) / 24.0);
            q.lat = -1.2 + 2.4 * (static_cast<double>(j) + 0.37) / 16.0;
            if (tect.plateAt(q) != wantPlate) continue;
            if (ctx.plateIdAt(q) != wantPlate) continue;
            const double L = static_cast<double>(fullEv.evaluate_bake(q)) -
                             static_cast<double>(baseEv.evaluate_bake(q));
            if (std::fabs(L) < minAbsL) continue;
            return q;
        }
    }
    return std::nullopt;
}

} // namespace

// ===========================================================================
// Part A: adaptive TIN
// ===========================================================================

TEST_CASE("tin_adaptive: default params and base grid match synthetic builder") {
    const tin_ns::AdaptiveTinParams defaults{};
    CHECK(defaults.baseLatBands >= 2);
    CHECK(defaults.baseLonBands >= 3);
    CHECK(std::isfinite(defaults.curvatureThreshold));
    CHECK(defaults.curvatureThreshold > 0.0);
    CHECK(defaults.maxVertices == 0);  // 0 = unlimited [G]

    const std::uint32_t latBands = 6;
    const std::uint32_t lonBands = 8;
    auto h = [](const CylCoord& p) { return 0.7 * p.lat - 0.3; };

    auto synRes = tin_ns::buildSyntheticCylinderTin(latBands, lonBands, h);
    REQUIRE(synRes.ok());
    const tin_ns::Tin& syn = synRes.value();

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = latBands;
    p.baseLonBands = lonBands;
    p.curvatureThreshold = 1.0e9;  // huge => no face may split
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto adRes = tin_ns::buildAdaptiveTin(p, h);
    REQUIRE(adRes.ok());
    const tin_ns::Tin& ad = adRes.value();

    CHECK(ad.vertices.size() == syn.vertices.size());
    // [W24/F9] 6x8 side grid 48 + 2 pole vertices; 80 side faces + 16 cap fans.
    CHECK(ad.vertices.size() == 50);
    CHECK(ad.faces.size() == syn.faces.size());
    CHECK(ad.faces.size() == 96);
    CHECK(ad.edgeCount() == syn.edgeCount());

    bool sameVerts = ad.vertices.size() == syn.vertices.size();
    for (std::size_t i = 0; i < std::min(ad.vertices.size(), syn.vertices.size()); ++i) {
        sameVerts = sameVerts && ad.vertices[i].id == syn.vertices[i].id &&
                    ad.vertices[i].pos.lon == syn.vertices[i].pos.lon &&
                    ad.vertices[i].pos.lat == syn.vertices[i].pos.lat &&
                    ad.vertices[i].baseElevation == syn.vertices[i].baseElevation;
    }
    CHECK(sameVerts);

    bool sameFaces = ad.faces.size() == syn.faces.size();
    for (std::size_t i = 0; i < std::min(ad.faces.size(), syn.faces.size()); ++i) {
        sameFaces = sameFaces && ad.faces[i].v0 == syn.faces[i].v0 &&
                    ad.faces[i].v1 == syn.faces[i].v1 &&
                    ad.faces[i].v2 == syn.faces[i].v2;
    }
    CHECK(sameFaces);

    // Row-centre lat band (no vertex on a pole).
    const double firstLat = -kHalfPi + 0.5 * kPi / static_cast<double>(latBands);
    CHECK(approx(ad.vertices[0].pos.lat, firstLat, 1e-12));
    CHECK(ad.vertices[0].pos.lat > -kHalfPi);
    CHECK(ad.vertices[0].pos.lat < kHalfPi);
}

TEST_CASE("tin_adaptive: invalid params and callbacks fail") {
    auto h = [](const CylCoord& p) { return 0.5 * p.lat; };
    tin_ns::AdaptiveTinParams ok;
    ok.baseLatBands = 6;
    ok.baseLonBands = 8;

    {
        tin_ns::AdaptiveTinParams p = ok;
        p.baseLatBands = 1;
        auto r = tin_ns::buildAdaptiveTin(p, h);
        CHECK(!r.ok());
        CHECK(!r.error().empty());
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.baseLatBands = 0;
        CHECK(!tin_ns::buildAdaptiveTin(p, h).ok());
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.baseLonBands = 2;
        auto r = tin_ns::buildAdaptiveTin(p, h);
        CHECK(!r.ok());
        CHECK(!r.error().empty());
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.baseLonBands = 0;
        CHECK(!tin_ns::buildAdaptiveTin(p, h).ok());
    }
    for (double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity()}) {
        tin_ns::AdaptiveTinParams p = ok;
        p.curvatureThreshold = bad;
        auto r = tin_ns::buildAdaptiveTin(p, h);
        CHECK(!r.ok());
        CHECK(!r.error().empty());
    }
    {
        tin_ns::AdaptiveHeightFn empty;
        auto r = tin_ns::buildAdaptiveTin(ok, empty);
        CHECK(!r.ok());
        CHECK(r.error().find("height callback") != std::string::npos);
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.maxVertices = 47;  // base = 6*8 = 48
        auto r = tin_ns::buildAdaptiveTin(p, h);
        CHECK(!r.ok());
        CHECK(r.error().find("maxVertices") != std::string::npos);
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.maxVertices = 48;  // exactly the side base count is valid, no room to split
        auto r = tin_ns::buildAdaptiveTin(p, h);
        REQUIRE(r.ok());
        CHECK(r.value().vertices.size() == 50);  // +2 mandatory pole vertices
    }
    {
        tin_ns::AdaptiveTinParams p = ok;
        p.baseLatBands = 70000;
        p.baseLonBands = 70000;  // 4.9e9 > uint32 max
        auto r = tin_ns::buildAdaptiveTin(p, h);
        CHECK(!r.ok());
        CHECK(r.error().find("too large") != std::string::npos);
    }
}

TEST_CASE("tin_adaptive: plane and constant heights produce zero refinement") {
    const std::uint32_t latBands = 6;
    const std::uint32_t lonBands = 8;

    {
        // Linear in lat only: affine in the unwrapped (lon,lat) plane on every
        // face, including faces across the seam.
        auto plane = [](const CylCoord& p) { return 0.7 * p.lat - 0.3; };
        tin_ns::AdaptiveTinParams p;
        p.baseLatBands = latBands;
        p.baseLonBands = lonBands;
        p.curvatureThreshold = 1e-3;  // well above float storage rounding
        p.maxDepth = 4;
        p.maxVertices = 0;
        auto r = tin_ns::buildAdaptiveTin(p, plane);
        REQUIRE(r.ok());
        CHECK(r.value().vertices.size() == 50);
        CHECK(r.value().faces.size() == 96);
    }
    {
        auto plane = [](const CylCoord& p) { return 2.5 * p.lat + 1.25; };
        tin_ns::AdaptiveTinParams p;
        p.baseLatBands = 8;
        p.baseLonBands = 12;
        p.curvatureThreshold = 1e-3;
        p.maxDepth = 3;
        auto r = tin_ns::buildAdaptiveTin(p, plane);
        REQUIRE(r.ok());
        // [W24/F9] 8x12: 96 side + 2 poles; 168 side faces + 24 cap fans.
        CHECK(r.value().vertices.size() == 98);
        CHECK(r.value().faces.size() == 192);
    }
    {
        auto constant = [](const CylCoord&) { return 3.25; };
        tin_ns::AdaptiveTinParams p;
        p.baseLatBands = latBands;
        p.baseLonBands = lonBands;
        p.curvatureThreshold = 1e-9;
        p.maxDepth = 5;
        auto r = tin_ns::buildAdaptiveTin(p, constant);
        REQUIRE(r.ok());
        CHECK(r.value().vertices.size() == 50);
        CHECK(r.value().faces.size() == 96);
    }
}

TEST_CASE("tin_adaptive: bump refinement concentrates vertices near curvature") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    const double sigma = 0.35;
    auto bump = [&](const CylCoord& p) { return bumpHeight(p, center, sigma); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto r = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r.ok());
    const tin_ns::Tin& t = r.value();

    // [W24/F9] side base 48/80; caps add 2 pole vertices and 16 fan faces;
    // only side faces split: S = V - 50, F = 96 + 2S.
    const std::size_t baseV = 48;
    CHECK(t.vertices.size() > baseV);
    CHECK(t.faces.size() == 96 + 2 * (t.vertices.size() - 50));

    std::size_t nearAdaptive = 0;
    std::size_t farAdaptive = 0;
    for (const auto& v : t.vertices) {
        if (std::abs(v.pos.lat) >= kHalfPi - 1e-6) continue;  // cap poles
        const double d = v.pos.distanceTo(center);
        if (d <= 0.7) ++nearAdaptive;
        if (d > 1.5) ++farAdaptive;
    }
    std::size_t nearBase = 0;
    std::size_t farBase = 0;
    for (std::uint32_t j = 0; j < p.baseLatBands; ++j) {
        for (std::uint32_t i = 0; i < p.baseLonBands; ++i) {
            const double d = gridVertex(i, j, p.baseLonBands, p.baseLatBands)
                                 .distanceTo(center);
            if (d <= 0.7) ++nearBase;
            if (d > 1.5) ++farBase;
        }
    }
    CHECK(nearBase == 2);
    CHECK(nearAdaptive > nearBase);
    CHECK(nearAdaptive >= 100);
    CHECK(nearAdaptive > 10 * nearBase);
    // Far from the bump the function is flat (err ~ 0 <= threshold): no splits
    // are triggered there, so the far vertex count is unchanged.
    CHECK(farAdaptive == farBase);
}

TEST_CASE("tin_adaptive: ridge across the seam is refined on both sides") {
    const double sigma = 0.25;
    auto ridge = [&](const CylCoord& p) { return seamRidgeHeight(p, sigma); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto r = tin_ns::buildAdaptiveTin(p, ridge);
    REQUIRE(r.ok());
    const tin_ns::Tin& t = r.value();
    CHECK(t.vertices.size() > 48);

    std::size_t seamAdaptive = 0;
    std::size_t leftSide = 0;
    std::size_t rightSide = 0;
    bool lonInRange = true;
    for (const auto& v : t.vertices) {
        lonInRange = lonInRange && v.pos.lon >= 0.0 && v.pos.lon < kTwoPi;
        const double dlon = std::fabs(core::wrapLon(v.pos.lon + kPi) - kPi);
        if (dlon < 0.2) ++seamAdaptive;
        if (v.pos.lon < 0.2) ++leftSide;
        if (v.pos.lon > kTwoPi - 0.2) ++rightSide;
    }
    CHECK(lonInRange);

    std::size_t seamBase = 0;
    for (std::uint32_t j = 0; j < 6; ++j) {
        for (std::uint32_t i = 0; i < 8; ++i) {
            const double lon = gridVertex(i, j, 8, 6).lon;
            const double dlon = std::fabs(core::wrapLon(lon + kPi) - kPi);
            if (dlon < 0.2) ++seamBase;
        }
    }
    CHECK(seamBase == 6);
    CHECK(seamAdaptive > 5 * seamBase);
    CHECK(leftSide > 10);
    CHECK(rightSide > 10);
}

TEST_CASE("tin_adaptive: threshold sensitivity is monotone") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    auto bump = [&](const CylCoord& p) { return bumpHeight(p, center, 0.35); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.maxDepth = 4;
    p.maxVertices = 3000;

    p.curvatureThreshold = 1.0e6;
    auto rHuge = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(rHuge.ok());
    CHECK(rHuge.value().vertices.size() == 50);  // no side splits + 2 poles

    p.curvatureThreshold = 0.1;
    auto rHigh = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(rHigh.ok());
    p.curvatureThreshold = 0.01;
    auto rMid = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(rMid.ok());
    p.curvatureThreshold = 0.002;
    auto rLow = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(rLow.ok());

    const std::size_t vHigh = rHigh.value().vertices.size();
    const std::size_t vMid = rMid.value().vertices.size();
    const std::size_t vLow = rLow.value().vertices.size();
    CHECK(vHigh > 48);
    CHECK(vHigh < vMid);
    CHECK(vMid < vLow);
    CHECK(vLow <= 3000);
}

TEST_CASE("tin_adaptive: maxVertices cap is hard") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    auto bump = [&](const CylCoord& p) { return bumpHeight(p, center, 0.35); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto rUncapped = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(rUncapped.ok());
    const std::size_t uncapped = rUncapped.value().vertices.size();
    CHECK(uncapped > 300);

    p.maxVertices = 98;  // side cap: base 48 + 50 splits; poles appended after
    auto r1 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r1.ok());
    CHECK(r1.value().vertices.size() == 100);  // 98 side + 2 mandatory poles
    CHECK(r1.value().faces.size() == 96 + 2 * (100 - 50));

    p.maxVertices = 200;
    auto r2 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r2.ok());
    CHECK(r2.value().vertices.size() == 202);  // 200 side + 2 poles
    CHECK(r2.value().faces.size() == 96 + 2 * (202 - 50));

    p.maxVertices = 10000;
    auto r3 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r3.ok());
    CHECK(r3.value().vertices.size() == uncapped);
    CHECK(r3.value().vertices.size() <= 10000);
}

TEST_CASE("tin_adaptive: maxDepth bounds the number of splits") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    auto bump = [&](const CylCoord& p) { return bumpHeight(p, center, 0.35); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxVertices = 0;

    // [W24/F9] side base 48/80; caps add 2 vertices / 16 faces and never split.
    const std::size_t baseV = 50;
    const std::size_t baseF = 96;

    p.maxDepth = 0;
    auto r0 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r0.ok());
    CHECK(r0.value().vertices.size() == baseV);
    CHECK(r0.value().faces.size() == baseF);

    p.maxDepth = 1;
    auto r1 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r1.ok());
    // Each side base face can split at most once => at most 80 new vertices;
    // caps/poles are not refined.
    CHECK(r1.value().vertices.size() > baseV);
    CHECK(r1.value().vertices.size() <= baseV + 80);

    p.maxDepth = 2;
    auto r2 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r2.ok());
    // Depth 0 faces contribute <= 80; depth 1 faces <= 3*80 splits.
    CHECK(r2.value().vertices.size() >= r1.value().vertices.size());
    CHECK(r2.value().vertices.size() <= baseV + 80 + 3 * 80);

    p.maxDepth = 4;
    auto r4 = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r4.ok());
    CHECK(r4.value().vertices.size() > r2.value().vertices.size());
}

TEST_CASE("tin_adaptive: determinism (two builds are bitwise identical)") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    auto bump = [&](const CylCoord& p) { return bumpHeight(p, center, 0.35); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;

    auto a = tin_ns::buildAdaptiveTin(p, bump);
    auto b = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    const tin_ns::Tin& ta = a.value();
    const tin_ns::Tin& tb = b.value();
    CHECK(ta.vertices.size() == tb.vertices.size());
    CHECK(ta.faces.size() == tb.faces.size());
    CHECK(ta.edgeCount() == tb.edgeCount());

    bool vertsIdentical = ta.vertices.size() == tb.vertices.size();
    for (std::size_t i = 0; i < std::min(ta.vertices.size(), tb.vertices.size()); ++i) {
        vertsIdentical = vertsIdentical &&
                         ta.vertices[i].id == tb.vertices[i].id &&
                         ta.vertices[i].pos.lon == tb.vertices[i].pos.lon &&
                         ta.vertices[i].pos.lat == tb.vertices[i].pos.lat &&
                         ta.vertices[i].pos.z == tb.vertices[i].pos.z &&
                         ta.vertices[i].baseElevation == tb.vertices[i].baseElevation &&
                         ta.vertices[i].kind == tb.vertices[i].kind;
    }
    CHECK(vertsIdentical);

    bool facesIdentical = ta.faces.size() == tb.faces.size();
    for (std::size_t i = 0; i < std::min(ta.faces.size(), tb.faces.size()); ++i) {
        facesIdentical = facesIdentical && ta.faces[i].v0 == tb.faces[i].v0 &&
                         ta.faces[i].v1 == tb.faces[i].v1 &&
                         ta.faces[i].v2 == tb.faces[i].v2;
    }
    CHECK(facesIdentical);
}

TEST_CASE("tin_adaptive: non-finite heights fail at base vertex and centroid") {
    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 2;

    {
        auto nanAll = [](const CylCoord&) {
            return std::numeric_limits<double>::quiet_NaN();
        };
        auto r = tin_ns::buildAdaptiveTin(p, nanAll);
        CHECK(!r.ok());
        CHECK(r.error().find("non-finite") != std::string::npos);
    }
    {
        auto infAll = [](const CylCoord&) {
            return std::numeric_limits<double>::infinity();
        };
        auto r = tin_ns::buildAdaptiveTin(p, infAll);
        CHECK(!r.ok());
    }
    {
        auto tooBig = [](const CylCoord&) { return 1.0e300; };
        auto r = tin_ns::buildAdaptiveTin(p, tooBig);
        CHECK(!r.ok());
        CHECK(r.error().find("float range") != std::string::npos);
    }
    {
        // Finite on base grid vertices, NaN anywhere else: base vertices pass
        // validation, the first sampled centroid fails.
        auto gridOnly = [&](const CylCoord& q) {
            for (std::uint32_t j = 0; j < p.baseLatBands; ++j) {
                for (std::uint32_t i = 0; i < p.baseLonBands; ++i) {
                    const CylCoord gv =
                        gridVertex(i, j, p.baseLonBands, p.baseLatBands);
                    if (std::fabs(q.lon - gv.lon) < 1e-12 &&
                        std::fabs(q.lat - gv.lat) < 1e-12) {
                        return 1.0;
                    }
                }
            }
            return std::numeric_limits<double>::quiet_NaN();
        };
        auto r = tin_ns::buildAdaptiveTin(p, gridOnly);
        CHECK(!r.ok());
        CHECK(r.error().find("centroid") != std::string::npos);
    }
}

TEST_CASE("tin_adaptive: result is a valid TIN (B5, CCW, adjacency, locateFace)") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    auto bump = [&](const CylCoord& q) { return bumpHeight(q, center, 0.35); };

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto r = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(r.ok());
    const tin_ns::Tin& t = r.value();

    bool vertsOk = true;
    for (std::size_t i = 0; i < t.vertices.size(); ++i) {
        const auto& v = t.vertices[i];
        vertsOk = vertsOk && v.id == static_cast<std::uint32_t>(i) &&
                  std::isfinite(v.pos.lon) && std::isfinite(v.pos.lat) &&
                  std::isfinite(v.baseElevation) && v.pos.lon >= 0.0 &&
                  v.pos.lon < kTwoPi && v.pos.lat >= -kHalfPi && v.pos.lat <= kHalfPi;
    }
    CHECK(vertsOk);
    CHECK(t.vertices.size() > 48);

    bool ccwOk = true;
    bool facesInRange = true;
    for (const auto& f : t.faces) {
        facesInRange = facesInRange && f.v0 < t.vertices.size() &&
                       f.v1 < t.vertices.size() && f.v2 < t.vertices.size() &&
                       f.v0 != f.v1 && f.v1 != f.v2 && f.v0 != f.v2;
        ccwOk = ccwOk && faceIsCcw(t, f);
    }
    CHECK(facesInRange);
    CHECK(ccwOk);
    // [W24/F9] side 80 + 2S, caps 16, poles +2: F = 96 + 2*(V-50).
    CHECK(t.faces.size() == 96 + 2 * (t.vertices.size() - 50));

    // Closed capped cylinder/sphere-like Euler: V - E + F = 2 -> E = V + F - 2.
    CHECK(t.edgeCount() == t.vertices.size() + t.faces.size() - 2);

    bool adjSymmetric = true;
    for (const auto& e : t.edges()) {
        const auto& nu = t.neighbors(e.u);
        const auto& nv = t.neighbors(e.v);
        adjSymmetric = adjSymmetric &&
                       std::binary_search(nu.begin(), nu.end(), e.v) &&
                       std::binary_search(nv.begin(), nv.end(), e.u) &&
                       e.length > 0.0 && std::isfinite(e.length);
    }
    CHECK(adjSymmetric);

    // Every face centroid locates to that same face, and interpolateHeight at
    // the centroid equals the mean of the three vertex elevations.
    bool locateOk = true;
    bool interpOk = true;
    for (std::size_t fi = 0; fi < t.faces.size(); ++fi) {
        const auto& f = t.faces[fi];
        const CylCoord& a = t.vertices[f.v0].pos;
        const CylCoord& b = t.vertices[f.v1].pos;
        const CylCoord& c = t.vertices[f.v2].pos;
        // [W24/F9] pole fan triangles are longitude-degenerate; cap locate/
        // interpolation is covered by dedicated polar-cap tests, so skip the
        // generic planar-centroid containment/mean check for them.
        const double kPoleEps = 1e-9;
        if (std::abs(a.lat) >= kHalfPi - kPoleEps ||
            std::abs(b.lat) >= kHalfPi - kPoleEps ||
            std::abs(c.lat) >= kHalfPi - kPoleEps) {
            continue;
        }
        const double dlonB = tin_ns::detail::wrapDiffSigned(b.lon - a.lon);
        const double dlonC = tin_ns::detail::wrapDiffSigned(c.lon - a.lon);
        CylCoord m;
        m.lon = core::wrapLon(a.lon + (dlonB + dlonC) / 3.0);
        m.lat = core::clampLat((a.lat + b.lat + c.lat) / 3.0);
        const auto lf = t.locateFace(m);
        locateOk = locateOk && lf.has_value();
        if (lf.has_value()) {
            locateOk = locateOk && *lf == fi;
            const double expected =
                (static_cast<double>(t.vertices[f.v0].baseElevation) +
                 static_cast<double>(t.vertices[f.v1].baseElevation) +
                 static_cast<double>(t.vertices[f.v2].baseElevation)) / 3.0;
            const double got =
                static_cast<double>(t.interpolateHeight(*lf, m));
            interpOk = interpOk && approx(got, expected, 1e-5);
        }
    }
    CHECK(locateOk);
    CHECK(interpOk);

    // [W24/F9] polar caps close the open bands: poles and the former gap
    // between the top row and the pole are now covered (locate + interpolate).
    CylCoord pole;
    pole.lon = 1.0;
    pole.lat = kHalfPi;
    CHECK(t.locateFace(pole).has_value());
    CHECK(std::isfinite(t.interpolateHeight(*t.locateFace(pole), pole)));
    CylCoord aboveBand;
    aboveBand.lon = 1.0;
    aboveBand.lat = kHalfPi - 1e-4;
    CHECK(t.locateFace(aboveBand).has_value());
    const auto capSample = t.sample(aboveBand);
    CHECK(capSample.has_value());
    CHECK(std::isfinite(*capSample));
    // A face centroid samples to the mean vertex height.
    const auto sample = t.sample(CylCoord{0.4, 0.1, 0.0});
    CHECK(sample.has_value());
    CHECK(std::isfinite(*sample));
}

TEST_CASE("tin_adaptive: analytic error decreases after refinement") {
    CylCoord center;
    center.lon = 0.0;
    center.lat = 0.0;
    const double sigma = 0.35;
    auto bump = [&](const CylCoord& q) { return bumpHeight(q, center, sigma); };

    auto baseRes = tin_ns::buildSyntheticCylinderTin(6, 8, bump);
    REQUIRE(baseRes.ok());

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.01;
    p.maxDepth = 4;
    p.maxVertices = 0;
    auto adRes = tin_ns::buildAdaptiveTin(p, bump);
    REQUIRE(adRes.ok());

    double maxBase = 0.0;
    double maxAd = 0.0;
    double sumBase = 0.0;
    double sumAd = 0.0;
    std::size_t nSamples = 0;
    for (int i = 0; i < 48; ++i) {
        for (int j = 0; j < 20; ++j) {
            CylCoord q;
            q.lon = kTwoPi * (static_cast<double>(i) + 0.5) / 48.0;
            q.lat = -kHalfPi + kPi * (static_cast<double>(j) + 0.5) / 20.0;
            const double h = bump(q);
            const auto sb = baseRes.value().sample(q);
            const auto sa = adRes.value().sample(q);
            if (!sb.has_value() || !sa.has_value()) continue;
            const double eb = std::fabs(h - static_cast<double>(*sb));
            const double ea = std::fabs(h - static_cast<double>(*sa));
            maxBase = std::max(maxBase, eb);
            maxAd = std::max(maxAd, ea);
            sumBase += eb;
            sumAd += ea;
            ++nSamples;
        }
    }
    CHECK(nSamples > 500);
    CHECK(maxBase > 0.05);
    CHECK(maxAd < maxBase);
    CHECK(maxAd < 0.8 * maxBase);
    CHECK(sumAd < sumBase);
}

// ===========================================================================
// Part B: PlateNoiseContext + H1 integration
// ===========================================================================

TEST_CASE("PlateNoiseContext: ids, plate type, region, biome, field") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    REQUIRE(tect.plates().size() == 6);
    CHECK(&ctx.tectonics() == &tect);

    bool idOk = true;
    bool idInRange = true;
    for (int j = 0; j < 8; ++j) {
        for (int i = 0; i < 16; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 16, 8);
            const std::uint64_t id = ctx.plateIdAt(q);
            idOk = idOk && id == static_cast<std::uint64_t>(tect.plateAt(q));
            idInRange = idInRange && id < tect.plates().size() && id != noise::NO_SEED_MASK;
        }
    }
    CHECK(idOk);
    CHECK(idInRange);

    for (std::uint32_t i = 0; i < tect.plates().size(); ++i) {
        const auto& pl = tect.plates()[i];
        CylCoord s;
        s.lon = pl.seedLon;
        s.lat = pl.seedLat;
        CHECK(ctx.plateIdAt(s) == static_cast<std::uint64_t>(i));
        CHECK(tect.plateAt(s) == i);
        const std::uint64_t rid = ctx.regionIdAt(s);
        CHECK(rid == ctx.plateIdAt(s));  // region := plate [G]
        CHECK(!ctx.plateTypeAt(s).empty());
        const char* expectedType =
            static_cast<double>(pl.baseElev) < 0.0 ? "oceanic" : "continental";
        CHECK(ctx.plateTypeAt(s) == expectedType);
        CHECK(ctx.biomeAt(s).empty());            // unavailable in M2 [G]
        CHECK(ctx.fieldHashAt("any", s) == 0);    // stub [G]
        CHECK(ctx.fieldValueAt("any", s) == 0.0); // stub [G]
    }

    // plateTypeMidElev option overrides the oceanic/continental threshold.
    {
        pipeline::PlateNoiseContextOptions opts;
        opts.plateTypeMidElev = 0.45;
        pipeline::PlateNoiseContext hiCtx(tect, opts);
        const auto& p0 = tect.plates()[0];
        CylCoord s0;
        s0.lon = p0.seedLon;
        s0.lat = p0.seedLat;
        CHECK(static_cast<double>(p0.baseElev) < 0.45);
        CHECK(hiCtx.plateTypeAt(s0) == "oceanic");
    }
    {
        pipeline::PlateNoiseContextOptions opts;
        opts.plateTypeMidElev = -100.0;  // everything above => continental
        pipeline::PlateNoiseContext allC(tect, opts);
        bool allContinental = true;
        for (const auto& pl : tect.plates()) {
            CylCoord s;
            s.lon = pl.seedLon;
            s.lat = pl.seedLat;
            allContinental = allContinental && allC.plateTypeAt(s) == "continental";
        }
        CHECK(allContinental);
    }
    {
        pipeline::PlateNoiseContextOptions opts;
        opts.plateTypeMidElev = 100.0;  // everything below => oceanic
        pipeline::PlateNoiseContext allO(tect, opts);
        bool allOceanic = true;
        for (const auto& pl : tect.plates()) {
            CylCoord s;
            s.lon = pl.seedLon;
            s.lat = pl.seedLat;
            allOceanic = allOceanic && allO.plateTypeAt(s) == "oceanic";
        }
        CHECK(allOceanic);
    }
}

TEST_CASE("PlateNoiseContext: chunk hash and plate motion hash") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContextOptions opts;
    opts.chunkSizeRad = 0.25;
    pipeline::PlateNoiseContext ctx(tect, opts);

    CylCoord pA;
    pA.lon = 0.1;
    pA.lat = 0.0;
    CylCoord pB;  // same chunk (0.25 rad grid)
    pB.lon = 0.2;
    pB.lat = 0.05;
    CylCoord pC;  // different chunk
    pC.lon = 0.8;
    pC.lat = 0.0;

    const std::uint64_t hA = ctx.chunkCoordHashAt(pA);
    CHECK(hA == ctx.chunkCoordHashAt(pA));
    CHECK(hA == ctx.chunkCoordHashAt(pB));
    CHECK(hA != ctx.chunkCoordHashAt(pC));
    CHECK(hA != noise::NO_SEED_MASK);
    CHECK(ctx.chunkCoordHashAt(pC) != noise::NO_SEED_MASK);

    // Seam wrap: lon 0 and lon 2*pi - eps are the same chunk column.
    CylCoord seamA;
    seamA.lon = 0.0;
    seamA.lat = 0.0;
    CHECK(ctx.chunkCoordHashAt(seamA) == ctx.chunkCoordHashAt(pA));

    // Disabled grid (chunkSizeRad <= 0 or non-finite) => hash 0.
    {
        pipeline::PlateNoiseContextOptions off;
        off.chunkSizeRad = 0.0;
        pipeline::PlateNoiseContext ctxOff(tect, off);
        CHECK(ctxOff.chunkCoordHashAt(pA) == 0);
        CHECK(ctxOff.chunkCoordHashAt(pC) == 0);
    }
    {
        pipeline::PlateNoiseContextOptions neg;
        neg.chunkSizeRad = -1.0;
        pipeline::PlateNoiseContext ctxNeg(tect, neg);
        CHECK(ctxNeg.chunkCoordHashAt(pA) == 0);
    }
    {
        CylCoord nanP;
        nanP.lon = std::numeric_limits<double>::quiet_NaN();
        nanP.lat = 0.0;
        CHECK(ctx.chunkCoordHashAt(nanP) == 0);
    }

    // Motion hash: constant inside a plate, differs between plates, never the
    // sentinel.
    const auto& pl0 = tect.plates()[0];
    const auto& pl1 = tect.plates()[1];
    CylCoord s0;
    s0.lon = pl0.seedLon;
    s0.lat = pl0.seedLat;
    CylCoord s1;
    s1.lon = pl1.seedLon;
    s1.lat = pl1.seedLat;
    const std::uint64_t m0 = ctx.plateMotionHashAt(s0);
    const std::uint64_t m1 = ctx.plateMotionHashAt(s1);
    CHECK(m0 == ctx.plateMotionHashAt(s0));
    CHECK(m0 != noise::NO_SEED_MASK);
    CHECK(m1 != noise::NO_SEED_MASK);
    CHECK(m0 != m1);
    // (0.5, -0.2) lies in plate 0 (same plate => same motion hash).
    CylCoord inside0;
    inside0.lon = 0.5;
    inside0.lat = -0.2;
    REQUIRE(tect.plateAt(inside0) == 0);
    CHECK(ctx.plateMotionHashAt(inside0) == m0);
}

TEST_CASE("PlateNoiseContext: boundary distances by target") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    const plate_ns::PlateBoundary* bC =
        firstBoundary(tect, plate_ns::Convergence::Convergent);
    const plate_ns::PlateBoundary* bD =
        firstBoundary(tect, plate_ns::Convergence::Divergent);
    REQUIRE(bC != nullptr);
    REQUIRE(bD != nullptr);
    CHECK(countBoundaries(tect, plate_ns::Convergence::Convergent) > 0);
    CHECK(countBoundaries(tect, plate_ns::Convergence::Divergent) > 0);

    const CylCoord midC = bC->polyline[bC->polyline.size() / 2];
    const CylCoord midD = bD->polyline[bD->polyline.size() / 2];

    CHECK(approx(ctx.distanceToBoundary(midC, "any"), 0.0, 1e-9));
    CHECK(approx(ctx.distanceToBoundary(midC, ""), 0.0, 1e-9));
    CHECK(approx(ctx.distanceToBoundary(midC, "convergent"), 0.0, 1e-9));
    CHECK(ctx.distanceToBoundary(midC, "Convergent") ==
          ctx.distanceToBoundary(midC, "convergent"));  // case-insensitive
    CHECK(ctx.distanceToBoundary(midC, "divergent") > 0.5);  // [G] distance to D
    // No transform components in this N=6 build => +infinity (mask weight 0).
    CHECK(countBoundaries(tect, plate_ns::Convergence::Transform) == 0);
    const double dTr = ctx.distanceToBoundary(midC, "transform");
    CHECK(std::isinf(dTr));
    CHECK(dTr > 0.0);

    CHECK(approx(ctx.distanceToBoundary(midD, "any"), 0.0, 1e-9));
    CHECK(approx(ctx.distanceToBoundary(midD, "divergent"), 0.0, 1e-9));
    CHECK(approx(ctx.distanceToBoundary(midD, "DIVERGENT"), 0.0, 1e-9));
    CHECK(ctx.distanceToBoundary(midD, "convergent") > 0.2);

    // Unknown target => +infinity (documented [G], W6 maps non-finite to 0).
    const double dBogus = ctx.distanceToBoundary(midC, "bogus");
    CHECK(std::isinf(dBogus));
    CHECK(dBogus > 0.0);

    // "" == "any" and the min matches a direct scan over tect.boundaries().
    CylCoord q = gridVertex(3, 5, 16, 8);
    CHECK(ctx.distanceToBoundary(q, "") == ctx.distanceToBoundary(q, "any"));
    double directMin = std::numeric_limits<double>::infinity();
    for (const auto& b : tect.boundaries()) {
        directMin = std::min(directMin, tect.distanceToBoundary(q, b));
    }
    CHECK(approx(ctx.distanceToBoundary(q, "any"), directMin, 1e-12));

    // distanceToCoast is the documented nearest-plate-boundary proxy in M2.
    for (int k = 0; k < 5; ++k) {
        CylCoord s = gridVertex(static_cast<std::uint32_t>(k * 3),
                                static_cast<std::uint32_t>(k), 16, 8);
        CHECK(ctx.distanceToCoast(s) == ctx.distanceToBoundary(s, "any"));
    }
}

TEST_CASE("PlateNoiseContext: orientation sources") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    for (std::uint32_t i = 0; i < tect.plates().size(); ++i) {
        const auto& pl = tect.plates()[i];
        CylCoord s;
        s.lon = pl.seedLon;
        s.lat = pl.seedLat;
        const double expected =
            std::atan2(static_cast<double>(pl.motionY),
                       static_cast<double>(pl.motionX));
        const double a1 = ctx.orientationAt(s, "from_plates");
        const double a2 = ctx.orientationAt(s, "connects_land");
        const double a3 = ctx.orientationAt(s, "plate_motion");
        const double a4 = ctx.orientationAt(s, "FROM_PLATES");
        CHECK(std::isfinite(a1));
        CHECK(approx(a1, expected, 1e-9));
        CHECK(approx(a2, expected, 1e-9));
        CHECK(approx(a3, expected, 1e-9));
        CHECK(approx(a4, expected, 1e-9));
    }

    // Different plates with different motion give different angles.
    const double ang0 =
        std::atan2(static_cast<double>(tect.plates()[0].motionY),
                   static_cast<double>(tect.plates()[0].motionX));
    const double ang1 =
        std::atan2(static_cast<double>(tect.plates()[1].motionY),
                   static_cast<double>(tect.plates()[1].motionX));
    CHECK(std::fabs(ang0 - ang1) > 0.5);

    // Constant within a plate.
    const auto& pl0 = tect.plates()[0];
    CylCoord s0;
    s0.lon = pl0.seedLon;
    s0.lat = pl0.seedLat;
    CylCoord inside0;
    inside0.lon = 0.5;
    inside0.lat = -0.2;
    REQUIRE(tect.plateAt(inside0) == 0);
    CHECK(ctx.orientationAt(inside0, "from_plates") ==
          ctx.orientationAt(s0, "from_plates"));

    // "default" => 0.0; unknown / empty => NaN => plugin fallback [G].
    CHECK(ctx.orientationAt(s0, "default") == 0.0);
    CHECK(ctx.orientationAt(s0, "DEFAULT") == 0.0);
    CHECK(std::isnan(ctx.orientationAt(s0, "nonsense")));
    CHECK(std::isnan(ctx.orientationAt(s0, "")));

    // "boundary" => normal angle of the nearest boundary component.
    const plate_ns::PlateBoundary* bC =
        firstBoundary(tect, plate_ns::Convergence::Convergent);
    REQUIRE(bC != nullptr);
    const CylCoord midC = bC->polyline[bC->polyline.size() / 2];
    const plate_ns::PlateBoundary* nearest = nullptr;
    double best = std::numeric_limits<double>::infinity();
    for (const auto& b : tect.boundaries()) {
        const double d = tect.distanceToBoundary(midC, b);
        if (d < best) {
            best = d;
            nearest = &b;
        }
    }
    REQUIRE(nearest != nullptr);
    const auto nrm = tect.boundaryNormal(*nearest);
    const double expectedBoundary = std::atan2(nrm.second, nrm.first);
    CHECK(approx(ctx.orientationAt(midC, "boundary"), expectedBoundary, 1e-9));
    CHECK(approx(ctx.orientationAt(midC, "plate_boundary"), expectedBoundary, 1e-9));
    CHECK(std::isfinite(ctx.orientationAt(gridVertex(2, 3, 16, 8), "boundary")));
}

TEST_CASE("SeedResolver + PlateNoiseContext: plate_id, region, motion, field") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    noise::SeedResolver resolver(kGenSeed, &ctx);
    CHECK(resolver.generatorSeed() == kGenSeed);

    constexpr std::uint64_t kSalt = 0xABCULL;
    noise::SeedSource plateSrc;
    plateSrc.kind = noise::SeedSourceKind::Mask;
    plateSrc.mask.type = noise::SeedMaskType::PlateId;
    plateSrc.mask.op = "xor";
    plateSrc.mask.salt = kSalt;

    for (std::uint32_t i = 0; i < tect.plates().size(); ++i) {
        const auto& pl = tect.plates()[i];
        CylCoord s;
        s.lon = pl.seedLon;
        s.lat = pl.seedLat;
        const std::uint64_t expected = kGenSeed ^ (static_cast<std::uint64_t>(i) ^ kSalt);
        CHECK(resolver.resolve(plateSrc, s) == expected);
    }

    // Different plates => different resolved seeds.
    const auto& p0 = tect.plates()[0];
    const auto& p1 = tect.plates()[1];
    CylCoord s0;
    s0.lon = p0.seedLon;
    s0.lat = p0.seedLat;
    CylCoord s1;
    s1.lon = p1.seedLon;
    s1.lat = p1.seedLat;
    CHECK(resolver.resolve(plateSrc, s0) != resolver.resolve(plateSrc, s1));

    // Salt changes the resolved seed.
    noise::SeedSource plateSrc0 = plateSrc;
    plateSrc0.mask.salt = 0;
    CHECK(resolver.resolve(plateSrc0, s0) == (kGenSeed ^ 0ULL));
    CHECK(resolver.resolve(plateSrc, s0) != resolver.resolve(plateSrc0, s0));

    // op add / mul combine generator_seed with (plate_id XOR salt).
    {
        noise::SeedSource addSrc = plateSrc;
        addSrc.mask.op = "add";
        const std::uint64_t mv = ctx.plateIdAt(s0) ^ kSalt;
        CHECK(resolver.resolve(addSrc, s0) == kGenSeed + mv);
        noise::SeedSource mulSrc = plateSrc;
        mulSrc.mask.op = "mul";
        CHECK(resolver.resolve(mulSrc, s0) == kGenSeed * mv);
    }

    // region mask behaves like plate_id (region := plate in M2 [G]).
    {
        noise::SeedSource regionSrc;
        regionSrc.kind = noise::SeedSourceKind::Mask;
        regionSrc.mask.type = noise::SeedMaskType::Region;
        regionSrc.mask.salt = kSalt;
        CHECK(resolver.resolve(regionSrc, s0) == resolver.resolve(plateSrc, s0));
        CHECK(resolver.resolve(regionSrc, s1) == resolver.resolve(plateSrc, s1));
    }

    // plate_motion mask uses plateMotionHashAt(p).
    {
        noise::SeedSource motionSrc;
        motionSrc.kind = noise::SeedSourceKind::Mask;
        motionSrc.mask.type = noise::SeedMaskType::PlateMotion;
        motionSrc.mask.salt = kSalt;
        const std::uint64_t mv0 = ctx.plateMotionHashAt(s0) ^ kSalt;
        CHECK(resolver.resolve(motionSrc, s0) == (kGenSeed ^ mv0));
        CHECK(resolver.resolve(motionSrc, s0) != resolver.resolve(motionSrc, s1));
    }

    // field mask: fieldHashAt stub is 0, so mask = 0 XOR salt != sentinel.
    {
        noise::SeedSource fieldSrc;
        fieldSrc.kind = noise::SeedSourceKind::Mask;
        fieldSrc.mask.type = noise::SeedMaskType::Field;
        fieldSrc.mask.field = "temperature";
        fieldSrc.mask.salt = 0x55ULL;
        CHECK(resolver.resolve(fieldSrc, s0) == (kGenSeed ^ 0x55ULL));
    }

    // Default mask type and null context => pass-through generator_seed.
    {
        noise::SeedSource defSrc;
        defSrc.kind = noise::SeedSourceKind::Mask;
        defSrc.mask.type = noise::SeedMaskType::Default;
        CHECK(resolver.resolve(defSrc, s0) == kGenSeed);
        noise::SeedResolver noCtx(kGenSeed, nullptr);
        CHECK(noCtx.resolve(plateSrc, s0) == kGenSeed);
        CHECK(noCtx.resolve(plateSrc, s1) == kGenSeed);
    }
}

TEST_CASE("Evaluator masks: distance_to_boundary convergent vs divergent") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    noise::MapConfig baseCfg = makeMaskConfig();
    baseCfg.layers.resize(1);
    auto baseEv = createOk(compileOk(baseCfg), pipeline::makeH1EvaluatorOptions(ctx));
    auto fullEv = createOk(compileOk(makeMaskConfig()),
                           pipeline::makeH1EvaluatorOptions(ctx));

    // Pick a convergent boundary midpoint whose layer contribution is non-zero.
    const plate_ns::PlateBoundary* bC = nullptr;
    CylCoord midC;
    double LC = 0.0;
    for (const auto& b : tect.boundaries()) {
        if (b.convergence != plate_ns::Convergence::Convergent) continue;
        const CylCoord m = b.polyline[b.polyline.size() / 2];
        const double L = static_cast<double>(fullEv.evaluate_bake(m)) -
                         static_cast<double>(baseEv.evaluate_bake(m));
        if (std::fabs(L) > 0.05) {
            bC = &b;
            midC = m;
            LC = L;
            break;
        }
    }
    REQUIRE(bC != nullptr);
    CHECK(std::fabs(LC) > 0.05);

    const plate_ns::PlateBoundary* bD =
        firstBoundary(tect, plate_ns::Convergence::Divergent);
    REQUIRE(bD != nullptr);
    const CylCoord midD = bD->polyline[bD->polyline.size() / 2];

    // Convergent mask, max_distance = 0.2, linear falloff.
    {
        noise::MapConfig cfg = makeMaskConfig();
        noise::MaskSpec ms;
        ms.type = "distance_to_boundary";
        ms.falloff = "linear";
        ms.params = noise::ParamValue::map({
            {"max_distance", noise::ParamValue::number(0.2)},
            {"target", noise::ParamValue::string("convergent")}});
        cfg.layers[1].apply.mask = ms;
        auto masked = createOk(compileOk(cfg), pipeline::makeH1EvaluatorOptions(ctx));

        // At the convergent boundary: d=0 => weight 1 => equals unmasked.
        CHECK(approx(masked.evaluate_bake(midC), fullEv.evaluate_bake(midC), 1e-5));
        CHECK(std::fabs(static_cast<double>(masked.evaluate_bake(midC)) -
                        static_cast<double>(baseEv.evaluate_bake(midC))) > 0.05);

        // At the divergent boundary d_conv = 0.4374 > 0.2 => weight 0 => base.
        REQUIRE(ctx.distanceToBoundary(midD, "convergent") > 0.2);
        CHECK(approx(masked.evaluate_bake(midD), baseEv.evaluate_bake(midD), 1e-7));

        // Far from every convergent boundary (> max_distance) => weight 0.
        bool foundFar = false;
        for (int j = 0; j < 20 && !foundFar; ++j) {
            for (int i = 0; i < 32 && !foundFar; ++i) {
                CylCoord q;
                q.lon = kTwoPi * (static_cast<double>(i) + 0.41) / 32.0;
                q.lat = -1.3 + 2.6 * (static_cast<double>(j) + 0.29) / 20.0;
                if (ctx.distanceToBoundary(q, "convergent") > 0.4) {
                    CHECK(approx(masked.evaluate_bake(q), baseEv.evaluate_bake(q), 1e-7));
                    foundFar = true;
                }
            }
        }
        CHECK(foundFar);
    }

    // Divergent mask, max_distance = 0.5: active at divergent boundary,
    // inactive at the convergent boundary (d_div = 1.2996 > 0.5).
    {
        noise::MapConfig cfg = makeMaskConfig();
        noise::MaskSpec ms;
        ms.type = "distance_to_boundary";
        ms.falloff = "linear";
        ms.params = noise::ParamValue::map({
            {"max_distance", noise::ParamValue::number(0.5)},
            {"target", noise::ParamValue::string("divergent")}});
        cfg.layers[1].apply.mask = ms;
        auto masked = createOk(compileOk(cfg), pipeline::makeH1EvaluatorOptions(ctx));

        CHECK(approx(masked.evaluate_bake(midD), fullEv.evaluate_bake(midD), 1e-5));
        CHECK(std::fabs(static_cast<double>(masked.evaluate_bake(midD)) -
                        static_cast<double>(baseEv.evaluate_bake(midD))) > 0.05);
        REQUIRE(ctx.distanceToBoundary(midC, "divergent") > 0.5);
        CHECK(approx(masked.evaluate_bake(midC), baseEv.evaluate_bake(midC), 1e-7));
    }
}

TEST_CASE("W23 warped PlateNoiseContext: p-space boundary distances + h1 mask") {
    plate_ns::PlateTectonicsConfig cfg;
    cfg.plateCount = 6;
    cfg.structureSeed = 42;
    cfg.boundarySamples = 9;
    const noise::NoisePlugin* curlPlugin =
        noise::NoisePluginRegistry::instance().find("curl");
    REQUIRE(curlPlugin != nullptr);
    if (curlPlugin == nullptr) return;
    noise::CurlParams cp;
    cp.frequency = 0.005;
    cp.amplitude = 50.0;
    cfg.warp = pipeline::makeCurlPlateWarp(*curlPlugin, cp, cp.amplitude, 777ULL);
    auto tr = plate_ns::PlateTectonics::build(cfg);
    REQUIRE(tr.ok());
    const plate_ns::PlateTectonics& tect = tr.value();
    pipeline::PlateNoiseContext ctx(tect);
    REQUIRE(tect.boundaries().size() == tect.voronoi().boundaries().size());
    REQUIRE(!tect.boundaries().empty());
    for (const auto& b : tect.boundaries()) {
        CHECK(b.polyline.size() ==
              std::max<std::uint32_t>(cfg.boundarySamples,
                                      plate_ns::kMinWarpedBoundarySamples));
    }

    // Context distanceToBoundary(target) == p-space min over tect.boundaries()
    // with the same convergence filter (no warpPoint(p)).
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            const CylCoord p{kTwoPi * (static_cast<double>(i) + 0.37) / 24.0,
                             -kHalfPi + kPi * (static_cast<double>(j) + 0.21) / 12.0,
                             0.0};
            const char* targets[5] = {"any", "", "convergent", "divergent",
                                      "transform"};
            for (const char* t : targets) {
                bool all = (t[0] == '\0' || std::string_view(t) == "any");
                plate_ns::Convergence want = plate_ns::Convergence::Transform;
                if (std::string_view(t) == "convergent") {
                    want = plate_ns::Convergence::Convergent;
                } else if (std::string_view(t) == "divergent") {
                    want = plate_ns::Convergence::Divergent;
                } else if (std::string_view(t) == "transform") {
                    want = plate_ns::Convergence::Transform;
                }
                double direct = std::numeric_limits<double>::infinity();
                for (const auto& b : tect.boundaries()) {
                    if (!all && b.convergence != want) continue;
                    direct = std::min(direct, tect.distanceToBoundary(p, b));
                }
                const double got = ctx.distanceToBoundary(p, t);
                if (std::isinf(direct)) {
                    CHECK(std::isinf(got));
                } else {
                    CHECK(approx(got, direct, 1e-12));
                }
            }
            CHECK(ctx.distanceToCoast(p) == ctx.distanceToBoundary(p, "any"));

            // orientation "boundary": normal angle of the p-space nearest
            // boundary component (ties by first in boundaries() order).
            double best = std::numeric_limits<double>::infinity();
            const plate_ns::PlateBoundary* nearest = nullptr;
            for (const auto& b : tect.boundaries()) {
                const double d = tect.distanceToBoundary(p, b);
                if (d < best) {
                    best = d;
                    nearest = &b;
                }
            }
            REQUIRE(nearest != nullptr);
            const auto n = tect.boundaryNormal(*nearest);
            const double expected = std::atan2(n.second, n.first);
            CHECK(approx(ctx.orientationAt(p, "boundary"), expected, 1e-9));
        }
    }

    // On warped boundary midpoints the p-space distance is zero.
    const plate_ns::PlateBoundary* bC = nullptr;
    CylCoord midC;
    for (const auto& b : tect.boundaries()) {
        if (b.convergence != plate_ns::Convergence::Convergent) continue;
        const auto& m = b.polyline[b.polyline.size() / 2];
        if (approx(ctx.distanceToBoundary(CylCoord{m.lon, m.lat, 0.0}, "any"), 0.0, 1e-9) &&
            approx(ctx.distanceToBoundary(CylCoord{m.lon, m.lat, 0.0}, "convergent"), 0.0,
                   1e-9)) {
            bC = &b;
            midC = CylCoord{m.lon, m.lat, 0.0};
            break;
        }
    }
    REQUIRE(bC != nullptr);

    // h1: hTect(p) uses the warped contours (p-space); a convergent
    // distance_to_boundary mask is active at the warped boundary midpoint and
    // inactive far from it.
    noise::MapConfig baseCfg = makeMaskConfig();
    baseCfg.layers.resize(1);
    auto baseEv = createOk(compileOk(baseCfg), pipeline::makeH1EvaluatorOptions(ctx));
    auto fullEv = createOk(compileOk(makeMaskConfig()),
                           pipeline::makeH1EvaluatorOptions(ctx));
    const double L = static_cast<double>(fullEv.evaluate_bake(midC)) -
                     static_cast<double>(baseEv.evaluate_bake(midC));
    CHECK(std::fabs(L) > 0.02);

    noise::MapConfig maskedCfg = makeMaskConfig();
    noise::MaskSpec ms;
    ms.type = "distance_to_boundary";
    ms.falloff = "linear";
    ms.params = noise::ParamValue::map({
        {"max_distance", noise::ParamValue::number(0.2)},
        {"target", noise::ParamValue::string("convergent")}});
    maskedCfg.layers[1].apply.mask = ms;
    auto masked = createOk(compileOk(maskedCfg), pipeline::makeH1EvaluatorOptions(ctx));
    CHECK(approx(masked.evaluate_bake(midC), fullEv.evaluate_bake(midC), 1e-5));

    bool foundFar = false;
    for (int j = 0; j < 20 && !foundFar; ++j) {
        for (int i = 0; i < 32 && !foundFar; ++i) {
            CylCoord q;
            q.lon = kTwoPi * (static_cast<double>(i) + 0.41) / 32.0;
            q.lat = -1.3 + 2.6 * (static_cast<double>(j) + 0.29) / 20.0;
            if (ctx.distanceToBoundary(q, "convergent") > 0.4) {
                CHECK(approx(masked.evaluate_bake(q), baseEv.evaluate_bake(q), 1e-7));
                foundFar = true;
            }
        }
    }
    CHECK(foundFar);

    // H1Field consistency at the warped boundary: sampleBake = hTect +
    // evaluate_bake, and hTect differs from the identity-map evaluation at
    // warpPoint(p) in general.
    pipeline::H1Field h1(tect, fullEv);
    CHECK(approx(h1.sampleBake(midC),
                 static_cast<double>(tect.hTect(midC)) +
                     static_cast<double>(fullEv.evaluate_bake(midC)),
                 1e-9));
    plate_ns::PlateTectonicsConfig idCfg = cfg;
    idCfg.warp = nullptr;
    auto idRes = plate_ns::PlateTectonics::build(idCfg);
    REQUIRE(idRes.ok());
    int hTectDiff = 0;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            const CylCoord p{kTwoPi * (static_cast<double>(i) + 0.37) / 24.0,
                             -kHalfPi + kPi * (static_cast<double>(j) + 0.21) / 12.0,
                             0.0};
            const CylCoord w = tect.warpPoint(p);
            if (std::fabs(static_cast<double>(tect.hTect(p)) -
                          static_cast<double>(idRes.value().hTect(w))) > 1e-5) {
                ++hTectDiff;
            }
        }
    }
    CHECK(hTectDiff > 0);
}

TEST_CASE("Evaluator masks: plate_type and plate_id") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    noise::MapConfig baseCfg = makeMaskConfig();
    baseCfg.layers.resize(1);
    auto baseEv = createOk(compileOk(baseCfg), pipeline::makeH1EvaluatorOptions(ctx));
    auto fullEv = createOk(compileOk(makeMaskConfig()),
                           pipeline::makeH1EvaluatorOptions(ctx));

    auto p0 = findMaskPoint(tect, baseEv, fullEv, ctx, 0, 0.05);
    auto p1 = findMaskPoint(tect, baseEv, fullEv, ctx, 1, 0.05);
    REQUIRE(p0.has_value());
    REQUIRE(p1.has_value());
    CHECK(ctx.plateTypeAt(*p0) == "continental");
    CHECK(ctx.plateTypeAt(*p1) == "oceanic");

    auto compileMasked = [&](noise::MaskSpec ms) {
        noise::MapConfig cfg = makeMaskConfig();
        cfg.layers[1].apply.mask = ms;
        return createOk(compileOk(cfg), pipeline::makeH1EvaluatorOptions(ctx));
    };

    // plate_type oceanic: active on plate 1, inactive on plate 0.
    {
        noise::MaskSpec ms;
        ms.type = "plate_type";
        ms.params = noise::ParamValue::map(
            {{"type", noise::ParamValue::string("oceanic")}});
        auto ev = compileMasked(ms);
        CHECK(approx(ev.evaluate_bake(*p1), fullEv.evaluate_bake(*p1), 1e-5));
        CHECK(std::fabs(static_cast<double>(ev.evaluate_bake(*p1)) -
                        static_cast<double>(baseEv.evaluate_bake(*p1))) > 0.05);
        CHECK(approx(ev.evaluate_bake(*p0), baseEv.evaluate_bake(*p0), 1e-7));
    }
    // plate_type continental: active on plate 0, inactive on plate 1.
    {
        noise::MaskSpec ms;
        ms.type = "plate_type";
        ms.params = noise::ParamValue::map(
            {{"type", noise::ParamValue::string("continental")}});
        auto ev = compileMasked(ms);
        CHECK(approx(ev.evaluate_bake(*p0), fullEv.evaluate_bake(*p0), 1e-5));
        CHECK(approx(ev.evaluate_bake(*p1), baseEv.evaluate_bake(*p1), 1e-7));
    }
    // Unknown plate type matches nothing => base everywhere.
    {
        noise::MaskSpec ms;
        ms.type = "plate_type";
        ms.params = noise::ParamValue::map(
            {{"type", noise::ParamValue::string("lava")}});
        auto ev = compileMasked(ms);
        CHECK(approx(ev.evaluate_bake(*p0), baseEv.evaluate_bake(*p0), 1e-7));
        CHECK(approx(ev.evaluate_bake(*p1), baseEv.evaluate_bake(*p1), 1e-7));
    }
    // plate_id mask: matches only the requested plate.
    {
        noise::MaskSpec ms;
        ms.type = "plate_id";
        ms.params = noise::ParamValue::map(
            {{"plate_id", noise::ParamValue::number(1.0)}});
        auto ev = compileMasked(ms);
        CHECK(approx(ev.evaluate_bake(*p1), fullEv.evaluate_bake(*p1), 1e-5));
        CHECK(approx(ev.evaluate_bake(*p0), baseEv.evaluate_bake(*p0), 1e-7));
    }
    {
        noise::MaskSpec ms;
        ms.type = "plate_id";
        ms.params = noise::ParamValue::map(
            {{"plate_id", noise::ParamValue::number(0.0)}});
        auto ev = compileMasked(ms);
        CHECK(approx(ev.evaluate_bake(*p0), fullEv.evaluate_bake(*p0), 1e-5));
        CHECK(approx(ev.evaluate_bake(*p1), baseEv.evaluate_bake(*p1), 1e-7));
    }
}

TEST_CASE("Evaluator seed_mask plate_id uses context") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    noise::MapConfig baseCfg = makeMaskConfig();
    baseCfg.layers.resize(1);
    auto baseEv = createOk(compileOk(baseCfg), pipeline::makeH1EvaluatorOptions(ctx));
    auto plainEv = createOk(compileOk(makeMaskConfig()),
                            pipeline::makeH1EvaluatorOptions(ctx));

    auto p0 = findMaskPoint(tect, baseEv, plainEv, ctx, 0, 0.05);
    auto p1 = findMaskPoint(tect, baseEv, plainEv, ctx, 1, 0.05);
    REQUIRE(p0.has_value());
    REQUIRE(p1.has_value());

    noise::MapConfig cfg = makeMaskConfig();
    noise::SeedMaskSpec sm;
    sm.type = noise::SeedMaskType::PlateId;
    sm.op = "xor";
    sm.salt = 0xABCDULL;
    cfg.layers[1].seed_mask = sm;
    auto seeded = createOk(compileOk(cfg), pipeline::makeH1EvaluatorOptions(ctx));

    const float s0 = seeded.evaluate_bake(*p0);
    const float s1 = seeded.evaluate_bake(*p1);
    CHECK(std::isfinite(s0));
    CHECK(std::isfinite(s1));
    CHECK(seeded.evaluate_bake(*p0) == s0);  // deterministic
    CHECK(seeded.evaluate_bake(*p1) == s1);
    // Plate-dependent layer seed changes the layer output on both plates.
    CHECK(std::fabs(static_cast<double>(s0) -
                    static_cast<double>(plainEv.evaluate_bake(*p0))) > 1e-3);
    CHECK(std::fabs(static_cast<double>(s1) -
                    static_cast<double>(plainEv.evaluate_bake(*p1))) > 1e-3);

    // A different salt changes the result further.
    noise::MapConfig cfg2 = makeMaskConfig();
    noise::SeedMaskSpec sm2 = sm;
    sm2.salt = 0x1234ULL;
    cfg2.layers[1].seed_mask = sm2;
    auto seeded2 = createOk(compileOk(cfg2), pipeline::makeH1EvaluatorOptions(ctx));
    CHECK(std::fabs(static_cast<double>(seeded2.evaluate_bake(*p0)) -
                    static_cast<double>(s0)) > 1e-3);
    CHECK(std::fabs(static_cast<double>(seeded2.evaluate_bake(*p1)) -
                    static_cast<double>(s1)) > 1e-3);

    // Without seed_ctx the mask is a pass-through sentinel => equals the plain
    // plan (generator_seed only).
    auto noCtx = createOk(compileOk(cfg), noise::EvaluatorOptions{});
    CHECK(approx(noCtx.evaluate_bake(*p0), plainEv.evaluate_bake(*p0), 1e-5));
    CHECK(approx(noCtx.evaluate_bake(*p1), plainEv.evaluate_bake(*p1), 1e-5));
}

TEST_CASE("Evaluator gabor orientation from_plates and fallback") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);

    // from_plates: gabor theta equals atan2(motionY, motionX) of plateAt(p).
    {
        auto gcfg = makeGaborConfig("from_plates", 0.25);
        auto ctxEv = createOk(compileOk(gcfg), pipeline::makeH1EvaluatorOptions(ctx));

        const CylCoord pA{0.5, -0.2, 0.0};  // plate 0
        const CylCoord pB{0.5, 0.2, 0.0};   // plate 1
        REQUIRE(tect.plateAt(pA) == 0);
        REQUIRE(tect.plateAt(pB) == 1);
        auto evalWithTheta = [&](const CylCoord& p, double theta) {
            FixedOrientation fo;
            fo.theta = theta;
            noise::EvaluatorOptions eo;
            eo.orientation = &fo;
            auto ev = createOk(compileOk(makeGaborConfig("from_plates", 0.25)), eo);
            return ev.evaluate_bake(p);
        };
        const double th0 = std::atan2(static_cast<double>(tect.plates()[0].motionY),
                                      static_cast<double>(tect.plates()[0].motionX));
        const double th1 = std::atan2(static_cast<double>(tect.plates()[1].motionY),
                                      static_cast<double>(tect.plates()[1].motionX));
        const float vA = ctxEv.evaluate_bake(pA);
        const float vB = ctxEv.evaluate_bake(pB);
        CHECK(std::isfinite(vA));
        CHECK(std::isfinite(vB));
        CHECK(vA == evalWithTheta(pA, th0));  // ctx angle == plate motion angle
        CHECK(vB == evalWithTheta(pB, th1));
        CHECK(vA == ctxEv.evaluate_bake(pA));  // deterministic
        // Orientation actually matters at these points.
        CHECK(std::fabs(static_cast<double>(vA) -
                        static_cast<double>(evalWithTheta(pA, th0 + 0.6))) > 0.1);
        CHECK(std::fabs(static_cast<double>(vB) -
                        static_cast<double>(evalWithTheta(pB, th1 + 0.6))) > 0.1);
    }

    // Unknown source => provider returns NaN => plugin uses (finite) fallback.
    {
        auto bogusCfg = makeGaborConfig("bogus", 0.3);
        auto ctxEv = createOk(compileOk(bogusCfg), pipeline::makeH1EvaluatorOptions(ctx));
        // Same plan with the default FallbackOrientationProvider (no options)
        // also returns NaN => identical fallback result.
        auto fallbackEv = createOk(compileOk(bogusCfg), noise::EvaluatorOptions{});
        CylCoord p{1.0, 0.3, 0.0};
        const float vCtx = ctxEv.evaluate_bake(p);
        const float vFb = fallbackEv.evaluate_bake(p);
        CHECK(std::isfinite(vCtx));
        CHECK(vCtx == vFb);

        // Different fallback angle changes the value.
        auto otherCfg = makeGaborConfig("bogus", 0.7);
        auto otherEv = createOk(compileOk(otherCfg), pipeline::makeH1EvaluatorOptions(ctx));
        CHECK(std::isfinite(otherEv.evaluate_bake(p)));
        CHECK(std::fabs(static_cast<double>(otherEv.evaluate_bake(p)) -
                        static_cast<double>(vCtx)) > 1e-3);
    }

    // "default" source => ctx returns 0.0 (finite, no fallback).
    {
        auto defCfg = makeGaborConfig("default", 0.9);
        auto ctxEv = createOk(compileOk(defCfg), pipeline::makeH1EvaluatorOptions(ctx));
        FixedOrientation fo;
        fo.theta = 0.0;
        noise::EvaluatorOptions eo;
        eo.orientation = &fo;
        auto fixedEv = createOk(compileOk(defCfg), eo);
        CylCoord p{0.5, -0.2, 0.0};
        CHECK(ctxEv.evaluate_bake(p) == fixedEv.evaluate_bake(p));
    }
}

TEST_CASE("H1Field: bake/runtime/full/sampleBake semantics and B16") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    auto ev = createOk(compileOk(makeHardConfig()), pipeline::makeH1EvaluatorOptions(ctx));
    pipeline::H1Field h1(tect, ev);
    CHECK(&h1.tectonics() == &tect);
    CHECK(&h1.evaluator() == &ev);

    bool bakeOk = true;
    bool fullOk = true;
    bool b16Ok = true;
    bool sampleOk = true;
    bool castOk = true;
    bool finiteOk = true;
    bool detOk = true;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 24, 12);
            const double hTect = static_cast<double>(tect.hTect(q));
            const double stackBake = static_cast<double>(ev.evaluate_bake(q));
            const double stackFull = static_cast<double>(ev.evaluate_full_stack(q));
            const double expectedBake = hTect + stackBake;
            const double expectedFull = hTect + stackFull;
            const float bake = h1.evaluateBake(q);
            const float runtime = h1.evaluateRuntime(q);
            const float full = h1.evaluateFull(q);
            const double sample = h1.sampleBake(q);

            finiteOk = finiteOk && std::isfinite(bake) && std::isfinite(runtime) &&
                       std::isfinite(full) && std::isfinite(sample);
            bakeOk = bakeOk && approx(static_cast<double>(bake), expectedBake, 1e-5);
            fullOk = fullOk && approx(static_cast<double>(full), expectedFull, 1e-5);
            b16Ok = b16Ok && approx(static_cast<double>(bake) +
                                        static_cast<double>(runtime),
                                    static_cast<double>(full), 1e-5);
            sampleOk = sampleOk && approx(sample, expectedBake, 1e-12);
            castOk = castOk && bake == static_cast<float>(sample);
            detOk = detOk && h1.evaluateBake(q) == bake &&
                    h1.evaluateFull(q) == full &&
                    h1.evaluateRuntime(q) == runtime &&
                    h1.sampleBake(q) == sample;
        }
    }
    CHECK(finiteOk);
    CHECK(bakeOk);
    CHECK(fullOk);
    CHECK(b16Ok);
    CHECK(sampleOk);
    CHECK(castOk);
    CHECK(detOk);
}

TEST_CASE("H1Field: h_tect ridge visible and deterministic across builds") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    auto ev = createOk(compileOk(makeHardConfig()), pipeline::makeH1EvaluatorOptions(ctx));
    pipeline::H1Field h1(tect, ev);

    // Convergent boundary midpoint: h_tect is base + tallest ridge (d=0).
    const plate_ns::PlateBoundary* bC =
        firstBoundary(tect, plate_ns::Convergence::Convergent);
    REQUIRE(bC != nullptr);
    const CylCoord midC = bC->polyline[bC->polyline.size() / 2];
    const double hTectMid = static_cast<double>(tect.hTect(midC));
    const double maxBase = std::max(static_cast<double>(tect.baseElev(bC->plateA)),
                                    static_cast<double>(tect.baseElev(bC->plateB)));
    CHECK(hTectMid > maxBase + 0.5);
    // sampleBake(mid) - eval.evaluate_bake(mid) == h_tect(mid).
    const double hTectPart = h1.sampleBake(midC) -
                             static_cast<double>(ev.evaluate_bake(midC));
    CHECK(approx(hTectPart, hTectMid, 1e-6));

    // A point outside every ridge (d >= dMax) has h_tect == plate baseElev.
    bool foundFlat = false;
    for (int j = 0; j < 16 && !foundFlat; ++j) {
        for (int i = 0; i < 32 && !foundFlat; ++i) {
            CylCoord q;
            q.lon = kTwoPi * (static_cast<double>(i) + 0.5) / 32.0;
            q.lat = -1.3 + 2.6 * (static_cast<double>(j) + 0.5) / 16.0;
            const double base = static_cast<double>(tect.baseElev(tect.plateAt(q)));
            if (std::fabs(static_cast<double>(tect.hTect(q)) - base) <= 1e-6) {
                foundFlat = true;
            }
        }
    }
    CHECK(foundFlat);

    // Second evaluator from the same YAML/seed produces identical values.
    auto ev2 = createOk(compileOk(makeHardConfig()), pipeline::makeH1EvaluatorOptions(ctx));
    pipeline::H1Field h1b(tect, ev2);
    bool same = true;
    for (int k = 0; k < 20; ++k) {
        CylCoord q;
        q.lon = kTwoPi * (static_cast<double>(k) + 0.25) / 20.0;
        q.lat = -1.0 + 2.0 * (static_cast<double>(k) + 0.5) / 20.0;
        same = same && h1.sampleBake(q) == h1b.sampleBake(q) &&
               h1.evaluateBake(q) == h1b.evaluateBake(q) &&
               h1.evaluateFull(q) == h1b.evaluateFull(q) &&
               h1.evaluateRuntime(q) == h1b.evaluateRuntime(q);
    }
    CHECK(same);
}

TEST_CASE("H1 adaptive TIN: valid, denser near convergent ridges, elevations match") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    auto ev = createOk(compileOk(makeSoftConfig()), pipeline::makeH1EvaluatorOptions(ctx));
    pipeline::H1Field h1(tect, ev);

    const std::uint32_t latBands = 8;
    const std::uint32_t lonBands = 12;
    // [W24/F9] side 8x12 = 96/168; caps add 2 pole vertices and 24 fan faces.
    const std::size_t baseV = 98;

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = latBands;
    p.baseLonBands = lonBands;
    p.curvatureThreshold = 0.10;
    p.maxDepth = 4;
    p.maxVertices = 3000;

    auto r = tin_ns::buildAdaptiveTin(
        p, [&](const CylCoord& q) { return h1.sampleBake(q); });
    REQUIRE(r.ok());
    const tin_ns::Tin& t = r.value();

    CHECK(t.vertices.size() > baseV);
    CHECK(t.vertices.size() <= 3002);  // refinement cap 3000 side + 2 poles
    // side splits S = V - 98; side faces 168 + 2S; caps +24 => 192 + 2S.
    CHECK(t.faces.size() == 192 + 2 * (t.vertices.size() - 98));
    // Closed capped mesh Euler: E = V + F - 2.
    CHECK(t.edgeCount() == t.vertices.size() + t.faces.size() - 2);

    // Vertex elevation equals evaluateBake(vertex.pos) (float) [G].
    bool elevOk = true;
    for (const auto& v : t.vertices) {
        elevOk = elevOk && approx(static_cast<double>(v.baseElevation),
                                  static_cast<double>(h1.evaluateBake(v.pos)), 1e-6);
    }
    CHECK(elevOk);

    // Geometry: B5 lon, lat in open band, CCW faces, symmetric adjacency.
    bool vertsOk = true;
    for (const auto& v : t.vertices) {
        vertsOk = vertsOk && v.pos.lon >= 0.0 && v.pos.lon < kTwoPi &&
                  v.pos.lat >= -kHalfPi && v.pos.lat <= kHalfPi &&
                  std::isfinite(v.baseElevation);
    }
    CHECK(vertsOk);
    bool ccwOk = true;
    for (const auto& f : t.faces) ccwOk = ccwOk && faceIsCcw(t, f);
    CHECK(ccwOk);
    bool adjOk = true;
    for (const auto& e : t.edges()) {
        const auto& nu = t.neighbors(e.u);
        const auto& nv = t.neighbors(e.v);
        adjOk = adjOk && std::binary_search(nu.begin(), nu.end(), e.v) &&
                std::binary_search(nv.begin(), nv.end(), e.u);
    }
    CHECK(adjOk);

    // Density: vertices concentrate near convergent ridges relative to uniform
    // base sampling (near band d < 0.15, far band d > 1.0).
    std::size_t nearAdaptive = 0;
    std::size_t farAdaptive = 0;
    for (const auto& v : t.vertices) {
        if (std::abs(v.pos.lat) >= kHalfPi - 1e-6) continue;  // cap poles
        const double d = ctx.distanceToBoundary(v.pos, "convergent");
        if (d < 0.15) ++nearAdaptive;
        if (d > 1.0) ++farAdaptive;
    }
    std::size_t nearBase = 0;
    std::size_t farBase = 0;
    for (std::uint32_t j = 0; j < latBands; ++j) {
        for (std::uint32_t i = 0; i < lonBands; ++i) {
            const double d =
                ctx.distanceToBoundary(gridVertex(i, j, lonBands, latBands),
                                       "convergent");
            if (d < 0.15) ++nearBase;
            if (d > 1.0) ++farBase;
        }
    }
    CHECK(nearBase > 0);
    CHECK(farBase > 0);
    CHECK(nearAdaptive > nearBase);
    CHECK(nearAdaptive > 3 * nearBase);
    // Density ratios over side vertices only (exclude the two cap poles).
    const double totalV = static_cast<double>(t.vertices.size() - 2);
    const double densNear = (static_cast<double>(nearAdaptive) / totalV) /
                            (static_cast<double>(nearBase) / static_cast<double>(96));
    const double densFar = (static_cast<double>(farAdaptive) / totalV) /
                           (static_cast<double>(farBase) / static_cast<double>(96));
    CHECK(densNear > 1.3);          // enriched near convergent ridges
    CHECK(densFar < 0.9);           // depleted away from ridges
    CHECK(densNear > 2.0 * densFar);

    // Determinism: second adaptive build is identical.
    auto r2 = tin_ns::buildAdaptiveTin(
        p, [&](const CylCoord& q) { return h1.sampleBake(q); });
    REQUIRE(r2.ok());
    bool identical = r2.value().vertices.size() == t.vertices.size() &&
                     r2.value().faces.size() == t.faces.size();
    for (std::size_t i = 0; i < std::min(r2.value().vertices.size(), t.vertices.size()); ++i) {
        identical = identical &&
                    r2.value().vertices[i].pos.lon == t.vertices[i].pos.lon &&
                    r2.value().vertices[i].pos.lat == t.vertices[i].pos.lat &&
                    r2.value().vertices[i].baseElevation == t.vertices[i].baseElevation;
    }
    CHECK(identical);
}

TEST_CASE("H1 adaptive TIN -> FlowGraph (M2 -> M3 end-to-end)") {
    plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    pipeline::PlateNoiseContext ctx(tect);
    auto ev = createOk(compileOk(makeSoftConfig()), pipeline::makeH1EvaluatorOptions(ctx));
    pipeline::H1Field h1(tect, ev);

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 8;
    p.baseLonBands = 12;
    p.curvatureThreshold = 0.10;
    p.maxDepth = 4;
    p.maxVertices = 2000;

    auto r = tin_ns::buildAdaptiveTin(
        p, [&](const CylCoord& q) { return h1.sampleBake(q); });
    REQUIRE(r.ok());
    const tin_ns::Tin& t = r.value();

    double minE = std::numeric_limits<double>::infinity();
    double maxE = -std::numeric_limits<double>::infinity();
    for (const auto& v : t.vertices) {
        minE = std::min(minE, static_cast<double>(v.baseElevation));
        maxE = std::max(maxE, static_cast<double>(v.baseElevation));
    }
    REQUIRE(maxE > minE + 0.5);
    const float seaLevel = static_cast<float>(minE + 0.35 * (maxE - minE));
    CHECK(seaLevel > static_cast<float>(minE));
    CHECK(seaLevel < static_cast<float>(maxE));

    auto fr = tin_ns::buildFlowGraph(t, seaLevel);
    REQUIRE(fr.ok());
    const tin_ns::FlowGraph& g = fr.value();

    CHECK(g.nodes.size() == t.vertices.size());
    std::size_t oceanNodes = 0;
    bool nodesMatch = true;
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        nodesMatch = nodesMatch && g.nodes[i].id == static_cast<std::uint32_t>(i) &&
                     g.nodes[i].elevation == t.vertices[i].baseElevation &&
                     g.nodes[i].pos.lon == t.vertices[i].pos.lon &&
                     g.nodes[i].pos.lat == t.vertices[i].pos.lat;
        if (g.nodes[i].kind == core::NodeKind::Ocean) ++oceanNodes;
    }
    CHECK(nodesMatch);
    CHECK(oceanNodes > 0);
    CHECK(oceanNodes < g.nodes.size());
    CHECK(g.allReachOcean());
    CHECK(g.allNonOceanRouted());
    CHECK(g.oceanHasNoOutgoing());
    CHECK(g.edges.size() <= g.nodes.size());

    const auto topo = g.topoSort();
    CHECK(topo.ok());
    if (topo.ok()) CHECK(topo.value().size() == g.nodes.size());

    // Deterministic rebuild: same node/edge counts and edge endpoints.
    auto fr2 = tin_ns::buildFlowGraph(t, seaLevel);
    REQUIRE(fr2.ok());
    const tin_ns::FlowGraph& g2 = fr2.value();
    bool sameFlow = g2.nodes.size() == g.nodes.size() &&
                    g2.edges.size() == g.edges.size();
    for (std::size_t i = 0; i < std::min(g2.edges.size(), g.edges.size()); ++i) {
        sameFlow = sameFlow && g2.edges[i].from == g.edges[i].from &&
                   g2.edges[i].to == g.edges[i].to &&
                   g2.edges[i].kind == g.edges[i].kind;
    }
    CHECK(sameFlow);
}

// ===========================================================================
// W22 - explicit seeding: structureSeed (plates) vs generator_seed (noise)
// ===========================================================================

TEST_CASE("W22 explicit seeding: different generator_seed keeps plates/masks, changes h1") {
    constexpr std::uint64_t kStructSeed = 42ULL;
    constexpr std::uint64_t kGenA = kGenSeed;
    constexpr std::uint64_t kGenB = kGenSeed + 1ULL;

    // Two independent tectonics builds from the same explicit structureSeed.
    plate_ns::PlateTectonics tectA = makeTectonics(6, kStructSeed);
    plate_ns::PlateTectonics tectB = makeTectonics(6, kStructSeed);

    // PlateMap bitwise identical: plates, sites, motions, baseElev,
    // boundaries, convergence (structure has no relation to generator_seed).
    CHECK(samePlateMapExact(tectA.map(), tectB.map()));

    pipeline::PlateNoiseContext ctxA(tectA);
    pipeline::PlateNoiseContext ctxB(tectB);

    // Same plate partition, hTect, masks and orientation on a probe grid.
    bool plateAtSame = true;
    bool hTectSame = true;
    bool plateIdSame = true;
    bool plateTypeSame = true;
    bool boundaryDistSame = true;
    bool orientationSame = true;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 24, 12);
            plateAtSame = plateAtSame && tectA.plateAt(q) == tectB.plateAt(q);
            hTectSame = hTectSame && tectA.hTect(q) == tectB.hTect(q);
            plateIdSame = plateIdSame && ctxA.plateIdAt(q) == ctxB.plateIdAt(q);
            plateTypeSame =
                plateTypeSame && ctxA.plateTypeAt(q) == ctxB.plateTypeAt(q);
            boundaryDistSame =
                boundaryDistSame &&
                ctxA.distanceToBoundary(q, "convergent") ==
                    ctxB.distanceToBoundary(q, "convergent") &&
                ctxA.distanceToBoundary(q, "any") ==
                    ctxB.distanceToBoundary(q, "any");
            orientationSame =
                orientationSame &&
                ctxA.orientationAt(q, "from_plates") ==
                    ctxB.orientationAt(q, "from_plates");
        }
    }
    CHECK(plateAtSame);
    CHECK(hTectSame);
    CHECK(plateIdSame);
    CHECK(plateTypeSame);
    CHECK(boundaryDistSame);
    CHECK(orientationSame);

    // seed_mask plate_id: different plates get different layer seeds, the
    // plate partition is unchanged, and generator_seed only XOR-shifts them.
    noise::SeedSource plateSrc;
    plateSrc.kind = noise::SeedSourceKind::Mask;
    plateSrc.mask.type = noise::SeedMaskType::PlateId;
    plateSrc.mask.op = "xor";
    plateSrc.mask.salt = 0xABCULL;
    noise::SeedResolver resA(kGenA, &ctxA);
    noise::SeedResolver resB(kGenB, &ctxB);
    std::vector<std::uint64_t> seedsA;
    std::vector<std::uint64_t> seedsB;
    for (std::uint32_t i = 0; i < tectA.plates().size(); ++i) {
        CylCoord s{tectA.plates()[i].seedLon, tectA.plates()[i].seedLat, 0.0};
        const std::uint64_t ra = resA.resolve(plateSrc, s);
        const std::uint64_t rb = resB.resolve(plateSrc, s);
        const std::uint64_t expectedA =
            kGenA ^ (static_cast<std::uint64_t>(i) ^ 0xABCULL);
        const std::uint64_t expectedB =
            kGenB ^ (static_cast<std::uint64_t>(i) ^ 0xABCULL);
        CHECK(ra == expectedA);
        CHECK(rb == expectedB);
        CHECK(ra != rb);  // generator_seed shifts the resolved layer seed
        seedsA.push_back(ra);
        seedsB.push_back(rb);
    }
    // Distinct plates -> distinct layer seeds under both generator seeds.
    for (std::size_t i = 0; i < seedsA.size(); ++i) {
        for (std::size_t k = i + 1; k < seedsA.size(); ++k) {
            CHECK(seedsA[i] != seedsA[k]);
            CHECK(seedsB[i] != seedsB[k]);
        }
    }

    // Same noise plan structure at two generator seeds (yaml_hash excludes it).
    noise::MapConfig hardCfg = makeHardConfig();
    noise::CompiledPlan planA = compileSeed(hardCfg, kGenA);
    noise::CompiledPlan planB = compileSeed(hardCfg, kGenB);
    CHECK(planA.yaml_hash == planB.yaml_hash);
    CHECK(planA.map_id == planB.map_id);
    CHECK(planA.generator_seed == kGenA);
    CHECK(planB.generator_seed == kGenB);
    REQUIRE(planA.layers.size() == planB.layers.size());
    for (std::size_t i = 0; i < planA.layers.size(); ++i) {
        CHECK(planA.layers[i].id == planB.layers[i].id);
        CHECK(planA.layers[i].stage == planB.layers[i].stage);
        CHECK(planA.layers[i].type_name == planB.layers[i].type_name);
    }

    auto evA = createOk(compileSeed(hardCfg, kGenA),
                        pipeline::makeH1EvaluatorOptions(ctxA));
    auto evB = createOk(compileSeed(hardCfg, kGenB),
                        pipeline::makeH1EvaluatorOptions(ctxB));
    pipeline::H1Field hA(tectA, evA);
    pipeline::H1Field hB(tectB, evB);
    int sampleDiff = 0;
    int bakeDiff = 0;
    int fullDiff = 0;
    int runtimeDiff = 0;
    bool finiteOk = true;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 24, 12);
            const double sA = hA.sampleBake(q);
            const double sB = hB.sampleBake(q);
            const float bA = hA.evaluateBake(q);
            const float bB = hB.evaluateBake(q);
            const float fA = hA.evaluateFull(q);
            const float fB = hB.evaluateFull(q);
            const float rA = hA.evaluateRuntime(q);
            const float rB = hB.evaluateRuntime(q);
            finiteOk = finiteOk && std::isfinite(sA) && std::isfinite(sB) &&
                       std::isfinite(bA) && std::isfinite(bB) &&
                       std::isfinite(fA) && std::isfinite(fB) &&
                       std::isfinite(rA) && std::isfinite(rB);
            if (std::fabs(sA - sB) > 1e-9) ++sampleDiff;
            if (bA != bB) ++bakeDiff;
            if (fA != fB) ++fullDiff;
            if (rA != rB) ++runtimeDiff;
        }
    }
    CHECK(finiteOk);
    CHECK(sampleDiff > 0);   // different generator_seed changes h1
    CHECK(bakeDiff > 0);
    CHECK(fullDiff > 0);
    CHECK(runtimeDiff > 0);

    // seed_mask plate_id plan: generator_seed changes the output while the
    // plate partition (and therefore mask(p)) stays the same.
    noise::MapConfig maskedCfg = makeMaskConfig();
    noise::SeedMaskSpec sm;
    sm.type = noise::SeedMaskType::PlateId;
    sm.op = "xor";
    sm.salt = 0xABCDULL;
    maskedCfg.layers[1].seed_mask = sm;
    auto evMaskA = createOk(compileSeed(maskedCfg, kGenA),
                            pipeline::makeH1EvaluatorOptions(ctxA));
    auto evMaskB = createOk(compileSeed(maskedCfg, kGenB),
                            pipeline::makeH1EvaluatorOptions(ctxB));
    int maskedDiff = 0;
    bool maskedFinite = true;
    for (int j = 0; j < 8; ++j) {
        for (int i = 0; i < 16; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 16, 8);
            const float a = evMaskA.evaluate_bake(q);
            const float b = evMaskB.evaluate_bake(q);
            maskedFinite = maskedFinite && std::isfinite(a) && std::isfinite(b);
            if (a != b) ++maskedDiff;
        }
    }
    CHECK(maskedFinite);
    CHECK(maskedDiff > 0);
}

TEST_CASE("W22 explicit seeding: same explicit inputs => bit-identical h1 and TIN (2x)") {
    constexpr std::uint64_t kStructSeed = 0x5EED57A0ULL;

    // Two fully independent builds with the same explicit inputs.
    plate_ns::PlateTectonics tect1 = makeTectonics(6, kStructSeed);
    plate_ns::PlateTectonics tect2 = makeTectonics(6, kStructSeed);
    CHECK(samePlateMapExact(tect1.map(), tect2.map()));

    pipeline::PlateNoiseContextOptions opts;
    opts.chunkSizeRad = 0.3;
    opts.plateTypeMidElev = 0.05;
    pipeline::PlateNoiseContext ctx1(tect1, opts);
    pipeline::PlateNoiseContext ctx2(tect2, opts);

    noise::MapConfig hardCfg = makeHardConfig();
    auto ev1 = createOk(compileSeed(hardCfg, kGenSeed),
                        pipeline::makeH1EvaluatorOptions(ctx1));
    auto ev2 = createOk(compileSeed(hardCfg, kGenSeed),
                        pipeline::makeH1EvaluatorOptions(ctx2));
    pipeline::H1Field h1(tect1, ev1);
    pipeline::H1Field h2(tect2, ev2);

    bool exact = true;
    for (int j = 0; j < 12; ++j) {
        for (int i = 0; i < 24; ++i) {
            CylCoord q = gridVertex(static_cast<std::uint32_t>(i),
                                    static_cast<std::uint32_t>(j), 24, 12);
            exact = exact && h1.sampleBake(q) == h2.sampleBake(q) &&
                    h1.evaluateBake(q) == h2.evaluateBake(q) &&
                    h1.evaluateFull(q) == h2.evaluateFull(q) &&
                    h1.evaluateRuntime(q) == h2.evaluateRuntime(q);
        }
    }
    CHECK(exact);

    tin_ns::AdaptiveTinParams p;
    p.baseLatBands = 6;
    p.baseLonBands = 8;
    p.curvatureThreshold = 0.10;
    p.maxDepth = 3;
    p.maxVertices = 1200;
    auto t1Res = tin_ns::buildAdaptiveTin(
        p, [&](const CylCoord& q) { return h1.sampleBake(q); });
    auto t2Res = tin_ns::buildAdaptiveTin(
        p, [&](const CylCoord& q) { return h2.sampleBake(q); });
    REQUIRE(t1Res.ok());
    REQUIRE(t2Res.ok());
    const tin_ns::Tin& t1 = t1Res.value();
    const tin_ns::Tin& t2 = t2Res.value();
    CHECK(t1.vertices.size() == t2.vertices.size());
    CHECK(t1.faces.size() == t2.faces.size());
    bool vertsExact =
        t1.vertices.size() == t2.vertices.size() &&
        t1.faces.size() == t2.faces.size();
    for (std::size_t i = 0;
         i < std::min(t1.vertices.size(), t2.vertices.size()); ++i) {
        vertsExact = vertsExact && t1.vertices[i].id == t2.vertices[i].id &&
                     t1.vertices[i].pos.lon == t2.vertices[i].pos.lon &&
                     t1.vertices[i].pos.lat == t2.vertices[i].pos.lat &&
                     t1.vertices[i].baseElevation ==
                         t2.vertices[i].baseElevation;
    }
    CHECK(vertsExact);
    bool facesExact =
        t1.faces.size() == t2.faces.size();
    for (std::size_t i = 0; i < std::min(t1.faces.size(), t2.faces.size());
         ++i) {
        facesExact = facesExact && t1.faces[i].v0 == t2.faces[i].v0 &&
                     t1.faces[i].v1 == t2.faces[i].v1 &&
                     t1.faces[i].v2 == t2.faces[i].v2;
    }
    CHECK(facesExact);
}
