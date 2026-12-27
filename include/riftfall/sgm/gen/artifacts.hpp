#pragma once

// [G] Port of planetgen/cli.py relief stage (V4c 2026-12-25 reference).
// Namespace: riftfall::sgm::gen. C++20 std-only header-only inline.

#define py_round _artifacts_py_round_maps
#include "riftfall/sgm/gen/maps.hpp"
#undef py_round

#include "riftfall/sgm/gen/vector.hpp"
#include "riftfall/sgm/gen/plates.hpp"

#define py_round _artifacts_py_round_velocity
#include "riftfall/sgm/gen/velocity.hpp"
#undef py_round

#include "riftfall/sgm/gen/hillshade.hpp"
#include "riftfall/sgm/gen/capvector.hpp"
#include "riftfall/sgm/gen/spin.hpp"
#include "riftfall/sgm/gen/palette.hpp"
#include "riftfall/sgm/gen/hydro.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/gen/bands.hpp"
#include "riftfall/sgm/gen/isobands.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

// Compatibility alias used by task spec (hydro::Lake / hydro::RiverChain).
namespace hydro {
    using Lake = ::riftfall::sgm::gen::Lake;
    using RiverChain = ::riftfall::sgm::gen::RiverChain;
    using Cell = ::riftfall::sgm::gen::Cell;
}

using worldsim::JsonValue;
using worldsim::JsonArray;
using worldsim::JsonObject;

// restore a single py_round name (maps version)
inline double py_round(double v, int ndigits) {
    return _artifacts_py_round_maps(v, ndigits);
}

inline std::vector<std::vector<std::uint8_t>> lake_mask_from_lakes(
    const std::vector<Lake>& lakes, int nx, int ny) {
    std::vector<std::vector<std::uint8_t>> mask(
        static_cast<std::size_t>(ny),
        std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    for (const Lake& lake : lakes) {
        for (const Cell& cell : lake.cells) {
            const int ci = cell.first;
            const int cj = cell.second;
            if (ci < 0 || ci >= nx || cj < 0 || cj >= ny) continue;
            mask[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)] = 1;
        }
    }
    return mask;
}

inline std::vector<std::vector<std::uint8_t>> lakeMaskFromLakes(
    const std::vector<Lake>& lakes, int nx, int ny) {
    return lake_mask_from_lakes(lakes, nx, ny);
}

struct ReliefStageResult {
    std::string tectonics_svg_path;
    std::string relief_svg_path;
    std::string water_svg_path;
    JsonValue relief_info;
    JsonValue water_info;
    JsonValue geojson_maps;
    JsonValue hillshade_vector;
    JsonValue pole_relief_vectors;
    JsonValue velocity_field;
    JsonValue spin_data;
    std::vector<Lake> lakes;
    std::vector<RiverChain> rivers;
    std::vector<std::vector<std::uint8_t>> lake_mask;
};

