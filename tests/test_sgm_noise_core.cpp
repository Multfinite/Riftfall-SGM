#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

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

using namespace riftfall::sgm::noise;

namespace {

class FakeOrientation : public OrientationProvider {
public:
    double orientationAt(const NoiseCoord&, std::string_view) const override { return 0.0; }
};

class TestPlugin : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "ut_test_plugin"; }
    NoiseStage allowedStages() const noexcept override { return NoiseStage::Both; }
    float evaluate(const NoiseParams&, const NoiseCoord&, std::uint64_t,
                   const OrientationProvider&) const override {
        return 0.0f;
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
    NoiseResult validate(const NoiseParams&) const override {
        return NoiseResult::failure("plugin.ut_validated_fail_plugin: invalid params");
    }
};

class ValidatedOkPlugin : public TestPlugin {
public:
    std::string_view id() const noexcept override { return "ut_validated_ok_plugin"; }
    NoiseResult validate(const NoiseParams&) const override {
        return NoiseResult::success();
    }
};

// Returns a fixed angle (including non-finite to exercise the fallback path)
// and optionally records the `source` passed by an anisotropic plugin.
class AngleOrientation : public OrientationProvider {
public:
    explicit AngleOrientation(double angle, std::string* seenSource = nullptr)
        : angle_(angle), seenSource_(seenSource) {}

    double orientationAt(const NoiseCoord&, std::string_view source) const override {
        if (seenSource_ != nullptr) *seenSource_ = std::string(source);
        return angle_;
    }

private:
    double angle_;
    std::string* seenSource_;
};

struct FakeMaskContext : MaskContext {
    std::uint64_t plateIdAt(const NoiseCoord&) const override { return 7; }
    std::uint64_t plateMotionHashAt(const NoiseCoord&) const override {
        return 0x1122334455667788ULL;
    }
    std::uint64_t chunkCoordHashAt(const NoiseCoord&) const override {
        return 0xABCDEF0123456789ULL;
    }
    std::uint64_t fieldHashAt(std::string_view field, const NoiseCoord&) const override {
        return field == "temperature" ? 0x0102030405060708ULL : NO_SEED_MASK;
    }
    std::uint64_t regionIdAt(const NoiseCoord&) const override { return 42; }
};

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

    auto ok = reg.registerPlugin(std::make_unique<UniquePlugin>());
    CHECK(ok.ok);
    CHECK(reg.find("ut_unique_plugin") != nullptr);
    bool listed = false;
    for (const auto& id : reg.list())
        if (id == "ut_unique_plugin") listed = true;
    CHECK(listed);

    auto first = reg.registerPlugin(std::make_unique<TestPlugin>());
    CHECK(first.ok);
    auto dup = reg.registerPlugin(std::make_unique<TestPlugin>());
    CHECK_FALSE(dup.ok);
    CHECK(reg.find("ut_test_plugin") != nullptr);
    CHECK(reg.find("does_not_exist") == nullptr);
}

TEST_CASE("seed resolver pass-through / constant / mask / sentinel") {
    FakeMaskContext ctx;
    FakeOrientation ori;
    NoiseCoord p{10.0, 20.0, 0.0};
    SeedResolver res(0x1234ULL, &ctx);

    SeedSource pass;
    pass.kind = SeedSourceKind::PassThrough;
    CHECK(res.resolve(pass, p) == 0x1234ULL);

    SeedSource constant;
    constant.kind = SeedSourceKind::Constant;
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

    // evaluator interface is usable with the fake orientation provider
    TestPlugin plugin;
    NoiseParams params;
    CHECK(plugin.evaluate(params, p, 1, ori) == 0.0f);
    CHECK(plugin.allowedStages() == NoiseStage::Both);
}

// Tolerant of the process-wide singleton registry: these cases only use unique
// plugin ids and never assume the registry is empty.
TEST_CASE("plugin registry rejects null, empty id and duplicate id") {
    auto& reg = NoisePluginRegistry::instance();

    CHECK_FALSE(reg.registerPlugin(nullptr).ok);
    CHECK_FALSE(reg.registerPlugin(std::make_unique<EmptyIdPlugin>()).ok);

    const auto first = reg.registerPlugin(std::make_unique<FixRegPluginA>());
    REQUIRE(first.ok);
    CHECK(reg.find("ut_fix_reg_a") != nullptr);

    const auto dup = reg.registerPlugin(std::make_unique<FixRegPluginA>());
    CHECK_FALSE(dup.ok);
    CHECK(dup.error.find("duplicate") != std::string::npos);

    CHECK(reg.find("ut_fix_reg_b") == nullptr);
    CHECK(reg.registerPlugin(std::make_unique<FixRegPluginB>()).ok);
    CHECK(reg.find("ut_fix_reg_b") != nullptr);
}

TEST_CASE("seed resolver add/mul/xor combine and unknown op fallback") {
    FakeMaskContext ctx;
    NoiseCoord p{1.0, 2.0, 3.0};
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
    NoiseCoord p{0.5, -0.25, 0.0};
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
}

TEST_CASE("seed resolver null MaskContext pass-through") {
    NoiseCoord p{0.0, 0.0, 0.0};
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
    constant.kind = SeedSourceKind::Constant;
    constant.constant = 0xFFULL;
    CHECK(res.resolve(constant, p) == (0x5EEDULL ^ 0xFFULL));
}

