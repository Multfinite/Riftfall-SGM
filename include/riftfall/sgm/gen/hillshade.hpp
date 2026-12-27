#pragma once

// Hillshade (port of planetgen/hillshade.py).
// [G] std-only C++ port of weather-independent vector/raster-shade math.
// [G] PNG writers NOT ported: write_hillshade_png, pole_hillshade_rgba,
// [G] write_pole_hillshade, write_pole_hillshades, _write_rgba (PNG only).
// [G] _sample from poles.py not needed/ported.
// Deterministic, header-only, inline.

#include "riftfall/sgm/gen/geojson.hpp"
#include "riftfall/sgm/gen/vector.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

struct LightVector {
    double lx = 0.0;
    double ly = 0.0;
    double lz = 1.0;
};

struct HillBand {
    double low = 0.0;
    double high = 0.0;
    std::vector<std::vector<std::vector<LonLat>>> polygons;
};

struct ResampledShade {
    std::vector<std::vector<double>> grid;
    int snx = 0;
    int sny = 0;
    double lat_top = 0.0;
};

struct HillshadeVectorResult {
    worldsim::JsonValue collection;
    std::vector<HillBand> bands;
    std::vector<std::vector<double>> shade;
    double shade_min = 0.0;
    double shade_max = 0.0;
};

struct HillshadeWriteResult {
    std::string file;
    std::size_t bytes = 0;
    int levels = 0;
};

inline constexpr double kHillshadeMoat = -1.0e9;
inline constexpr double MOAT = kHillshadeMoat;

inline double _deg_to_rad(double deg) {
    return deg * (std::numbers::pi / 180.0);
}

// Python-compatible round (banker's rounding) for non-negative values used here.
inline int _py_round_int(double x) {
    const double flo = std::floor(x);
    const double frac = x - flo;
    if (frac < 0.5 - 1e-12) return static_cast<int>(flo);
    if (frac > 0.5 + 1e-12) return static_cast<int>(flo) + 1;
    const int fi = static_cast<int>(flo);
    if ((fi % 2) == 0) return fi;
    return fi + 1;
}

inline LightVector _light_vector(double azimuth_deg, double zenith_deg) {
    const double az = _deg_to_rad(azimuth_deg);
    const double ze = _deg_to_rad(zenith_deg);
    const double horizontal = std::sin(ze);
    LightVector v;
    v.lx = horizontal * std::sin(az);
    v.ly = -horizontal * std::cos(az);
    v.lz = std::cos(ze);
    return v;
}

inline LightVector light_vector(double azimuth_deg, double zenith_deg) {
    return _light_vector(azimuth_deg, zenith_deg);
}

inline LightVector light_vector(const double light3[3]) {
    const double length = std::sqrt(light3[0] * light3[0] + light3[1] * light3[1] + light3[2] * light3[2]);
    if (length > 1e-9) {
        LightVector v;
        v.lx = light3[0] / length;
        v.ly = light3[1] / length;
        v.lz = light3[2] / length;
        return v;
    }
    return LightVector{0.0, 0.0, 1.0};
}

inline LightVector light_vector(const std::array<double, 3>& light3) {
    const double raw[3] = {light3[0], light3[1], light3[2]};
    return light_vector(raw);
}

inline LightVector lightVector(double azimuth_deg, double zenith_deg) {
    return light_vector(azimuth_deg, zenith_deg);
}

inline LightVector lightVector(const std::array<double, 3>& light3) {
    return light_vector(light3);
}

