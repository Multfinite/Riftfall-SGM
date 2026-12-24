#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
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
#include <string>
#include <string_view>
#include <vector>

using namespace riftfall::sgm::noise;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::Result;
using core::Stage;
using core::StageMask;

// yaml-cpp is intentionally absent (C1/B1): noise_plugin.hpp only
// forward-declares YAML::Node. This empty test-local definition provides a
// complete type so parse_params() can be called; the plugin stubs ignore the
// node entirely.
namespace YAML {
class Node {};
} // namespace YAML

namespace {

class FakeOrientation : public OrientationProvider {
public:
    double theta = 0.0;
    double orientationAt(const CylCoord&, std::string_view) const override {
        return theta;
    }
};

bool containsId(const std::vector<std::string>& ids, std::string_view id) {
    for (const auto& entry : ids)
        if (entry == id) return true;
    return false;
}

void checkParseStub(const NoisePlugin* plugin) {
    REQUIRE(plugin != nullptr);
    YAML::Node node;
    const auto parsed = plugin->parse_params(node);
    CHECK_FALSE(parsed.ok());
    CHECK_FALSE(static_cast<bool>(parsed));
    CHECK(parsed.error().find("parse_params") != std::string::npos);
    CHECK(parsed.error().find("yaml-cpp adapter (C1/B1)") != std::string::npos);
}

} // namespace

TEST_CASE("builtin: all six plugins registered exactly once") {
    auto& reg = NoisePluginRegistry::instance();
    const auto ids = reg.list();

    const NoisePlugin* gabor = reg.find("gabor");
    const NoisePlugin* simplex = reg.find("simplex");
    const NoisePlugin* value = reg.find("value");
    const NoisePlugin* ridged = reg.find("ridged_simplex");
    const NoisePlugin* perlin = reg.find("perlin");
    const NoisePlugin* curl = reg.find("curl");

    REQUIRE(gabor != nullptr);
    REQUIRE(simplex != nullptr);
    REQUIRE(value != nullptr);
    REQUIRE(ridged != nullptr);
    REQUIRE(perlin != nullptr);
    REQUIRE(curl != nullptr);

    CHECK(gabor->id() == "gabor");
    CHECK(simplex->id() == "simplex");
    CHECK(value->id() == "value");
    CHECK(ridged->id() == "ridged_simplex");
    CHECK(perlin->id() == "perlin");
    CHECK(curl->id() == "curl");

    CHECK(containsId(ids, "gabor"));
    CHECK(containsId(ids, "simplex"));
    CHECK(containsId(ids, "value"));
    CHECK(containsId(ids, "ridged_simplex"));
    CHECK(containsId(ids, "perlin"));
    CHECK(containsId(ids, "curl"));

    int gaborCount = 0;
    int simplexCount = 0;
    int valueCount = 0;
    int ridgedCount = 0;
    int perlinCount = 0;
    int curlCount = 0;
    for (const auto& id : ids) {
        if (id == "gabor") ++gaborCount;
        if (id == "simplex") ++simplexCount;
        if (id == "value") ++valueCount;
        if (id == "ridged_simplex") ++ridgedCount;
        if (id == "perlin") ++perlinCount;
        if (id == "curl") ++curlCount;
    }
    CHECK(gaborCount == 1);
    CHECK(simplexCount == 1);
    CHECK(valueCount == 1);
    CHECK(ridgedCount == 1);
    CHECK(perlinCount == 1);
    CHECK(curlCount == 1);

    CHECK(reg.find("no_such_builtin_plugin") == nullptr);
}

TEST_CASE("builtin: stage masks follow §6.2 rules 8-9") {
    auto& reg = NoisePluginRegistry::instance();
    const auto* gabor = reg.find("gabor");
    const auto* simplex = reg.find("simplex");
    const auto* value = reg.find("value");
    const auto* ridged = reg.find("ridged_simplex");
    const auto* perlin = reg.find("perlin");
    const auto* curl = reg.find("curl");
    REQUIRE(gabor != nullptr);
    REQUIRE(simplex != nullptr);
    REQUIRE(value != nullptr);
    REQUIRE(ridged != nullptr);
    REQUIRE(perlin != nullptr);
    REQUIRE(curl != nullptr);

    // gabor: BakeOnly.
    CHECK(gabor->allowed_stages() == StageMask::BakeOnly);
    CHECK(gabor->allowed_stages().contains(Stage::Bake));
    CHECK_FALSE(gabor->allowed_stages().contains(Stage::Runtime));
    CHECK_FALSE(gabor->allowed_stages().contains_warp());

    // curl: DomainWarpOnly — accepted in domain_warp, rejected in layers.
    CHECK(curl->allowed_stages() == StageMask::DomainWarpOnly);
    CHECK(curl->allowed_stages().contains_warp());
    CHECK_FALSE(curl->allowed_stages().contains(Stage::Bake));
    CHECK_FALSE(curl->allowed_stages().contains(Stage::Runtime));

    // simplex/value/ridged_simplex/perlin: Both (layer stages, not warp).
    const NoisePlugin* bothPlugins[] = {simplex, value, ridged, perlin};
    for (const NoisePlugin* plugin : bothPlugins) {
        CHECK(plugin->allowed_stages() == StageMask::Both);
        CHECK(plugin->allowed_stages().contains(Stage::Bake));
        CHECK(plugin->allowed_stages().contains(Stage::Runtime));
        CHECK_FALSE(plugin->allowed_stages().contains_warp());
    }

    CHECK(StageMask::DomainWarpOnly != StageMask::Both);
    CHECK(StageMask::BakeOnly != StageMask::Both);
}

