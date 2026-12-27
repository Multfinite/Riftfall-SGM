#pragma once

// [G] Порт planetgen/params.py: PlanetParams (std-only, header-only).
// Namespace: riftfall::sgm::gen.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::gen {

struct PlanetParams {
    // ---- fields (180) ----
    int plates_min{ 67 };
    int plates_max{ 123 };
    bool plate_north_pole{ false };
    bool plate_south_pole{ false };
    int plate_points_min{ 7 };
    int plate_points_max{ 37 };
    double plate_area_spread_min{ 0.1 };
    double plate_area_spread_max{ 10.0 };
    double omega_min{ 0.05 };
    double omega_max{ 0.6 };
    std::vector<double> omega_explicit{};
    double land_fraction{ 0.3 };
    double rotation_period_seconds{ 86400.0 };
    double rotation_axis_tilt_deg{ 0.0 };
    double rotation_axis_azimuth_deg{ 0.0 };
    bool rotation_retrograde{ false };
    bool rotation_tidal_lock{ false };
    double orbit_eccentricity{ 0.0 };
    double orbit_perihelion_longitude_deg{ 0.0 };
    double orbit_period_days{ 365.25 };
    double heat_capacity_ocean_j_m2_k{ 200000000.0 };
    double heat_capacity_land_j_m2_k{ 5000000.0 };
    bool sea_ice_enabled{ true };
    double sea_ice_freeze_temp_c{ -1.9 };
    double sea_ice_growth_m_per_day_k{ 0.003 };
    double sea_ice_melt_m_per_day_k{ 0.01 };
    double sea_ice_max_thickness_m{ 3.0 };
    double sea_ice_full_fraction_thickness_m{ 0.5 };
    bool ice_bridge_enabled{ true };
    double ice_bridge_fraction_threshold{ 0.9 };
    double ice_bridge_thickness_threshold_m{ 0.5 };
    int ice_albedo_passes{ 2 };
    int ice_ocean_passes{ 2 };
    double star_distance_au{ 2.5 };
    double bond_albedo{ 0.85 };
    std::string star_spectral_class{ "A0V" };
    double star_luminosity_lsun{ 40.0 };
    double star_teff_k{ 9600.0 };
    double s0_scale{ 1.0 };
    double gravity_m_s2{ 9.80665 };
    double ocean_albedo{ 0.35 };
    double land_albedo{ 0.4 };
    double ice_albedo{ 0.45 };
    double cloudiness_default{ 0.5 };
    double transport_d_w_m2_k{ 3.0 };
    double transport_b_w_m2_k{ 2.09 };
    double p0_hpa{ 1013.25 };
    double greenhouse_forcing_w_m2{ -750.0 };
    double shelf_width_deg{ 1.2 };
    double crust_blend_deg{ 2.0 };
    double boundary_blend_mm_yr{ 40.0 };
    double boundary_noise_deg{ 1.4 };
    double coast_detail_m{ 220.0 };
    double uplift_per_mm_yr{ 60.0 };
    std::optional<double> max_uplift_m{ std::nullopt };
    double belt_width_deg{ 5.0 };
    double trench_depth_m{ 2500.0 };
    double ridge_axis_m{ -2500.0 };
    double rift_valley_m{ 700.0 };
    double abyssal_hills_m{ 620.0 };
    std::optional<double> lake_depth_min_m{ std::nullopt };
    std::optional<double> lake_depth_max_m{ std::nullopt };
    double warp_amplitude_deg{ 14.0 };
    double warp_cell_deg{ 40.0 };
    double boundary_wiggle_deg{ 5.0 };
    double polar_taper_deg{ 25.0 };
    int polar_blend_rows{ 1 };
    double plate_radius_min_deg{ 6.0 };
    double plate_radius_max_deg{ 24.0 };
    double plate_radius_weight{ 1.0 };
    std::array<int, 2> plate_radius_grid{ {720, 360} };
    std::string north_cap_crust{ "land" };
    std::string south_cap_crust{ "land" };
    double polar_cap_radius_deg{ 6.0 };
    double polar_cap_elevation_m{ 500.0 };
    double polar_cap_depth_m{ 4200.0 };
    double land_elevation_min_m{ 600.0 };
    double land_elevation_max_m{ 1600.0 };
    double land_roughness_m{ 350.0 };
    double land_plateau_m{ 1200.0 };
    double land_plateau_scale_deg{ 18.0 };
    double land_basin_depth_m{ 900.0 };
    double land_basin_scale_deg{ 12.0 };
    double land_fault_m{ 500.0 };
    double land_fault_scale_deg{ 9.0 };
    double land_fault_sharpness{ 6.0 };
    double land_mound_m{ 600.0 };
    double land_mound_scale_deg{ 4.0 };
    double land_plain_flatness{ 0.6 };
    double ocean_depth_min_m{ 3800.0 };
    double ocean_depth_max_m{ 5600.0 };
    double ocean_thermal_depth_m{ 2600.0 };
    double ocean_thermal_scale_deg{ 40.0 };
    double ocean_roughness_m{ 260.0 };
    double coast_roughness_m{ 700.0 };
    double coast_noise_window_m{ 500.0 };
    double base_continental_m{ 300.0 };
    double base_oceanic_m{ -4500.0 };
    double base_mixed_m{ -1200.0 };
    double shelf_level_m{ -250.0 };
    double transform_ridge_m{ 250.0 };
    double convergence_scale{ 3.0 };
    std::array<int, 2> fine_grid{ {360, 180} };
    int noise_broad_cells{ 6 };
    int noise_hills_cells{ 24 };
    int noise_detail_cells{ 80 };
    int warp_cells{ 4 };
    int boundary_noise_cells{ 12 };
    int wiggle_cells{ 96 };
    int coast_noise_cells{ 128 };
    int noise_octaves{ 3 };
    double noise_gain{ 0.55 };
    int max_noise_cells{ 128 };
    double plate_dart_gap{ 0.7 };
    double plate_min_gap_divisor{ 6.0 };
    int cap_min_plates{ 2 };
    double sea_level_band_m{ 2000.0 };
    int sea_level_flips{ 12 };
    double crust_target_bonus{ 0.1 };
    double planet_radius_km{ 9556.5 };
    double min_river_area_km2{ 60000.0 };
    double river_width_coeff{ 2.0 };
    double river_depth_coeff{ 0.05 };
    int max_river_nodes{ 4000 };
    double river_min_width_m{ 8.0 };
    double river_min_depth_m{ 0.4 };
    double river_depth_exponent{ 0.6 };
    int max_rivers{ 200 };
    int lake_min_area_divisor{ 4000 };
    int max_lakes{ 120 };
    double coast_simplify_deg{ 0.06 };
    double river_simplify_deg{ 0.03 };
    double outline_tolerance_deg{ 0.05 };
    std::array<int, 2> relief_texture{ {4096, 2048} };
    std::array<int, 2> plate_texture{ {1024, 512} };
    double sphere_distance{ 3.0 };
    double sphere_min_radius{ 1.25 };
    double sphere_fov{ 1.6 };
    double zoom_min{ 0.7 };
    double zoom_max{ 4.5 };
    double zoom_sensitivity{ 0.0012 };
    double line_halo_deg{ 0.055 };
    double auto_rotate_rad_s{ 0.21 };
    double rim_power{ 2.4 };
    double shade_min{ 0.42 };
    double shade_gain{ 0.72 };
    std::array<double, 3> light_dir{ {-0.55, 0.62, 0.86} };
    double noise_m{ 900.0 };
    double land_relief_m{ 1400.0 };
    bool landforms_enabled{ true };
    std::string plugin_dir{ "plugins" };
    std::vector<std::string> plugin_overrides{};
    bool terrain_flow_enabled{ true };
    bool terrain_flow_class_binding{ true };
    double terrain_block_height_m{ 3000.0 };
    double terrain_drag_coeff{ 0.35 };
    double terrain_slope_coeff{ 0.15 };
    double terrain_channel_coeff{ 0.1 };
    double terrain_stability_n{ 0.012 };
    double terrain_gwd_coeff{ 0.015 };
    double terrain_blocking_coeff{ 0.8 };
    double terrain_gwd_max_drag_fraction{ 0.6 };
    std::array<int, 2> grid{ {1440, 720} };
    double band_step_m{ 250.0 };
    std::string band_geometry{ "isobands" };
    double band_range_low_m{ -10000.0 };
    double band_range_high_m{ 10000.0 };
    double band_tolerance_deg{ 0.08 };
    int band_grid_step{ 1 };
    double vector_lat_clamp_deg{ 90.0 };
    int pole_cap_texture{ 1024 };
    double pole_cap_overlap_deg{ 0.5 };
    double hillshade_azimuth_deg{ 315.0 };
    double hillshade_zenith_deg{ 45.0 };
    int hillshade_levels{ 12 };
    int hillshade_vector_grid_step{ 3 };
    int hillshade_vector_smoothing_cells{ 1 };
    std::string glyph_velocity_color{ "#f0d264" };
    std::string glyph_wind_color{ "#5ec8d8" };
    std::string glyph_current_color{ "#4a90d9" };