inline std::vector<unsigned char> hillshade(const std::vector<std::vector<double>>& field,
                                            int nx, int ny, int width, int height,
                                            double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                            double planet_radius_km = 9556.5) {
    const LightVector lv = light_vector(azimuth_deg, zenith_deg);
    const double lx = lv.lx;
    const double ly = lv.ly;
    const double lz = lv.lz;
    const double rad_km = std::max(planet_radius_km, 1e-9);
    const int sx = 1;
    const int sy = 1;
    const double dx_m = _deg_to_rad(static_cast<double>(sx) * 360.0 / static_cast<double>(nx)) * rad_km;
    const double dy_m = _deg_to_rad(static_cast<double>(sy) * 180.0 / static_cast<double>(ny)) * rad_km;
    const double scale_x = static_cast<double>(nx) / static_cast<double>(width);
    const double scale_y = static_cast<double>(ny) / static_cast<double>(height);
    std::vector<unsigned char> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), static_cast<unsigned char>(0));
    for (int py = 0; py < height; ++py) {
        const double fy = (static_cast<double>(py) + 0.5) * scale_y;
        int j = static_cast<int>(fy);
        if (j < 0) j = 0;
        else if (j >= ny) j = ny - 1;
        const double cos_lat = std::cos(_deg_to_rad(90.0 - 180.0 * fy / static_cast<double>(ny)));
        const double dx_step = dx_m * std::max(cos_lat, 1e-4);
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const std::vector<double>& row_n = field[static_cast<std::size_t>(std::max(0, j - sy))];
        const std::vector<double>& row_s = field[static_cast<std::size_t>(std::min(ny, j + sy))];
        const std::size_t row_off = static_cast<std::size_t>(py) * static_cast<std::size_t>(width);
        for (int px = 0; px < width; ++px) {
            const double fx = (static_cast<double>(px) + 0.5) * scale_x;
            int i = static_cast<int>(fx);
            if (i < 0) i = 0;
            else if (i >= nx) i = nx - 1;
            const double west = row[static_cast<std::size_t>(((i - sx) % nx + nx) % nx)];
            const double east = row[static_cast<std::size_t>((i + sx) % nx)];
            const double south = row_s[static_cast<std::size_t>(i)];
            const double north = row_n[static_cast<std::size_t>(i)];
            const double dhdx = (east - west) / (2.0 * dx_step);
            const double dhdy = (north - south) / (2.0 * dy_m);
            const double dot = (dhdx * lx + dhdy * ly + lz) / std::hypot(dhdx, dhdy, 1.0);
            const int value = static_cast<int>((0.5 + 0.5 * dot) * 255.0);
            unsigned char v = 0;
            if (value < 0) v = static_cast<unsigned char>(0);
            else if (value > 255) v = static_cast<unsigned char>(255);
            else v = static_cast<unsigned char>(value);
            out[row_off + static_cast<std::size_t>(px)] = v;
        }
    }
    return out;
}

inline std::vector<unsigned char> hillshade(const std::vector<std::vector<double>>& field,
                                            int nx, int ny, int width, int height,
                                            const std::array<double, 3>& light3,
                                            double planet_radius_km = 9556.5) {
    const LightVector lv = light_vector(light3);
    const double lx = lv.lx;
    const double ly = lv.ly;
    const double lz = lv.lz;
    const double rad_km = std::max(planet_radius_km, 1e-9);
    const int sx = 1;
    const int sy = 1;
    const double dx_m = _deg_to_rad(static_cast<double>(sx) * 360.0 / static_cast<double>(nx)) * rad_km;
    const double dy_m = _deg_to_rad(static_cast<double>(sy) * 180.0 / static_cast<double>(ny)) * rad_km;
    const double scale_x = static_cast<double>(nx) / static_cast<double>(width);
    const double scale_y = static_cast<double>(ny) / static_cast<double>(height);
    std::vector<unsigned char> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), static_cast<unsigned char>(0));
    for (int py = 0; py < height; ++py) {
        const double fy = (static_cast<double>(py) + 0.5) * scale_y;
        int j = static_cast<int>(fy);
        if (j < 0) j = 0;
        else if (j >= ny) j = ny - 1;
        const double cos_lat = std::cos(_deg_to_rad(90.0 - 180.0 * fy / static_cast<double>(ny)));
        const double dx_step = dx_m * std::max(cos_lat, 1e-4);
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const std::vector<double>& row_n = field[static_cast<std::size_t>(std::max(0, j - sy))];
        const std::vector<double>& row_s = field[static_cast<std::size_t>(std::min(ny, j + sy))];
        const std::size_t row_off = static_cast<std::size_t>(py) * static_cast<std::size_t>(width);
        for (int px = 0; px < width; ++px) {
            const double fx = (static_cast<double>(px) + 0.5) * scale_x;
            int i = static_cast<int>(fx);
            if (i < 0) i = 0;
            else if (i >= nx) i = nx - 1;
            const double west = row[static_cast<std::size_t>(((i - sx) % nx + nx) % nx)];
            const double east = row[static_cast<std::size_t>((i + sx) % nx)];
            const double south = row_s[static_cast<std::size_t>(i)];
            const double north = row_n[static_cast<std::size_t>(i)];
            const double dhdx = (east - west) / (2.0 * dx_step);
            const double dhdy = (north - south) / (2.0 * dy_m);
            const double dot = (dhdx * lx + dhdy * ly + lz) / std::hypot(dhdx, dhdy, 1.0);
            const int value = static_cast<int>((0.5 + 0.5 * dot) * 255.0);
            unsigned char v = 0;
            if (value < 0) v = static_cast<unsigned char>(0);
            else if (value > 255) v = static_cast<unsigned char>(255);
            else v = static_cast<unsigned char>(value);
            out[row_off + static_cast<std::size_t>(px)] = v;
        }
    }
    return out;
}