TEST_CASE("REGISTER_NOISE_PLUGIN static registration and duplicate tolerance") {
    auto& reg = NoisePluginRegistry::instance();

    const auto* registered = reg.find("ut_macro_registered_plugin");
    REQUIRE(registered != nullptr);
    CHECK(registered->allowedStages() == NoiseStage::Both);

    // Two macro invocations with the same id at startup: first wins, second is
    // ignored; no crash, no duplicate entry.
    const auto* dupRegistered = reg.find("ut_macro_duplicate_plugin");
    REQUIRE(dupRegistered != nullptr);
    int dupCount = 0;
    for (const auto& id : reg.list())
        if (id == "ut_macro_duplicate_plugin") ++dupCount;
    CHECK(dupCount == 1);

    // Direct duplicate submission returns a clean failure; registry stays usable.
    const auto dup = reg.registerPlugin(std::make_unique<MacroRegisteredPlugin>());
    CHECK_FALSE(dup.ok);
    CHECK(dup.error.find("duplicate") != std::string::npos);
    CHECK(reg.find("ut_macro_registered_plugin") != nullptr);
}

TEST_CASE("NoisePlugin validate default success and virtual overrides") {
    const NoiseParams params;
    const TestPlugin defaultPlugin;
    const NoiseResult ok = defaultPlugin.validate(params);
    CHECK(ok.ok);
    CHECK(ok.error.empty());

    // Virtual dispatch through the registry-owned base pointer.
    auto& reg = NoisePluginRegistry::instance();
    const auto* failing = reg.find("ut_validated_fail_plugin");
    REQUIRE(failing != nullptr);
    const NoiseResult bad = failing->validate(params);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("ut_validated_fail_plugin") != std::string::npos);

    const auto* passing = reg.find("ut_validated_ok_plugin");
    REQUIRE(passing != nullptr);
    const NoiseResult overriddenOk = passing->validate(params);
    CHECK(overriddenOk.ok);
    CHECK(overriddenOk.error.empty());
}

TEST_CASE("builtin simplex/gabor plugins static registration and stages") {
    auto& reg = NoisePluginRegistry::instance();

    const auto* simplex = reg.find("simplex");
    const auto* gabor = reg.find("gabor");
    REQUIRE(simplex != nullptr);
    REQUIRE(gabor != nullptr);
    CHECK(simplex->allowedStages() == NoiseStage::Both);
    CHECK(gabor->allowedStages() == NoiseStage::Bake);

    // Minimal plugins rely on the inherited validate default (M1-A).
    const NoiseParams params;
    CHECK(simplex->validate(params).ok);
    CHECK(gabor->validate(params).ok);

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

TEST_CASE("simplex plugin evaluate is deterministic, seed/coord sensitive and bounded") {
    const auto* plugin = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const SimplexParams params;
    const NoiseCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= -1.0f);
    CHECK(a <= 1.0f);

    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, NoiseCoord{0.81, -0.21, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, NoiseCoord{0.37, -0.21, 1.75}, seed, ori) != a);

    // Base NoiseParams and non-finite coords take the safe default path.
    const NoiseParams base;
    CHECK(std::isfinite(plugin->evaluate(base, p, seed, ori)));
    const float nanOut =
        plugin->evaluate(params, NoiseCoord{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0},
                         seed, ori);
    CHECK(std::isfinite(nanOut));
    CHECK(nanOut >= -1.0f);
    CHECK(nanOut <= 1.0f);
}

TEST_CASE("gabor plugin evaluate uses orientation hook and fallback without crashing") {
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);

    GaborParams params;
    params.frequency = 2.0;
    params.sigma = 0.5;
    params.aspect = 1.5;
    params.orientationSource = "tectonic::plate_orientation";
    const NoiseCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    std::string seenSource;
    const AngleOrientation horizontal(0.0, &seenSource);
    const float v0 = plugin->evaluate(params, p, seed, horizontal);
    CHECK(seenSource == params.orientationSource);
    CHECK(std::isfinite(v0));
    CHECK(v0 >= -1.0f);
    CHECK(v0 <= 1.0f);
    CHECK(v0 == plugin->evaluate(params, p, seed, horizontal));

    const AngleOrientation vertical(1.5707963267948966, &seenSource);
    const float v90 = plugin->evaluate(params, p, seed, vertical);
    CHECK(std::isfinite(v90));
    CHECK(v90 != v0);  // orientation actually steers the kernel

    // No orientation available (non-finite angle) -> deterministic fallback.
    const AngleOrientation unavailable(std::numeric_limits<double>::quiet_NaN());
    const float fallback = plugin->evaluate(params, p, seed, unavailable);
    CHECK(std::isfinite(fallback));
    CHECK(fallback >= -1.0f);
    CHECK(fallback <= 1.0f);
    CHECK(fallback == plugin->evaluate(params, p, seed, unavailable));

    // Seed / coord sensitivity and base-params / non-finite coord safety.
    CHECK(plugin->evaluate(params, p, seed ^ 0x99ULL, horizontal) != v0);
    CHECK(plugin->evaluate(params, NoiseCoord{0.83, -0.21, 0.0}, seed, horizontal) != v0);
    const NoiseParams base;
    CHECK(std::isfinite(plugin->evaluate(base, p, seed, horizontal)));
    const float nanOut =
        plugin->evaluate(params, NoiseCoord{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0},
                         seed, horizontal);
    CHECK(std::isfinite(nanOut));
    CHECK(nanOut >= -1.0f);
    CHECK(nanOut <= 1.0f);
}