TEST_CASE("builtin: parse_params stub failure for all six plugins") {
    auto& reg = NoisePluginRegistry::instance();
    const char* ids[] = {"gabor", "simplex", "value", "ridged_simplex", "perlin", "curl"};
    for (const char* id : ids) {
        INFO("plugin id: " << id);
        checkParseStub(reg.find(id));
    }
}

TEST_CASE("value: defaults and validate success") {
    const auto* plugin = NoisePluginRegistry::instance().find("value");
    REQUIRE(plugin != nullptr);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    const auto* vp = dynamic_cast<const ValueParams*>(defaults.get());
    REQUIRE(vp != nullptr);
    CHECK(vp->frequency == 1.0);
    CHECK(vp->octaves == 3);
    CHECK(vp->lacunarity == 2.0);
    CHECK(vp->gain == 0.5);
    const auto okDefaults = plugin->validate(*defaults);
    CHECK(okDefaults.ok());
    CHECK(okDefaults.error().empty());

    // §6.3-style FBM params (documented [G] uniform schema for value).
    ValueParams custom;
    custom.frequency = 0.02;
    custom.octaves = 5;
    custom.lacunarity = 2.0;
    custom.gain = 0.5;
    CHECK(plugin->validate(custom).ok());

    // Wrong concrete params type.
    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("value") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    // A sibling plugin's params type is also rejected.
    const SimplexParams foreign;
    const auto foreignResult = plugin->validate(foreign);
    CHECK_FALSE(foreignResult.ok());
    CHECK(foreignResult.error().find("type mismatch") != std::string::npos);
}

