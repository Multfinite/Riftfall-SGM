#pragma once

// [G] Planet generator preset loader (vector-first, std-only, offline).
// Namespace: riftfall::sgm::gen. C++20 header-only inline.
//
// Preset JSON format (schema "planet.preset/1"):
//   {
//     "schema": "planet.preset/1",
//     "name": "stress-large",
//     "description": "...",
//     "seed": "0x5eed",              // or number
//     "width": 360.0, "height": 180.0,
//     "rng": "pcg32",                // alias: "algorithm"
//     "exportFields": "annual",      // alias: "export_fields"
//     "fieldFormat": "json",         // alias: "field_format"
//     "exportOnReady": false,        // alias: "export_on_ready"
//     "params": { "grid": "360 180", "plates_min": 96, ... }
//   }
//
// "params" values are passed to PlanetParams::set_field:
//   string -> verbatim; bool -> "true"/"false";
//   number -> shortest round-trip decimal text (std::to_chars).
// CLI flags passed after --preset override the loaded values.

#include "riftfall/sgm/gen/generate.hpp"
#include "riftfall/sgm/gen/maps.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::gen {

struct LoadedPreset {
    std::string schema;
    std::string name;
    std::string description;
    GenerateOptions options;
    PlanetParams params;
    std::vector<std::string> applied_params;
};

namespace detail_preset {

inline std::string scalar_text(const riftfall::sgm::worldsim::JsonValue& v) {
    using riftfall::sgm::worldsim::JsonValue;
    if (v.is_string()) return v.as_string();
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_number()) {
        const double d = v.as_number();
        if (!std::isfinite(d)) throw std::invalid_argument("preset: non-finite number");
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), d);
        if (res.ec != std::errc{}) throw std::invalid_argument("preset: number format error");
        return std::string(buf, res.ptr);
    }
    throw std::invalid_argument("preset: params values must be string, number or bool");
}

inline std::string require_string(const riftfall::sgm::worldsim::JsonValue& doc,
                                  const char* key) {
    using riftfall::sgm::worldsim::JsonValue;
    JsonValue v = doc.get(key);
    if (!v.is_string()) throw std::invalid_argument(std::string("preset: '") + key + "' must be a string");
    return v.as_string();
}

} // namespace detail_preset

inline std::string preset_scalar_text(const riftfall::sgm::worldsim::JsonValue& v) {
    return detail_preset::scalar_text(v);
}

inline std::string presetScalarText(const riftfall::sgm::worldsim::JsonValue& v) {
    return detail_preset::scalar_text(v);
}

inline void apply_preset_document(const riftfall::sgm::worldsim::JsonValue& doc,
                                  GenerateOptions& opt,
                                  PlanetParams& params,
                                  std::vector<std::string>* applied_keys = nullptr) {
    using namespace riftfall::sgm::worldsim;
    using detail_preset::scalar_text;
    if (!doc.is_object()) throw std::invalid_argument("preset: root must be a JSON object");

    if (doc.contains("schema")) {
        const std::string schema = detail_preset::require_string(doc, "schema");
        if (schema != "planet.preset/1") {
            throw std::invalid_argument("preset: unsupported schema '" + schema + "'");
        }
    }

    if (doc.contains("seed")) {
        JsonValue sv = doc.get("seed");
        if (sv.is_string()) {
            opt.seed = parse_seed(sv.as_string());
        } else if (sv.is_number()) {
            const double d = sv.as_number();
            if (!std::isfinite(d) || d < 0.0) throw std::invalid_argument("preset: invalid numeric seed");
            opt.seed = static_cast<std::uint64_t>(d);
        } else {
            throw std::invalid_argument("preset: 'seed' must be string or number");
        }
    }
    if (doc.contains("width")) {
        JsonValue wv = doc.get("width");
        if (!wv.is_number()) throw std::invalid_argument("preset: 'width' must be a number");
        opt.width = wv.as_number();
    }
    if (doc.contains("height")) {
        JsonValue hv = doc.get("height");
        if (!hv.is_number()) throw std::invalid_argument("preset: 'height' must be a number");
        opt.height = hv.as_number();
    }
    if (doc.contains("rng")) {
        opt.algorithm = detail_preset::require_string(doc, "rng");
    } else if (doc.contains("algorithm")) {
        opt.algorithm = detail_preset::require_string(doc, "algorithm");
    }
    if (doc.contains("exportFields")) {
        opt.export_fields = detail_preset::require_string(doc, "exportFields");
    } else if (doc.contains("export_fields")) {
        opt.export_fields = detail_preset::require_string(doc, "export_fields");
    }
    if (doc.contains("fieldFormat")) {
        opt.field_format = detail_preset::require_string(doc, "fieldFormat");
    } else if (doc.contains("field_format")) {
        opt.field_format = detail_preset::require_string(doc, "field_format");
    }
    if (doc.contains("exportOnReady")) {
        JsonValue bv = doc.get("exportOnReady");
        if (!bv.is_bool()) throw std::invalid_argument("preset: 'exportOnReady' must be bool");
        opt.export_on_ready = bv.as_bool();
    } else if (doc.contains("export_on_ready")) {
        JsonValue bv = doc.get("export_on_ready");
        if (!bv.is_bool()) throw std::invalid_argument("preset: 'export_on_ready' must be bool");
        opt.export_on_ready = bv.as_bool();
    }

    if (doc.contains("params")) {
        JsonValue pv = doc.get("params");
        if (!pv.is_object()) throw std::invalid_argument("preset: 'params' must be an object");
        const JsonObject& obj = pv.as_object();
        for (const auto& kv : obj) {
            const std::string& name = kv.first;
            const std::string text = scalar_text(kv.second);
            try {
                if (name.rfind("plugin.", 0) == 0) {
                    params.plugin_overrides.push_back(name + "=" + text);
                } else {
                    params.set_field(name, text);
                }
            } catch (const std::exception& e) {
                throw std::invalid_argument("preset: params." + name + ": " + e.what());
            }
            if (applied_keys != nullptr) applied_keys->push_back(name);
        }
    }
}

inline LoadedPreset parse_preset(const riftfall::sgm::worldsim::JsonValue& doc) {
    LoadedPreset out;
    apply_preset_document(doc, out.options, out.params, &out.applied_params);
    if (doc.contains("schema")) out.schema = doc.get("schema").as_string();
    if (doc.contains("name")) out.name = doc.get("name").as_string();
    if (doc.contains("description")) out.description = doc.get("description").as_string();
    return out;
}

inline LoadedPreset load_preset(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("preset: cannot open " + path.string());
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    return parse_preset(riftfall::sgm::worldsim::parse(text));
}

inline LoadedPreset loadPreset(const std::filesystem::path& path) { return load_preset(path); }

} // namespace riftfall::sgm::gen
