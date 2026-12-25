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

#include <algorithm>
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

// ===========================================================================
// W20: production Gabor (sparse impulse convolution) + production Simplex
// (canonical 2D/3D simplex FBM). All criteria below are [G] and documented in
// the headers include/riftfall/sgm/noise/plugins/{gabor,simplex}.hpp.
// ===========================================================================

namespace {

constexpr double kTwoPiTest = 2.0 * 3.14159265358979323846;

// Orientation provider that records the requested source string and can
// return NaN (unavailable orientation).
class ProbeOrientation : public OrientationProvider {
public:
    double theta = 0.0;
    mutable std::string seenSource;
    double orientationAt(const CylCoord&, std::string_view source) const override {
        seenSource.assign(source.begin(), source.end());
        return theta;
    }
};

struct GaborGridStats {
    int total = 0;
    int nonFinite = 0;
    int pos = 0;
    int neg = 0;
    int zeros = 0;
    int extrema = 0;
    int signChangesLon = 0;
    double mean = 0.0;
    double variance = 0.0;
    double minValue = 1.0e9;
    double maxValue = -1.0e9;
};

// Evaluate gabor on a lon x lat grid (lon in [0, 2pi), lat in [-1.4, 1.4])
// and collect non-degeneracy / multi-impulse statistics.
GaborGridStats gaborGridStats(const GaborParams& gp, std::uint64_t seed, double theta,
                              int nx, int ny) {
    GaborGridStats st;
    const NoisePlugin* plugin = NoisePluginRegistry::instance().find("gabor");
    if (plugin == nullptr) return st;
    ProbeOrientation ori;
    ori.theta = theta;
    std::vector<double> values(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny),
                               0.0);
    for (int i = 0; i < nx; ++i) {
        for (int j = 0; j < ny; ++j) {
            const double lon =
                kTwoPiTest * (static_cast<double>(i) + 0.5) / static_cast<double>(nx);
            const double lat =
                -1.4 + 2.8 * (static_cast<double>(j) + 0.5) / static_cast<double>(ny);
            const double v = static_cast<double>(
                plugin->evaluate(gp, CylCoord{lon, lat, 0.0}, seed, ori));
            values[static_cast<std::size_t>(i) * static_cast<std::size_t>(ny) +
                   static_cast<std::size_t>(j)] = v;
            ++st.total;
            if (!std::isfinite(v)) {
                ++st.nonFinite;
                continue;
            }
            st.mean += v;
            st.minValue = std::min(st.minValue, v);
            st.maxValue = std::max(st.maxValue, v);
            if (v > 0.0) ++st.pos;
            if (v < 0.0) ++st.neg;
            if (v == 0.0) ++st.zeros;
        }
    }
    if (st.total > 0) st.mean /= static_cast<double>(st.total);
    for (double v : values) {
        if (!std::isfinite(v)) continue;
        const double d = v - st.mean;
        st.variance += d * d;
    }
    if (st.total > 0) st.variance /= static_cast<double>(st.total);
    auto at = [&](int i, int j) -> double {
        const int ii = ((i % nx) + nx) % nx;
        return values[static_cast<std::size_t>(ii) * static_cast<std::size_t>(ny) +
                      static_cast<std::size_t>(j)];
    };
    for (int i = 0; i < nx; ++i) {
        for (int j = 0; j < ny; ++j) {
            const double v = at(i, j);
            const double vl = at(i - 1, j);
            const double vr = at(i + 1, j);
            const double vd = (j > 0) ? at(i, j - 1) : v;
            const double vu = (j + 1 < ny) ? at(i, j + 1) : v;
            const bool isMax = v > vl && v > vr && v > vd && v > vu;
            const bool isMin = v < vl && v < vr && v < vd && v < vu;
            if (isMax || isMin) ++st.extrema;
        }
    }
    for (int i = 0; i < nx; ++i) {
        for (int j = 0; j < ny; ++j) {
            const double v = at(i, j);
            const double vr = at(i + 1, j);
            if ((v > 0.0) != (vr > 0.0)) ++st.signChangesLon;
        }
    }
    return st;
}