inline std::vector<std::vector<double>> shade_grid(const std::vector<std::vector<double>>& field,
                                                   int nx, int ny,
                                                   double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                                   double planet_radius_km = 9556.5) {
    const LightVector lv = light_vector(azimuth_deg, zenith_deg);
    const double lx = lv.lx;
    const double ly = lv.ly;
    const double lz = lv.lz;
    const double rad_km = std::max(planet_radius_km, 1e-9);
    const double dx_m = _deg_to_rad(360.0 / static_cast<double>(nx)) * rad_km;
    const double dy_m = _deg_to_rad(180.0 / static_cast<double>(ny)) * rad_km;
    std::vector<std::vector<double>> out;
    out.reserve(static_cast<std::size_t>(ny) + 1);
    for (int j = 0; j <= ny; ++j) {
        const double cos_lat = std::max(std::cos(_deg_to_rad(90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny))), 1e-4);
        const double dx_step = dx_m * cos_lat;
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const std::vector<double>& row_n = field[static_cast<std::size_t>(std::max(0, j - 1))];
        const std::vector<double>& row_s = field[static_cast<std::size_t>(std::min(ny, j + 1))];
        std::vector<double> values(static_cast<std::size_t>(nx) + 1, 0.0);
        for (int i = 0; i < nx; ++i) {
            const double east = row[static_cast<std::size_t>((i + 1) % nx)];
            const double west = row[static_cast<std::size_t>(((i - 1) % nx + nx) % nx)];
            const double dhdx = (east - west) / (2.0 * dx_step);
            const double dhdy = (row_n[static_cast<std::size_t>(i)] - row_s[static_cast<std::size_t>(i)]) / (2.0 * dy_m);
            const double dot = (dhdx * lx + dhdy * ly + lz) / std::hypot(dhdx, dhdy, 1.0);
            double v = 0.5 + 0.5 * dot;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            values[static_cast<std::size_t>(i)] = v;
        }
        values[static_cast<std::size_t>(nx)] = values[0];
        out.push_back(std::move(values));
    }
    return out;
}

inline std::vector<std::vector<double>> shade_grid(const std::vector<std::vector<double>>& field,
                                                   int nx, int ny,
                                                   const std::array<double, 3>& light3,
                                                   double planet_radius_km = 9556.5) {
    const LightVector lv = light_vector(light3);
    const double lx = lv.lx;
    const double ly = lv.ly;
    const double lz = lv.lz;
    const double rad_km = std::max(planet_radius_km, 1e-9);
    const double dx_m = _deg_to_rad(360.0 / static_cast<double>(nx)) * rad_km;
    const double dy_m = _deg_to_rad(180.0 / static_cast<double>(ny)) * rad_km;
    std::vector<std::vector<double>> out;
    out.reserve(static_cast<std::size_t>(ny) + 1);
    for (int j = 0; j <= ny; ++j) {
        const double cos_lat = std::max(std::cos(_deg_to_rad(90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny))), 1e-4);
        const double dx_step = dx_m * cos_lat;
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const std::vector<double>& row_n = field[static_cast<std::size_t>(std::max(0, j - 1))];
        const std::vector<double>& row_s = field[static_cast<std::size_t>(std::min(ny, j + 1))];
        std::vector<double> values(static_cast<std::size_t>(nx) + 1, 0.0);
        for (int i = 0; i < nx; ++i) {
            const double east = row[static_cast<std::size_t>((i + 1) % nx)];
            const double west = row[static_cast<std::size_t>(((i - 1) % nx + nx) % nx)];
            const double dhdx = (east - west) / (2.0 * dx_step);
            const double dhdy = (row_n[static_cast<std::size_t>(i)] - row_s[static_cast<std::size_t>(i)]) / (2.0 * dy_m);
            const double dot = (dhdx * lx + dhdy * ly + lz) / std::hypot(dhdx, dhdy, 1.0);
            double v = 0.5 + 0.5 * dot;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            values[static_cast<std::size_t>(i)] = v;
        }
        values[static_cast<std::size_t>(nx)] = values[0];
        out.push_back(std::move(values));
    }
    return out;
}

