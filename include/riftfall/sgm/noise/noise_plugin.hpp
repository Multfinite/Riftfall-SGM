#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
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
};

class NoisePluginRegistry {
public:
    static NoisePluginRegistry& instance();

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
