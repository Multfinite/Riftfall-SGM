#pragma once

// gen/report.hpp — C++ port of planetgen/cli.py report helpers + checkpoint digest + temperature months.
// Source of truth: repos clone tools/planet-gen/planetgen (cli.py, checkpoint.py, temperature.py) V4c 2026-12-25.
// [G] JsonValue stores numbers as double only (no int/float distinction). canonical_json prints
//     integer-valued doubles as integer (no ".0") and non-integer as shortest %.15g-style repr.
//     This means Python float literals with integer value (e.g. 86400.0) serialize as "86400",
//     NOT "86400.0" as Python json.dumps would. Therefore compute_inputs_digest/build_inputs_digest
//     are deterministic and stable, but may NOT be byte-identical to Python for payloads containing
//     integer-valued floats. Consumers compare structure/semantic fields; digest equality is guaranteed
//     only within this C++ port. (Documented per task spec.)
// [G] ice_field_summary takes dtype from caller ("uint8" for names containing "mask"/"bridge", else
//     "float64") because JsonValue has no dtype. Shape/min/max/nonzero computed from JsonValue arrays.
// [G] canonical_json/pretty escape strings like json_lite (UTF-8 bytes passed through, control chars
//     escaped) — ensure_ascii=False equivalent (non-ASCII not \u-escaped).

#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

inline const char* kOrbitReportMissingReason =
    "climate.orbit \xd0\xbe\xd1\x82\xd1\x81\xd1\x83\xd1\x82\xd1\x81\xd1\x82\xd0\xb2\xd1\x83\xd0\xb5\xd1\x82 "
    "(\xd1\x81\xd1\x82\xd0\xb0\xd1\x80\xd1\x8b\xd0\xb9 \xd0\xba\xd1\x8d\xd1\x88/\xd0\xb0\xd1\x80\xd1\x82\xd0\xb5\xd1\x84\xd0\xb0\xd0\xba\xd1\x82 "
    "\xd0\xb8\xd0\xbb\xd0\xb8 --export-only \xd0\xb1\xd0\xb5\xd0\xb7 "
    "\xd0\xbe\xd1\x80\xd0\xb1\xd0\xb8\xd1\x82\xd0\xb0\xd0\xbb\xd1\x8c\xd0\xbd\xd1\x8b\xd1\x85 \xd0\xbf\xd0\xbe\xd0\xbb\xd0\xb5\xd0\xb9)";

inline const char* kSeaIceReportMissingReason =
    "climate.ice \xd0\xbe\xd1\x82\xd1\x81\xd1\x83\xd1\x82\xd1\x81\xd1\x82\xd0\xb2\xd1\x83\xd0\xb5\xd1\x82 "
    "(\xd1\x81\xd1\x82\xd0\xb0\xd1\x80\xd1\x8b\xd0\xb9 \xd0\xba\xd1\x8d\xd1\x88/\xd0\xb0\xd1\x80\xd1\x82\xd0\xb5\xd1\x84\xd0\xb0\xd0\xba\xd1\x82 "
    "\xd0\xb8\xd0\xbb\xd0\xb8 --export-only \xd0\xb1\xd0\xb5\xd0\xb7 "
    "\xd0\xbf\xd0\xbe\xd0\xbb\xd0\xb5\xd0\xb9 \xd0\xbc\xd0\xbe\xd1\x80\xd1\x81\xd0\xba\xd0\xbe\xd0\xb3\xd0\xbe \xd0\xbb\xd1\x8c\xd0\xb4\xd0\xb0)";

// Backward/alias names matching task text.
inline const char* ORBIT_REPORT_MISSING_REASON = kOrbitReportMissingReason;
inline const char* SEA_ICE_REPORT_MISSING_REASON = kSeaIceReportMissingReason;