inline std::vector<std::vector<double>> smooth_shade(const std::vector<std::vector<double>>& grid,
                                                     int nx, int ny, int radius) {
    if (radius <= 0) {
        return grid;
    }
    int r = std::min(radius, std::max(0, nx / 2 - 1));
    if (r <= 0) {
        return grid;
    }
    const int span = 2 * r + 1;

    std::vector<std::vector<double>> horizontal;
    horizontal.reserve(static_cast<std::size_t>(ny) + 1);
    const int width = 3 * nx;
    for (int j = 0; j <= ny; ++j) {
        const std::vector<double>& row = grid[static_cast<std::size_t>(j)];
        std::vector<double> extended;
        extended.reserve(static_cast<std::size_t>(width));
        for (int rep = 0; rep < 3; ++rep) {
            for (int i = 0; i < nx; ++i) {
                extended.push_back(row[static_cast<std::size_t>(i)]);
            }
        }
        std::vector<double> prefix(static_cast<std::size_t>(width) + 1, 0.0);
        for (int k = 0; k < width; ++k) {
            prefix[static_cast<std::size_t>(k + 1)] = prefix[static_cast<std::size_t>(k)] + extended[static_cast<std::size_t>(k)];
        }
        std::vector<double> values(static_cast<std::size_t>(nx) + 1, 0.0);
        for (int i = 0; i < nx; ++i) {
            const int start = i + nx - r;
            values[static_cast<std::size_t>(i)] = (prefix[static_cast<std::size_t>(start + span)] - prefix[static_cast<std::size_t>(start)]) / static_cast<double>(span);
        }
        values[static_cast<std::size_t>(nx)] = values[0];
        horizontal.push_back(std::move(values));
    }

    std::vector<std::vector<double>> vertical(static_cast<std::size_t>(ny) + 1,
                                              std::vector<double>(static_cast<std::size_t>(nx) + 1, 0.0));
    for (int i = 0; i <= nx; ++i) {
        std::vector<double> column(static_cast<std::size_t>(ny) + 1, 0.0);
        for (int j = 0; j <= ny; ++j) {
            column[static_cast<std::size_t>(j)] = horizontal[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
        }
        for (int j = 0; j <= ny; ++j) {
            const int low = std::max(0, j - r);
            const int high = std::min(ny, j + r);
            double total = 0.0;
            for (int k = low; k <= high; ++k) {
                total += column[static_cast<std::size_t>(k)];
            }
            vertical[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = total / static_cast<double>(high - low + 1);
        }
    }
    return vertical;
}

inline std::vector<std::vector<double>> smoothShade(const std::vector<std::vector<double>>& grid,
                                                    int nx, int ny, int radius) {
    return smooth_shade(grid, nx, ny, radius);
}

inline std::vector<double> shade_levels(int count) {
    if (count < 2) {
        throw std::invalid_argument("Levels of shade need at least 2");
    }
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(count) + 1);
    for (int index = 0; index < count + 1; ++index) {
        out.push_back(static_cast<double>(index) / static_cast<double>(count));
    }
    return out;
}

inline std::vector<double> shadeLevels(int count) { return shade_levels(count); }

inline std::string shade_color(double value) {
    double v = value;
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    const int level = _py_round_int(v * 255.0);
    const int clamped = std::max(0, std::min(255, level));
    static const char* hex = "0123456789abcdef";
    std::string s;
    s.push_back('#');
    s.push_back(hex[(clamped >> 4) & 0xF]);
    s.push_back(hex[clamped & 0xF]);
    s.push_back(hex[(clamped >> 4) & 0xF]);
    s.push_back(hex[clamped & 0xF]);
    s.push_back(hex[(clamped >> 4) & 0xF]);
    s.push_back(hex[clamped & 0xF]);
    return s;
}

inline std::string shadeColor(double value) { return shade_color(value); }

inline ResampledShade resample_shade(const std::vector<std::vector<double>>& shade,
                                     int nx, int ny,
                                     double lat_limit_deg = 85.0,
                                     int step = 3) {
    int drop = _py_round_int((90.0 - lat_limit_deg) / 180.0 * static_cast<double>(ny));
    if (drop < 0) drop = 0;
    if (drop > ny / 2) drop = ny / 2;
    const double lat_top = 90.0 - static_cast<double>(drop) * 180.0 / static_cast<double>(ny);
    const int inner = ny - 2 * drop;
    const int st = std::max(1, step);
    const int sny = std::max(1, _py_round_int(static_cast<double>(inner) / static_cast<double>(st)));
    const int snx = std::max(1, _py_round_int(static_cast<double>(nx) / static_cast<double>(st)));

    std::vector<std::vector<double>> grid;
    grid.reserve(static_cast<std::size_t>(sny) + 1);
    for (int j = 0; j <= sny; ++j) {
        const double fy = static_cast<double>(drop) + static_cast<double>(inner) * static_cast<double>(j) / static_cast<double>(sny);
        int j0 = static_cast<int>(std::floor(fy));
        if (j0 < 0) j0 = 0;
        if (j0 > ny - 1) j0 = ny - 1;
        const double ty = fy - static_cast<double>(j0);
        const int j1 = std::min(ny, j0 + 1);
        std::vector<double> row;
        row.reserve(static_cast<std::size_t>(snx) + 1);
        for (int i = 0; i <= snx; ++i) {
            const double fx = static_cast<double>(nx) * static_cast<double>(i) / static_cast<double>(snx);
            const int i0 = static_cast<int>(std::floor(fx)) % nx;
            const double tx = fx - std::floor(fx);
            const int i1 = (i0 + 1) % nx;
            const double top = shade[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0)] * (1.0 - tx)
                             + shade[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i1)] * tx;
            const double bottom = shade[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i0)] * (1.0 - tx)
                                + shade[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i1)] * tx;
            row.push_back(top * (1.0 - ty) + bottom * ty);
        }
        row[static_cast<std::size_t>(snx)] = row[0];
        grid.push_back(std::move(row));
    }
    ResampledShade rs;
    rs.grid = std::move(grid);
    rs.snx = snx;
    rs.sny = sny;
    rs.lat_top = lat_top;
    return rs;
}