inline ReliefStageResult run_relief_stage(const std::filesystem::path& maps,
                                         std::uint64_t seed,
                                         const std::vector<Plate>& plates,
                                         const std::vector<std::vector<double>>& field,
                                         double width, double height,
                                         const std::string& algorithm,
                                         const PlanetParams& params) {
    std::filesystem::create_directories(maps);

    const int nx = params.grid[0];
    const int ny = params.grid[1];

    const std::vector<std::vector<double>> vector_field =
        clamp_latitudes(field, nx, ny, params.vector_lat_clamp_deg);

    const std::vector<std::vector<std::pair<double, double>>> coast =
        coastlines(vector_field, nx, ny, width, height, 0.0,
                  params.coast_simplify_deg);

    const std::string tectonics_svg =
        build_tectonics_svg(seed, plates, width, height, algorithm);
    {
        std::ofstream out(maps / "tectonics.svg", std::ios::binary | std::ios::trunc);
        out.write(tectonics_svg.data(),
                  static_cast<std::streamsize>(tectonics_svg.size()));
        out.close();
    }

    std::vector<Isoband> relief_bands;
    bool has_bands = false;
    if (params.band_geometry != "rectangles") {
        const std::vector<double> levels = band_levels(
            params.band_range_low_m, params.band_range_high_m, params.band_step_m);
        relief_bands = build_bands(
            vector_field, nx, ny, levels, width, height,
            params.band_tolerance_deg, params.band_grid_step,
            std::vector<double>{0.0}, params.vector_lat_clamp_deg);
        has_bands = true;
    }

    auto relief_built = build_relief_svg(
        seed, plates, field, width, height, algorithm, params,
        has_bands ? &relief_bands : nullptr);
    const std::string relief_svg = relief_built.first;
    JsonValue relief_info = relief_built.second;
    {
        std::ofstream out(maps / "relief.svg", std::ios::binary | std::ios::trunc);
        out.write(relief_svg.data(),
                  static_cast<std::streamsize>(relief_svg.size()));
        out.close();
    }

    JsonArray pole_heights;
    pole_heights.push_back(JsonValue(py_round(field[0][0], 1)));
    pole_heights.push_back(JsonValue(py_round(field[static_cast<std::size_t>(ny)][0], 1)));
    relief_info.set("poleHeightsM", JsonValue(std::move(pole_heights)));
    relief_info.set("polarProfiles",
                    polar_profile(field, nx, ny, params.pole_cap_limit_deg()));

    auto water = build_water_svg(seed, plates, field, width, height, algorithm, params);
    const std::string water_svg = water.svg;
    JsonValue water_info = water.info;
    {
        std::ofstream out(maps / "water.svg", std::ios::binary | std::ios::trunc);
        out.write(water_svg.data(),
                  static_cast<std::streamsize>(water_svg.size()));
        out.close();
    }

    const auto geojson_sizes = write_geojson_maps(
        maps, plates, has_bands ? &relief_bands : nullptr, coast, water.lakes,
        water.rivers, params, width, height);

    JsonValue geojson_maps(JsonObject{});
    geojson_maps.set("plates", JsonValue(static_cast<double>(geojson_sizes.plates)));
    geojson_maps.set("platePoles", JsonValue(static_cast<double>(geojson_sizes.platePoles)));
    geojson_maps.set("relief", JsonValue(static_cast<double>(geojson_sizes.relief)));
    geojson_maps.set("coast", JsonValue(static_cast<double>(geojson_sizes.coast)));
    geojson_maps.set("water", JsonValue(static_cast<double>(geojson_sizes.water)));
    geojson_maps.set("hasRelief", JsonValue(geojson_sizes.hasRelief));

    const std::vector<std::vector<double>> shade =
        smooth_shade(
            shade_grid(field, nx, ny, params.hillshade_azimuth_deg,
                      params.hillshade_zenith_deg,
                      params.planet_radius_km),
            nx, ny, params.hillshade_vector_smoothing_cells);

    const auto hs_wr = write_hillshade_vector(
        (maps / "relief-hillshade.geojson").string(), field, nx, ny,
        params.hillshade_levels, params.hillshade_azimuth_deg,
        params.hillshade_zenith_deg, params.planet_radius_km,
        params.vector_lat_clamp_deg, params.hillshade_vector_grid_step,
        params.hillshade_vector_smoothing_cells, params.band_tolerance_deg,
        &shade);

    JsonValue hillshade_vector(JsonObject{});
    hillshade_vector.set("file", JsonValue(hs_wr.file));
    hillshade_vector.set("bytes", JsonValue(static_cast<double>(hs_wr.bytes)));
    hillshade_vector.set("levels", JsonValue(static_cast<double>(hs_wr.levels)));

    const std::vector<double> cap_levels = band_levels(
        params.band_range_low_m, params.band_range_high_m, params.band_step_m);

    const JsonValue pole_relief_vectors = write_cap_vectors(
        maps, field, shade, nx, ny, cap_levels,
        params.band_tolerance_deg, params.coast_simplify_deg,
        params.hillshade_levels);

    const std::vector<std::vector<std::uint8_t>> lake_mask =
        lake_mask_from_lakes(water.lakes, nx, ny);

    const JsonValue spin_data = write_spin_json(maps / "spin.json", params);

    std::map<std::string, std::string> palette_params;
    palette_params["glyph_velocity_color"] = params.glyph_velocity_color;
    palette_params["glyph_wind_color"] = params.glyph_wind_color;
    palette_params["glyph_current_color"] = params.glyph_current_color;
    const std::map<std::string, std::string> palette =
        palette_from_params_map(palette_params);

    const JsonValue velocity_field = write_velocity_artifacts(
        maps.string(), spin_data, params.planet_radius_km, &palette);

    ReliefStageResult result;
    result.tectonics_svg_path = (maps / "tectonics.svg").string();
    result.relief_svg_path = (maps / "relief.svg").string();
    result.water_svg_path = (maps / "water.svg").string();
    result.relief_info = std::move(relief_info);
    result.water_info = std::move(water_info);
    result.geojson_maps = std::move(geojson_maps);
    result.hillshade_vector = std::move(hillshade_vector);
    result.pole_relief_vectors = std::move(pole_relief_vectors);
    result.velocity_field = std::move(velocity_field);
    result.spin_data = std::move(spin_data);
    result.lakes = std::move(water.lakes);
    result.rivers = std::move(water.rivers);
    result.lake_mask = std::move(lake_mask);
    return result;
}

} // namespace riftfall::sgm::gen
