#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

// yaml-cpp is intentionally absent (C1/B1): noise_plugin.hpp only
// forward-declares YAML::Node. This empty test-local definition provides a
// complete type so parse_params() can be called without guessing yaml-cpp
// API; the plugin stubs ignore the node entirely.
namespace YAML {
class Node {};
} // namespace YAML

namespace {

class FakeOrientation : public OrientationProvider {
public:
    double orientationAt(const CylCoord&, std::string_view) const override { return 0.0; }
};

class TestPlugin : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "ut_test_plugin"; }
    StageMask allowed_stages() const noexcept override { return StageMask::Both; }
    Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return Result<ParamsPtr>::failure("ut_test_plugin: parse stub");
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
};

class UniquePlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_unique_plugin"; }
};

class EmptyIdPlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return ""; }
};

class FixRegPluginA : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_fix_reg_a"; }
};

class FixRegPluginB : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_fix_reg_b"; }
};

// Plugins registered via REGISTER_NOISE_PLUGIN at static startup (below).
class MacroRegisteredPlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_macro_registered_plugin"; }
};

class MacroDuplicatePlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_macro_duplicate_plugin"; }
};

class ValidatedFailPlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_validated_fail_plugin"; }
    Result<void> validate(const Params&) const override {
        return Result<void>::failure("plugin.ut_validated_fail_plugin: invalid params");
    }
};

class ValidatedOkPlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_validated_ok_plugin"; }
    Result<void> validate(const Params&) const override {
        return Result<void>::success();
    }
};

// Returns a fixed angle (including non-finite to exercise the fallback path)
// and optionally records the `source` passed by an anisotropic plugin.
class AngleOrientation : public OrientationProvider {
public:
    explicit AngleOrientation(double angle, std::string* seenSource = nullptr)
        : angle_(angle), seenSource_(seenSource) {}

    double orientationAt(const CylCoord&, std::string_view source) const override {
        if (seenSource_ != nullptr) *seenSource_ = std::string(source);
        return angle_;
    }

private:
    double angle_;
    std::string* seenSource_;
};

struct FakeMaskContext : MaskContext {
    std::uint64_t plateIdAt(const CylCoord&) const override { return 7; }
    std::uint64_t plateMotionHashAt(const CylCoord&) const override {
        return 0x1122334455667788ULL;
    }
    std::uint64_t chunkCoordHashAt(const CylCoord&) const override {
        return 0xABCDEF0123456789ULL;
    }
    std::uint64_t fieldHashAt(std::string_view field, const CylCoord&) const override {
        return field == "temperature" ? 0x0102030405060708ULL : NO_SEED_MASK;
    }
    std::uint64_t regionIdAt(const CylCoord&) const override { return 42; }
};

// Plate id depends on longitude: one plate for lon < pi, another beyond.
struct PlateAwareMaskContext : MaskContext {
    std::uint64_t plateIdAt(const CylCoord& p) const override {
        return p.lon < 3.14159265358979323846 ? 7 : 9;
    }
};

// Inherits the default MaskContext methods, which all return the sentinel.
struct DefaultMaskContext : MaskContext {};

} // namespace

// Static startup registration; Meyers singleton + anonymous namespace make this
// safe across TUs. ut_macro_duplicate_plugin is deliberately registered twice
// to verify that a duplicate id is ignored without throw/UB.
REGISTER_NOISE_PLUGIN(MacroRegisteredPlugin)
REGISTER_NOISE_PLUGIN(MacroDuplicatePlugin)
REGISTER_NOISE_PLUGIN(MacroDuplicatePlugin)
REGISTER_NOISE_PLUGIN(ValidatedFailPlugin)
REGISTER_NOISE_PLUGIN(ValidatedOkPlugin)

TEST_CASE("fnv1a64 known vectors and determinism") {
    CHECK(fnv1a64("") == 0xcbf29ce484222325ULL);
    CHECK(fnv1a64("a") == 0xaf63dc4c8601ec8cULL);
    CHECK(fnv1a64("riftfall") == fnv1a64("riftfall"));
    CHECK(fnv1a64("riftfall") != fnv1a64("riftfalL"));
}

