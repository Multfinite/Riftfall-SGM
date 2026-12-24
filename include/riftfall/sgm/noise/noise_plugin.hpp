#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise {

enum class NoiseStage : std::uint8_t { Bake = 1, Runtime = 2, Both = 3 };

// Unit-sphere / cylinder coordinate (lon, lat in radians; z = height/aux).
struct NoiseCoord {
    double lon = 0.0;
    double lat = 0.0;
    double z = 0.0;
};

// Plugin-owned parsed parameters. The YAML adapter (slice 2) builds the
// concrete subclass via the plugin's own parser; the core only owns the
// polymorphic handle.
struct NoiseParams {
    virtual ~NoiseParams() = default;
};

// Field/plate orientation provider for anisotropic plugins (e.g. Gabor).
// The flecs/CONNECTS-backed implementation is wired by the runtime adapter;
// the core interface is std-only and accepts test fakes.
struct OrientationProvider {
    virtual ~OrientationProvider() = default;
    // `source` names the orientation source (e.g. layer/field/plate id) for
    // anisotropic plugins; the core passes it through without interpreting it.
    virtual double orientationAt(const NoiseCoord& p, std::string_view source) const = 0;
};

struct NoiseResult {
    bool ok = true;
    std::string error;

    static NoiseResult success() { return NoiseResult{}; }
    static NoiseResult failure(std::string msg) {
        return NoiseResult{false, std::move(msg)};
    }
};

// Noise algorithm plugin. The core knows only this interface; YAML parsing,
// params validation and concrete evaluate() live in the plugin/adapter.
// New algorithms are new files + static registration, no core edits.
class NoisePlugin {
public:
    virtual ~NoisePlugin() = default;
    virtual std::string_view id() const noexcept = 0;
    virtual NoiseStage allowedStages() const noexcept = 0;
    virtual float evaluate(const NoiseParams& params, const NoiseCoord& p,
                           std::uint64_t layerSeed,
                           const OrientationProvider& orientation) const = 0;

    // Optional parameter validation hook. The default accepts all parameters so
    // existing plugins and test fakes remain source-compatible. Concrete plugins
    // / YAML adapters (M1-C) override it to report invalid params, prefixing
    // diagnostics with plugin.id(). Not noexcept: overrides may build messages.
    virtual NoiseResult validate(const NoiseParams& /*params*/) const {
        return NoiseResult::success();
    }
};

// Lifetime/concurrency contract (std-only M1 core):
// - Registration is single-threaded static startup, before runtime find().
//   No mutex is provided; concurrent register/find is not supported (M2+).
// - find() returns a non-owning pointer into the registry's vector. Any pointer
//   is valid only until the next registerPlugin(), which may reallocate; do not
//   cache it across registrations. Register all plugins at startup.
class NoisePluginRegistry {
public:
    static NoisePluginRegistry& instance();

    // Startup-only: may reallocate plugins_, invalidating earlier find() pointers.
    NoiseResult registerPlugin(std::unique_ptr<NoisePlugin> plugin) {
        if (!plugin) return NoiseResult::failure("null noise plugin");
        const std::string_view id = plugin->id();
        if (id.empty()) return NoiseResult::failure("noise plugin has empty id");
        for (const auto& existing : plugins_) {
            if (existing->id() == id)
                return NoiseResult::failure("duplicate noise plugin id: " + std::string(id));
        }
        plugins_.push_back(std::move(plugin));
        return NoiseResult::success();
    }

    const NoisePlugin* find(std::string_view id) const {
        for (const auto& p : plugins_)
            if (p->id() == id) return p.get();
        return nullptr;
    }

    std::vector<std::string> list() const {
        std::vector<std::string> ids;
        ids.reserve(plugins_.size());
        for (const auto& p : plugins_) ids.emplace_back(p->id());
        return ids;
    }

private:
    NoisePluginRegistry() = default;
    std::vector<std::unique_ptr<NoisePlugin>> plugins_;
};

inline NoisePluginRegistry& NoisePluginRegistry::instance() {
    static NoisePluginRegistry registry;
    return registry;
}

} // namespace riftfall::sgm::noise

// Header-only static registration: place REGISTER_NOISE_PLUGIN(MyPlugin) at
// namespace scope in a plugin TU (not inside a function). An anonymous-namespace
// registrar constructs std::make_unique<MyPlugin>() during static startup and
// submits it to the Meyers-singleton registry, so no static-init-order fiasco
// and no ODR collision across TUs (__COUNTER__ + internal linkage). Registration
// is single-threaded startup (see NoisePluginRegistry contract above).
// Duplicate ids make registerPlugin() return a failure NoiseResult; the macro
// ignores it (no throw, no abort, no UB), so repeated registration is harmless.
#define RIFTFAUL_SGM_NOISE_CAT_IMPL(a, b) a##b
#define RIFTFAUL_SGM_NOISE_CAT(a, b) RIFTFAUL_SGM_NOISE_CAT_IMPL(a, b)
#define RIFTFAUL_SGM_NOISE_REGISTER_IMPL(PluginType, Counter)                        \
    namespace {                                                                     \
    struct RIFTFAUL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter) {                 \
        RIFTFAUL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter)() {                  \
            (void)::riftfall::sgm::noise::NoisePluginRegistry::instance()             \
                .registerPlugin(std::make_unique<PluginType>());                      \
        }                                                                           \
    };                                                                              \
    [[maybe_unused]] RIFTFAUL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter)         \
        RIFTFAUL_SGM_NOISE_CAT(riftfall_noise_registrar_, Counter);                   \
    }

#define REGISTER_NOISE_PLUGIN(PluginType) \
    RIFTFAUL_SGM_NOISE_REGISTER_IMPL(PluginType, __COUNTER__)