TEST_CASE("value: validate rejects out-of-range fields") {
    const auto* plugin = NoisePluginRegistry::instance().find("value");
    REQUIRE(plugin != nullptr);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    auto expectInvalid = [&](auto mutate, const char* field) {
        ValueParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("value") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](ValueParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](ValueParams& p) { p.frequency = -0.5; }, "frequency");
    expectInvalid([nan](ValueParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](ValueParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([](ValueParams& p) { p.octaves = 0; }, "octaves");
    expectInvalid([](ValueParams& p) { p.octaves = -2; }, "octaves");
    expectInvalid([](ValueParams& p) { p.lacunarity = 1.0; }, "lacunarity");
    expectInvalid([](ValueParams& p) { p.lacunarity = 0.5; }, "lacunarity");
    expectInvalid([nan](ValueParams& p) { p.lacunarity = nan; }, "lacunarity");
    expectInvalid([inf](ValueParams& p) { p.lacunarity = inf; }, "lacunarity");
    expectInvalid([](ValueParams& p) { p.gain = 0.0; }, "gain");
    expectInvalid([](ValueParams& p) { p.gain = 1.0; }, "gain");
    expectInvalid([](ValueParams& p) { p.gain = 1.5; }, "gain");
    expectInvalid([](ValueParams& p) { p.gain = -0.2; }, "gain");
    expectInvalid([nan](ValueParams& p) { p.gain = nan; }, "gain");
}

TEST_CASE("perlin: defaults and validate success") {
    const auto* plugin = NoisePluginRegistry::instance().find("perlin");
    REQUIRE(plugin != nullptr);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    const auto* pp = dynamic_cast<const PerlinParams*>(defaults.get());
    REQUIRE(pp != nullptr);
    CHECK(pp->frequency == 1.0);
    CHECK(pp->octaves == 3);
    CHECK(pp->lacunarity == 2.0);
    CHECK(pp->gain == 0.5);
    const auto okDefaults = plugin->validate(*defaults);
    CHECK(okDefaults.ok());
    CHECK(okDefaults.error().empty());

    PerlinParams custom;
    custom.frequency = 0.02;
    custom.octaves = 5;
    custom.lacunarity = 2.0;
    custom.gain = 0.5;
    CHECK(plugin->validate(custom).ok());

    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("perlin") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    const ValueParams foreign;
    const auto foreignResult = plugin->validate(foreign);
    CHECK_FALSE(foreignResult.ok());
    CHECK(foreignResult.error().find("type mismatch") != std::string::npos);
}

TEST_CASE("perlin: validate rejects out-of-range fields") {
    const auto* plugin = NoisePluginRegistry::instance().find("perlin");
    REQUIRE(plugin != nullptr);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    auto expectInvalid = [&](auto mutate, const char* field) {
        PerlinParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("perlin") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](PerlinParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](PerlinParams& p) { p.frequency = -0.5; }, "frequency");
    expectInvalid([nan](PerlinParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](PerlinParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([](PerlinParams& p) { p.octaves = 0; }, "octaves");
    expectInvalid([](PerlinParams& p) { p.octaves = -2; }, "octaves");
    expectInvalid([](PerlinParams& p) { p.lacunarity = 1.0; }, "lacunarity");
    expectInvalid([](PerlinParams& p) { p.lacunarity = 0.5; }, "lacunarity");
    expectInvalid([nan](PerlinParams& p) { p.lacunarity = nan; }, "lacunarity");
    expectInvalid([inf](PerlinParams& p) { p.lacunarity = inf; }, "lacunarity");
    expectInvalid([](PerlinParams& p) { p.gain = 0.0; }, "gain");
    expectInvalid([](PerlinParams& p) { p.gain = 1.0; }, "gain");
    expectInvalid([](PerlinParams& p) { p.gain = 1.5; }, "gain");
    expectInvalid([](PerlinParams& p) { p.gain = -0.2; }, "gain");
    expectInvalid([nan](PerlinParams& p) { p.gain = nan; }, "gain");
}

TEST_CASE("ridged_simplex: defaults and validate success") {
    const auto* plugin = NoisePluginRegistry::instance().find("ridged_simplex");
    REQUIRE(plugin != nullptr);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    const auto* rp = dynamic_cast<const RidgedSimplexParams*>(defaults.get());
    REQUIRE(rp != nullptr);
    CHECK(rp->frequency == 1.0);
    CHECK(rp->octaves == 3);
    CHECK(rp->lacunarity == 2.0);
    CHECK(rp->gain == 0.5);
    const auto okDefaults = plugin->validate(*defaults);
    CHECK(okDefaults.ok());
    CHECK(okDefaults.error().empty());

    // §6.3 micro_ridges example.
    RidgedSimplexParams microRidges;
    microRidges.frequency = 0.01;
    microRidges.octaves = 5;
    microRidges.lacunarity = 2.0;
    microRidges.gain = 0.5;
    CHECK(plugin->validate(microRidges).ok());

    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("ridged_simplex") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    const PerlinParams foreign;
    const auto foreignResult = plugin->validate(foreign);
    CHECK_FALSE(foreignResult.ok());
    CHECK(foreignResult.error().find("type mismatch") != std::string::npos);
}

TEST_CASE("ridged_simplex: validate rejects out-of-range fields") {
    const auto* plugin = NoisePluginRegistry::instance().find("ridged_simplex");
    REQUIRE(plugin != nullptr);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    auto expectInvalid = [&](auto mutate, const char* field) {
        RidgedSimplexParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("ridged_simplex") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](RidgedSimplexParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](RidgedSimplexParams& p) { p.frequency = -0.5; }, "frequency");
    expectInvalid([nan](RidgedSimplexParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](RidgedSimplexParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([](RidgedSimplexParams& p) { p.octaves = 0; }, "octaves");
    expectInvalid([](RidgedSimplexParams& p) { p.octaves = -2; }, "octaves");
    expectInvalid([](RidgedSimplexParams& p) { p.lacunarity = 1.0; }, "lacunarity");
    expectInvalid([](RidgedSimplexParams& p) { p.lacunarity = 0.5; }, "lacunarity");
    expectInvalid([nan](RidgedSimplexParams& p) { p.lacunarity = nan; }, "lacunarity");
    expectInvalid([inf](RidgedSimplexParams& p) { p.lacunarity = inf; }, "lacunarity");
    expectInvalid([](RidgedSimplexParams& p) { p.gain = 0.0; }, "gain");
    expectInvalid([](RidgedSimplexParams& p) { p.gain = 1.0; }, "gain");
    expectInvalid([](RidgedSimplexParams& p) { p.gain = 1.5; }, "gain");
    expectInvalid([](RidgedSimplexParams& p) { p.gain = -0.2; }, "gain");
    expectInvalid([nan](RidgedSimplexParams& p) { p.gain = nan; }, "gain");
}

TEST_CASE("curl: defaults and validate success") {
    const auto* plugin = NoisePluginRegistry::instance().find("curl");
    REQUIRE(plugin != nullptr);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    const auto* cp = dynamic_cast<const CurlParams*>(defaults.get());
    REQUIRE(cp != nullptr);
    CHECK(cp->frequency == 0.005);
    CHECK(cp->amplitude == 50.0);
    const auto okDefaults = plugin->validate(*defaults);
    CHECK(okDefaults.ok());
    CHECK(okDefaults.error().empty());

    // §6.3 curl_warp example.
    CurlParams curlWarp;
    curlWarp.frequency = 0.005;
    curlWarp.amplitude = 50.0;
    CHECK(plugin->validate(curlWarp).ok());

    // amplitude: any finite value is accepted (sign/magnitude unrestricted).
    CurlParams negativeAmplitude;
    negativeAmplitude.frequency = 0.01;
    negativeAmplitude.amplitude = -12.5;
    CHECK(plugin->validate(negativeAmplitude).ok());
    CurlParams zeroAmplitude;
    zeroAmplitude.amplitude = 0.0;
    CHECK(plugin->validate(zeroAmplitude).ok());

    const NoiseParams base;
    const auto mismatch = plugin->validate(base);
    CHECK_FALSE(mismatch.ok());
    CHECK(mismatch.error().find("curl") != std::string::npos);
    CHECK(mismatch.error().find("type mismatch") != std::string::npos);

    const GaborParams foreign;
    const auto foreignResult = plugin->validate(foreign);
    CHECK_FALSE(foreignResult.ok());
    CHECK(foreignResult.error().find("type mismatch") != std::string::npos);
}

TEST_CASE("curl: validate rejects out-of-range fields") {
    const auto* plugin = NoisePluginRegistry::instance().find("curl");
    REQUIRE(plugin != nullptr);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    auto expectInvalid = [&](auto mutate, const char* field) {
        CurlParams p;
        mutate(p);
        const auto r = plugin->validate(p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("curl") != std::string::npos);
        CHECK(r.error().find(field) != std::string::npos);
    };

    expectInvalid([](CurlParams& p) { p.frequency = 0.0; }, "frequency");
    expectInvalid([](CurlParams& p) { p.frequency = -1.0; }, "frequency");
    expectInvalid([nan](CurlParams& p) { p.frequency = nan; }, "frequency");
    expectInvalid([inf](CurlParams& p) { p.frequency = inf; }, "frequency");
    expectInvalid([nan](CurlParams& p) { p.amplitude = nan; }, "amplitude");
    expectInvalid([inf](CurlParams& p) { p.amplitude = inf; }, "amplitude");
    expectInvalid([inf](CurlParams& p) { p.amplitude = -inf; }, "amplitude");
}

TEST_CASE("value evaluate: deterministic, seed/coord sensitive, bounded [-1,1]") {
    const auto* plugin = NoisePluginRegistry::instance().find("value");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const ValueParams params;
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= -1.0f);
    CHECK(a <= 1.0f);
    CHECK(a != 0.0f);

    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.81, -0.21, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, 0.25, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, -0.21, 1.75}, seed, ori) != a);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->evaluate(*defaults, p, seed, ori) == a);

    // Base NoiseParams takes the safe default path (same as defaults).
    const NoiseParams base;
    CHECK(plugin->evaluate(base, p, seed, ori) == a);

    // Non-finite coordinates -> exactly 0.0f.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const float nanLon = plugin->evaluate(params, CylCoord{nan, 0.0, 0.0}, seed, ori);
    const float infLat = plugin->evaluate(params, CylCoord{0.0, inf, 0.0}, seed, ori);
    const float nanZ = plugin->evaluate(params, CylCoord{0.0, 0.0, nan}, seed, ori);
    CHECK(nanLon == 0.0f);
    CHECK(infLat == 0.0f);
    CHECK(nanZ == 0.0f);

    // Out-of-range fields fall back to defaults / saturate octaves at 8.
    ValueParams wrongOctaves;
    wrongOctaves.octaves = 0;
    CHECK(plugin->evaluate(wrongOctaves, p, seed, ori) == a);
    ValueParams deep;
    deep.octaves = 9;
    ValueParams saturated;
    saturated.octaves = 8;
    CHECK(plugin->evaluate(deep, p, seed, ori) ==
          plugin->evaluate(saturated, p, seed, ori));
    ValueParams badFreq;
    badFreq.frequency = nan;
    CHECK(plugin->evaluate(badFreq, p, seed, ori) == a);
    ValueParams badGain;
    badGain.gain = 0.0;
    CHECK(plugin->evaluate(badGain, p, seed, ori) == a);
    ValueParams badLacunarity;
    badLacunarity.lacunarity = 1.0;
    CHECK(plugin->evaluate(badLacunarity, p, seed, ori) == a);

    // Sweep a few points explicitly: always finite and within [-1, 1].
    const float v1 = plugin->evaluate(params, CylCoord{1.1, 0.4, 0.2}, seed, ori);
    const float v2 = plugin->evaluate(params, CylCoord{3.0, -1.2, -0.7}, seed, ori);
    const float v3 = plugin->evaluate(params, CylCoord{6.1, 1.4, 2.3}, seed, ori);
    CHECK(std::isfinite(v1));
    CHECK(v1 >= -1.0f);
    CHECK(v1 <= 1.0f);
    CHECK(std::isfinite(v2));
    CHECK(v2 >= -1.0f);
    CHECK(v2 <= 1.0f);
    CHECK(std::isfinite(v3));
    CHECK(v3 >= -1.0f);
    CHECK(v3 <= 1.0f);

    // A larger frequency changes the result.
    ValueParams fast;
    fast.frequency = 4.0;
    CHECK(plugin->evaluate(fast, p, seed, ori) != a);
}