TEST_CASE("plugin registry register/find/list/duplicate") {
    auto& reg = NoisePluginRegistry::instance();

    auto ok = reg.register_plugin(std::make_unique<UniquePlugin>());
    CHECK(ok.ok());
    CHECK(static_cast<bool>(ok));
    CHECK(ok.error().empty());
    CHECK(reg.find("ut_unique_plugin") != nullptr);
    bool listed = false;
    for (const auto& id : reg.list())
        if (id == "ut_unique_plugin") listed = true;
    CHECK(listed);

    auto first = reg.register_plugin(std::make_unique<TestPlugin>());
    CHECK(first.ok());
    auto dup = reg.register_plugin(std::make_unique<TestPlugin>());
    CHECK_FALSE(dup.ok());
    CHECK_FALSE(static_cast<bool>(dup));
    CHECK(dup.error().find("duplicate") != std::string::npos);
    CHECK(dup.error().find("ut_test_plugin") != std::string::npos);
    CHECK(reg.find("ut_test_plugin") != nullptr);
    CHECK(reg.find("does_not_exist") == nullptr);
}

TEST_CASE("seed resolver pass-through / constant / mask / sentinel") {
    FakeMaskContext ctx;
    FakeOrientation ori;
    const CylCoord p{10.0, 20.0, 0.0};
    SeedResolver res(0x1234ULL, &ctx);

    CHECK(res.generatorSeed() == 0x1234ULL);
    CHECK(NO_SEED_MASK == 0xFFFFFFFFFFFFFFFFULL);

    SeedSource pass;
    pass.kind = SeedSourceKind::PassThrough;
    CHECK(res.resolve(pass, p) == 0x1234ULL);

    SeedSource constant;
    constant.kind = SeedSourceKind::ConstantSeed;
    constant.constant = 0xCAFEULL;
    CHECK(res.resolve(constant, p) == (0x1234ULL ^ 0xCAFEULL));

    SeedSource plateMask;
    plateMask.kind = SeedSourceKind::Mask;
    plateMask.mask.type = SeedMaskType::PlateId;
    plateMask.mask.salt = 0xCAFEULL;
    // mask(p) = plateId(7) XOR salt; layer_seed = gen XOR mask
    const std::uint64_t expectedPlate = 0x1234ULL ^ (7ULL ^ 0xCAFEULL);
    CHECK(res.resolve(plateMask, p) == expectedPlate);

    SeedSource defaultMask;
    defaultMask.kind = SeedSourceKind::Mask;
    defaultMask.mask.type = SeedMaskType::Default;
    CHECK(res.resolve(defaultMask, p) == 0x1234ULL);  // sentinel -> pass-through

    SeedSource chunkMask;
    chunkMask.kind = SeedSourceKind::Mask;
    chunkMask.mask.type = SeedMaskType::ChunkCoord;
    const std::uint64_t chunkHash = 0xABCDEF0123456789ULL;  // salt 0
    CHECK(res.resolve(chunkMask, p) == (0x1234ULL ^ chunkHash));

    // The plugin interface is usable with the fake orientation provider.
    TestPlugin plugin;
    NoiseParams params;
    CHECK(plugin.evaluate(params, p, 1, ori) == 0.0f);
    CHECK(plugin.validate(params).ok());
    CHECK(plugin.allowed_stages() == StageMask::Both);
    CHECK(plugin.default_params() != nullptr);
}

// Tolerant of the process-wide singleton registry: these cases only use unique
// plugin ids and never assume the registry is empty.
TEST_CASE("plugin registry rejects null, empty id and duplicate id") {
    auto& reg = NoisePluginRegistry::instance();

    CHECK_FALSE(reg.register_plugin(nullptr).ok());
    CHECK_FALSE(reg.register_plugin(std::make_unique<EmptyIdPlugin>()).ok());

    const auto first = reg.register_plugin(std::make_unique<FixRegPluginA>());
    REQUIRE(first.ok());
    CHECK(reg.find("ut_fix_reg_a") != nullptr);

    const auto dup = reg.register_plugin(std::make_unique<FixRegPluginA>());
    CHECK_FALSE(dup.ok());
    CHECK(dup.error().find("duplicate") != std::string::npos);

    CHECK(reg.find("ut_fix_reg_b") == nullptr);
    CHECK(reg.register_plugin(std::make_unique<FixRegPluginB>()).ok());
    CHECK(reg.find("ut_fix_reg_b") != nullptr);
}