namespace detail_report {

inline std::string escapeString(const std::string& s) {
    // Same as json_lite: escape control chars and " and \; pass UTF-8 bytes through (ensure_ascii=False).
    std::string out;
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

inline std::string numberToString(double d) {
    if (!std::isfinite(d)) return "null";
    // Integer-valued: print as integer (no ".0"). [G] differs from Python for float-typed whole numbers.
    if (d == std::floor(d) && std::fabs(d) < 1e15) {
        // avoid -0
        if (d == 0.0) return "0";
        auto v = static_cast<long long>(d);
        return std::to_string(v);
    }
    // Non-integer: shortest Python-like repr. %.15g gives good results for common cases (0.1,0.3,9556.5).
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.15g", d);
    std::string s(buf);
    // Ensure we didn't produce an integer-looking string for a non-integer (shouldn't happen here).
    // Also normalize "-0" edge cases.
    if (s == "-0") return "0";
    return s;
}

inline void dumpCanonical(const riftfall::sgm::worldsim::JsonValue& v, std::string& out) {
    using riftfall::sgm::worldsim::JsonValue;
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
    if (v.is_number()) { out += numberToString(v.as_number()); return; }
    if (v.is_string()) { out += escapeString(v.as_string()); return; }
    if (v.is_array()) {
        const auto& a = v.as_array();
        out += '[';
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (i) out += ',';
            dumpCanonical(a[i], out);
        }
        out += ']';
        return;
    }
    if (v.is_object()) {
        // sort keys ascending (Python sort_keys=True). Preserve stable order for equal keys (unlikely).
        const auto& o = v.as_object();
        std::vector<std::size_t> idx(o.size());
        for (std::size_t i = 0; i < o.size(); ++i) idx[i] = i;
        std::stable_sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
            return o[a].first < o[b].first;
        });
        out += '{';
        for (std::size_t k = 0; k < idx.size(); ++k) {
            if (k) out += ',';
            out += escapeString(o[idx[k]].first);
            out += ':';
            dumpCanonical(o[idx[k]].second, out);
        }
        out += '}';
        return;
    }
    out += "null";
}

inline void dumpPretty(const riftfall::sgm::worldsim::JsonValue& v, std::string& out, int indent, int level) {
    using riftfall::sgm::worldsim::JsonValue;
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
    if (v.is_number()) { out += numberToString(v.as_number()); return; }
    if (v.is_string()) { out += escapeString(v.as_string()); return; }
    if (v.is_array()) {
        const auto& a = v.as_array();
        if (a.empty()) { out += "[]"; return; }
        out += "[\n";
        for (std::size_t k = 0; k < a.size(); ++k) {
            out += std::string(static_cast<std::size_t>((level + 1) * indent), ' ');
            dumpPretty(a[k], out, indent, level + 1);
            if (k + 1 < a.size()) out += ',';
            out += '\n';
        }
        out += std::string(static_cast<std::size_t>(level * indent), ' ');
        out += ']';
        return;
    }
    if (v.is_object()) {
        const auto& o = v.as_object();
        if (o.empty()) { out += "{}"; return; }
        out += "{\n";
        for (std::size_t k = 0; k < o.size(); ++k) {
            out += std::string(static_cast<std::size_t>((level + 1) * indent), ' ');
            out += escapeString(o[k].first);
            out += ": ";
            dumpPretty(o[k].second, out, indent, level + 1);
            if (k + 1 < o.size()) out += ',';
            out += '\n';
        }
        out += std::string(static_cast<std::size_t>(level * indent), ' ');
        out += '}';
        return;
    }
    out += "null";
}

inline bool isNumericScalar(const riftfall::sgm::worldsim::JsonValue& v) {
    return v.is_number();
}

inline void collectNumbers(const riftfall::sgm::worldsim::JsonValue& v, std::vector<double>& out) {
    if (v.is_number()) {
        out.push_back(v.as_number());
        return;
    }
    if (v.is_array()) {
        for (const auto& it : v.as_array()) collectNumbers(it, out);
    }
    // objects/bools/strings/null not treated as numeric scalars for min/max/nonzero
}

inline bool inferShape(const riftfall::sgm::worldsim::JsonValue& v, std::vector<long long>& shape) {
    // Returns true if v is an array (possibly nested) forming a regular-ish shape at the top levels.
    if (!v.is_array()) return false;
    const auto& a = v.as_array();
    shape.push_back(static_cast<long long>(a.size()));
    if (a.empty()) return true;
    // If first element is array, recurse to determine inner shape (use first element as representative).
    if (a[0].is_array()) {
        std::vector<long long> inner;
        if (!inferShape(a[0], inner)) {
            // first is array but couldn't infer; still record
        }
        for (auto dim : inner) shape.push_back(dim);
        // we don't strictly validate regularity beyond first element; Python numpy would error on ragged,
        // but our input comes from structured data.
    }
    return true;
}

} // namespace detail_report

