#pragma once

// W17 / C1 — ParamValue -> builtin plugin Params adapter.
//
// HEADER-ONLY, std-only (no yaml-cpp, no flecs).
//
// The NoisePlugin ABI has `parse_params(const YAML::Node&)` which stays an
// honest "requires yaml-cpp adapter (C1/B1)" stub in the std-only build (the
// plugins are NOT modified by W17). The stack compiler (W4) already exposes a
// YAML-free hook:
//
//   CompileOptions::parse_params =
//       std::function<core::Result<ParamsPtr>(const NoisePlugin&,
//                                             const ParamValue& raw_params)>;
//
// This adapter implements that hook for the six builtin plugins by mapping the
// merged ParamValue params onto the public Params structs of the plugin
// headers. `compileMapFile` (map_config_loader.hpp) installs it by default.
//
// Policy [G]:
// - `raw` must be a ParamValue map (an empty map is valid and yields the
//   plugin struct's own defaults). Any other type (including Null) is a
//   failure: the AST always carries params as a map; a non-map means the
//   caller built a malformed config.
// - Unknown keys are a failure (strict), with the offending key name.
// - Wrong types are a failure; numbers must be finite; `octaves` must be an
//   integral number in int range (the plugin's validate() checks the allowed
//   range afterwards — this adapter checks types/shape only).
// - `gabor.orientation` is a map with only `source` (string) and `fallback`
//   (number) keys; omitted fields keep the struct defaults.
// - Plugin ids covered (plugin.id()):
//     "gabor"                         -> GaborParams
//     "simplex"                       -> SimplexParams
//     "value"                         -> ValueParams
//     "perlin"                        -> PerlinParams
//     "ridged_simplex"                -> RidgedSimplexParams
//     "curl"                          -> CurlParams
//   Any other plugin id fails with
//   "no builtin param adapter for plugin '<id>'".

#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/noise/plugins/value.hpp"

#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace riftfall::sgm::noise {

// Parse `raw` (merged ParamValue map) into the concrete Params struct for the
// plugin identified by plugin.id(). Strict: unknown keys, wrong types and
// non-finite numbers fail; an empty map yields struct defaults.
inline core::Result<ParamsPtr> parseBuiltinParams(const NoisePlugin& plugin,
                                                  const ParamValue& raw) {
    using R = core::Result<ParamsPtr>;
    const std::string id(plugin.id());
    const std::string prefix = "plugin '" + id + "'";

    if (!raw.is_map()) return R::failure(prefix + ": params must be a mapping");
    const auto& m = raw.as_map();

    auto setNumber = [&](const std::string& key, const ParamValue& v,
                         double& dst) -> core::Result<void> {
        if (!v.is_number())
            return core::Result<void>::failure(prefix + ": param '" + key +
                                               "' must be a number");
        const double d = v.as_number();
        if (!std::isfinite(d))
            return core::Result<void>::failure(prefix + ": param '" + key +
                                               "' must be finite");
        dst = d;
        return core::Result<void>::success();
    };

    auto setInt = [&](const std::string& key, const ParamValue& v,
                      int& dst) -> core::Result<void> {
        if (!v.is_number())
            return core::Result<void>::failure(prefix + ": param '" + key +
                                               "' must be an integer");
        const double d = v.as_number();
        if (!std::isfinite(d) || std::floor(d) != d)
            return core::Result<void>::failure(prefix + ": param '" + key +
                                               "' must be an integer");
        if (d < -2147483648.0 || d > 2147483647.0)
            return core::Result<void>::failure(prefix + ": param '" + key +
                                               "' is out of int range");
        dst = static_cast<int>(d);
        return core::Result<void>::success();
    };

    if (id == "gabor") {
        auto p = std::make_unique<GaborParams>();
        for (const auto& [k, v] : m) {
            if (k == "frequency") {
                auto r = setNumber(k, v, p->frequency);
                if (!r.ok()) return R::failure(r.error());
            } else if (k == "anisotropy") {
                auto r = setNumber(k, v, p->anisotropy);
                if (!r.ok()) return R::failure(r.error());
            } else if (k == "sigma") {
                auto r = setNumber(k, v, p->sigma);
                if (!r.ok()) return R::failure(r.error());
            } else if (k == "phase") {
                auto r = setNumber(k, v, p->phase);
                if (!r.ok()) return R::failure(r.error());
            } else if (k == "orientation") {
                if (!v.is_map())
                    return R::failure(prefix +
                                      ": param 'orientation' must be a mapping");
                for (const auto& [ok, ov] : v.as_map()) {
                    if (ok == "source") {
                        if (!ov.is_string())
                            return R::failure(
                                prefix +
                                ": param 'orientation.source' must be a string");
                        p->orientation.source = ov.as_string();
                    } else if (ok == "fallback") {
                        auto r = setNumber("orientation.fallback", ov,
                                           p->orientation.fallback);
                        if (!r.ok()) return R::failure(r.error());
                    } else {
                        return R::failure(prefix +
                                          ": unknown param 'orientation." + ok +
                                          "'");
                    }
                }
            } else {
                return R::failure(prefix + ": unknown param '" + k + "'");
            }
        }
        return R::success(std::move(p));
    }

    // The four FBM plugins share the same params schema:
    // { frequency, octaves, lacunarity, gain }.
    auto parseFbm = [&](auto& p) -> core::Result<void> {
        for (const auto& [k, v] : m) {
            if (k == "frequency") {
                auto r = setNumber(k, v, p.frequency);
                if (!r.ok()) return r;
            } else if (k == "octaves") {
                auto r = setInt(k, v, p.octaves);
                if (!r.ok()) return r;
            } else if (k == "lacunarity") {
                auto r = setNumber(k, v, p.lacunarity);
                if (!r.ok()) return r;
            } else if (k == "gain") {
                auto r = setNumber(k, v, p.gain);
                if (!r.ok()) return r;
            } else {
                return core::Result<void>::failure(prefix + ": unknown param '" +
                                                   k + "'");
            }
        }
        return core::Result<void>::success();
    };

    if (id == "simplex") {
        auto p = std::make_unique<SimplexParams>();
        auto r = parseFbm(*p);
        if (!r.ok()) return R::failure(r.error());
        return R::success(std::move(p));
    }
    if (id == "value") {
        auto p = std::make_unique<ValueParams>();
        auto r = parseFbm(*p);
        if (!r.ok()) return R::failure(r.error());
        return R::success(std::move(p));
    }
    if (id == "perlin") {
        auto p = std::make_unique<PerlinParams>();
        auto r = parseFbm(*p);
        if (!r.ok()) return R::failure(r.error());
        return R::success(std::move(p));
    }
    if (id == "ridged_simplex") {
        auto p = std::make_unique<RidgedSimplexParams>();
        auto r = parseFbm(*p);
        if (!r.ok()) return R::failure(r.error());
        return R::success(std::move(p));
    }
    if (id == "curl") {
        auto p = std::make_unique<CurlParams>();
        for (const auto& [k, v] : m) {
            if (k == "frequency") {
                auto r = setNumber(k, v, p->frequency);
                if (!r.ok()) return R::failure(r.error());
            } else if (k == "amplitude") {
                auto r = setNumber(k, v, p->amplitude);
                if (!r.ok()) return R::failure(r.error());
            } else {
                return R::failure(prefix + ": unknown param '" + k + "'");
            }
        }
        return R::success(std::move(p));
    }

    return R::failure("no builtin param adapter for plugin '" + id + "'");
}

}  // namespace riftfall::sgm::noise