TEST_CASE("seed resolver add/mul/xor combine and unknown op fallback") {
    FakeMaskContext ctx;
    const CylCoord p{1.0, 2.0, 3.0};
    const std::uint64_t gen = 0x1234ULL;
    const std::uint64_t mask = 7ULL ^ 0x00FFULL;  // plateId(7) XOR salt
    SeedResolver res(gen, &ctx);

    SeedSource src;
    src.kind = SeedSourceKind::Mask;
    src.mask.type = SeedMaskType::PlateId;
    src.mask.salt = 0x00FFULL;

    src.mask.op = "xor";
    CHECK(res.resolve(src, p) == (gen ^ mask));
    src.mask.op = "add";
    CHECK(res.resolve(src, p) == (gen + mask));
    src.mask.op = "mul";
    CHECK(res.resolve(src, p) == (gen * mask));
    // Unknown op silently defaults to xor; validation belongs to YAML compilation.
    src.mask.op = "unknown_op";
    CHECK(res.resolve(src, p) == (gen ^ mask));
}

TEST_CASE("seed resolver PlateMotion/Field/Region masks and sentinel") {
    FakeMaskContext ctx;
    const CylCoord p{0.5, -0.25, 0.0};
    SeedResolver res(0xABCDULL, &ctx);

    SeedSource src;
    src.kind = SeedSourceKind::Mask;

    src.mask.type = SeedMaskType::PlateMotion;
    src.mask.salt = 0x10ULL;
    CHECK(res.resolve(src, p) == (0xABCDULL ^ (0x1122334455667788ULL ^ 0x10ULL)));

    src.mask.type = SeedMaskType::Field;
    src.mask.field = "temperature";
    src.mask.salt = 0x20ULL;
    CHECK(res.resolve(src, p) == (0xABCDULL ^ (0x0102030405060708ULL ^ 0x20ULL)));

    src.mask.field = "missing_field";  // NO_SEED_MASK -> pass-through
    CHECK(res.resolve(src, p) == 0xABCDULL);

    src.mask.field.clear();
    src.mask.salt = 0;
    src.mask.type = SeedMaskType::Region;
    CHECK(res.resolve(src, p) == (0xABCDULL ^ 42ULL));

    // Sentinel invariant: mask providers must never return NO_SEED_MASK as a
    // real id/hash; returning it means "no mask value" -> generator_seed.
    src.mask.type = SeedMaskType::Region;
    src.mask.op = "mul";
    src.mask.salt = 0xDEADULL;
    struct SentinelContext : MaskContext {
        std::uint64_t regionIdAt(const CylCoord&) const override { return NO_SEED_MASK; }
    } sc;
    SeedResolver sentinelRes(0xABCDULL, &sc);
    CHECK(sentinelRes.resolve(src, p) == 0xABCDULL);
}

TEST_CASE("seed resolver null MaskContext pass-through") {
    const CylCoord p{0.0, 0.0, 0.0};
    SeedResolver res(0x5EEDULL, nullptr);
    const SeedMaskType types[] = {
        SeedMaskType::Default, SeedMaskType::PlateId,   SeedMaskType::PlateMotion,
        SeedMaskType::ChunkCoord, SeedMaskType::Field,  SeedMaskType::Region
    };
    for (SeedMaskType type : types) {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = type;
        src.mask.op = "add";
        src.mask.salt = 0x99ULL;
        CHECK(res.resolve(src, p) == 0x5EEDULL);
    }

    SeedSource constant;
    constant.kind = SeedSourceKind::ConstantSeed;
    constant.constant = 0xFFULL;
    CHECK(res.resolve(constant, p) == (0x5EEDULL ^ 0xFFULL));
}