    double pole_cap_limit_deg() const {
        return vector_lat_clamp_deg - pole_cap_overlap_deg;
    }

    void validate() const {
        if (plates_min < 1 || plates_max < plates_min)
            throw std::invalid_argument("plates: min >=1 and max>=min");
        if (plate_points_min < 3 || plate_points_max < plate_points_min)
            throw std::invalid_argument("plate points: min>=3 and max>=min");
        if (!(0.0 < plate_area_spread_min && plate_area_spread_min <= plate_area_spread_max))
            throw std::invalid_argument("plate area spread invalid");
        {
            int caps = static_cast<int>(plate_north_pole) + static_cast<int>(plate_south_pole);
            if (caps && plates_max < caps + 1)
                throw std::invalid_argument("polar caps require enough plates");
        }
        if (!(0.0 < land_fraction && land_fraction < 1.0))
            throw std::invalid_argument("land_fraction in (0,1)");
        if (rotation_period_seconds <= 0.0)
            throw std::invalid_argument("rotation period >0");
        if (!(0.0 <= rotation_axis_tilt_deg && rotation_axis_tilt_deg <= 90.0))
            throw std::invalid_argument("tilt in [0,90]");
        if (!(0.0 <= rotation_axis_azimuth_deg && rotation_axis_azimuth_deg <= 360.0))
            throw std::invalid_argument("azimuth in [0,360]");
        if (!(star_distance_au > 0.0))
            throw std::invalid_argument("star distance >0");
        if (!(0.83 <= bond_albedo && bond_albedo <= 0.86))
            throw std::invalid_argument("bond_albedo in [0.83,0.86]");
        if (star_spectral_class.empty() || star_spectral_class.find_first_not_of(" \t") == std::string::npos)
            throw std::invalid_argument("spectral class nonempty");
        if (!(star_luminosity_lsun > 0.0))
            throw std::invalid_argument("luminosity >0");
        if (!(star_teff_k > 0.0))
            throw std::invalid_argument("teff >0");
        if (!(s0_scale > 0.0))
            throw std::invalid_argument("s0_scale >0");
        if (!(gravity_m_s2 > 0.0))
            throw std::invalid_argument("gravity >0");
        if (!(0.0 <= ocean_albedo && ocean_albedo <= 1.0))
            throw std::invalid_argument("ocean_albedo in [0,1]");
        if (!(0.0 <= land_albedo && land_albedo <= 1.0))
            throw std::invalid_argument("land_albedo in [0,1]");
        if (!(0.0 <= ice_albedo && ice_albedo <= 1.0))
            throw std::invalid_argument("ice_albedo in [0,1]");
        if (!(0.0 <= cloudiness_default && cloudiness_default <= 1.0))
            throw std::invalid_argument("cloudiness in [0,1]");
        if (!(transport_d_w_m2_k > 0.0))
            throw std::invalid_argument("transport_d >0");
        if (!(transport_b_w_m2_k > 0.0))
            throw std::invalid_argument("transport_b >0");
        if (!(p0_hpa > 0.0))
            throw std::invalid_argument("p0 >0");
        if (!std::isfinite(greenhouse_forcing_w_m2))
            throw std::invalid_argument("greenhouse finite");
        if (omega_min <= 0.0 || omega_max <= 0.0)
            throw std::invalid_argument("omega >0");
        if (omega_min > omega_max)
            throw std::invalid_argument("omega_min <= omega_max");
        if (!omega_explicit.empty()) {
            if (plates_min != plates_max)
                throw std::invalid_argument("explicit omega requires plates_min==plates_max");
            if (omega_explicit.size() != static_cast<std::size_t>(plates_max))
                throw std::invalid_argument("explicit omega count mismatch");
            for (double v : omega_explicit) if (v == 0.0) throw std::invalid_argument("omega explicit nonzero");
        }
        if (belt_width_deg <= 0.0 || warp_amplitude_deg < 0.0)
            throw std::invalid_argument("belt/warp invalid");
        if (boundary_wiggle_deg < 0.0)
            throw std::invalid_argument("boundary wiggle >=0");
        if (!(0.0 <= polar_taper_deg && polar_taper_deg < 90.0))
            throw std::invalid_argument("polar taper in [0,90)");
        if (coast_roughness_m < 0.0)
            throw std::invalid_argument("coast roughness >=0");
        if (coast_noise_window_m <= 0.0)
            throw std::invalid_argument("coast noise window >0");
        if (trench_depth_m < 0.0 || abyssal_hills_m < 0.0)
            throw std::invalid_argument("trench/abyssal >=0");
        if (ridge_axis_m >= 0.0)
            throw std::invalid_argument("ridge axis <0");
        if (uplift_per_mm_yr <= 0.0)
            throw std::invalid_argument("uplift >0");
        if (max_uplift_m && *max_uplift_m <= 0.0)
            throw std::invalid_argument("max uplift >0");
        if (lake_depth_min_m && *lake_depth_min_m <= 0.0)
            throw std::invalid_argument("lake depth min >0");
        if (lake_depth_max_m && *lake_depth_max_m <= 0.0)
            throw std::invalid_argument("lake depth max >0");
        if (lake_depth_min_m && lake_depth_max_m && *lake_depth_min_m > *lake_depth_max_m)
            throw std::invalid_argument("lake depth min<=max");
        if (grid[0] < 8 || grid[1] < 8)
            throw std::invalid_argument("grid >=8");
        if (fine_grid[0] < 8 || fine_grid[1] < 8)
            throw std::invalid_argument("fine grid >=8");
        if (!(84.5 <= vector_lat_clamp_deg && vector_lat_clamp_deg <= 90.0))
            throw std::invalid_argument("vector lat clamp in [84.5,90]");
        if (!(0.0 <= pole_cap_overlap_deg && pole_cap_overlap_deg < vector_lat_clamp_deg))
            throw std::invalid_argument("pole cap overlap in [0,clamp)");
        if (!(0.0 <= hillshade_zenith_deg && hillshade_zenith_deg <= 90.0))
            throw std::invalid_argument("hillshade zenith in [0,90]");
        if (hillshade_levels < 2 || hillshade_levels > 64)
            throw std::invalid_argument("hillshade levels in [2,64]");
        if (hillshade_vector_grid_step < 1)
            throw std::invalid_argument("hillshade grid step >=1");
        if (hillshade_vector_smoothing_cells < 0)
            throw std::invalid_argument("hillshade smoothing >=0");
        if (band_step_m <= 0.0)
            throw std::invalid_argument("band step >0");
        if (std::min(relief_texture[0], std::min(relief_texture[1], std::min(plate_texture[0], plate_texture[1]))) < 8)
            throw std::invalid_argument("texture >=8");
        if (zoom_min <= 0.0 || zoom_max <= zoom_min)
            throw std::invalid_argument("zoom 0<min<max");
        if (sphere_distance <= 1.0)
            throw std::invalid_argument("sphere distance >1");
        if (sphere_fov <= 0.0 || line_halo_deg < 0.0 || zoom_sensitivity < 0.0)
            throw std::invalid_argument("fov/halo/sens invalid");
        if (plate_dart_gap <= 0.0 || plate_min_gap_divisor <= 0.0)
            throw std::invalid_argument("plate dart gap >0");
        if (noise_octaves < 1 || !(0.0 < noise_gain && noise_gain <= 1.0))
            throw std::invalid_argument("noise octaves/gain invalid");
        if (max_noise_cells < 2)
            throw std::invalid_argument("max noise cells >=2");
        if (convergence_scale <= 0.0)
            throw std::invalid_argument("convergence scale >0");
        if (sea_level_band_m <= 0.0 || sea_level_flips < 1)
            throw std::invalid_argument("sea level band >0, flips>=1");
        if (planet_radius_km <= 0.0)
            throw std::invalid_argument("planet radius >0");
        if (min_river_area_km2 <= 0.0 || max_river_nodes < 2)
            throw std::invalid_argument("river area/nodes invalid");
        if (lake_min_area_divisor < 1 || max_lakes < 0)
            throw std::invalid_argument("lake divisor/max invalid");
        if (coast_simplify_deg < 0.0 || river_simplify_deg < 0.0)
            throw std::invalid_argument("simplify >=0");
        if (rim_power <= 0.0 || shade_min < 0.0 || shade_gain < 0.0)
            throw std::invalid_argument("rim/shade invalid");
        // terrain flow
        for (double value : {terrain_block_height_m, terrain_drag_coeff, terrain_slope_coeff, terrain_channel_coeff, terrain_stability_n, terrain_gwd_coeff, terrain_blocking_coeff, terrain_gwd_max_drag_fraction}) {
            if (!std::isfinite(value) || value < 0.0)
                throw std::invalid_argument("terrain params >=0 finite");
        }
        if (terrain_block_height_m <= 0.0)
            throw std::invalid_argument("terrain block height >0");
        if (terrain_stability_n <= 0.0)
            throw std::invalid_argument("terrain stability >0");
        if (terrain_gwd_max_drag_fraction > 1.0)
            throw std::invalid_argument("terrain max drag <=1");
        // orbit/ice
        if (!std::isfinite(orbit_eccentricity) || !(0.0 <= orbit_eccentricity && orbit_eccentricity < 0.95))
            throw std::invalid_argument("orbit eccentricity in [0,0.95)");
        if (!std::isfinite(orbit_perihelion_longitude_deg) || !(0.0 <= orbit_perihelion_longitude_deg && orbit_perihelion_longitude_deg < 360.0))
            throw std::invalid_argument("perihelion in [0,360)");
        if (!std::isfinite(orbit_period_days) || !(orbit_period_days > 0.0))
            throw std::invalid_argument("orbit period >0");
        if (!std::isfinite(heat_capacity_ocean_j_m2_k) || !(heat_capacity_ocean_j_m2_k > 0.0))
            throw std::invalid_argument("heat cap ocean >0");
        if (!std::isfinite(heat_capacity_land_j_m2_k) || !(heat_capacity_land_j_m2_k > 0.0))
            throw std::invalid_argument("heat cap land >0");
        if (!std::isfinite(sea_ice_freeze_temp_c) || !(sea_ice_freeze_temp_c < 0.0))
            throw std::invalid_argument("sea ice freeze <0");
        if (!std::isfinite(sea_ice_growth_m_per_day_k) || !(sea_ice_growth_m_per_day_k > 0.0))
            throw std::invalid_argument("sea ice growth >0");
        if (!std::isfinite(sea_ice_melt_m_per_day_k) || !(sea_ice_melt_m_per_day_k >= 0.0))
            throw std::invalid_argument("sea ice melt >=0");
        if (!std::isfinite(sea_ice_max_thickness_m) || !(sea_ice_max_thickness_m > 0.0))
            throw std::invalid_argument("sea ice max >0");
        if (!std::isfinite(sea_ice_full_fraction_thickness_m) || !(sea_ice_full_fraction_thickness_m > 0.0))
            throw std::invalid_argument("sea ice full frac >0");
        if (!std::isfinite(ice_bridge_fraction_threshold) || !(0.0 <= ice_bridge_fraction_threshold && ice_bridge_fraction_threshold <= 1.0))
            throw std::invalid_argument("ice bridge frac in [0,1]");
        if (!std::isfinite(ice_bridge_thickness_threshold_m) || !(ice_bridge_thickness_threshold_m > 0.0))
            throw std::invalid_argument("ice bridge thick >0");
        if (ice_albedo_passes < 1)
            throw std::invalid_argument("ice albedo passes >=1");
        if (ice_ocean_passes < 1)
            throw std::invalid_argument("ice ocean passes >=1");
        // Note: Python checks isinstance int not bool; C++ int cannot be bool at runtime, so skip.


    }

