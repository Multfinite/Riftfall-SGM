#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <memory>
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

struct FakeMaskContext : MaskContext {
    std::uint64_t plateIdAt(const NoiseCoord&) const override { return 7; }
    std::uint64_t chunkCoordHashAt(const NoiseCoord&) const override {
        return 0xABCDEF0123456789ULL;
    }
};

} // namespace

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