inline riftfall::sgm::worldsim::JsonValue climate_months() {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("monthCountAstro", J(12.0));
    o.set("sectorDeg", J(30.0));
    o.set("phaseOffsetDeg", J(0.0));
    o.set("monthCalendar", J(12.0));
    o.set("note", J(std::string(
        "\xd0\x90\xd1\x81\xd1\x82\xd1\x80\xd0\xbe\xd0\xbd\xd0\xbe\xd0\xbc\xd0\xb8\xd1\x87\xd0\xb5\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9 "
        "\xd0\xbc\xd0\xb5\xd1\x81\xd1\x8f\xd1\x86 \xe2\x80\x94 "
        "\xd1\x81\xd0\xb5\xd0\xba\xd1\x82\xd0\xbe\xd1\x80 "
        "\xd1\x81\xd0\xbe\xd0\xbb\xd0\xbd\xd0\xb5\xd1\x87\xd0\xbd\xd0\xbe\xd0\xb9 "
        "\xd0\xb4\xd0\xbe\xd0\xbb\xd0\xb3\xd0\xbe\xd1\x82\xd1\x8b 30\xc2\xb0 "
        "\xd0\xbe\xd1\x82 \xd1\x80\xd0\xb0\xd0\xb2\xd0\xbd\xd0\xbe\xd0\xb4\xd0\xb5\xd0\xbd\xd1\x81\xd1\x82\xd0\xb2\xd0\xb8\xd1\x8f; "
        "\xd0\xba\xd0\xb0\xd0\xbb\xd0\xb5\xd0\xbd\xd0\xb4\xd0\xb0\xd1\x80\xd0\xbd\xd1\x8b\xd0\xb9 (12) \xe2\x80\x94 "
        "\xd1\x82\xd0\xbe\xd0\xbb\xd1\x8c\xd0\xba\xd0\xbe \xd0\xbf\xd0\xbe\xd0\xb4\xd0\xbf\xd0\xb8\xd1\x81\xd1\x8c, "
        "\xd0\xb2 \xd1\x84\xd0\xb8\xd0\xb7\xd0\xb8\xd0\xba\xd0\xb5 "
        "\xd0\xbd\xd0\xb5 \xd1\x83\xd1\x87\xd0\xb0\xd1\x81\xd1\x82\xd0\xb2\xd1\x83\xd0\xb5\xd1\x82 [\xd0\x90]")));
    return o;
}

inline riftfall::sgm::worldsim::JsonValue climate_months_block() {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("months", climate_months());
    return o;
}

inline std::string canonical_json(const riftfall::sgm::worldsim::JsonValue& v) {
    std::string out;
    detail_report::dumpCanonical(v, out);
    return out;
}

inline std::string compute_inputs_digest(const riftfall::sgm::worldsim::JsonValue& payload) {
    const std::string canon = canonical_json(payload);
    const std::string hex = riftfall::sgm::exporters::sha256Hex(canon);
    // sha256Hex returns raw hex (no prefix). Normalize to exactly one "sha256:" prefix.
    if (hex.rfind("sha256:", 0) == 0) return hex;
    return "sha256:" + hex;
}

inline std::string json_pretty(const riftfall::sgm::worldsim::JsonValue& v) {
    std::string out;
    detail_report::dumpPretty(v, out, 2, 0);
    return out;
}

inline std::string json_pretty_document(const riftfall::sgm::worldsim::JsonValue& v) {
    return json_pretty(v) + "\n";
}

inline riftfall::sgm::worldsim::JsonValue ice_field_summary(
    const riftfall::sgm::worldsim::JsonValue& value,
    const std::string& dtype = "float64") {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    using A = riftfall::sgm::worldsim::JsonArray;

    J out = J(O{});
    std::vector<long long> shape;
    std::int64_t size = 0;
    if (value.is_array()) {
        detail_report::inferShape(value, shape);
        std::vector<double> nums;
        detail_report::collectNumbers(value, nums);
        size = static_cast<std::int64_t>(nums.size());
        // but size should be total element count including non-numeric? Python uses arr.size (all elements).
        // Compute total elements by shape product.
        std::int64_t shapeProd = 1;
        bool shapeOk = !shape.empty();
        for (auto d : shape) {
            if (d < 0) { shapeOk = false; break; }
            shapeProd *= d;
        }
        if (shapeOk) size = shapeProd;
        A shapeArr;
        for (auto d : shape) shapeArr.push_back(J(static_cast<double>(d)));
        out.set("shape", J(shapeArr));
        out.set("dtype", J(dtype));
        out.set("size", J(static_cast<double>(size)));
        if (size > 0 && !nums.empty()) {
            double mn = nums[0];
            double mx = nums[0];
            std::int64_t nonzero = 0;
            for (double n : nums) {
                if (n < mn) mn = n;
                if (n > mx) mx = n;
                if (n != 0.0) ++nonzero;
            }
            out.set("min", J(mn));
            out.set("max", J(mx));
            out.set("nonzero", J(static_cast<double>(nonzero)));
        }
        return out;
    }

    // scalar
    A shapeArr;
    out.set("shape", J(shapeArr));
    out.set("dtype", J(dtype));
    out.set("size", J(1.0));
    if (value.is_number()) {
        double n = value.as_number();
        out.set("min", J(n));
        out.set("max", J(n));
        out.set("nonzero", J(static_cast<double>(n != 0.0 ? 1 : 0)));
    } else if (value.is_bool()) {
        double n = value.as_bool() ? 1.0 : 0.0;
        out.set("min", J(n));
        out.set("max", J(n));
        out.set("nonzero", J(static_cast<double>(n != 0.0 ? 1 : 0)));
    }
    // string/null: no min/max/nonzero
    return out;
}