inline ResampledShade resampleShade(const std::vector<std::vector<double>>& shade,
                                    int nx, int ny,
                                    double lat_limit_deg = 85.0,
                                    int step = 3) {
    return resample_shade(shade, nx, ny, lat_limit_deg, step);
}

inline std::vector<std::vector<double>> _with_moat(const std::vector<std::vector<double>>& source,
                                                   int nx, int /*ny*/) {
    std::vector<std::vector<double>> out;
    out.reserve(source.size() + 2);
    out.push_back(std::vector<double>(static_cast<std::size_t>(nx) + 3, MOAT));
    for (const auto& values : source) {
        std::vector<double> row;
        row.reserve(static_cast<std::size_t>(nx) + 3);
        row.push_back(MOAT);
        row.insert(row.end(), values.begin(), values.end());
        row.push_back(MOAT);
        out.push_back(std::move(row));
    }
    out.push_back(std::vector<double>(static_cast<std::size_t>(nx) + 3, MOAT));
    return out;
}

inline std::vector<std::vector<double>> withMoat(const std::vector<std::vector<double>>& source,
                                                 int nx, int ny) {
    return _with_moat(source, nx, ny);
}

inline std::vector<HillBand> _bands(const std::vector<std::vector<double>>& grid,
                                    int nx, int ny, double lat_top,
                                    const std::vector<double>& thresholds,
                                    double tolerance_deg) {
    const std::vector<std::vector<double>> coarse = _with_moat(grid, nx, ny);
    const std::map<double, std::vector<Segment>> segments = segments_for_levels(coarse, nx + 2, ny + 2, thresholds);
    const double step_x = 360.0 / static_cast<double>(nx);
    const double step_y = (lat_top * 2.0) / static_cast<double>(ny);
    std::vector<HillBand> bands;
    if (thresholds.size() < 2) return bands;
    bands.reserve(thresholds.size() - 1);
    for (std::size_t index = 0; index + 1 < thresholds.size(); ++index) {
        const double low = thresholds[index];
        const double high = thresholds[index + 1];
        std::vector<std::vector<std::vector<LonLat>>> polygons;
        auto it = segments.find(low);
        if (it != segments.end()) {
            polygons = level_polygons(
                coarse, nx + 2, ny + 2, low,
                /*width=*/step_x * static_cast<double>(nx + 2),
                /*height=*/step_y * static_cast<double>(ny + 2),
                /*tolerance_deg=*/tolerance_deg,
                /*segments_in=*/&it->second,
                /*y_offset=*/1.0,
                /*lat_top=*/lat_top,
                /*x_offset=*/1.0,
                /*max_segment_deg=*/10.0);
        } else {
            polygons = level_polygons(
                coarse, nx + 2, ny + 2, low,
                /*width=*/step_x * static_cast<double>(nx + 2),
                /*height=*/step_y * static_cast<double>(ny + 2),
                /*tolerance_deg=*/tolerance_deg,
                /*segments_in=*/nullptr,
                /*y_offset=*/1.0,
                /*lat_top=*/lat_top,
                /*x_offset=*/1.0,
                /*max_segment_deg=*/10.0);
        }
        if (polygons.empty() && index == 0) {
            std::vector<LonLat> base;
            base.push_back(LonLat{-180.0, -lat_top});
            base.push_back(LonLat{180.0, -lat_top});
            base.push_back(LonLat{180.0, lat_top});
            base.push_back(LonLat{-180.0, lat_top});
            base.push_back(LonLat{-180.0, -lat_top});
            std::vector<std::vector<LonLat>> poly;
            poly.push_back(densify_ring(base));
            polygons.push_back(std::move(poly));
        }
        HillBand hb;
        hb.low = low;
        hb.high = high;
        hb.polygons = std::move(polygons);
        bands.push_back(std::move(hb));
    }
    return bands;
}