// Directional roughness ratio lat / lon of the gabor field on a full-lon
// grid at low carrier frequency (so the envelope shape dominates).
// anisotropy > 1 with theta = 0 stretches the kernel along the lon/u axis:
// the field is smooth along lon and rough across lat -> ratio >> 1.
// theta = pi/2 swaps the axes -> ratio << 1.
double gaborRoughnessRatio(double aniso, double theta, double frequency,
                           std::uint64_t seed) {
    const NoisePlugin* plugin = NoisePluginRegistry::instance().find("gabor");
    if (plugin == nullptr) return 0.0;
    GaborParams gp;
    gp.frequency = frequency;
    gp.anisotropy = aniso;
    gp.sigma = 0.5;
    gp.phase = 0.0;
    ProbeOrientation ori;
    ori.theta = theta;
    const int nl = 140;
    const int nb = 70;
    std::vector<double> v(static_cast<std::size_t>(nl) * static_cast<std::size_t>(nb),
                          0.0);
    for (int i = 0; i < nl; ++i) {
        for (int j = 0; j < nb; ++j) {
            const double lon =
                kTwoPiTest * (static_cast<double>(i) + 0.5) / static_cast<double>(nl);
            const double lat =
                -1.5 + 3.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(nb);
            v[static_cast<std::size_t>(i) * static_cast<std::size_t>(nb) +
              static_cast<std::size_t>(j)] = static_cast<double>(
                plugin->evaluate(gp, CylCoord{lon, lat, 0.0}, seed, ori));
        }
    }
    double diffLon = 0.0;
    double diffLat = 0.0;
    int count = 0;
    for (int i = 0; i < nl; ++i) {
        const int ip = (i + 1) % nl;
        for (int j = 0; j + 1 < nb; ++j) {
            const double here =
                v[static_cast<std::size_t>(i) * static_cast<std::size_t>(nb) +
                  static_cast<std::size_t>(j)];
            const double nextLon =
                v[static_cast<std::size_t>(ip) * static_cast<std::size_t>(nb) +
                  static_cast<std::size_t>(j)];
            const double nextLat =
                v[static_cast<std::size_t>(i) * static_cast<std::size_t>(nb) +
                  static_cast<std::size_t>(j + 1)];
            const double dLon = nextLon - here;
            const double dLat = nextLat - here;
            diffLon += dLon * dLon;
            diffLat += dLat * dLat;
            ++count;
        }
    }
    if (count <= 0 || !(diffLon > 0.0) || !std::isfinite(diffLat) ||
        !std::isfinite(diffLon))
        return 0.0;
    return (diffLat / static_cast<double>(count)) /
           (diffLon / static_cast<double>(count));
}

}  // namespace

TEST_CASE("gabor: production sparse convolution - multiple impulses, extrema, non-degenerate (W20)") {
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);
    if (plugin == nullptr) return;
    const std::uint64_t seed = 0x5EEDULL;

    // Default params: frequency 2, anisotropy 1, sigma 0.5. The field is a sum
    // of many sparse Gabor impulses, so the grid must show many local extrema
    // and plenty of sign changes (not a single localized spot).
    const GaborGridStats def = gaborGridStats(GaborParams{}, seed, 0.0, 96, 48);
    CHECK(def.total == 96 * 48);
    CHECK(def.nonFinite == 0);
    CHECK(def.zeros == 0);
    CHECK(def.variance > 0.05);
    CHECK(def.minValue < -0.2);
    CHECK(def.maxValue > 0.2);
    CHECK(def.pos > 1000);
    CHECK(def.neg > 1000);
    CHECK(def.extrema >= 20);
    CHECK(def.signChangesLon >= 50);

    // §6.3 fold_gabor params (low carrier frequency 0.02, anisotropy 2.5):
    // still many impulses (the lattice is independent of carrier frequency).
    GaborParams fold;
    fold.frequency = 0.02;
    fold.anisotropy = 2.5;
    fold.orientation.source = "connects_land";
    const GaborGridStats fs = gaborGridStats(fold, seed, 0.0, 96, 48);
    CHECK(fs.nonFinite == 0);
    CHECK(fs.zeros == 0);
    CHECK(fs.variance > 0.05);
    CHECK(fs.pos > 500);
    CHECK(fs.neg > 500);
    CHECK(fs.extrema >= 8);
    CHECK(fs.signChangesLon >= 20);
}

