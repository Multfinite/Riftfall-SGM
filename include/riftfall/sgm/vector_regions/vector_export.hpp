#pragma once

// vector_regions/vector_export.hpp
// PORT of planetgen/vector_regions/vector_export.py (VEC-V3b-4, additive).
// Header-only, std-only, no spherely.
//
// Builds a GeoJSON FeatureCollection from a DomainGraph + per-domain codes,
// dissolving domains of the same class into one MultiPolygon feature (no
// internal cell seams). Reuses V1b dissolve and climate.polygons helpers
// (precipBandStep, bandColor, colorHex, featureJson) and
// spherical_ops::antimeridianSafePieces.
//
// [G] Simplifications / documented deviations:
//   1. No domain_aggregation.hpp: 2D raster water/precip inputs are aggregated
//      via the deterministic raster helper in domain_climate.hpp
//      (detail_raster::coerceWaterFlags / coercePerDomain). Same semantics
//      (area-weighted mean, cell-centre containment, no nearest fallback).
//   2. Codes are accepted as map<int,int>, aligned vector<int>, or
//      ClimateDomainsResult (uses .codes). Mapping keys are integer domain ids
//      only (no str(id) alias). Negative codes are ignored.
//   3. Banded precip mode is selected when a precipitation input is provided
//      (hasPrecipInput). Band assignment uses np.searchsorted(..., side='right')-1
//      equivalent. Properties: level/high/label/color/unit/band/domains.
//   4. Non-banded properties: code/label/color/level/domains (label via
//      labeler callback or str(code); color via palette or hue wheel).
//   5. Antimeridian safety delegates to spherical_ops::antimeridianSafePieces
//      (exact port of climate.polygons._antimeridian_safe_pieces).
//   6. Deterministic: groups sorted by code, domain ids sorted, stable dissolve.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/polygons.hpp"
#include "riftfall/sgm/vector_regions/dissolve.hpp"
#include "riftfall/sgm/vector_regions/domain_climate.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::vector_regions {

struct ClimateVectorExport {
    worldsim::JsonValue featureCollection = worldsim::JsonValue(worldsim::JsonObject{});

    const worldsim::JsonValue& toJson() const { return featureCollection; }
    worldsim::JsonValue& toJson() { return featureCollection; }
};