TEST_CASE("seed resolver default MaskContext sentinel pass-through invariant") {
    DefaultMaskContext ctx;  // every accessor returns NO_SEED_MASK
    const CylCoord p{0.0, 0.0, 0.0};
    SeedResolver res(0x7777ULL, &ctx);
    const SeedMaskType types[] = {
        SeedMaskType::Default, SeedMaskType::PlateId,   SeedMaskType::PlateMotion,
        SeedMaskType::ChunkCoord, SeedMaskType::Field,  SeedMaskType::Region
    };
    for (SeedMaskType type : types) {
        SeedSource src;
        src.kind = SeedSourceKind::Mask;
        src.mask.type = type;
        src.mask.salt = 0x42ULL;
        for (const char* op : {"xor", "add", "mul"}) {
            src.mask.op = op;
            // Sentinel mask value -> generator_seed regardless of op/salt.
            CHECK(res.resolve(src, p) == 0x7777ULL);
        }
    }
}

TEST_CASE("seed resolver plate_id constant within plate and jumps across plates") {
    PlateAwareMaskContext ctx;
    const CylCoord insideA1{0.5, 0.1, 0.0};
    const CylCoord insideA2{1.5, -0.2, 0.0};
    const CylCoord insideB{4.0, 0.0, 0.0};
    const std::uint64_t gen = 0x1234ULL;
    const std::uint64_t salt = 0x55ULL;
    SeedResolver res(gen, &ctx);

    SeedSource src;
    src.kind = SeedSourceKind::Mask;
    src.mask.type = SeedMaskType::PlateId;
    src.mask.op = "xor";
    src.mask.salt = salt;

    const auto seedA1 = res.resolve(src, insideA1);
    const auto seedA2 = res.resolve(src, insideA2);
    const auto seedB = res.resolve(src, insideB);
    CHECK(seedA1 == seedA2);                        // same plate -> same seed
    CHECK(seedA1 == (gen ^ (7ULL ^ salt)));
    CHECK(seedB == (gen ^ (9ULL ^ salt)));
    CHECK(seedA1 != seedB);                         // plate boundary -> jump

    // Changing generator_seed shifts every plate identically (relative diff kept).
    SeedResolver shifted(gen ^ 0x1ULL, &ctx);
    CHECK(shifted.resolve(src, insideA1) == (seedA1 ^ 0x1ULL));
    CHECK(shifted.resolve(src, insideB) == (seedB ^ 0x1ULL));
}

TEST_CASE("REGISTER_NOISE_PLUGIN static registration and duplicate tolerance") {
    auto& reg = NoisePluginRegistry::instance();

    const auto* registered = reg.find("ut_macro_registered_plugin");
    REQUIRE(registered != nullptr);
    CHECK(registered->allowed_stages() == StageMask::Both);
    CHECK(registered->id() == "ut_macro_registered_plugin");

    // Two macro invocations with the same id at startup: first wins, second is
    // ignored; no crash, no duplicate entry.
    const auto* dupRegistered = reg.find("ut_macro_duplicate_plugin");
    REQUIRE(dupRegistered != nullptr);
    int dupCount = 0;
    for (const auto& id : reg.list())
        if (id == "ut_macro_duplicate_plugin") ++dupCount;
    CHECK(dupCount == 1);

    // Direct duplicate submission returns a clean failure; registry stays usable.
    const auto dup = reg.register_plugin(std::make_unique<MacroRegisteredPlugin>());
    CHECK_FALSE(dup.ok());
    CHECK(dup.error().find("duplicate") != std::string::npos);
    CHECK(reg.find("ut_macro_registered_plugin") != nullptr);
}

TEST_CASE("NoisePlugin validate default success and virtual overrides") {
    const NoiseParams params;
    const TestPlugin defaultPlugin;
    const Result<void> ok = defaultPlugin.validate(params);
    CHECK(ok.ok());
    CHECK(ok.error().empty());

    // Virtual dispatch through the registry-owned base pointer.
    auto& reg = NoisePluginRegistry::instance();
    const auto* failing = reg.find("ut_validated_fail_plugin");
    REQUIRE(failing != nullptr);
    const Result<void> bad = failing->validate(params);
    CHECK_FALSE(bad.ok());
    CHECK(bad.error().find("ut_validated_fail_plugin") != std::string::npos);

    const auto* passing = reg.find("ut_validated_ok_plugin");
    REQUIRE(passing != nullptr);
    const Result<void> overriddenOk = passing->validate(params);
    CHECK(overriddenOk.ok());
    CHECK(overriddenOk.error().empty());
}