TEST_CASE("ridged_simplex evaluate: deterministic, seed/coord sensitive, bounded [0,1]") {
    const auto* plugin = NoisePluginRegistry::instance().find("ridged_simplex");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const RidgedSimplexParams params;
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= 0.0f);
    CHECK(a <= 1.0f);
    CHECK(a != 0.0f);

    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.81, -0.21, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, 0.25, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, -0.21, 1.75}, seed, ori) != a);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->evaluate(*defaults, p, seed, ori) == a);

    const NoiseParams base;
    CHECK(plugin->evaluate(base, p, seed, ori) == a);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const float nanLon = plugin->evaluate(params, CylCoord{nan, 0.0, 0.0}, seed, ori);
    const float infLat = plugin->evaluate(params, CylCoord{0.0, inf, 0.0}, seed, ori);
    const float nanZ = plugin->evaluate(params, CylCoord{0.0, 0.0, nan}, seed, ori);
    CHECK(nanLon == 0.0f);
    CHECK(infLat == 0.0f);
    CHECK(nanZ == 0.0f);

    // §6.3 micro_ridges example evaluates within [0,1].
    RidgedSimplexParams microRidges;
    microRidges.frequency = 0.01;
    microRidges.octaves = 5;
    microRidges.lacunarity = 2.0;
    microRidges.gain = 0.5;
    const float ridge = plugin->evaluate(microRidges, p, seed, ori);
    CHECK(std::isfinite(ridge));
    CHECK(ridge >= 0.0f);
    CHECK(ridge <= 1.0f);

    RidgedSimplexParams wrongOctaves;
    wrongOctaves.octaves = 0;
    CHECK(plugin->evaluate(wrongOctaves, p, seed, ori) == a);
    RidgedSimplexParams deep;
    deep.octaves = 9;
    RidgedSimplexParams saturated;
    saturated.octaves = 8;
    CHECK(plugin->evaluate(deep, p, seed, ori) ==
          plugin->evaluate(saturated, p, seed, ori));
    RidgedSimplexParams badFreq;
    badFreq.frequency = nan;
    CHECK(plugin->evaluate(badFreq, p, seed, ori) == a);

    const float v1 = plugin->evaluate(params, CylCoord{1.1, 0.4, 0.2}, seed, ori);
    const float v2 = plugin->evaluate(params, CylCoord{3.0, -1.2, -0.7}, seed, ori);
    const float v3 = plugin->evaluate(params, CylCoord{6.1, 1.4, 2.3}, seed, ori);
    CHECK(std::isfinite(v1));
    CHECK(v1 >= 0.0f);
    CHECK(v1 <= 1.0f);
    CHECK(std::isfinite(v2));
    CHECK(v2 >= 0.0f);
    CHECK(v2 <= 1.0f);
    CHECK(std::isfinite(v3));
    CHECK(v3 >= 0.0f);
    CHECK(v3 <= 1.0f);

    RidgedSimplexParams fast;
    fast.frequency = 4.0;
    CHECK(plugin->evaluate(fast, p, seed, ori) != a);
}