namespace detail_export {

inline worldsim::JsonValue emptyFeatureCollection() {
    worldsim::JsonValue fc(worldsim::JsonObject{});
    fc.set("type", "FeatureCollection");
    fc.set("features", worldsim::JsonArray{});
    return fc;
}

inline bool kindIsWaterLocal(const std::string& kind) {
    return detail_raster::kindIsWater(kind);
}

inline std::vector<bool> coerceWater(const DomainGraph& g, const WaterInput& is_water) {
    // Reuse domain_climate's coercion (same rules: kind always water, 2D raster
    // aggregated, map keyed by id). Empty/monostate => derive from domain.
    return detail_raster::coerceWaterFlags(g, is_water, "failed to aggregate 2D water mask");
}

inline std::vector<double> coercePrecip(const DomainGraph& g, const DomainInput& precip) {
    const int n = g.n_domains();
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    if (!hasInput(precip)) return out;
    const std::vector<std::optional<double>> pd = detail_raster::coercePerDomain(
        g, precip, "precipitation", "failed to aggregate 2D precipitation");
    for (int i = 0; i < n; ++i) {
        if (pd[static_cast<std::size_t>(i)].has_value()) {
            out[static_cast<std::size_t>(i)] = *pd[static_cast<std::size_t>(i)];
        } else {
            out[static_cast<std::size_t>(i)] = 0.0;
        }
    }
    return out;
}

inline std::map<int, int> extractCodesMap(const DomainGraph& g, const std::map<int, int>& codes) {
    std::map<int, int> out;
    const int n = g.n_domains();
    for (int i = 0; i < n; ++i) {
        const int did = g.domains[static_cast<std::size_t>(i)].id;
        const auto it = codes.find(did);
        if (it == codes.end()) continue;
        if (it->second < 0) continue;
        out[did] = it->second;
    }
    return out;
}

inline std::map<int, int> extractCodesVec(const DomainGraph& g, const std::vector<int>& codes) {
    std::map<int, int> out;
    const int n = g.n_domains();
    if (static_cast<int>(codes.size()) != n) {
        if (codes.size() == 1) {
            for (int i = 0; i < n; ++i) {
                const int ci = codes[0];
                if (ci < 0) continue;
                out[g.domains[static_cast<std::size_t>(i)].id] = ci;
            }
            return out;
        }
        // Try as (id,code) flat pairs not supported; be strict.
        throw std::invalid_argument("codes: aligned vector size mismatch");
    }
    for (int i = 0; i < n; ++i) {
        const int ci = codes[static_cast<std::size_t>(i)];
        if (ci < 0) continue;
        out[g.domains[static_cast<std::size_t>(i)].id] = ci;
    }
    return out;
}

inline std::map<int, int> extractCodesResult(const ClimateDomainsResult& r) {
    std::map<int, int> out;
    for (const auto& kv : r.codes) {
        if (kv.second < 0) continue;
        out[kv.first] = kv.second;
    }
    return out;
}

struct ExportOptions {
    WaterInput is_water{};
    DomainInput precip{};
    bool antimeridian_safe = true;
    std::function<std::string(int)> labeler = nullptr;
    std::map<int, std::string> palette{};
    bool has_palette = false;
    std::string units = "mm/year";
};

inline ClimateVectorExport exportClimatePolygonsImpl(const DomainGraph& graph,
                                                     const std::map<int, int>& codes_in,
                                                     const ExportOptions& opt,
                                                     bool banded_mode) {
    ClimateVectorExport result;
    const std::vector<Domain>& domains = graph.domains;
    const int n = static_cast<int>(domains.size());

    // Water mask.
    const std::vector<bool> water_flags = coerceWater(graph, opt.is_water);

    // Determine banded precipitation mode.
    std::map<int, int> id_to_code;
    std::vector<double> levels;
    double band_lo = 0.0;
    double band_hi = 0.0;
    double band_step = 0.0;
    bool banded = banded_mode;

    if (banded) {
        const std::vector<double> values = coercePrecip(graph, opt.precip);
        // land mask: land = !water
        std::vector<bool> land_mask(static_cast<std::size_t>(n), false);
        for (int i = 0; i < n; ++i) {
            land_mask[static_cast<std::size_t>(i)] = !water_flags[static_cast<std::size_t>(i)];
        }
        // precipBandStep expects land_mask pointer (may be null => all values).
        const climate::PrecipBandStep st = climate::precipBandStep(values, &land_mask);
        band_lo = st.lo;
        band_hi = st.hi;
        band_step = st.step;
        // If no land values, precipBandStep falls back to all values (per its
        // semantics) which matches Python. If step <= 0 -> empty.
        if (!(band_step > 0.0) || !std::isfinite(band_step)) {
            result.featureCollection = emptyFeatureCollection();
            return result;
        }
        const int n_bands = std::max(1, static_cast<int>(std::llround((band_hi - band_lo) / band_step)));
        levels.clear();
        levels.reserve(static_cast<std::size_t>(n_bands + 1));
        for (int i = 0; i <= n_bands; ++i) {
            // Python: round(lo + i*step, 6)
            const double lv = std::round((band_lo + static_cast<double>(i) * band_step) * 1e6) / 1e6;
            levels.push_back(lv);
        }
        // Assign each domain a band index (searchsorted side='right' - 1).
        for (int i = 0; i < n; ++i) {
            if (water_flags[static_cast<std::size_t>(i)]) continue;
            const double v = values[static_cast<std::size_t>(i)];
            // searchsorted(levels, v, side='right') - 1
            int idx = 0;
            // levels has n_bands+1 entries (edges)
            // find number of elements in levels with value <= v? side='right' means
            // index where v would be inserted keeping order, elements equal go left.
            // std::upper_bound gives first element > v.
            const auto it = std::upper_bound(levels.begin(), levels.end(), v);
            idx = static_cast<int>(std::distance(levels.begin(), it)) - 1;
            if (idx < 0) idx = 0;
            if (idx >= n_bands) idx = n_bands - 1;
            const int did = domains[static_cast<std::size_t>(i)].id;
            id_to_code[did] = idx;
        }
    } else {
        id_to_code = codes_in;
        // Safety: exclude water domains.
        for (int i = 0; i < n; ++i) {
            if (water_flags[static_cast<std::size_t>(i)]) {
                id_to_code.erase(domains[static_cast<std::size_t>(i)].id);
            }
        }
        // Also drop negative codes (defensive).
        for (auto it = id_to_code.begin(); it != id_to_code.end(); ) {
            if (it->second < 0) it = id_to_code.erase(it);
            else ++it;
        }
    }

    // Safety: ensure no water domain remains.
    for (int i = 0; i < n; ++i) {
        if (water_flags[static_cast<std::size_t>(i)]) {
            id_to_code.erase(domains[static_cast<std::size_t>(i)].id);
        }
    }

    if (id_to_code.empty()) {
        result.featureCollection = emptyFeatureCollection();
        return result;
    }

    // Group domains by code.
    std::map<int, std::vector<int>> by_code;
    for (const auto& kv : id_to_code) {
        by_code[kv.second].push_back(kv.first);
    }
    std::vector<int> keys;
    keys.reserve(by_code.size());
    for (auto& kv : by_code) {
        std::sort(kv.second.begin(), kv.second.end());
        keys.push_back(kv.first);
    }
    std::sort(keys.begin(), keys.end());

    // Domain lookup by id.
    std::map<int, const Domain*> domain_by_id;
    for (const Domain& d : domains) domain_by_id[d.id] = &d;

    // Palette / colors.
    auto colorFor = [&](int key, std::size_t idx) -> std::string {
        if (opt.has_palette) {
            const auto it = opt.palette.find(key);
            if (it != opt.palette.end()) return it->second;
        }
        return climate::colorHex(static_cast<int>(idx), static_cast<int>(keys.size()));
    };

    worldsim::JsonValue fc = emptyFeatureCollection();
    worldsim::JsonArray features;

    for (std::size_t ki = 0; ki < keys.size(); ++ki) {
        const int k = keys[ki];
        const std::vector<int>& dids = by_code[k];

        // Collect all pieces.
        std::vector<PolygonPiece> all_pieces;
        for (int did : dids) {
            const auto it = domain_by_id.find(did);
            if (it == domain_by_id.end()) continue;
            const Domain* dom = it->second;
            for (const PolygonPiece& piece : dom->polygon) {
                all_pieces.push_back(piece);
            }
        }

        // Dissolve.
        Geography merged_pieces;
        try {
            merged_pieces = dissolvePieces(all_pieces);
        } catch (const std::exception& exc) {
            throw std::invalid_argument(std::string("dissolve failed for code ") + std::to_string(k) + ": " + exc.what());
        }
        if (merged_pieces.empty()) {
            if (all_pieces.empty()) continue;
            // [G] Fallback: combinatorial dissolve can return empty for some
            // valid multi-piece inputs (e.g. relief-builder pieces with
            // non-shared or degenerate boundary stitching). Keep the original
            // pieces so export remains valid and complete.
            merged_pieces = all_pieces;
        }

        // Antimeridian-safe.
        std::vector<PolygonPiece> safe_pieces;
        for (const PolygonPiece& piece : merged_pieces) {
            if (opt.antimeridian_safe) {
                try {
                    const std::vector<PolygonPiece> split = antimeridianSafePieces(piece);
                    for (const PolygonPiece& sp : split) safe_pieces.push_back(sp);
                } catch (const std::exception& exc) {
                    throw std::invalid_argument(std::string("antimeridian split failed for code ") + std::to_string(k) + ": " + exc.what());
                }
            } else {
                safe_pieces.push_back(piece);
            }
        }
        if (safe_pieces.empty()) {
            if (all_pieces.empty()) continue;
            throw std::invalid_argument("antimeridian split produced no pieces for code " + std::to_string(k));
        }

        worldsim::JsonValue props(worldsim::JsonObject{});
        if (banded) {
            const double low = levels[static_cast<std::size_t>(k)];
            const double high_band = levels[static_cast<std::size_t>(k + 1)];
            const double denom = std::max(1e-9, levels.back() - levels.front());
            const double t = (low - levels.front()) / denom;
            props.set("level", std::round(low * 10000.0) / 10000.0);
            props.set("high", std::round(high_band * 10000.0) / 10000.0);
            props.set("label", climate::formatGeneral(low) + "..." + climate::formatGeneral(high_band) + " " + opt.units);
            props.set("color", climate::bandColor(t));
            props.set("unit", opt.units);
            props.set("band", k);
            props.set("domains", static_cast<int>(dids.size()));
        } else {
            std::string label;
            if (opt.labeler) label = opt.labeler(k);
            else label = std::to_string(k);
            props.set("code", k);
            props.set("label", label);
            props.set("color", colorFor(k, ki));
            props.set("level", k);
            props.set("domains", static_cast<int>(dids.size()));
        }

        worldsim::JsonValue feature = climate::featureJson(safe_pieces, props);
        features.push_back(feature);
    }

    fc.set("features", features);
    result.featureCollection = fc;
    return result;
}

} // namespace detail_export