TEST_CASE("builtin simplex/gabor plugins static registration and stages") {
    auto& reg = NoisePluginRegistry::instance();

    const auto* simplex = reg.find("simplex");
    const auto* gabor = reg.find("gabor");
    REQUIRE(simplex != nullptr);
    REQUIRE(gabor != nullptr);
    CHECK(simplex->id() == "simplex");
    CHECK(gabor->id() == "gabor");

    // §6.2 builtins: gabor -> BakeOnly, simplex -> Both (StageMask).
    CHECK(simplex->allowed_stages() == StageMask::Both);
    CHECK(gabor->allowed_stages() == StageMask::BakeOnly);
    CHECK(simplex->allowed_stages().contains(Stage::Bake));
    CHECK(simplex->allowed_stages().contains(Stage::Runtime));
    CHECK_FALSE(simplex->allowed_stages().contains_warp());
    CHECK(gabor->allowed_stages().contains(Stage::Bake));
    CHECK_FALSE(gabor->allowed_stages().contains(Stage::Runtime));
    CHECK_FALSE(gabor->allowed_stages().contains_warp());

    // Singleton-tolerant: exactly one occurrence of each id regardless of how
    // many TUs included the headers and ran the static registrars.
    int simplexCount = 0;
    int gaborCount = 0;
    for (const auto& id : reg.list()) {
        if (id == "simplex") ++simplexCount;
        if (id == "gabor") ++gaborCount;
    }
    CHECK(simplexCount == 1);
    CHECK(gaborCount == 1);
}

TEST_CASE("builtin parse_params stub failure and default_params") {
    const auto* simplex = NoisePluginRegistry::instance().find("simplex");
    const auto* gabor = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(simplex != nullptr);
    REQUIRE(gabor != nullptr);

    // parse_params is an honest stub until yaml-cpp adapter (C1/B1).
    YAML::Node node;
    const auto gParsed = gabor->parse_params(node);
    CHECK_FALSE(gParsed.ok());
    CHECK(gParsed.error().find("parse_params") != std::string::npos);
    CHECK(gParsed.error().find("yaml-cpp adapter (C1/B1)") != std::string::npos);
    const auto sParsed = simplex->parse_params(node);
    CHECK_FALSE(sParsed.ok());
    CHECK(sParsed.error().find("parse_params") != std::string::npos);
    CHECK(sParsed.error().find("yaml-cpp adapter (C1/B1)") != std::string::npos);

    // Gabor defaults match the §6.3 schema + documented [G] kernel constants.
    ParamsPtr gDefaults = gabor->default_params();
    REQUIRE(gDefaults != nullptr);
    const auto* gp = dynamic_cast<const GaborParams*>(gDefaults.get());
    REQUIRE(gp != nullptr);
    CHECK(gp->frequency == 2.0);
    CHECK(gp->anisotropy == 1.0);
    CHECK(gp->orientation.source == "default");
    CHECK(gp->orientation.fallback == 0.0);
    CHECK(gp->sigma == 0.5);
    CHECK(gp->phase == 0.0);
    CHECK(gabor->validate(*gDefaults).ok());

    // Simplex defaults match §6.3 micro_ridges field set.
    ParamsPtr sDefaults = simplex->default_params();
    REQUIRE(sDefaults != nullptr);
    const auto* sp = dynamic_cast<const SimplexParams*>(sDefaults.get());
    REQUIRE(sp != nullptr);
    CHECK(sp->frequency == 1.0);
    CHECK(sp->octaves == 3);
    CHECK(sp->lacunarity == 2.0);
    CHECK(sp->gain == 0.5);
    CHECK(simplex->validate(*sDefaults).ok());
}