TEST_CASE("gabor: anisotropy elongation + orientation steering + NaN fallback (W20)") {
    const auto* plugin = NoisePluginRegistry::instance().find("gabor");
    REQUIRE(plugin != nullptr);
    if (plugin == nullptr) return;
    const std::uint64_t seed = 0x5EEDULL;
    const double pi = 3.14159265358979323846;

    // [G] elongation criterion: directional roughness ratio lat/lon at low
    // carrier frequency (0.05).
    const double rIso = gaborRoughnessRatio(1.0, 0.0, 0.05, seed);
    const double rAniso = gaborRoughnessRatio(4.0, 0.0, 0.05, seed);
    const double rRot = gaborRoughnessRatio(4.0, pi * 0.5, 0.05, seed);
    const double rMid = gaborRoughnessRatio(4.0, 1.0, 0.05, seed);
    CHECK(std::isfinite(rIso));
    CHECK(std::isfinite(rAniso));
    CHECK(std::isfinite(rRot));
    CHECK(std::isfinite(rMid));
    // Isotropic control: ratio near 1 (finite-sample realisation 0.3..2.5).
    CHECK(rIso > 0.3);
    CHECK(rIso < 2.5);
    // anisotropy 4 at theta=0 -> elongated along u/lon: rough across lat.
    CHECK(rAniso > 5.0);
    CHECK(rAniso > 4.0 * rIso);
    // rotate orientation by pi/2 -> elongation along lat: ratio << 1.
    CHECK(rRot < 0.5);
    CHECK(rRot * 10.0 < rAniso);
    // orientation ~1 rad rotates the elongation (pattern and stretch change).
    CHECK(rMid < 2.0);
    CHECK(rMid < 0.5 * rAniso);

    // Orientation provider: source string is passed through, angle 0 vs ~1 rad
    // changes the value, NaN provider falls back to orientation.fallback.
    GaborParams fold;
    fold.frequency = 0.02;
    fold.anisotropy = 2.5;
    fold.orientation.source = "connects_land";
    fold.orientation.fallback = 0.75;
    const CylCoord p{0.4, 0.3, 0.0};

    ProbeOrientation o0;
    o0.theta = 0.0;
    ProbeOrientation o1;
    o1.theta = 1.0;
    const float v0 = plugin->evaluate(fold, p, seed, o0);
    const float v1 = plugin->evaluate(fold, p, seed, o1);
    CHECK(o0.seenSource == "connects_land");
    CHECK(o1.seenSource == "connects_land");
    CHECK(std::isfinite(v0));
    CHECK(std::isfinite(v1));
    CHECK(std::fabs(static_cast<double>(v0) - static_cast<double>(v1)) > 1e-3);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    ProbeOrientation nanOri;
    nanOri.theta = nan;
    ProbeOrientation good;
    good.theta = 0.75;
    GaborParams fb;
    fb.frequency = 2.0;
    fb.anisotropy = 1.5;
    fb.orientation.source = "connects_land";
    fb.orientation.fallback = 0.75;
    const float vNan = plugin->evaluate(fb, p, seed, nanOri);
    const float vGood = plugin->evaluate(fb, p, seed, good);
    CHECK(nanOri.seenSource == "connects_land");
    CHECK(vNan == vGood);
    CHECK(std::isfinite(vNan));
    CHECK(vNan >= -1.0f);
    CHECK(vNan <= 1.0f);

    // A different configured fallback steers the unavailable-orientation value.
    GaborParams fb2 = fb;
    fb2.orientation.fallback = 1.2;
    ProbeOrientation good2;
    good2.theta = 1.2;
    const float v2 = plugin->evaluate(fb2, p, seed, good2);
    CHECK(v2 != vGood);
    CHECK(plugin->evaluate(fb2, p, seed, nanOri) == v2);

    // Invalid fallback (NaN) degrades to a deterministic layer-seed angle.
    GaborParams badFb = fb;
    badFb.orientation.fallback = nan;
    const float degraded = plugin->evaluate(badFb, p, seed, nanOri);
    CHECK(std::isfinite(degraded));
    CHECK(degraded >= -1.0f);
    CHECK(degraded <= 1.0f);
    CHECK(degraded == plugin->evaluate(badFb, p, seed, nanOri));

    // Non-finite lon/lat -> exactly 0.0f; auxiliary z is ignored (unchanged).
    ProbeOrientation horizontal;
    horizontal.theta = 0.0;
    CHECK(plugin->evaluate(fb, CylCoord{nan, 0.0, 0.0}, seed, horizontal) == 0.0f);
    CHECK(plugin->evaluate(fb, CylCoord{0.0, inf, 0.0}, seed, horizontal) == 0.0f);
    CHECK(plugin->evaluate(fb, CylCoord{0.0, nan, 0.0}, seed, horizontal) == 0.0f);
    const float z0 = plugin->evaluate(fb, CylCoord{0.4, 0.3, 0.0}, seed, horizontal);
    const float z1 = plugin->evaluate(fb, CylCoord{0.4, 0.3, 2.5}, seed, horizontal);
    CHECK(z0 == z1);

    // Out-of-range kernel fields fall back to the documented defaults.
    GaborParams bad = fb;
    bad.frequency = nan;
    bad.anisotropy = -1.0;
    bad.sigma = nan;
    bad.phase = nan;
    GaborParams def;
    const float vBad = plugin->evaluate(bad, CylCoord{0.4, 0.3, 0.0}, seed, good);
    const float vDef = plugin->evaluate(def, CylCoord{0.4, 0.3, 0.0}, seed, good);
    CHECK(vBad == vDef);
}