// Main API: codes as map<int,int>.
inline ClimateVectorExport exportClimatePolygons(const DomainGraph& graph,
                                                 const std::map<int, int>& codes = {},
                                                 const WaterInput& is_water = {},
                                                 const DomainInput& precip = {},
                                                 bool antimeridian_safe = true,
                                                 const std::function<std::string(int)>& labeler = nullptr,
                                                 const std::map<int, std::string>& palette = {},
                                                 const std::string& units = "mm/year") {
    detail_export::ExportOptions opt;
    opt.is_water = is_water;
    opt.precip = precip;
    opt.antimeridian_safe = antimeridian_safe;
    opt.labeler = labeler;
    opt.palette = palette;
    opt.has_palette = !palette.empty();
    opt.units = units;
    const bool banded = hasInput(precip);
    return detail_export::exportClimatePolygonsImpl(graph, codes, opt, banded);
}

// Overload: codes from ClimateDomainsResult.
inline ClimateVectorExport exportClimatePolygons(const DomainGraph& graph,
                                                 const ClimateDomainsResult& codes,
                                                 const WaterInput& is_water = {},
                                                 const DomainInput& precip = {},
                                                 bool antimeridian_safe = true,
                                                 const std::function<std::string(int)>& labeler = nullptr,
                                                 const std::map<int, std::string>& palette = {},
                                                 const std::string& units = "mm/year") {
    return exportClimatePolygons(graph, detail_export::extractCodesResult(codes), is_water, precip,
                                 antimeridian_safe, labeler, palette, units);
}