inline riftfall::sgm::worldsim::JsonValue param_to_json(const PlanetParams& params, const std::string& name) {
    using J = riftfall::sgm::worldsim::JsonValue;
    // Only fields needed by _SEA_ICE_REPORT_PARAMS.
    if (name == "sea_ice_enabled") return J(params.sea_ice_enabled);
    if (name == "sea_ice_freeze_temp_c") return J(params.sea_ice_freeze_temp_c);
    if (name == "sea_ice_growth_m_per_day_k") return J(params.sea_ice_growth_m_per_day_k);
    if (name == "sea_ice_melt_m_per_day_k") return J(params.sea_ice_melt_m_per_day_k);
    if (name == "sea_ice_max_thickness_m") return J(params.sea_ice_max_thickness_m);
    if (name == "sea_ice_full_fraction_thickness_m") return J(params.sea_ice_full_fraction_thickness_m);
    if (name == "ice_bridge_enabled") return J(params.ice_bridge_enabled);
    if (name == "ice_bridge_fraction_threshold") return J(params.ice_bridge_fraction_threshold);
    if (name == "ice_bridge_thickness_threshold_m") return J(params.ice_bridge_thickness_threshold_m);
    if (name == "ice_albedo_passes") return J(static_cast<double>(params.ice_albedo_passes));
    if (name == "ice_ocean_passes") return J(static_cast<double>(params.ice_ocean_passes));
    if (name == "ice_albedo") return J(params.ice_albedo);
    return J(nullptr);
}

inline bool param_has_field(const std::string& name) {
    return name == "sea_ice_enabled" || name == "sea_ice_freeze_temp_c" ||
           name == "sea_ice_growth_m_per_day_k" || name == "sea_ice_melt_m_per_day_k" ||
           name == "sea_ice_max_thickness_m" || name == "sea_ice_full_fraction_thickness_m" ||
           name == "ice_bridge_enabled" || name == "ice_bridge_fraction_threshold" ||
           name == "ice_bridge_thickness_threshold_m" || name == "ice_albedo_passes" ||
           name == "ice_ocean_passes" || name == "ice_albedo";
}