TEST_CASE("perlin evaluate: deterministic, seed/coord sensitive, bounded [-1,1]") {
    const auto* plugin = NoisePluginRegistry::instance().find("perlin");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const PerlinParams params;
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= -1.0f);
    CHECK(a <= 1.0f);
    CHECK(a != 0.0f);

    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.81, -0.21, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, 0.25, 0.0}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, -0.21, 1.75}, seed, ori) != a);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->evaluate(*defaults, p, seed, ori) == a);

    const NoiseParams base;
    CHECK(plugin->evaluate(base, p, seed, ori) == a);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const float nanLon = plugin->evaluate(params, CylCoord{nan, 0.0, 0.0}, seed, ori);
    const float infLat = plugin->evaluate(params, CylCoord{0.0, inf, 0.0}, seed, ori);
    const float nanZ = plugin->evaluate(params, CylCoord{0.0, 0.0, nan}, seed, ori);
    CHECK(nanLon == 0.0f);
    CHECK(infLat == 0.0f);
    CHECK(nanZ == 0.0f);

    PerlinParams wrongOctaves;
    wrongOctaves.octaves = 0;
    CHECK(plugin->evaluate(wrongOctaves, p, seed, ori) == a);
    PerlinParams deep;
    deep.octaves = 9;
    PerlinParams saturated;
    saturated.octaves = 8;
    CHECK(plugin->evaluate(deep, p, seed, ori) ==
          plugin->evaluate(saturated, p, seed, ori));
    PerlinParams badFreq;
    badFreq.frequency = nan;
    CHECK(plugin->evaluate(badFreq, p, seed, ori) == a);
    PerlinParams badGain;
    badGain.gain = 1.0;
    CHECK(plugin->evaluate(badGain, p, seed, ori) == a);

    const float v1 = plugin->evaluate(params, CylCoord{1.1, 0.4, 0.2}, seed, ori);
    const float v2 = plugin->evaluate(params, CylCoord{3.0, -1.2, -0.7}, seed, ori);
    const float v3 = plugin->evaluate(params, CylCoord{6.1, 1.4, 2.3}, seed, ori);
    CHECK(std::isfinite(v1));
    CHECK(v1 >= -1.0f);
    CHECK(v1 <= 1.0f);
    CHECK(std::isfinite(v2));
    CHECK(v2 >= -1.0f);
    CHECK(v2 <= 1.0f);
    CHECK(std::isfinite(v3));
    CHECK(v3 >= -1.0f);
    CHECK(v3 <= 1.0f);

    PerlinParams fast;
    fast.frequency = 4.0;
    CHECK(plugin->evaluate(fast, p, seed, ori) != a);
}