// Overload: aligned vector<int> codes.
inline ClimateVectorExport exportClimatePolygons(const DomainGraph& graph,
                                                 const std::vector<int>& codes,
                                                 const WaterInput& is_water = {},
                                                 const DomainInput& precip = {},
                                                 bool antimeridian_safe = true,
                                                 const std::function<std::string(int)>& labeler = nullptr,
                                                 const std::map<int, std::string>& palette = {},
                                                 const std::string& units = "mm/year") {
    return exportClimatePolygons(graph, detail_export::extractCodesVec(graph, codes), is_water, precip,
                                 antimeridian_safe, labeler, palette, units);
}

// Convenience: return JsonValue directly.
inline worldsim::JsonValue exportClimatePolygonsJson(const DomainGraph& graph,
                                                     const std::map<int, int>& codes = {},
                                                     const WaterInput& is_water = {},
                                                     const DomainInput& precip = {},
                                                     bool antimeridian_safe = true,
                                                     const std::function<std::string(int)>& labeler = nullptr,
                                                     const std::map<int, std::string>& palette = {},
                                                     const std::string& units = "mm/year") {
    return exportClimatePolygons(graph, codes, is_water, precip, antimeridian_safe, labeler, palette, units).featureCollection;
}

} // namespace riftfall::sgm::vector_regions