TEST_CASE("simplex validate accepts valid params and rejects out-of-range") {
    const auto* plugin = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(plugin != nullptr);

    // Valid defaults and a §6.3-style spec example.
    const auto defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->validate(*defaults).ok());

    SimplexParams spec;
    spec.frequency = 0.01;
    spec.octaves = 5;
    spec.lacunarity = 2.0;
    spec.gain = 0.5;
    CHECK(plugin->validate(spec).ok());

    // Base NoiseParams is not this plugin's concrete params type.
    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("simplex") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    auto expectInvalid = [&](auto mutate, const char* field) {
        SimplexParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("simplex") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](SimplexParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](SimplexParams& p) { p.frequency = -0.5; }, "frequency");
    expectInvalid([nan](SimplexParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](SimplexParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([](SimplexParams& p) { p.octaves = 0; }, "octaves");
    expectInvalid([](SimplexParams& p) { p.octaves = -2; }, "octaves");
    expectInvalid([](SimplexParams& p) { p.lacunarity = 1.0; }, "lacunarity");
    expectInvalid([](SimplexParams& p) { p.lacunarity = 0.5; }, "lacunarity");
    expectInvalid([nan](SimplexParams& p) { p.lacunarity = nan; }, "lacunarity");
    expectInvalid([inf](SimplexParams& p) { p.lacunarity = inf; }, "lacunarity");
    expectInvalid([](SimplexParams& p) { p.gain = 0.0; }, "gain");
    expectInvalid([](SimplexParams& p) { p.gain = 1.0; }, "gain");
    expectInvalid([](SimplexParams& p) { p.gain = 1.5; }, "gain");
    expectInvalid([](SimplexParams& p) { p.gain = -0.2; }, "gain");
    expectInvalid([nan](SimplexParams& p) { p.gain = nan; }, "gain");
}

TEST_CASE("gabor validate accepts valid params and rejects out-of-range") {
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);

    const auto defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->validate(*defaults).ok());

    // §6.3 fold_gabor params: frequency 0.02, anisotropy 2.5,
    // orientation { source: connects_land, fallback: 0.0 }.
    GaborParams fold;
    fold.frequency = 0.02;
    fold.anisotropy = 2.5;
    fold.orientation.source = "connects_land";
    fold.orientation.fallback = 0.0;
    CHECK(plugin->validate(fold).ok());

    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("gabor") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    auto expectInvalid = [&](auto mutate, const char* field) {
        GaborParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("gabor") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](GaborParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](GaborParams& p) { p.frequency = -1.0; }, "frequency");
    expectInvalid([nan](GaborParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](GaborParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([](GaborParams& p) { p.anisotropy = 0.0; }, "anisotropy");
    expectInvalid([](GaborParams& p) { p.anisotropy = -2.0; }, "anisotropy");
    expectInvalid([nan](GaborParams& p) { p.anisotropy = nan; }, "anisotropy");
    expectInvalid([inf](GaborParams& p) { p.anisotropy = inf; }, "anisotropy");
    expectInvalid([nan](GaborParams& p) { p.orientation.fallback = nan; },
                  "orientation.fallback");
    expectInvalid([inf](GaborParams& p) { p.orientation.fallback = inf; },
                  "orientation.fallback");
    expectInvalid([](GaborParams& p) { p.sigma = 0.0; }, "sigma");
    expectInvalid([nan](GaborParams& p) { p.sigma = nan; }, "sigma");
    expectInvalid([nan](GaborParams& p) { p.phase = nan; }, "phase");
}

TEST_CASE("simplex plugin evaluate is deterministic, seed/coord sensitive and bounded") {
    const auto* plugin = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const SimplexParams params;
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= -1.0f);
    CHECK(a <= 1.0f);

    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.81, -0.21, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, -0.21, 1.75}, seed, ori) != a);

    // default_params() evaluates identically to the concrete defaults.
    const auto defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->evaluate(*defaults, p, seed, ori) == a);

    // Base NoiseParams and non-finite coords take the safe default path.
    const NoiseParams base;
    CHECK(plugin->evaluate(base, p, seed, ori) == a);
    const float nanOut =
        plugin->evaluate(params, CylCoord{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0},
                         seed, ori);
    CHECK(std::isfinite(nanOut));
    CHECK(nanOut >= -1.0f);
    CHECK(nanOut <= 1.0f);
    const float infOut =
        plugin->evaluate(params, CylCoord{std::numeric_limits<double>::infinity(), 0.0, 0.0},
                         seed, ori);
    CHECK(std::isfinite(infOut));

    // Out-of-range field values fall back to defaults in evaluate().
    SimplexParams clamped;
    clamped.octaves = 0;  // <= 0 -> default 3, same as SimplexParams{}
    CHECK(plugin->evaluate(clamped, p, seed, ori) == a);
    SimplexParams deep;
    deep.octaves = 9;
    SimplexParams saturated;
    saturated.octaves = 8;
    CHECK(plugin->evaluate(deep, p, seed, ori) ==
          plugin->evaluate(saturated, p, seed, ori));
}

