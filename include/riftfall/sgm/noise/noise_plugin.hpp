#pragma once

// Noise plugin interface (spec v2.0 §6.2 / §6.7).
//
// The core knows only this interface. A plugin owns its parameters (a concrete
// subclass of NoiseParams), parses its own YAML node, validates its own ranges
// and evaluates its kernel. New algorithms are new files + static registration;
// no core edits, no core knowledge of plugin fields (§6.1, §6.7 rule 14).
//
// Core types are shared with the vector-first core (W1):
//   core::Result<T>  - value-or-error channel (no exceptions),
//   core::CylCoord   - lon/lat radians + auxiliary z,
//   core::StageMask  - stage capability bitmask (Bake/Runtime/DomainWarp).
//
// YAML adapter (slice C1/B1): yaml-cpp is intentionally NOT included here.
// `YAML::Node` is forward-declared and passed by const reference, so the core
// interface is std-only and linkable before the YAML adapter exists.

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace YAML {
class Node;  // incomplete on purpose: yaml-cpp adapter lands in C1/B1
}

namespace riftfall::sgm::noise {

// Plugin-owned parsed parameters. The YAML adapter builds the concrete
// subclass via the plugin's own parse_params(); the core only owns the
// polymorphic handle. `Params` is the §6.2 spelling of the same base type.
struct NoiseParams {
    virtual ~NoiseParams() = default;
};
using Params = NoiseParams;
using ParamsPtr = std::unique_ptr<NoiseParams>;

// Field/plate orientation provider for anisotropic plugins (e.g. Gabor).
// The flecs/CONNECTS-backed implementation is wired by the runtime adapter;
// the core interface is std-only and accepts test fakes.
struct OrientationProvider {
    virtual ~OrientationProvider() = default;
    // `source` names the orientation source (e.g. layer/field/plate id) for
    // anisotropic plugins; the core passes it through without interpreting it.
    // May return a non-finite value when the source is unavailable; plugins
    // fall back to their own configured fallback in that case.
    virtual double orientationAt(const core::CylCoord& p,
                                 std::string_view source) const = 0;
};

// Noise algorithm plugin (spec v2.0 §6.2).
class NoisePlugin {
public:
    virtual ~NoisePlugin() = default;

    virtual std::string_view id() const noexcept = 0;

    // Parse plugin-owned params from a YAML node. In the std-only core build
    // yaml-cpp is absent (C1/B1), so plugins may honestly return a failure
    // Result stating that the YAML adapter is pending instead of guessing the
    // YAML API.
    virtual core::Result<ParamsPtr> parse_params(const YAML::Node&) const = 0;

    // Validate plugin-owned parameter ranges. Diagnostics are the plugin's;
    // the core validator may prefix them with plugin.id() (W5).
    virtual core::Result<void> validate(const Params&) const = 0;

    virtual float evaluate(const Params&, const core::CylCoord& p,
                           std::uint64_t seed,
                           const OrientationProvider&) const = 0;

    // Fresh defaults for direct C++ construction; always a concrete subclass
    // of NoiseParams owned by this plugin.
    virtual ParamsPtr default_params() const = 0;

    virtual core::StageMask allowed_stages() const noexcept = 0;
};

// Lifetime/concurrency contract (std-only M1 core):
// - Registration is single-threaded static startup, before runtime find().
//   No mutex is provided; concurrent register/find is not supported (M2+).
// - find() returns a non-owning pointer into the registry's vector. Any pointer
//   is valid only until the next register_plugin(), which may reallocate; do
//   not cache it across registrations. Register all plugins at startup.
class NoisePluginRegistry {
public:
    static NoisePluginRegistry& instance();

    // Startup-only: may reallocate plugins_, invalidating earlier find() pointers.
    core::Result<void> register_plugin(std::unique_ptr<NoisePlugin> plugin) {
        if (!plugin) return core::Result<void>::failure("null noise plugin");
        const std::string_view id = plugin->id();
        if (id.empty())
            return core::Result<void>::failure("noise plugin has empty id");
        for (const auto& existing : plugins_) {
            if (existing->id() == id)
                return core::Result<void>::failure("duplicate noise plugin id: " +
                                                   std::string(id));
        }
        plugins_.push_back(std::move(plugin));
        return core::Result<void>::success();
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
// Duplicate ids make register_plugin() return a failure core::Result<void>;
// the macro ignores it (no throw, no abort, no UB), so repeated registration
// is harmless.
#define RIFTFALL_SGM_NOISE_CAT_IMPL(a, b) a##b
#define RIFTFALL_SGM_NOISE_CAT(a, b) RIFTFALL_SGM_NOISE_CAT_IMPL(a, b)
#define RIFTFALL_SGM_NOISE_REGISTER_IMPL(PluginType, Counter)                        \
    namespace {                                                                     \
    struct RIFTFALL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter) {                 \
        RIFTFALL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter)() {                  \
            (void)::riftfall::sgm::noise::NoisePluginRegistry::instance()             \
                .register_plugin(std::make_unique<PluginType>());                     \
        }                                                                           \
    };                                                                              \
    [[maybe_unused]] RIFTFALL_SGM_NOISE_CAT(RiftfallNoiseRegistrar_, Counter)         \
        RIFTFALL_SGM_NOISE_CAT(riftfall_noise_registrar_, Counter);                   \
    }

#define REGISTER_NOISE_PLUGIN(PluginType) \
    RIFTFALL_SGM_NOISE_REGISTER_IMPL(PluginType, __COUNTER__)