inline std::vector<HillBand> hillshadeBands(const std::vector<std::vector<double>>& grid,
                                            int nx, int ny, double lat_top,
                                            const std::vector<double>& thresholds,
                                            double tolerance_deg) {
    return _bands(grid, nx, ny, lat_top, thresholds, tolerance_deg);
}

inline HillshadeVectorResult build_hillshade_vector(const std::vector<std::vector<double>>& field,
                                                    int nx, int ny,
                                                    int levels = 12,
                                                    double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                                    double planet_radius_km = 9556.5,
                                                    double lat_limit_deg = 85.0,
                                                    int grid_step = 3,
                                                    int smoothing_cells = 1,
                                                    double tolerance_deg = 0.08,
                                                    const std::vector<std::vector<double>>* shade_in = nullptr) {
    std::vector<std::vector<double>> shade;
    if (shade_in == nullptr) {
        shade = shade_grid(field, nx, ny, azimuth_deg, zenith_deg, planet_radius_km);
        shade = smooth_shade(shade, nx, ny, smoothing_cells);
    } else {
        shade = *shade_in;
    }
    const std::vector<double> thresholds = shade_levels(levels);
    const ResampledShade rs = resample_shade(shade, nx, ny, lat_limit_deg, grid_step);
    std::vector<HillBand> bands = _bands(rs.grid, rs.snx, rs.sny, rs.lat_top, thresholds, tolerance_deg);
    std::vector<std::string> colors;
    colors.reserve(bands.size());
    for (const auto& b : bands) {
        colors.push_back(shade_color((b.low + b.high) * 0.5));
    }
    worldsim::JsonValue collection = hillshade_collection(bands, colors);
    double shade_min = shade[0][0];
    double shade_max = shade[0][0];
    for (const auto& row : shade) {
        for (double v : row) {
            if (v < shade_min) shade_min = v;
            if (v > shade_max) shade_max = v;
        }
    }
    HillshadeVectorResult res;
    res.collection = std::move(collection);
    res.bands = std::move(bands);
    res.shade = std::move(shade);
    res.shade_min = shade_min;
    res.shade_max = shade_max;
    return res;
}