TEST_CASE("simplex: production simplex FBM - non-degenerate, continuity, params influence (W20)") {
    const auto* plugin = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(plugin != nullptr);
    if (plugin == nullptr) return;
    const std::uint64_t seed = 0x5EEDULL;
    FakeOrientation ori;
    const SimplexParams sp;

    // Grid distribution: significant variance, both signs, many distinct
    // values (not constant, not a few plateau levels).
    const int nl = 32;
    const int nb = 16;
    std::vector<float> vals;
    vals.reserve(static_cast<std::size_t>(nl) * static_cast<std::size_t>(nb));
    double mean = 0.0;
    double minV = 1.0e9;
    double maxV = -1.0e9;
    int pos = 0;
    int neg = 0;
    int nonFinite = 0;
    for (int i = 0; i < nl; ++i) {
        for (int j = 0; j < nb; ++j) {
            const double lon =
                kTwoPiTest * (static_cast<double>(i) + 0.5) / static_cast<double>(nl);
            const double lat =
                -1.2 + 2.4 * (static_cast<double>(j) + 0.5) / static_cast<double>(nb);
            const float v = plugin->evaluate(sp, CylCoord{lon, lat, 0.0}, seed, ori);
            if (!std::isfinite(v)) {
                ++nonFinite;
                continue;
            }
            CHECK(v >= -1.0f);
            CHECK(v <= 1.0f);
            vals.push_back(v);
            mean += static_cast<double>(v);
            minV = std::min(minV, static_cast<double>(v));
            maxV = std::max(maxV, static_cast<double>(v));
            if (v > 0.0f) ++pos;
            if (v < 0.0f) ++neg;
        }
    }
    CHECK(nonFinite == 0);
    REQUIRE(vals.size() == static_cast<std::size_t>(nl) * static_cast<std::size_t>(nb));
    mean /= static_cast<double>(vals.size());
    double var = 0.0;
    for (float v : vals) {
        const double d = static_cast<double>(v) - mean;
        var += d * d;
    }
    var /= static_cast<double>(vals.size());
    CHECK(var > 0.005);
    CHECK(minV < -0.05);
    CHECK(maxV > 0.05);
    CHECK(pos > 100);
    CHECK(neg > 100);
    std::vector<float> sorted = vals;
    std::sort(sorted.begin(), sorted.end());
    const auto uniqueIt = std::unique(sorted.begin(), sorted.end());
    CHECK(static_cast<std::size_t>(uniqueIt - sorted.begin()) > 450);

    // Continuity: small steps (1e-4) produce only small value changes.
    double maxStep = 0.0;
    for (int i = 0; i < nl; ++i) {
        for (int j = 0; j < nb; ++j) {
            const double lon =
                kTwoPiTest * (static_cast<double>(i) + 0.5) / static_cast<double>(nl);
            const double lat =
                -1.2 + 2.4 * (static_cast<double>(j) + 0.5) / static_cast<double>(nb);
            const double a = static_cast<double>(
                plugin->evaluate(sp, CylCoord{lon, lat, 0.0}, seed, ori));
            const double b = static_cast<double>(
                plugin->evaluate(sp, CylCoord{lon + 1e-4, lat, 0.0}, seed, ori));
            const double c = static_cast<double>(
                plugin->evaluate(sp, CylCoord{lon, lat + 1e-4, 0.0}, seed, ori));
            maxStep = std::max(maxStep, std::max(std::fabs(a - b), std::fabs(a - c)));
        }
    }
    CHECK(std::isfinite(maxStep));
    CHECK(maxStep < 0.01);

    // FBM parameters steer the field (octaves, lacunarity, gain, frequency).
    const std::vector<CylCoord> pts = {
        {0.37, -0.21, 0.0}, {0.81, 0.25, 0.11}, {1.4, -0.7, 0.3},
        {2.2, 0.5, -0.2},   {4.1, -0.9, 0.7},   {5.7, 1.1, 0.2}};
    auto meanAbsDiff = [&](const SimplexParams& a, const SimplexParams& b) -> double {
        double acc = 0.0;
        for (const auto& q : pts) {
            const double va = static_cast<double>(plugin->evaluate(a, q, seed, ori));
            const double vb = static_cast<double>(plugin->evaluate(b, q, seed, ori));
            acc += std::fabs(va - vb);
        }
        return acc / static_cast<double>(pts.size());
    };
    SimplexParams o1 = sp;
    o1.octaves = 1;
    SimplexParams o5 = sp;
    o5.octaves = 5;
    SimplexParams lac = sp;
    lac.lacunarity = 3.0;
    SimplexParams gain = sp;
    gain.gain = 0.8;
    SimplexParams fast = sp;
    fast.frequency = 2.0;
    CHECK(meanAbsDiff(sp, o1) > 1e-3);
    CHECK(meanAbsDiff(sp, o5) > 1e-3);
    CHECK(meanAbsDiff(sp, lac) > 1e-3);
    CHECK(meanAbsDiff(sp, gain) > 1e-3);
    CHECK(meanAbsDiff(sp, fast) > 1e-3);

    // Octaves > 8 saturate at 8; non-finite coordinates -> exactly 0.0f.
    SimplexParams deep = sp;
    deep.octaves = 9;
    SimplexParams sat = sp;
    sat.octaves = 8;
    CHECK(plugin->evaluate(deep, pts[0], seed, ori) ==
          plugin->evaluate(sat, pts[0], seed, ori));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(plugin->evaluate(sp, CylCoord{nan, 0.0, 0.0}, seed, ori) == 0.0f);
    CHECK(plugin->evaluate(sp, CylCoord{0.0, inf, 0.0}, seed, ori) == 0.0f);
    CHECK(plugin->evaluate(sp, CylCoord{0.0, 0.0, nan}, seed, ori) == 0.0f);
}