TEST_CASE("curl evaluate: deterministic, seed/coord sensitive, bounded [-1,1]") {
    const auto* plugin = NoisePluginRegistry::instance().find("curl");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const CurlParams params;  // §6.3 curl_warp: frequency 0.005, amplitude 50
    const CylCoord p{0.37, -0.21, 0.0};
    const std::uint64_t seed = 0x5EEDULL;

    const float a = plugin->evaluate(params, p, seed, ori);
    const float b = plugin->evaluate(params, p, seed, ori);
    CHECK(a == b);
    CHECK(std::isfinite(a));
    CHECK(a >= -1.0f);
    CHECK(a <= 1.0f);

    const ParamsPtr defaults = plugin->default_params();
    REQUIRE(defaults != nullptr);
    CHECK(plugin->evaluate(*defaults, p, seed, ori) == a);

    const NoiseParams base;
    CHECK(plugin->evaluate(base, p, seed, ori) == a);

    // Scalar potential does not depend on amplitude (applied by W6 domain_warp).
    CurlParams otherAmplitude = params;
    otherAmplitude.amplitude = 10.0;
    CHECK(plugin->evaluate(otherAmplitude, p, seed, ori) == a);
    otherAmplitude.amplitude = -50.0;
    CHECK(plugin->evaluate(otherAmplitude, p, seed, ori) == a);

    // Seed/coord sensitivity at a well-sampled scale (frequency 1.0).
    CurlParams unit;
    unit.frequency = 1.0;
    const CylCoord q{0.37, -0.21, 0.13};
    const float u0 = plugin->evaluate(unit, q, seed, ori);
    CHECK(std::isfinite(u0));
    CHECK(u0 >= -1.0f);
    CHECK(u0 <= 1.0f);
    CHECK(u0 != 0.0f);
    CHECK(plugin->evaluate(unit, q, seed, ori) == u0);
    CHECK(plugin->evaluate(unit, q, seed ^ 0x1234ULL, ori) != u0);
    CHECK(plugin->evaluate(unit, CylCoord{0.81, -0.21, 0.13}, seed, ori) != u0);
    CHECK(plugin->evaluate(unit, CylCoord{0.37, 0.25, 0.13}, seed, ori) != u0);
    CHECK(plugin->evaluate(unit, CylCoord{0.37, -0.21, 1.75}, seed, ori) != u0);

    // Frequency steers the potential.
    CurlParams faster = params;
    faster.frequency = 0.05;
    CHECK(plugin->evaluate(faster, p, seed, ori) != a);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const float nanLon = plugin->evaluate(params, CylCoord{nan, 0.0, 0.0}, seed, ori);
    const float infLat = plugin->evaluate(params, CylCoord{0.0, inf, 0.0}, seed, ori);
    const float nanZ = plugin->evaluate(params, CylCoord{0.0, 0.0, nan}, seed, ori);
    CHECK(nanLon == 0.0f);
    CHECK(infLat == 0.0f);
    CHECK(nanZ == 0.0f);

    // Out-of-range frequency falls back to the spec default 0.005.
    CurlParams badFreq;
    badFreq.frequency = nan;
    CHECK(plugin->evaluate(badFreq, p, seed, ori) == a);
    badFreq.frequency = -1.0;
    CHECK(plugin->evaluate(badFreq, p, seed, ori) == a);

    const float v1 = plugin->evaluate(unit, CylCoord{1.1, 0.4, 0.2}, seed, ori);
    const float v2 = plugin->evaluate(unit, CylCoord{3.0, -1.2, -0.7}, seed, ori);
    const float v3 = plugin->evaluate(unit, CylCoord{6.1, 1.4, 2.3}, seed, ori);
    CHECK(std::isfinite(v1));
    CHECK(v1 >= -1.0f);
    CHECK(v1 <= 1.0f);
    CHECK(std::isfinite(v2));
    CHECK(v2 >= -1.0f);
    CHECK(v2 <= 1.0f);
    CHECK(std::isfinite(v3));
    CHECK(v3 >= -1.0f);
    CHECK(v3 <= 1.0f);
}