inline HillshadeVectorResult build_hillshade_vector(const std::vector<std::vector<double>>& field,
                                                    int nx, int ny,
                                                    int levels,
                                                    const std::array<double, 3>& light3,
                                                    double planet_radius_km = 9556.5,
                                                    double lat_limit_deg = 85.0,
                                                    int grid_step = 3,
                                                    int smoothing_cells = 1,
                                                    double tolerance_deg = 0.08,
                                                    const std::vector<std::vector<double>>* shade_in = nullptr) {
    std::vector<std::vector<double>> shade;
    if (shade_in == nullptr) {
        shade = shade_grid(field, nx, ny, light3, planet_radius_km);
        shade = smooth_shade(shade, nx, ny, smoothing_cells);
    } else {
        shade = *shade_in;
    }
    const std::vector<double> thresholds = shade_levels(levels);
    const ResampledShade rs = resample_shade(shade, nx, ny, lat_limit_deg, grid_step);
    std::vector<HillBand> bands = _bands(rs.grid, rs.snx, rs.sny, rs.lat_top, thresholds, tolerance_deg);
    std::vector<std::string> colors;
    colors.reserve(bands.size());
    for (const auto& b : bands) {
        colors.push_back(shade_color((b.low + b.high) * 0.5));
    }
    worldsim::JsonValue collection = hillshade_collection(bands, colors);
    double shade_min = shade[0][0];
    double shade_max = shade[0][0];
    for (const auto& row : shade) {
        for (double v : row) {
            if (v < shade_min) shade_min = v;
            if (v > shade_max) shade_max = v;
        }
    }
    HillshadeVectorResult res;
    res.collection = std::move(collection);
    res.bands = std::move(bands);
    res.shade = std::move(shade);
    res.shade_min = shade_min;
    res.shade_max = shade_max;
    return res;
}

inline HillshadeVectorResult buildHillshadeVector(const std::vector<std::vector<double>>& field,
                                                  int nx, int ny,
                                                  int levels = 12,
                                                  double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                                  double planet_radius_km = 9556.5,
                                                  double lat_limit_deg = 85.0,
                                                  int grid_step = 3,
                                                  int smoothing_cells = 1,
                                                  double tolerance_deg = 0.08,
                                                  const std::vector<std::vector<double>>* shade_in = nullptr) {
    return build_hillshade_vector(field, nx, ny, levels, azimuth_deg, zenith_deg, planet_radius_km,
                                  lat_limit_deg, grid_step, smoothing_cells, tolerance_deg, shade_in);
}

inline HillshadeWriteResult write_hillshade_vector(const std::string& path,
                                                   const std::vector<std::vector<double>>& field,
                                                   int nx, int ny,
                                                   int levels = 12,
                                                   double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                                   double planet_radius_km = 9556.5,
                                                   double lat_limit_deg = 85.0,
                                                   int grid_step = 3,
                                                   int smoothing_cells = 1,
                                                   double tolerance_deg = 0.08,
                                                   const std::vector<std::vector<double>>* shade_in = nullptr) {
    const HillshadeVectorResult built = build_hillshade_vector(field, nx, ny, levels, azimuth_deg, zenith_deg,
                                                               planet_radius_km, lat_limit_deg, grid_step,
                                                               smoothing_cells, tolerance_deg, shade_in);
    (void)write_collection(path, built.collection);
    std::size_t bytes = 0;
    try {
        bytes = static_cast<std::size_t>(std::filesystem::file_size(path));
    } catch (...) {
        bytes = dump_geojson(built.collection).size();
    }
    HillshadeWriteResult wr;
    wr.file = path;
    wr.bytes = bytes;
    wr.levels = levels;
    return wr;
}

inline HillshadeWriteResult writeHillshadeVector(const std::string& path,
                                                 const std::vector<std::vector<double>>& field,
                                                 int nx, int ny,
                                                 int levels = 12,
                                                 double azimuth_deg = 315.0, double zenith_deg = 45.0,
                                                 double planet_radius_km = 9556.5,
                                                 double lat_limit_deg = 85.0,
                                                 int grid_step = 3,
                                                 int smoothing_cells = 1,
                                                 double tolerance_deg = 0.08,
                                                 const std::vector<std::vector<double>>* shade_in = nullptr) {
    return write_hillshade_vector(path, field, nx, ny, levels, azimuth_deg, zenith_deg, planet_radius_km,
                                  lat_limit_deg, grid_step, smoothing_cells, tolerance_deg, shade_in);
}

} // namespace riftfall::sgm::gen