TEST_CASE("gabor plugin evaluate uses orientation hook and fallback without crashing") {
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);

    GaborParams params;
    params.frequency = 2.0;
    params.anisotropy = 1.5;
    params.orientation.source = "tectonic::plate_orientation";
    params.orientation.fallback = 0.0;
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    std::string seenSource;
    const AngleOrientation horizontal(0.0, &seenSource);
    const float v0 = plugin->evaluate(params, p, seed, horizontal);
    CHECK(seenSource == params.orientation.source);
    CHECK(std::isfinite(v0));
    CHECK(v0 >= -1.0f);
    CHECK(v0 <= 1.0f);
    CHECK(v0 == plugin->evaluate(params, p, seed, horizontal));

    const AngleOrientation vertical(1.5707963267948966, &seenSource);
    const float v90 = plugin->evaluate(params, p, seed, vertical);
    CHECK(std::isfinite(v90));
    CHECK(v90 != v0);  // orientation actually steers the kernel

    // No orientation available (non-finite angle) -> configured fallback.
    // Params fallback is 0.0, which equals the horizontal provider angle.
    const AngleOrientation unavailable(std::numeric_limits<double>::quiet_NaN());
    const float fallback = plugin->evaluate(params, p, seed, unavailable);
    CHECK(std::isfinite(fallback));
    CHECK(fallback >= -1.0f);
    CHECK(fallback <= 1.0f);
    CHECK(fallback == v0);
    CHECK(fallback == plugin->evaluate(params, p, seed, unavailable));

    // A different configured fallback steers the unavailable-orientation result.
    GaborParams rotated = params;
    rotated.orientation.fallback = 1.5707963267948966;
    CHECK(plugin->evaluate(rotated, p, seed, unavailable) == v90);

    // Invalid fallback (NaN) degrades to a deterministic layer-seed angle.
    GaborParams badFallback = params;
    badFallback.orientation.fallback = std::numeric_limits<double>::quiet_NaN();
    const float degraded = plugin->evaluate(badFallback, p, seed, unavailable);
    CHECK(std::isfinite(degraded));
    CHECK(degraded >= -1.0f);
    CHECK(degraded <= 1.0f);
    CHECK(degraded == plugin->evaluate(badFallback, p, seed, unavailable));

    // Anisotropy and frequency steer the kernel.
    GaborParams isotropic = params;
    isotropic.anisotropy = 1.0;
    CHECK(plugin->evaluate(isotropic, p, seed, horizontal) != v0);
    GaborParams slower = params;
    slower.frequency = 1.0;
    CHECK(plugin->evaluate(slower, p, seed, horizontal) != v0);

    // Seed / coord sensitivity and base-params / non-finite coord safety.
    CHECK(plugin->evaluate(params, p, seed ^ 0x99ULL, horizontal) != v0);
    CHECK(plugin->evaluate(params, CylCoord{0.83, -0.21, 0.0}, seed, horizontal) != v0);
    const NoiseParams base;
    const GaborParams defaults;
    CHECK(std::isfinite(plugin->evaluate(base, p, seed, horizontal)));
    CHECK(plugin->evaluate(base, p, seed, horizontal) ==
          plugin->evaluate(defaults, p, seed, horizontal));
    const float nanOut =
        plugin->evaluate(params, CylCoord{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0},
                         seed, horizontal);
    CHECK(std::isfinite(nanOut));
    CHECK(nanOut >= -1.0f);
    CHECK(nanOut <= 1.0f);
}