    std::vector<double> omegas() const {
        if (!omega_explicit.empty()) {
            std::vector<double> out;
            out.reserve(omega_explicit.size());
            for (double v : omega_explicit) out.push_back(std::fabs(v));
            return out;
        }
        return {};
    }

    void set_field(const std::string& name, const std::string& raw) {
        std::string text = raw;
        while (!text.empty() && (text.front()==' ' || text.front()=='\t' || text.front()=='\n' || text.front()=='\r')) text.erase(text.begin());
        while (!text.empty() && (text.back()==' ' || text.back()=='\t' || text.back()=='\n' || text.back()=='\r')) text.pop_back();
        if (name == "plates_min") {
            this->plates_min = std::stoi(text);
            return;
        }
        if (name == "plates_max") {
            this->plates_max = std::stoi(text);
            return;
        }
        if (name == "plate_north_pole") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->plate_north_pole = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "plate_south_pole") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->plate_south_pole = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "plate_points_min") {
            this->plate_points_min = std::stoi(text);
            return;
        }
        if (name == "plate_points_max") {
            this->plate_points_max = std::stoi(text);
            return;
        }
        if (name == "plate_area_spread_min") {
            this->plate_area_spread_min = std::stod(text);
            return;
        }
        if (name == "plate_area_spread_max") {
            this->plate_area_spread_max = std::stod(text);
            return;
        }
        if (name == "omega_min") {
            this->omega_min = std::stod(text);
            return;
        }
        if (name == "omega_max") {
            this->omega_max = std::stod(text);
            return;
        }
        if (name == "omega_explicit") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("omega_explicit: empty");
            std::vector<double> vec;
            for (auto&p:parts) vec.push_back(std::stod(p));
            this->omega_explicit = vec;
            return;
        }
        if (name == "land_fraction") {
            this->land_fraction = std::stod(text);
            return;
        }
        if (name == "rotation_period_seconds") {
            this->rotation_period_seconds = std::stod(text);
            return;
        }
        if (name == "rotation_axis_tilt_deg") {
            this->rotation_axis_tilt_deg = std::stod(text);
            return;
        }
        if (name == "rotation_axis_azimuth_deg") {
            this->rotation_axis_azimuth_deg = std::stod(text);
            return;
        }
        if (name == "rotation_retrograde") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->rotation_retrograde = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "rotation_tidal_lock") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->rotation_tidal_lock = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "orbit_eccentricity") {
            this->orbit_eccentricity = std::stod(text);
            return;
        }
        if (name == "orbit_perihelion_longitude_deg") {
            this->orbit_perihelion_longitude_deg = std::stod(text);
            return;
        }
        if (name == "orbit_period_days") {
            this->orbit_period_days = std::stod(text);
            return;
        }
        if (name == "heat_capacity_ocean_j_m2_k") {
            this->heat_capacity_ocean_j_m2_k = std::stod(text);
            return;
        }
        if (name == "heat_capacity_land_j_m2_k") {
            this->heat_capacity_land_j_m2_k = std::stod(text);
            return;
        }
        if (name == "sea_ice_enabled") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->sea_ice_enabled = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "sea_ice_freeze_temp_c") {
            this->sea_ice_freeze_temp_c = std::stod(text);
            return;
        }
        if (name == "sea_ice_growth_m_per_day_k") {
            this->sea_ice_growth_m_per_day_k = std::stod(text);
            return;
        }
        if (name == "sea_ice_melt_m_per_day_k") {
            this->sea_ice_melt_m_per_day_k = std::stod(text);
            return;
        }
        if (name == "sea_ice_max_thickness_m") {
            this->sea_ice_max_thickness_m = std::stod(text);
            return;
        }
        if (name == "sea_ice_full_fraction_thickness_m") {
            this->sea_ice_full_fraction_thickness_m = std::stod(text);
            return;
        }
        if (name == "ice_bridge_enabled") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->ice_bridge_enabled = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "ice_bridge_fraction_threshold") {
            this->ice_bridge_fraction_threshold = std::stod(text);
            return;
        }
        if (name == "ice_bridge_thickness_threshold_m") {
            this->ice_bridge_thickness_threshold_m = std::stod(text);
            return;
        }
        if (name == "ice_albedo_passes") {
            this->ice_albedo_passes = std::stoi(text);
            return;
        }
        if (name == "ice_ocean_passes") {
            this->ice_ocean_passes = std::stoi(text);
            return;
        }
        if (name == "star_distance_au") {
            this->star_distance_au = std::stod(text);
            return;
        }
        if (name == "bond_albedo") {
            this->bond_albedo = std::stod(text);
            return;
        }
        if (name == "star_spectral_class") {
            this->star_spectral_class = text;
            return;
        }
        if (name == "star_luminosity_lsun") {
            this->star_luminosity_lsun = std::stod(text);
            return;
        }
        if (name == "star_teff_k") {
            this->star_teff_k = std::stod(text);
            return;
        }
        if (name == "s0_scale") {
            this->s0_scale = std::stod(text);
            return;
        }
        if (name == "gravity_m_s2") {
            this->gravity_m_s2 = std::stod(text);
            return;
        }
        if (name == "ocean_albedo") {
            this->ocean_albedo = std::stod(text);
            return;
        }
        if (name == "land_albedo") {
            this->land_albedo = std::stod(text);
            return;
        }
        if (name == "ice_albedo") {
            this->ice_albedo = std::stod(text);
            return;
        }
        if (name == "cloudiness_default") {
            this->cloudiness_default = std::stod(text);
            return;
        }
        if (name == "transport_d_w_m2_k") {
            this->transport_d_w_m2_k = std::stod(text);
            return;
        }
        if (name == "transport_b_w_m2_k") {
            this->transport_b_w_m2_k = std::stod(text);
            return;
        }
        if (name == "p0_hpa") {
            this->p0_hpa = std::stod(text);
            return;
        }
        if (name == "greenhouse_forcing_w_m2") {
            this->greenhouse_forcing_w_m2 = std::stod(text);
            return;
        }
        if (name == "shelf_width_deg") {
            this->shelf_width_deg = std::stod(text);
            return;
        }
        if (name == "crust_blend_deg") {
            this->crust_blend_deg = std::stod(text);
            return;
        }
        if (name == "boundary_blend_mm_yr") {
            this->boundary_blend_mm_yr = std::stod(text);
            return;
        }
        if (name == "boundary_noise_deg") {
            this->boundary_noise_deg = std::stod(text);
            return;
        }
        if (name == "coast_detail_m") {
            this->coast_detail_m = std::stod(text);
            return;
        }
        if (name == "uplift_per_mm_yr") {
            this->uplift_per_mm_yr = std::stod(text);
            return;
        }
        if (name == "max_uplift_m") {
            this->max_uplift_m = std::stod(text);
            return;
        }
        if (name == "belt_width_deg") {
            this->belt_width_deg = std::stod(text);
            return;
        }
        if (name == "trench_depth_m") {
            this->trench_depth_m = std::stod(text);
            return;
        }
        if (name == "ridge_axis_m") {
            this->ridge_axis_m = std::stod(text);
            return;
        }
        if (name == "rift_valley_m") {
            this->rift_valley_m = std::stod(text);
            return;
        }
        if (name == "abyssal_hills_m") {
            this->abyssal_hills_m = std::stod(text);
            return;
        }
        if (name == "lake_depth_min_m") {
            this->lake_depth_min_m = std::stod(text);
            return;
        }
        if (name == "lake_depth_max_m") {
            this->lake_depth_max_m = std::stod(text);
            return;
        }
        if (name == "warp_amplitude_deg") {
            this->warp_amplitude_deg = std::stod(text);
            return;
        }
        if (name == "warp_cell_deg") {
            this->warp_cell_deg = std::stod(text);
            return;
        }
        if (name == "boundary_wiggle_deg") {
            this->boundary_wiggle_deg = std::stod(text);
            return;
        }
        if (name == "polar_taper_deg") {
            this->polar_taper_deg = std::stod(text);
            return;
        }
        if (name == "polar_blend_rows") {
            this->polar_blend_rows = std::stoi(text);
            return;
        }
        if (name == "plate_radius_min_deg") {
            this->plate_radius_min_deg = std::stod(text);
            return;
        }
        if (name == "plate_radius_max_deg") {
            this->plate_radius_max_deg = std::stod(text);
            return;
        }
        if (name == "plate_radius_weight") {
            this->plate_radius_weight = std::stod(text);
            return;
        }
        if (name == "plate_radius_grid") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("plate_radius_grid: empty");
            std::array<int, 2> arr{};
            if (parts.size() != 2) throw std::invalid_argument("plate_radius_grid: count");
            for (std::size_t i=0;i<2;++i) arr[i] = std::stoi(parts[i]);
            this->plate_radius_grid = arr;
            return;
        }
        if (name == "north_cap_crust") {
            this->north_cap_crust = text;
            return;
        }
        if (name == "south_cap_crust") {
            this->south_cap_crust = text;
            return;
        }
        if (name == "polar_cap_radius_deg") {
            this->polar_cap_radius_deg = std::stod(text);
            return;
        }
        if (name == "polar_cap_elevation_m") {
            this->polar_cap_elevation_m = std::stod(text);
            return;
        }
        if (name == "polar_cap_depth_m") {
            this->polar_cap_depth_m = std::stod(text);
            return;
        }
        if (name == "land_elevation_min_m") {
            this->land_elevation_min_m = std::stod(text);
            return;
        }
        if (name == "land_elevation_max_m") {
            this->land_elevation_max_m = std::stod(text);
            return;
        }
        if (name == "land_roughness_m") {
            this->land_roughness_m = std::stod(text);
            return;
        }
        if (name == "land_plateau_m") {
            this->land_plateau_m = std::stod(text);
            return;
        }
        if (name == "land_plateau_scale_deg") {
            this->land_plateau_scale_deg = std::stod(text);
            return;
        }
        if (name == "land_basin_depth_m") {
            this->land_basin_depth_m = std::stod(text);
            return;
        }
        if (name == "land_basin_scale_deg") {
            this->land_basin_scale_deg = std::stod(text);
            return;
        }
        if (name == "land_fault_m") {
            this->land_fault_m = std::stod(text);
            return;
        }
        if (name == "land_fault_scale_deg") {
            this->land_fault_scale_deg = std::stod(text);
            return;
        }
        if (name == "land_fault_sharpness") {
            this->land_fault_sharpness = std::stod(text);
            return;
        }
        if (name == "land_mound_m") {
            this->land_mound_m = std::stod(text);
            return;
        }
        if (name == "land_mound_scale_deg") {
            this->land_mound_scale_deg = std::stod(text);
            return;
        }
        if (name == "land_plain_flatness") {
            this->land_plain_flatness = std::stod(text);
            return;
        }
        if (name == "ocean_depth_min_m") {
            this->ocean_depth_min_m = std::stod(text);
            return;
        }
        if (name == "ocean_depth_max_m") {
            this->ocean_depth_max_m = std::stod(text);
            return;
        }
        if (name == "ocean_thermal_depth_m") {
            this->ocean_thermal_depth_m = std::stod(text);
            return;
        }
        if (name == "ocean_thermal_scale_deg") {
            this->ocean_thermal_scale_deg = std::stod(text);
            return;
        }
        if (name == "ocean_roughness_m") {
            this->ocean_roughness_m = std::stod(text);
            return;
        }
        if (name == "coast_roughness_m") {
            this->coast_roughness_m = std::stod(text);
            return;
        }
        if (name == "coast_noise_window_m") {
            this->coast_noise_window_m = std::stod(text);
            return;
        }
        if (name == "base_continental_m") {
            this->base_continental_m = std::stod(text);
            return;
        }
        if (name == "base_oceanic_m") {
            this->base_oceanic_m = std::stod(text);
            return;
        }
        if (name == "base_mixed_m") {
            this->base_mixed_m = std::stod(text);
            return;
        }
        if (name == "shelf_level_m") {
            this->shelf_level_m = std::stod(text);
            return;
        }
        if (name == "transform_ridge_m") {
            this->transform_ridge_m = std::stod(text);
            return;
        }
        if (name == "convergence_scale") {
            this->convergence_scale = std::stod(text);
            return;
        }
        if (name == "fine_grid") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("fine_grid: empty");
            std::array<int, 2> arr{};
            if (parts.size() != 2) throw std::invalid_argument("fine_grid: count");
            for (std::size_t i=0;i<2;++i) arr[i] = std::stoi(parts[i]);
            this->fine_grid = arr;
            return;
        }
        if (name == "noise_broad_cells") {
            this->noise_broad_cells = std::stoi(text);
            return;
        }
        if (name == "noise_hills_cells") {
            this->noise_hills_cells = std::stoi(text);
            return;
        }
        if (name == "noise_detail_cells") {
            this->noise_detail_cells = std::stoi(text);
            return;
        }
        if (name == "warp_cells") {
            this->warp_cells = std::stoi(text);
            return;
        }
        if (name == "boundary_noise_cells") {
            this->boundary_noise_cells = std::stoi(text);
            return;
        }
        if (name == "wiggle_cells") {
            this->wiggle_cells = std::stoi(text);
            return;
        }
        if (name == "coast_noise_cells") {
            this->coast_noise_cells = std::stoi(text);
            return;
        }
        if (name == "noise_octaves") {
            this->noise_octaves = std::stoi(text);
            return;
        }
        if (name == "noise_gain") {
            this->noise_gain = std::stod(text);
            return;
        }
        if (name == "max_noise_cells") {
            this->max_noise_cells = std::stoi(text);
            return;
        }
        if (name == "plate_dart_gap") {
            this->plate_dart_gap = std::stod(text);
            return;
        }
        if (name == "plate_min_gap_divisor") {
            this->plate_min_gap_divisor = std::stod(text);
            return;
        }
        if (name == "cap_min_plates") {
            this->cap_min_plates = std::stoi(text);
            return;
        }
        if (name == "sea_level_band_m") {
            this->sea_level_band_m = std::stod(text);
            return;
        }
        if (name == "sea_level_flips") {
            this->sea_level_flips = std::stoi(text);
            return;
        }
        if (name == "crust_target_bonus") {
            this->crust_target_bonus = std::stod(text);
            return;
        }
        if (name == "planet_radius_km") {
            this->planet_radius_km = std::stod(text);
            return;
        }
        if (name == "min_river_area_km2") {
            this->min_river_area_km2 = std::stod(text);
            return;
        }
        if (name == "river_width_coeff") {
            this->river_width_coeff = std::stod(text);
            return;
        }
        if (name == "river_depth_coeff") {
            this->river_depth_coeff = std::stod(text);
            return;
        }
        if (name == "max_river_nodes") {
            this->max_river_nodes = std::stoi(text);
            return;
        }
        if (name == "river_min_width_m") {
            this->river_min_width_m = std::stod(text);
            return;
        }
        if (name == "river_min_depth_m") {
            this->river_min_depth_m = std::stod(text);
            return;
        }
        if (name == "river_depth_exponent") {
            this->river_depth_exponent = std::stod(text);
            return;
        }
        if (name == "max_rivers") {
            this->max_rivers = std::stoi(text);
            return;
        }
        if (name == "lake_min_area_divisor") {
            this->lake_min_area_divisor = std::stoi(text);
            return;
        }
        if (name == "max_lakes") {
            this->max_lakes = std::stoi(text);
            return;
        }
        if (name == "coast_simplify_deg") {
            this->coast_simplify_deg = std::stod(text);
            return;
        }
        if (name == "river_simplify_deg") {
            this->river_simplify_deg = std::stod(text);
            return;
        }
        if (name == "outline_tolerance_deg") {
            this->outline_tolerance_deg = std::stod(text);
            return;
        }
        if (name == "relief_texture") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("relief_texture: empty");
            std::array<int, 2> arr{};
            if (parts.size() != 2) throw std::invalid_argument("relief_texture: count");
            for (std::size_t i=0;i<2;++i) arr[i] = std::stoi(parts[i]);
            this->relief_texture = arr;
            return;
        }
        if (name == "plate_texture") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("plate_texture: empty");
            std::array<int, 2> arr{};
            if (parts.size() != 2) throw std::invalid_argument("plate_texture: count");
            for (std::size_t i=0;i<2;++i) arr[i] = std::stoi(parts[i]);
            this->plate_texture = arr;
            return;
        }
        if (name == "sphere_distance") {
            this->sphere_distance = std::stod(text);
            return;
        }
        if (name == "sphere_min_radius") {
            this->sphere_min_radius = std::stod(text);
            return;
        }
        if (name == "sphere_fov") {
            this->sphere_fov = std::stod(text);
            return;
        }
        if (name == "zoom_min") {
            this->zoom_min = std::stod(text);
            return;
        }
        if (name == "zoom_max") {
            this->zoom_max = std::stod(text);
            return;
        }
        if (name == "zoom_sensitivity") {
            this->zoom_sensitivity = std::stod(text);
            return;
        }
        if (name == "line_halo_deg") {
            this->line_halo_deg = std::stod(text);
            return;
        }
        if (name == "auto_rotate_rad_s") {
            this->auto_rotate_rad_s = std::stod(text);
            return;
        }
        if (name == "rim_power") {
            this->rim_power = std::stod(text);
            return;
        }
        if (name == "shade_min") {
            this->shade_min = std::stod(text);
            return;
        }
        if (name == "shade_gain") {
            this->shade_gain = std::stod(text);
            return;
        }
        if (name == "light_dir") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("light_dir: empty");
            std::array<double, 3> arr{};
            if (parts.size() != 3) throw std::invalid_argument("light_dir: count");
            for (std::size_t i=0;i<3;++i) arr[i] = std::stod(parts[i]);
            this->light_dir = arr;
            return;
        }
        if (name == "noise_m") {
            this->noise_m = std::stod(text);
            return;
        }
        if (name == "land_relief_m") {
            this->land_relief_m = std::stod(text);
            return;
        }
        if (name == "landforms_enabled") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->landforms_enabled = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "plugin_dir") {
            this->plugin_dir = text;
            return;
        }
        if (name == "plugin_overrides") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (parts.empty()) throw std::invalid_argument("plugin_overrides: empty");
            this->plugin_overrides = parts;
            return;
        }
        if (name == "terrain_flow_enabled") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->terrain_flow_enabled = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "terrain_flow_class_binding") {
            std::string low = text;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            this->terrain_flow_class_binding = (low=="1"||low=="true"||low=="yes"||low=="on");
            return;
        }
        if (name == "terrain_block_height_m") {
            this->terrain_block_height_m = std::stod(text);
            return;
        }
        if (name == "terrain_drag_coeff") {
            this->terrain_drag_coeff = std::stod(text);
            return;
        }
        if (name == "terrain_slope_coeff") {
            this->terrain_slope_coeff = std::stod(text);
            return;
        }
        if (name == "terrain_channel_coeff") {
            this->terrain_channel_coeff = std::stod(text);
            return;
        }
        if (name == "terrain_stability_n") {
            this->terrain_stability_n = std::stod(text);
            return;
        }
        if (name == "terrain_gwd_coeff") {
            this->terrain_gwd_coeff = std::stod(text);
            return;
        }
        if (name == "terrain_blocking_coeff") {
            this->terrain_blocking_coeff = std::stod(text);
            return;
        }
        if (name == "terrain_gwd_max_drag_fraction") {
            this->terrain_gwd_max_drag_fraction = std::stod(text);
            return;
        }
        if (name == "grid") {
            std::vector<std::string> parts;
            std::string cur;
            for (char c : text) { if (c==','||c==' ') { if(!cur.empty()){parts.push_back(cur);cur.clear();} } else cur.push_back(c); }
            if (!cur.empty()) parts.push_back(cur);
            if (parts.empty()) throw std::invalid_argument("grid: empty");
            std::array<int, 2> arr{};
            if (parts.size() != 2) throw std::invalid_argument("grid: count");
            for (std::size_t i=0;i<2;++i) arr[i] = std::stoi(parts[i]);
            this->grid = arr;
            return;
        }
        if (name == "band_step_m") {
            this->band_step_m = std::stod(text);
            return;
        }
        if (name == "band_geometry") {
            this->band_geometry = text;
            return;
        }
        if (name == "band_range_low_m") {
            this->band_range_low_m = std::stod(text);
            return;
        }
        if (name == "band_range_high_m") {
            this->band_range_high_m = std::stod(text);
            return;
        }
        if (name == "band_tolerance_deg") {
            this->band_tolerance_deg = std::stod(text);
            return;
        }
        if (name == "band_grid_step") {
            this->band_grid_step = std::stoi(text);
            return;
        }
        if (name == "vector_lat_clamp_deg") {
            this->vector_lat_clamp_deg = std::stod(text);
            return;
        }
        if (name == "pole_cap_texture") {
            this->pole_cap_texture = std::stoi(text);
            return;
        }
        if (name == "pole_cap_overlap_deg") {
            this->pole_cap_overlap_deg = std::stod(text);
            return;
        }
        if (name == "hillshade_azimuth_deg") {
            this->hillshade_azimuth_deg = std::stod(text);
            return;
        }
        if (name == "hillshade_zenith_deg") {
            this->hillshade_zenith_deg = std::stod(text);
            return;
        }
        if (name == "hillshade_levels") {
            this->hillshade_levels = std::stoi(text);
            return;
        }
        if (name == "hillshade_vector_grid_step") {
            this->hillshade_vector_grid_step = std::stoi(text);
            return;
        }
        if (name == "hillshade_vector_smoothing_cells") {
            this->hillshade_vector_smoothing_cells = std::stoi(text);
            return;
        }
        if (name == "glyph_velocity_color") {
            this->glyph_velocity_color = text;
            return;
        }
        if (name == "glyph_wind_color") {
            this->glyph_wind_color = text;
            return;
        }
        if (name == "glyph_current_color") {
            this->glyph_current_color = text;
            return;
        }
        throw std::invalid_argument("unknown field: " + name);
    }

    riftfall::sgm::worldsim::JsonValue viewer() const {
        using J = riftfall::sgm::worldsim::JsonValue;
        J o = J(riftfall::sgm::worldsim::JsonObject{});
        o.set("distance", J(sphere_distance));
        o.set("minRadius", J(sphere_min_radius));
        o.set("fov", J(sphere_fov));
        o.set("zoomMin", J(zoom_min));
        o.set("zoomMax", J(zoom_max));
        o.set("zoomSensitivity", J(zoom_sensitivity));
        o.set("haloDeg", J(line_halo_deg));
        o.set("autoRotate", J(auto_rotate_rad_s));
        o.set("rimPower", J(rim_power));
        o.set("shadeMin", J(shade_min));
        o.set("shadeGain", J(shade_gain));
        riftfall::sgm::worldsim::JsonArray light;
        for (double v : light_dir) light.push_back(J(v));
        o.set("light", J(light));
        return o;
    }
    riftfall::sgm::worldsim::JsonValue to_dict() const {
        using J = riftfall::sgm::worldsim::JsonValue;
        using O = riftfall::sgm::worldsim::JsonObject;
        using A = riftfall::sgm::worldsim::JsonArray;
        J root = J(O{});

        // plates
        {
            J plates = J(O{});
            plates.set("min", J(plates_min));
            plates.set("max", J(plates_max));
            plates.set("northPoleCap", J(plate_north_pole));
            plates.set("southPoleCap", J(plate_south_pole));
            root.set("plates", plates);
        }
        {
            J o = J(O{});
            o.set("min", J(plate_points_min));
            o.set("max", J(plate_points_max));
            root.set("platePoints", o);
        }
        {
            J o = J(O{});
            o.set("min", J(plate_area_spread_min));
            o.set("max", J(plate_area_spread_max));
            root.set("plateAreaSpread", o);
        }
        {
            J o = J(O{});
            o.set("min", J(omega_min));
            o.set("max", J(omega_max));
            A ex;
            for (double v : omega_explicit) ex.push_back(J(v));
            o.set("explicit", J(ex));
            root.set("omegaDegMy", o);
        }
        root.set("landFraction", J(land_fraction));

        // rotation
        {
            J o = J(O{});
            o.set("periodSeconds", J(rotation_period_seconds));
            o.set("axisTiltDeg", J(rotation_axis_tilt_deg));
            o.set("axisAzimuthDeg", J(rotation_axis_azimuth_deg));
            o.set("retrograde", J(rotation_retrograde));
            o.set("tidalLock", J(rotation_tidal_lock));
            o.set("orbitEccentricity", J(orbit_eccentricity));
            o.set("orbitPerihelionLongitudeDeg", J(orbit_perihelion_longitude_deg));
            o.set("orbitPeriodDays", J(orbit_period_days));
            root.set("rotation", o);
        }
        // star
        {
            J o = J(O{});
            o.set("distanceAU", J(star_distance_au));
            o.set("bondAlbedo", J(bond_albedo));
            o.set("spectralClass", J(star_spectral_class));
            o.set("luminosityLSun", J(star_luminosity_lsun));
            o.set("teffK", J(star_teff_k));
            o.set("s0Scale", J(s0_scale));
            root.set("star", o);
        }
        // climate
        {
            J o = J(O{});
            o.set("gravityMS2", J(gravity_m_s2));
            o.set("oceanAlbedo", J(ocean_albedo));
            o.set("landAlbedo", J(land_albedo));
            o.set("iceAlbedo", J(ice_albedo));
            o.set("cloudinessDefault", J(cloudiness_default));
            o.set("transportDWm2K", J(transport_d_w_m2_k));
            o.set("transportBWm2K", J(transport_b_w_m2_k));
            o.set("p0HPa", J(p0_hpa));
            o.set("greenhouseForcingWm2", J(greenhouse_forcing_w_m2));
            o.set("heatCapacityOceanJM2K", J(heat_capacity_ocean_j_m2_k));
            o.set("heatCapacityLandJM2K", J(heat_capacity_land_j_m2_k));
            o.set("seaIceEnabled", J(sea_ice_enabled));
            o.set("seaIceFreezeTempC", J(sea_ice_freeze_temp_c));
            o.set("seaIceGrowthMPerDayK", J(sea_ice_growth_m_per_day_k));
            o.set("seaIceMeltMPerDayK", J(sea_ice_melt_m_per_day_k));
            o.set("seaIceMaxThicknessM", J(sea_ice_max_thickness_m));
            o.set("seaIceFullFractionThicknessM", J(sea_ice_full_fraction_thickness_m));
            o.set("iceBridgeEnabled", J(ice_bridge_enabled));
            o.set("iceBridgeFractionThreshold", J(ice_bridge_fraction_threshold));
            o.set("iceBridgeThicknessThresholdM", J(ice_bridge_thickness_threshold_m));
            o.set("iceAlbedoPasses", J(ice_albedo_passes));
            o.set("iceOceanPasses", J(ice_ocean_passes));
            root.set("climate", o);
        }

        root.set("shelfWidthDeg", J(shelf_width_deg));
        root.set("crustBlendDeg", J(crust_blend_deg));
        root.set("boundaryBlendMmYr", J(boundary_blend_mm_yr));
        root.set("boundaryNoiseDeg", J(boundary_noise_deg));
        root.set("coastDetailM", J(coast_detail_m));

        // mountains
        {
            J o = J(O{});
            o.set("upliftPerMmYr", J(uplift_per_mm_yr));
            if (max_uplift_m) o.set("maxUpliftM", J(*max_uplift_m)); else o.set("maxUpliftM", J(nullptr));
            o.set("beltWidthDeg", J(belt_width_deg));
            root.set("mountains", o);
        }
        // ocean
        {
            J o = J(O{});
            o.set("trenchDepthM", J(trench_depth_m));
            o.set("ridgeAxisM", J(ridge_axis_m));
            o.set("riftValleyM", J(rift_valley_m));
            o.set("abyssalHillsM", J(abyssal_hills_m));
            root.set("ocean", o);
        }
        // lakes
        {
            J o = J(O{});
            if (lake_depth_min_m) o.set("depthMinM", J(*lake_depth_min_m)); else o.set("depthMinM", J(nullptr));
            if (lake_depth_max_m) o.set("depthMaxM", J(*lake_depth_max_m)); else o.set("depthMaxM", J(nullptr));
            root.set("lakes", o);
        }
        // warp
        {
            J o = J(O{});
            o.set("amplitudeDeg", J(warp_amplitude_deg));
            o.set("cellDeg", J(warp_cell_deg));
            root.set("warp", o);
        }
        // coast
        {
            J o = J(O{});
            o.set("wiggleDeg", J(boundary_wiggle_deg));
            o.set("polarTaperDeg", J(polar_taper_deg));
            o.set("roughnessM", J(coast_roughness_m));
            o.set("windowM", J(coast_noise_window_m));
            root.set("coast", o);
        }
        // land
        {
            J o = J(O{});
            A elev; elev.push_back(J(land_elevation_min_m)); elev.push_back(J(land_elevation_max_m));
            o.set("elevationM", J(elev));
            o.set("reliefM", J(land_relief_m));
            o.set("roughnessM", J(land_roughness_m));
            A plateau; plateau.push_back(J(land_plateau_m)); plateau.push_back(J(land_plateau_scale_deg));
            o.set("plateau", J(plateau));
            A basin; basin.push_back(J(land_basin_depth_m)); basin.push_back(J(land_basin_scale_deg));
            o.set("basin", J(basin));
            A fault; fault.push_back(J(land_fault_m)); fault.push_back(J(land_fault_scale_deg)); fault.push_back(J(land_fault_sharpness));
            o.set("fault", J(fault));
            A mound; mound.push_back(J(land_mound_m)); mound.push_back(J(land_mound_scale_deg));
            o.set("mound", J(mound));
            o.set("plainFlatness", J(land_plain_flatness));
            root.set("land", o);
        }
        // ocean (second, overwrites first ocean key? Python has duplicate "ocean" keys in dict -> last wins)
        {
            J o = J(O{});
            A depth; depth.push_back(J(ocean_depth_min_m)); depth.push_back(J(ocean_depth_max_m));
            o.set("depthM", J(depth));
            o.set("thermalDepthM", J(ocean_thermal_depth_m));
            o.set("thermalScaleDeg", J(ocean_thermal_scale_deg));
            o.set("roughnessM", J(ocean_roughness_m));
            o.set("hillsM", J(abyssal_hills_m));
            root.set("ocean", o);
        }
        // platesShape
        {
            J o = J(O{});
            A rad; rad.push_back(J(plate_radius_min_deg)); rad.push_back(J(plate_radius_max_deg));
            o.set("radiusDeg", J(rad));
            o.set("radiusWeight", J(plate_radius_weight));
            A gridv; gridv.push_back(J(plate_radius_grid[0])); gridv.push_back(J(plate_radius_grid[1]));
            o.set("grid", J(gridv));
            A cap; cap.push_back(J(north_cap_crust)); cap.push_back(J(south_cap_crust));
            o.set("capCrust", J(cap));
            o.set("capRadiusDeg", J(polar_cap_radius_deg));
            root.set("platesShape", o);
        }
        root.set("noiseM", J(noise_m));
        root.set("landReliefM", J(land_relief_m));
        root.set("landformsEnabled", J(landforms_enabled));
        root.set("pluginDir", J(plugin_dir));

        // terrainFlow
        {
            J o = J(O{});
            o.set("enabled", J(terrain_flow_enabled));
            o.set("classBinding", J(terrain_flow_class_binding));
            o.set("blockHeightM", J(terrain_block_height_m));
            o.set("dragCoeff", J(terrain_drag_coeff));
            o.set("slopeCoeff", J(terrain_slope_coeff));
            o.set("channelCoeff", J(terrain_channel_coeff));
            o.set("stabilityN", J(terrain_stability_n));
            o.set("gwdCoeff", J(terrain_gwd_coeff));
            o.set("blockingCoeff", J(terrain_blocking_coeff));
            o.set("maxDragFraction", J(terrain_gwd_max_drag_fraction));
            root.set("terrainFlow", o);
        }
        // grid
        {
            A g; g.push_back(J(grid[0])); g.push_back(J(grid[1]));
            root.set("grid", J(g));
        }
        root.set("bandStepM", J(band_step_m));
        root.set("bandGeometry", J(band_geometry));
        root.set("bandToleranceDeg", J(band_tolerance_deg));
        root.set("bandGridStep", J(band_grid_step));
        root.set("vectorLatClampDeg", J(vector_lat_clamp_deg));
        root.set("poleCapTexture", J(pole_cap_texture));
        root.set("poleCapOverlapDeg", J(pole_cap_overlap_deg));
        root.set("hillshadeAzimuthDeg", J(hillshade_azimuth_deg));
        root.set("hillshadeZenithDeg", J(hillshade_zenith_deg));
        root.set("hillshadeLevels", J(hillshade_levels));
        root.set("hillshadeVectorGridStep", J(hillshade_vector_grid_step));
        root.set("hillshadeVectorSmoothingCells", J(hillshade_vector_smoothing_cells));

        // crustBaseM
        {
            J o = J(O{});
            o.set("continental", J(base_continental_m));
            o.set("oceanic", J(base_oceanic_m));
            o.set("mixed", J(base_mixed_m));
            o.set("shelf", J(shelf_level_m));
            o.set("transformRidge", J(transform_ridge_m));
            o.set("convergenceScale", J(convergence_scale));
            root.set("crustBaseM", o);
        }
        // fineGrid
        {
            A f; f.push_back(J(fine_grid[0])); f.push_back(J(fine_grid[1]));
            root.set("fineGrid", J(f));
        }
        // noiseCells
        {
            J o = J(O{});
            o.set("broad", J(noise_broad_cells));
            o.set("hills", J(noise_hills_cells));
            o.set("detail", J(noise_detail_cells));
            o.set("warp", J(warp_cells));
            o.set("boundary", J(boundary_noise_cells));
            o.set("wiggle", J(wiggle_cells));
            o.set("coast", J(coast_noise_cells));
            o.set("octaves", J(noise_octaves));
            o.set("gain", J(noise_gain));
            o.set("maxCells", J(max_noise_cells));
            root.set("noiseCells", o);
        }
        // plateLayout
        {
            J o = J(O{});
            o.set("dartGap", J(plate_dart_gap));
            o.set("minGapDivisor", J(plate_min_gap_divisor));
            o.set("capMinPlates", J(cap_min_plates));
            root.set("plateLayout", o);
        }
        // seaLevelFit
        {
            J o = J(O{});
            o.set("bandM", J(sea_level_band_m));
            o.set("flips", J(sea_level_flips));
            o.set("crustBonus", J(crust_target_bonus));
            root.set("seaLevelFit", o);
        }
        // hydro
        {
            J o = J(O{});
            o.set("planetRadiusKm", J(planet_radius_km));
            o.set("minRiverAreaKm2", J(min_river_area_km2));
            o.set("widthCoeff", J(river_width_coeff));
            o.set("depthCoeff", J(river_depth_coeff));
            o.set("maxRiverNodes", J(max_river_nodes));
            o.set("minWidthM", J(river_min_width_m));
            o.set("minDepthM", J(river_min_depth_m));
            o.set("depthExponent", J(river_depth_exponent));
            o.set("maxRivers", J(max_rivers));
            o.set("lakeMinAreaDivisor", J(lake_min_area_divisor));
            o.set("maxLakes", J(max_lakes));
            root.set("hydro", o);
        }
        // vectors
        {
            J o = J(O{});
            o.set("coastSimplifyDeg", J(coast_simplify_deg));
            o.set("riverSimplifyDeg", J(river_simplify_deg));
            o.set("outlineToleranceDeg", J(outline_tolerance_deg));
            root.set("vectors", o);
        }
        // textures
        {
            J o = J(O{});
            A rel; rel.push_back(J(relief_texture[0])); rel.push_back(J(relief_texture[1]));
            o.set("relief", J(rel));
            A plt; plt.push_back(J(plate_texture[0])); plt.push_back(J(plate_texture[1]));
            o.set("plates", J(plt));
            root.set("textures", o);
        }
        // viewer
        root.set("viewer", viewer());

        return root;
    }

};

} // namespace riftfall::sgm::gen