TEST_CASE("simplex detail: canonical 2D/3D kernels bounded, non-degenerate, continuous (W20)") {
    const std::uint64_t seed = 0x5EEDULL;
    const double base2 = detail::simplexNoise2D(0.37, -0.21, seed, 0);
    const double base3 = detail::simplexNoise3D(0.37, -0.21, 0.11, seed, 0);
    CHECK(std::isfinite(base2));
    CHECK(std::isfinite(base3));
    CHECK(base2 == detail::simplexNoise2D(0.37, -0.21, seed, 0));
    CHECK(base3 == detail::simplexNoise3D(0.37, -0.21, 0.11, seed, 0));

    // Aggregate grid check (2D and 3D): bounded in [-1, 1], significant
    // variance, both signs, non-constant.
    const int n = 40;
    double sum2 = 0.0;
    double sum3 = 0.0;
    double min2 = 1.0e9;
    double max2 = -1.0e9;
    double min3 = 1.0e9;
    double max3 = -1.0e9;
    int nonFinite = 0;
    int pos2 = 0;
    int neg2 = 0;
    int pos3 = 0;
    int neg3 = 0;
    std::vector<double> v2;
    std::vector<double> v3;
    v2.reserve(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
    v3.reserve(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const double x = -1.5 + static_cast<double>(i) * 0.075 + 0.00013;
            const double y = -1.5 + static_cast<double>(j) * 0.075 + 0.00007;
            const double a = detail::simplexNoise2D(x, y, seed, 0);
            const double b = detail::simplexNoise3D(x, y, 0.37 * x + 0.11 * y, seed, 0);
            if (!std::isfinite(a) || !std::isfinite(b)) {
                ++nonFinite;
                continue;
            }
            v2.push_back(a);
            v3.push_back(b);
            sum2 += a;
            sum3 += b;
            min2 = std::min(min2, a);
            max2 = std::max(max2, a);
            min3 = std::min(min3, b);
            max3 = std::max(max3, b);
            if (a > 0.0) ++pos2;
            if (a < 0.0) ++neg2;
            if (b > 0.0) ++pos3;
            if (b < 0.0) ++neg3;
        }
    }
    CHECK(nonFinite == 0);
    REQUIRE(v2.size() == static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
    CHECK(min2 >= -1.0);
    CHECK(max2 <= 1.0);
    CHECK(min3 >= -1.0);
    CHECK(max3 <= 1.0);
    CHECK(min2 < -0.05);
    CHECK(max2 > 0.05);
    CHECK(min3 < -0.05);
    CHECK(max3 > 0.05);
    CHECK(pos2 > 200);
    CHECK(neg2 > 200);
    CHECK(pos3 > 200);
    CHECK(neg3 > 200);
    sum2 /= static_cast<double>(v2.size());
    sum3 /= static_cast<double>(v3.size());
    double var2 = 0.0;
    double var3 = 0.0;
    for (double a : v2) var2 += (a - sum2) * (a - sum2);
    for (double b : v3) var3 += (b - sum3) * (b - sum3);
    var2 /= static_cast<double>(v2.size());
    var3 /= static_cast<double>(v3.size());
    CHECK(var2 > 0.01);
    CHECK(var3 > 0.01);

    // Continuity (1e-7 step) and seed/octave sensitivity.
    CHECK(std::fabs(detail::simplexNoise2D(0.37 + 1e-7, -0.21, seed, 0) - base2) < 1e-5);
    CHECK(std::fabs(detail::simplexNoise3D(0.37 + 1e-7, -0.21, 0.11, seed, 0) - base3) <
          1e-5);
    CHECK(detail::simplexNoise2D(0.37, -0.21, seed, 1) != base2);
    CHECK(detail::simplexNoise3D(0.37, -0.21, 0.11, seed ^ 0x1234ULL, 0) != base3);
}

TEST_CASE("gabor/simplex evaluate: tight seam 0 vs 2pi and continuity at +-1e-6 (W20)") {
    const NoisePlugin* gabor = NoisePluginRegistry::instance().find("gabor");
    const NoisePlugin* simplex = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(gabor != nullptr);
    REQUIRE(simplex != nullptr);
    if (gabor == nullptr || simplex == nullptr) return;
    const std::uint64_t seed = 0x5EEDULL;
    const double eps = 1e-6;
    FakeOrientation ori;
    const GaborParams gp;
    const SimplexParams sp;

    struct Entry {
        const NoisePlugin* plugin;
        const NoiseParams* params;
        const char* id;
    };
    const Entry entries[] = {{gabor, &gp, "gabor"}, {simplex, &sp, "simplex"}};
    for (const Entry& e : entries) {
        INFO("plugin " << e.id);
        for (double lat : {0.0, 0.4, -0.7, 1.2}) {
            for (double z : {0.0, 0.13}) {
                const float at0 =
                    e.plugin->evaluate(*e.params, CylCoord{0.0, lat, z}, seed, ori);
                const float at2 =
                    e.plugin->evaluate(*e.params, CylCoord{kTwoPiTest, lat, z}, seed, ori);
                const float right =
                    e.plugin->evaluate(*e.params, CylCoord{eps, lat, z}, seed, ori);
                const float left = e.plugin->evaluate(
                    *e.params, CylCoord{kTwoPiTest - eps, lat, z}, seed, ori);
                CHECK(std::isfinite(at0));
                CHECK(std::isfinite(at2));
                CHECK(std::isfinite(right));
                CHECK(std::isfinite(left));
                CHECK(at0 >= -1.0f);
                CHECK(at0 <= 1.0f);
                CHECK(std::fabs(static_cast<double>(at0) - static_cast<double>(at2)) <=
                      1e-5);
                CHECK(std::fabs(static_cast<double>(right) - static_cast<double>(at0)) <=
                      1e-4);
                CHECK(std::fabs(static_cast<double>(left) - static_cast<double>(at2)) <=
                      1e-4);
                CHECK(std::fabs(static_cast<double>(right) - static_cast<double>(left)) <=
                      1e-3);
            }
        }
        // Interior continuity along both axes with 1e-6 steps.
        const CylCoord p{0.91, -0.37, 0.05};
        const float base = e.plugin->evaluate(*e.params, p, seed, ori);
        const float dLon =
            e.plugin->evaluate(*e.params, CylCoord{p.lon + eps, p.lat, p.z}, seed, ori);
        const float dLat =
            e.plugin->evaluate(*e.params, CylCoord{p.lon, p.lat + eps, p.z}, seed, ori);
        CHECK(std::fabs(static_cast<double>(base) - static_cast<double>(dLon)) <= 1e-4);
        CHECK(std::fabs(static_cast<double>(base) - static_cast<double>(dLat)) <= 1e-4);
    }
}

TEST_CASE("gabor/simplex: defaults, validate and parse stub preserved (W20)") {
    const auto* gabor = NoisePluginRegistry::instance().find("gabor");
    const auto* simplex = NoisePluginRegistry::instance().find("simplex");
    REQUIRE(gabor != nullptr);
    REQUIRE(simplex != nullptr);
    if (gabor == nullptr || simplex == nullptr) return;

    const ParamsPtr gDef = gabor->default_params();
    REQUIRE(gDef != nullptr);
    const auto* gp = dynamic_cast<const GaborParams*>(gDef.get());
    REQUIRE(gp != nullptr);
    CHECK(gp->frequency == 2.0);
    CHECK(gp->anisotropy == 1.0);
    CHECK(gp->orientation.source == "default");
    CHECK(gp->orientation.fallback == 0.0);
    CHECK(gp->sigma == 0.5);
    CHECK(gp->phase == 0.0);
    CHECK(gabor->validate(*gDef).ok());

    const ParamsPtr sDef = simplex->default_params();
    REQUIRE(sDef != nullptr);
    const auto* sp = dynamic_cast<const SimplexParams*>(sDef.get());
    REQUIRE(sp != nullptr);
    CHECK(sp->frequency == 1.0);
    CHECK(sp->octaves == 3);
    CHECK(sp->lacunarity == 2.0);
    CHECK(sp->gain == 0.5);
    CHECK(simplex->validate(*sDef).ok());

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    GaborParams gBad;
    gBad.frequency = 0.0;
    const auto gR1 = gabor->validate(gBad);
    CHECK_FALSE(gR1.ok());
    CHECK(gR1.error().find("frequency") != std::string::npos);
    gBad = GaborParams{};
    gBad.anisotropy = -1.0;
    const auto gR2 = gabor->validate(gBad);
    CHECK_FALSE(gR2.ok());
    CHECK(gR2.error().find("anisotropy") != std::string::npos);
    gBad = GaborParams{};
    gBad.sigma = inf;
    const auto gR3 = gabor->validate(gBad);
    CHECK_FALSE(gR3.ok());
    CHECK(gR3.error().find("sigma") != std::string::npos);

    SimplexParams sBad;
    sBad.octaves = 0;
    const auto sR1 = simplex->validate(sBad);
    CHECK_FALSE(sR1.ok());
    CHECK(sR1.error().find("octaves") != std::string::npos);
    sBad = SimplexParams{};
    sBad.lacunarity = 1.0;
    const auto sR2 = simplex->validate(sBad);
    CHECK_FALSE(sR2.ok());
    CHECK(sR2.error().find("lacunarity") != std::string::npos);
    sBad = SimplexParams{};
    sBad.gain = nan;
    const auto sR3 = simplex->validate(sBad);
    CHECK_FALSE(sR3.ok());
    CHECK(sR3.error().find("gain") != std::string::npos);

    checkParseStub(gabor);
    checkParseStub(simplex);
}