inline std::pair<std::optional<riftfall::sgm::worldsim::JsonValue>, std::optional<riftfall::sgm::worldsim::JsonValue>>
orbit_ice_report_blocks(const riftfall::sgm::worldsim::JsonValue& climate, const PlanetParams& params) {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    std::optional<J> orbit_block;
    std::optional<J> sea_ice_block;

    const J* source = climate.is_object() ? &climate : nullptr;
    if (source != nullptr) {
        const J* orbit = source->find("orbit");
        if (orbit != nullptr && orbit->is_object() && !orbit->as_object().empty()) {
            // native = orbit (already native JsonValue)
            const auto& nativeObj = orbit->as_object();
            J block = J(O{});
            // ordered fields first
            static const char* kOrbitFields[] = {
                "eccentricity", "obliquityDeg", "perihelionLongitudeDeg", "periodDays",
                "months", "monthBoundariesDays", "monthWeights", "solarConstantWm2",
                "timeWeighted"
            };
            for (const char* key : kOrbitFields) {
                const J* v = orbit->find(key);
                if (v != nullptr) block.set(key, *v);
            }
            // then remaining keys in native order
            for (const auto& kv : nativeObj) {
                if (!block.contains(kv.first)) block.set(kv.first, kv.second);
            }
            orbit_block = block;
        }

        const J* ice = source->find("ice");
        if (ice != nullptr && ice->is_object() && !ice->as_object().empty()) {
            J block = J(O{});
            block.set("schema", J(std::string("planet.sea-ice/1")));
            block.set("months", J(12.0));
            J fields = J(O{});
            for (const auto& kv : ice->as_object()) {
                const std::string& name = kv.first;
                // dtype heuristic: uint8 for names containing "mask" or "bridge", else float64
                std::string dtype = "float64";
                if (name.find("mask") != std::string::npos || name.find("bridge") != std::string::npos) {
                    dtype = "uint8";
                }
                fields.set(name, ice_field_summary(kv.second, dtype));
            }
            block.set("fields", fields);
            J p = J(O{});
            static const char* kSeaIceParams[] = {
                "sea_ice_enabled", "sea_ice_freeze_temp_c", "sea_ice_growth_m_per_day_k",
                "sea_ice_melt_m_per_day_k", "sea_ice_max_thickness_m",
                "sea_ice_full_fraction_thickness_m", "ice_bridge_enabled",
                "ice_bridge_fraction_threshold", "ice_bridge_thickness_threshold_m",
                "ice_albedo_passes", "ice_ocean_passes", "ice_albedo"
            };
            for (const char* name : kSeaIceParams) {
                if (param_has_field(name)) {
                    p.set(name, param_to_json(params, name));
                }
            }
            block.set("params", p);
            sea_ice_block = block;
        }
    }

    return {orbit_block, sea_ice_block};
}

inline void fill_orbit_ice_report(riftfall::sgm::worldsim::JsonValue& report,
                                  const riftfall::sgm::worldsim::JsonValue& climate,
                                  const PlanetParams& params) {
    using J = riftfall::sgm::worldsim::JsonValue;
    if (!report.is_object()) report = J(riftfall::sgm::worldsim::JsonObject{});
    auto blocks = orbit_ice_report_blocks(climate, params);
    if (blocks.first.has_value()) {
        report.set("orbit", *blocks.first);
        // remove orbitUnavailableReason if present
        if (report.is_object()) {
            auto& obj = report.as_object();
            obj.erase(std::remove_if(obj.begin(), obj.end(), [](const auto& kv) { return kv.first == "orbitUnavailableReason"; }), obj.end());
        }
    } else if (!report.contains("orbit")) {
        report.set("orbit", J(nullptr));
        report.set("orbitUnavailableReason", J(std::string(ORBIT_REPORT_MISSING_REASON)));
    }

    if (blocks.second.has_value()) {
        report.set("seaIce", *blocks.second);
        if (report.is_object()) {
            auto& obj = report.as_object();
            obj.erase(std::remove_if(obj.begin(), obj.end(), [](const auto& kv) { return kv.first == "seaIceUnavailableReason"; }), obj.end());
        }
    } else if (!report.contains("seaIce")) {
        report.set("seaIce", J(nullptr));
        report.set("seaIceUnavailableReason", J(std::string(SEA_ICE_REPORT_MISSING_REASON)));
    }
}

inline std::string build_inputs_digest(std::uint64_t seed, double width, double height,
                                       const std::string& algorithm,
                                       const PlanetParams& params,
                                       const std::string& export_fields,
                                       const std::string& field_format,
                                       const riftfall::sgm::worldsim::JsonValue& mesh_steps,
                                       const std::string& climate_engine = "vector") {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J payload = J(O{});
    payload.set("seed", J(static_cast<double>(static_cast<std::int64_t>(seed))));
    payload.set("width", J(width));
    payload.set("height", J(height));
    payload.set("rng", J(algorithm));
    payload.set("params", params.to_dict());
    payload.set("exportFields", J(export_fields));
    payload.set("fieldFormat", J(field_format));
    payload.set("pipelineVersion", J(1.0));
    payload.set("climateVersion", J(1.0));
    payload.set("climateEngine", J(climate_engine));
    payload.set("meshSteps", mesh_steps);
    return compute_inputs_digest(payload);
}

inline std::string build_inputs_digest(std::uint64_t seed, double width, double height,
                                       const std::string& algorithm,
                                       const PlanetParams& params,
                                       const std::string& export_fields,
                                       const std::string& field_format) {
    return build_inputs_digest(seed, width, height, algorithm, params, export_fields, field_format,
                               riftfall::sgm::worldsim::JsonValue(riftfall::sgm::worldsim::JsonObject{}),
                               std::string("vector"));
}

} // namespace riftfall::sgm::gen

