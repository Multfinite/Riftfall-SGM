#pragma once

// Palette for glyph field colors (port of planetgen/palette.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Colors are #rrggbb lowercase. Speed tint: t=speed/vmax in [0,1],
// muted = 0.55*base + 0.45*128 at t=0, base at t=1.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace riftfall::sgm::gen {

inline const std::map<std::string, std::string>& default_glyph_palette() {
    static const std::map<std::string, std::string> k = {
        {"current", "#4a90d9"},
        {"velocity", "#f0d264"},
        {"wind", "#5ec8d8"},
    };
    return k;
}

inline const std::vector<std::string>& field_types() {
    static const std::vector<std::string> k = {"velocity", "wind", "current"};
    return k;
}

// Alias
inline const std::map<std::string, std::string>& defaultGlyphPalette() { return default_glyph_palette(); }
inline const std::vector<std::string>& fieldTypes() { return field_types(); }

inline std::string _to_lower_hex(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline bool _is_hex_color(const std::string& value) {
    if (value.size() != 7 || value[0] != '#') return false;
    for (std::size_t i = 1; i < value.size(); ++i) {
        const char c = value[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

inline std::map<std::string, std::string> normalize_palette(const std::map<std::string, std::string>* palette = nullptr) {
    std::map<std::string, std::string> result = default_glyph_palette();
    if (palette == nullptr) return result;
    for (const auto& kv : *palette) {
        const std::string& key = kv.first;
        const std::string& value = kv.second;
        if (result.find(key) == result.end()) continue;
        if (!_is_hex_color(value)) {
            throw std::runtime_error("glyphPalette." + key + ": expected #rrggbb, got " + value);
        }
        result[key] = _to_lower_hex(value);
    }
    return result;
}

inline std::map<std::string, std::string> normalizePalette(const std::map<std::string, std::string>* palette = nullptr) {
    return normalize_palette(palette);
}

inline std::tuple<int, int, int> _hex_to_rgb(const std::string& value) {
    const std::string t = (value.empty() ? std::string() : (value[0] == '#' ? value.substr(1) : value));
    auto hex2 = [&](std::size_t pos) -> int {
        return static_cast<int>(std::stoul(t.substr(pos, 2), nullptr, 16));
    };
    return std::make_tuple(hex2(0), hex2(2), hex2(4));
}

inline std::string _rgb_to_hex(int r, int g, int b) {
    auto clampc = [](int v) -> int { return std::max(0, std::min(255, v)); };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", clampc(r), clampc(g), clampc(b));
    return std::string(buf);
}

inline std::string field_color(const std::string& field, double speed, double vmax,
                               const std::map<std::string, std::string>* palette = nullptr) {
    const auto& defs = default_glyph_palette();
    if (defs.find(field) == defs.end()) {
        throw std::runtime_error("unknown glyph field type: " + field);
    }
    const std::map<std::string, std::string> norm = normalize_palette(palette);
    const std::string base = norm.at(field);
    const auto rgb = _hex_to_rgb(base);
    const int r = std::get<0>(rgb);
    const int g = std::get<1>(rgb);
    const int b = std::get<2>(rgb);
    double t = 0.0;
    if (vmax > 0.0) {
        t = static_cast<double>(speed) / static_cast<double>(vmax);
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
    }
    const double mr = 0.55 * static_cast<double>(r) + 0.45 * 128.0;
    const double mg = 0.55 * static_cast<double>(g) + 0.45 * 128.0;
    const double mb = 0.55 * static_cast<double>(b) + 0.45 * 128.0;
    const double rr = mr + (static_cast<double>(r) - mr) * t;
    const double gg = mg + (static_cast<double>(g) - mg) * t;
    const double bb = mb + (static_cast<double>(b) - mb) * t;
    auto roundi = [](double v) -> int { return static_cast<int>(std::llround(v)); };
    return _rgb_to_hex(roundi(rr), roundi(gg), roundi(bb));
}

inline std::string fieldColor(const std::string& field, double speed, double vmax,
                              const std::map<std::string, std::string>* palette = nullptr) {
    return field_color(field, speed, vmax, palette);
}

// palette_from_params: takes any object with glyph_<field>_color string fields/getters.
// [G] C++ adaptation: accept a map<string,string> of overrides (keys like "velocity"/"wind"/"current"
// or "glyph_velocity_color" style) for simplicity; callers can adapt from params structs.
inline std::map<std::string, std::string> palette_from_params_map(const std::map<std::string, std::string>& params) {
    std::map<std::string, std::string> values;
    for (const std::string& field : field_types()) {
        const std::string name = "glyph_" + field + "_color";
        auto it = params.find(name);
        if (it != params.end() && !it->second.empty()) {
            values[field] = it->second;
        } else {
            auto it2 = params.find(field);
            if (it2 != params.end() && !it2->second.empty()) values[field] = it2->second;
        }
    }
    return normalize_palette(&values);
}

inline std::map<std::string, std::string> paletteFromParamsMap(const std::map<std::string, std::string>& params) {
    return palette_from_params_map(params);
}

} // namespace riftfall::sgm::gen