TEST_CASE("curl evaluate: periodic in lon across the 2pi seam and continuous") {
    const auto* plugin = NoisePluginRegistry::instance().find("curl");
    REQUIRE(plugin != nullptr);
    FakeOrientation ori;
    const double twoPi = 2.0 * 3.14159265358979323846;
    const std::uint64_t seed = 0x5EEDULL;

    // Default frequency 0.005: psi(lon=0) == psi(lon=2pi) within float.
    const CurlParams params;
    for (double lat : {0.0, 0.4, -0.7, 1.2}) {
        for (double z : {0.0, 0.13, 1.75}) {
            const float at0 = plugin->evaluate(params, CylCoord{0.0, lat, z}, seed, ori);
            const float at2pi =
                plugin->evaluate(params, CylCoord{twoPi, lat, z}, seed, ori);
            // 2*pi periodicity within fp (sin(2pi) is ~-2.4e-16 in double).
            CHECK(std::fabs(static_cast<double>(at0) -
                            static_cast<double>(at2pi)) < 1e-5);
        }
    }

    // Frequency 1.0: exact seam match and continuous approach from both sides.
    CurlParams unit;
    unit.frequency = 1.0;
    for (double lat : {0.0, 0.4, -0.7}) {
        const float at0 = plugin->evaluate(unit, CylCoord{0.0, lat, 0.0}, seed, ori);
        const float at2pi =
            plugin->evaluate(unit, CylCoord{twoPi, lat, 0.0}, seed, ori);
        CHECK(std::fabs(static_cast<double>(at0) -
                        static_cast<double>(at2pi)) < 1e-5);

        const float nearRight =
            plugin->evaluate(unit, CylCoord{1e-6, lat, 0.0}, seed, ori);
        const float nearLeft =
            plugin->evaluate(unit, CylCoord{twoPi - 1e-6, lat, 0.0}, seed, ori);
        CHECK(std::isfinite(nearRight));
        CHECK(std::isfinite(nearLeft));
        CHECK(nearRight >= -1.0f);
        CHECK(nearRight <= 1.0f);
        CHECK(nearLeft >= -1.0f);
        CHECK(nearLeft <= 1.0f);
        CHECK(std::fabs(static_cast<double>(nearRight) -
                        static_cast<double>(nearLeft)) < 1e-4);
    }
}

// ===========================================================================
// W19 F1: seam periodization of the W3 plugins (cylindrical embedding)
// ===========================================================================

