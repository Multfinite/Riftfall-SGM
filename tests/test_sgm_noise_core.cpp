#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <cstdint>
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