namespace {

// Shared seam/continuity/determinism checks for the cylindrical-embedded
// plugins: periodic across lon = 0 / 2*pi, continuous near the seam, finite
// and in range, deterministic, seed/coord sensitive (z sensitivity optional:
// gabor ignores the auxiliary z).
template <typename ParamsT>
void checkSeamPeriodic(const char* id, const ParamsT& params, float lo, float hi,
                       bool zSensitive) {
    const NoisePlugin* plugin = NoisePluginRegistry::instance().find(id);
    REQUIRE(plugin != nullptr);
    if (plugin == nullptr) return;
    FakeOrientation ori;
    const std::uint64_t seed = 0x5EEDULL;
    const double twoPi = 2.0 * 3.14159265358979323846;
    const double eps = 1e-6;

    for (double lat : {0.0, 0.4, -0.7, 1.2}) {
        for (double z : {0.0, 0.13}) {
            INFO("plugin " << id << " lat " << lat << " z " << z);
            const float at0 = plugin->evaluate(params, CylCoord{0.0, lat, z}, seed, ori);
            const float at2pi =
                plugin->evaluate(params, CylCoord{twoPi, lat, z}, seed, ori);
            CHECK(std::isfinite(at0));
            CHECK(std::isfinite(at2pi));
            CHECK(at0 >= lo);
            CHECK(at0 <= hi);
            CHECK(at2pi >= lo);
            CHECK(at2pi <= hi);
            // 2*pi periodicity within float fp (sin(2*pi) ~ -2.4e-16).
            CHECK(std::fabs(static_cast<double>(at0) - static_cast<double>(at2pi)) <
                  1e-5);
            // No jump approaching the seam from either side.
            const float right =
                plugin->evaluate(params, CylCoord{eps, lat, z}, seed, ori);
            const float left =
                plugin->evaluate(params, CylCoord{twoPi - eps, lat, z}, seed, ori);
            CHECK(std::isfinite(right));
            CHECK(std::isfinite(left));
            CHECK(std::fabs(static_cast<double>(right) - static_cast<double>(at0)) <
                  1e-3);
            CHECK(std::fabs(static_cast<double>(left) - static_cast<double>(at2pi)) <
                  1e-3);
            CHECK(std::fabs(static_cast<double>(right) - static_cast<double>(left)) <
                  1e-3);
            // Determinism.
            CHECK(plugin->evaluate(params, CylCoord{0.0, lat, z}, seed, ori) == at0);
            CHECK(plugin->evaluate(params, CylCoord{twoPi, lat, z}, seed, ori) == at2pi);
        }
    }

    // Seed and coordinate sensitivity (well-sampled interior point).
    const CylCoord p{0.37, -0.21, 0.11};
    const float a = plugin->evaluate(params, p, seed, ori);
    CHECK(std::isfinite(a));
    CHECK(a >= lo);
    CHECK(a <= hi);
    CHECK(plugin->evaluate(params, p, seed, ori) == a);
    CHECK(plugin->evaluate(params, p, seed ^ 0x1234ULL, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.81, -0.21, 0.11}, seed, ori) != a);
    CHECK(plugin->evaluate(params, CylCoord{0.37, 0.25, 0.11}, seed, ori) != a);
    if (zSensitive) {
        CHECK(plugin->evaluate(params, CylCoord{0.37, -0.21, 1.75}, seed, ori) != a);
    }
}

}  // namespace

TEST_CASE("gabor evaluate: seam-periodic across lon 0/2pi and continuous (W19 F1)") {
    checkSeamPeriodic("gabor", GaborParams{}, -1.0f, 1.0f, false);

    // Anisotropy and orientation-provider sensitivity are preserved by the
    // periodic chord embedding (same contract as the old planar kernel).
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);
    if (plugin == nullptr) return;
    GaborParams gp;
    gp.frequency = 0.02;
    gp.anisotropy = 2.5;
    FakeOrientation o0;
    o0.theta = 0.0;
    FakeOrientation o1;
    o1.theta = 1.0;
    const CylCoord p{0.4, 0.3, 0.0};
    const float v0 = plugin->evaluate(gp, p, 0x5EEDULL, o0);
    const float v1 = plugin->evaluate(gp, p, 0x5EEDULL, o1);
    CHECK(std::isfinite(v0));
    CHECK(std::isfinite(v1));
    CHECK(std::fabs(static_cast<double>(v0) - static_cast<double>(v1)) > 1e-3);
    GaborParams iso = gp;
    iso.anisotropy = 1.0;
    const float vIso = plugin->evaluate(iso, p, 0x5EEDULL, o0);
    CHECK(std::fabs(static_cast<double>(v0) - static_cast<double>(vIso)) > 1e-3);
}

TEST_CASE("simplex evaluate: seam-periodic across lon 0/2pi and continuous (W19 F1)") {
    checkSeamPeriodic("simplex", SimplexParams{}, -1.0f, 1.0f, true);
}

TEST_CASE("value evaluate: seam-periodic across lon 0/2pi and continuous (W19 F1)") {
    checkSeamPeriodic("value", ValueParams{}, -1.0f, 1.0f, true);
}

TEST_CASE("perlin evaluate: seam-periodic across lon 0/2pi and continuous (W19 F1)") {
    checkSeamPeriodic("perlin", PerlinParams{}, -1.0f, 1.0f, true);
}

TEST_CASE("ridged_simplex evaluate: seam-periodic across lon 0/2pi and continuous (W19 F1)") {
    checkSeamPeriodic("ridged_simplex", RidgedSimplexParams{}, 0.0f, 1.0f, true);
}
