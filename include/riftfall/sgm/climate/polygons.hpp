#pragma once

// climate/polygons.hpp
// PORT of planetgen/climate/polygons.py (helpers; writers are separate).
// Header-only, std-only.
//
// Ported 1:1 (pure helpers):
//   _color(index, total)                  -> _color / colorHex
//   _band_color(t)                        -> _band_color / bandColor
//   _precip_band_step(precip, land_mask)  -> _precip_band_step / precipBandStep
//   _sample_points / node_grid            -> _sample_points / node_grid
//   _feature(polygons, props)             -> _feature / featureJson
//   _antimeridian_safe_pieces(piece)      -> _antimeridian_safe_pieces
//                                            (delegates to vector_regions::antimeridianSafePieces)
//   categorical_collection / banded_collection -> same names (simplified, see [G])
//
// [G] Simplifications (documented deviations from the Python reference):
//   1. No C++ isobands.build_bands exists. categorical_collection and
//      banded_collection therefore emit one lon/lat cell quad per matching
//      raster cell (MultiPolygon of cell pieces) instead of marching-squares
//      contour polygons. The output schema (FeatureCollection / MultiPolygon /
//      properties code,label,color,level and level,high,label,color,unit) and
//      the band/value selection rules are kept; tolerance_deg and
//      lat_limit_deg are accepted for signature parity but do not smooth.
//   2. Python round() is round-half-even; C++ std::nearbyint (default
//      FE_TONEAREST) is used. _feature rounds/clamps coordinates with
//      nearbyint(v * 1e4) / 1e4.
//   3. `:g` label formatting uses snprintf("%.*g", 6) with the exponent
//      normalized to Python's e+NN form (formatGeneral).
//   4. LEGACY WRITERS ARE NOT PORTED HERE: write_climate_polygons(_mesh),
//      mesh_regions_collection, mesh region builders and the climate points
//      table (planet.climate-points/1) belong to the writer workstream.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::climate {

using vector_regions::LonLat;
using vector_regions::PolygonPiece;
using vector_regions::Ring;

// Palette from climate/polygons.py (kept for parity; _color is used for
// categorical collections, this list is not indexed by the helpers below).
inline constexpr std::array<const char*, 10> PALETTE = {
    "#2b6cb0", "#2f855a", "#b7791f", "#c53030", "#6b46c1",
    "#319795", "#975a16", "#4a5568", "#dd6b20", "#38a169",
};

// ---------------------------------------------------------------------------
// Formatting / rounding helpers ([G] shared with vector_export).
// ---------------------------------------------------------------------------

// Python round(x) -> int (half-even via nearbyint in the default mode).
inline int pyRoundInt(double x) {
    return static_cast<int>(std::nearbyint(x));
}

// Round to `decimals` decimal places with half-even rounding.
inline double roundDecimals(double x, int decimals) {
    if (!std::isfinite(x)) return x;
    double scale = 1.0;
    for (int i = 0; i < decimals; ++i) scale *= 10.0;
    return std::nearbyint(x * scale) / scale;
}

// Python f"{v:g}" (default precision 6). Exponent normalized to e+NN.
inline std::string formatGeneral(double v, int precision = 6) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0.0 ? "-inf" : "inf";
    if (v == 0.0) return std::signbit(v) ? "-0" : "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*g", precision, v);
    std::string s(buf);
    std::size_t epos = s.find('e');
    if (epos == std::string::npos) epos = s.find('E');
    if (epos != std::string::npos) {
        const std::string mant = s.substr(0, epos);
        char sign = '+';
        if (epos + 1 < s.size()) sign = s[epos + 1];
        std::string digits = (epos + 2 <= s.size()) ? s.substr(epos + 2) : std::string();
        while (digits.size() > 2 && digits[0] == '0') digits.erase(digits.begin());
        while (digits.size() < 2) digits.insert(digits.begin(), '0');
        s = mant + "e" + sign + digits;
    }
    return s;
}

// ---------------------------------------------------------------------------
// Colors (exact port of _color / _band_color).
// ---------------------------------------------------------------------------

namespace detail_poly {

// colorsys._v (hue in [0, 1)).
inline double hlsV(double m1, double m2, double hue) {
    hue = std::fmod(hue, 1.0);
    if (hue < 0.0) hue += 1.0;
    if (hue < 1.0 / 6.0) return m1 + (m2 - m1) * hue * 6.0;
    if (hue < 0.5) return m2;
    if (hue < 2.0 / 3.0) return m1 + (m2 - m1) * (2.0 / 3.0 - hue) * 6.0;
    return m1;
}

// colorsys.hls_to_rgb(h, l, s).
inline void hlsToRgb(double h, double l, double s, double& r, double& g, double& b) {
    if (s == 0.0) {
        r = l;
        g = l;
        b = l;
        return;
    }
    const double m2 = (l <= 0.5) ? l * (1.0 + s) : l + s - l * s;
    const double m1 = 2.0 * l - m2;
    r = hlsV(m1, m2, h + 1.0 / 3.0);
    g = hlsV(m1, m2, h);
    b = hlsV(m1, m2, h - 1.0 / 3.0);
}

inline std::string hexFromRgb(double r, double g, double b) {
    int ri = pyRoundInt(r * 255.0);
    int gi = pyRoundInt(g * 255.0);
    int bi = pyRoundInt(b * 255.0);
    if (ri < 0) ri = 0;
    if (ri > 255) ri = 255;
    if (gi < 0) gi = 0;
    if (gi > 255) gi = 255;
    if (bi < 0) bi = 0;
    if (bi > 255) bi = 255;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", static_cast<unsigned>(ri),
                  static_cast<unsigned>(gi), static_cast<unsigned>(bi));
    return std::string(buf);
}

inline PolygonPiece cellQuad(int j, int i, int ny, int nx) {
    const double lon_w = -180.0 + 360.0 * static_cast<double>(i) / static_cast<double>(nx);
    const double lon_e = -180.0 + 360.0 * static_cast<double>(i + 1) / static_cast<double>(nx);
    const double lat_n = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
    const double lat_s = 90.0 - 180.0 * static_cast<double>(j + 1) / static_cast<double>(ny);
    Ring ring;
    ring.reserve(5);
    ring.push_back(LonLat{lon_w, lat_s});
    ring.push_back(LonLat{lon_e, lat_s});
    ring.push_back(LonLat{lon_e, lat_n});
    ring.push_back(LonLat{lon_w, lat_n});
    ring.push_back(LonLat{lon_w, lat_s});
    return PolygonPiece{std::move(ring)};
}

inline worldsim::JsonValue emptyCollection() {
    worldsim::JsonValue fc(worldsim::JsonObject{});
    fc.set("type", "FeatureCollection");
    fc.set("features", worldsim::JsonArray{});
    return fc;
}

} // namespace detail_poly

// Hue wheel color "#rrggbb" (port of polygons._color).
inline std::string colorHex(int index, int total) {
    double hue = std::fmod(static_cast<double>(index) / static_cast<double>(std::max(1, total)), 1.0);
    if (hue < 0.0) hue += 1.0;
    double r = 0.0, g = 0.0, b = 0.0;
    detail_poly::hlsToRgb(hue, 0.5, 0.6, r, g, b);
    return detail_poly::hexFromRgb(r, g, b);
}

inline std::string _color(int index, int total) { return colorHex(index, total); }

// Continuous blue -> green -> yellow -> red gradient (port of _band_color).
inline std::string bandColor(double t) {
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    static constexpr double stops[4][3] = {
        {43.0, 108.0, 176.0},
        {49.0, 151.0, 107.0},
        {214.0, 197.0, 72.0},
        {197.0, 48.0, 48.0},
    };
    const double x = t * 3.0;
    int i = static_cast<int>(x);
    if (i > 2) i = 2;
    if (i < 0) i = 0;
    const double f = x - static_cast<double>(i);
    const double* a = stops[i];
    const double* b = stops[i + 1];
    const double r = a[0] + (b[0] - a[0]) * f;
    const double g = a[1] + (b[1] - a[1]) * f;
    const double bl = a[2] + (b[2] - a[2]) * f;
    int ri = pyRoundInt(r);
    int gi = pyRoundInt(g);
    int bi = pyRoundInt(bl);
    if (ri < 0) ri = 0;
    if (ri > 255) ri = 255;
    if (gi < 0) gi = 0;
    if (gi > 255) gi = 255;
    if (bi < 0) bi = 0;
    if (bi > 255) bi = 255;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", static_cast<unsigned>(ri),
                  static_cast<unsigned>(gi), static_cast<unsigned>(bi));
    return std::string(buf);
}

inline std::string _band_color(double t) { return bandColor(t); }

// ---------------------------------------------------------------------------
// Precipitation band step (port of _precip_band_step).
// ---------------------------------------------------------------------------

struct PrecipBandStep {
    double lo = 0.0;
    double hi = 0.0;
    double step = 0.0;
    double vmin = 0.0;
    double vmax = 0.0;
};

// land_mask: optional pointer; if non-null and contains at least one true,
// only land values participate in vmin/vmax (empty land falls back to all
// values, as in Python). Values are assumed finite (Python propagates NaN).
inline PrecipBandStep precipBandStep(const std::vector<double>& precip,
                                     const std::vector<bool>* land_mask = nullptr) {
    PrecipBandStep out;
    bool use_land = false;
    if (land_mask != nullptr) {
        if (land_mask->size() != precip.size())
            throw std::invalid_argument("_precip_band_step: land_mask size mismatch");
        for (bool b : *land_mask) {
            if (b) {
                use_land = true;
                break;
            }
        }
    }
    double vmin = 0.0;
    double vmax = 0.0;
    bool any = false;
    for (std::size_t i = 0; i < precip.size(); ++i) {
        if (use_land && !(*land_mask)[i]) continue;
        const double v = precip[i];
        if (!any) {
            vmin = v;
            vmax = v;
            any = true;
        } else {
            if (v < vmin) vmin = v;
            if (v > vmax) vmax = v;
        }
    }
    if (!any) return out;
    const double span = vmax - vmin;
    double step = std::max(50.0, std::nearbyint(span / 8.0 / 50.0) * 50.0);
    if (vmax > vmin && vmax - vmin < step) {
        step = std::max(1e-6, (vmax - vmin) / 4.0);
    }
    const double lo = std::floor(vmin / step) * step;
    const double hi = std::ceil(vmax / step) * step;
    out.lo = lo;
    out.hi = hi;
    out.step = step;
    out.vmin = vmin;
    out.vmax = vmax;
    return out;
}

inline PrecipBandStep _precip_band_step(const std::vector<double>& precip,
                                        const std::vector<bool>* land_mask = nullptr) {
    return precipBandStep(precip, land_mask);
}

// ---------------------------------------------------------------------------
// Node lattice sampling (port of _sample_points / node_grid).
// ---------------------------------------------------------------------------

// Bilinear sample of a regular lat/lon field (ny rows north->south, nx cols)
// at given latitudes/longitudes (degrees). Longitude wraps modulo nx.
inline std::vector<std::vector<double>> _sample_points(
    const std::vector<std::vector<double>>& field2d,
    const std::vector<double>& lat_pts,
    const std::vector<double>& lon_pts) {
    const int ny = static_cast<int>(field2d.size());
    if (ny <= 0) throw std::invalid_argument("_sample_points: empty field");
    const int nx = static_cast<int>(field2d[0].size());
    if (nx <= 0) throw std::invalid_argument("_sample_points: empty field row");
    for (const auto& row : field2d) {
        if (static_cast<int>(row.size()) != nx)
            throw std::invalid_argument("_sample_points: ragged field");
    }
    std::vector<std::vector<double>> out(lat_pts.size(), std::vector<double>(lon_pts.size(), 0.0));
    for (std::size_t li = 0; li < lat_pts.size(); ++li) {
        double fy = (90.0 - lat_pts[li]) / 180.0 * static_cast<double>(ny) - 0.5;
        if (fy < 0.0) fy = 0.0;
        if (fy > static_cast<double>(ny - 1)) fy = static_cast<double>(ny - 1);
        const int j0 = static_cast<int>(std::floor(fy));
        const double aj = fy - static_cast<double>(j0);
        const int j1 = std::min(j0 + 1, ny - 1);
        for (std::size_t oi = 0; oi < lon_pts.size(); ++oi) {
            double raw = (lon_pts[oi] + 180.0) / 360.0 * static_cast<double>(nx) - 0.5;
            double fx = std::fmod(raw, static_cast<double>(nx));
            if (fx < 0.0) fx += static_cast<double>(nx);
            int i0 = static_cast<int>(std::floor(fx));
            if (i0 >= nx) i0 = nx - 1;
            if (i0 < 0) i0 = 0;
            const double ai = fx - static_cast<double>(i0);
            const int i1 = (i0 + 1) % nx;
            const double f00 = field2d[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0)];
            const double f10 = field2d[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i0)];
            const double f01 = field2d[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i1)];
            const double f11 = field2d[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i1)];
            out[li][oi] = (1.0 - aj) * (1.0 - ai) * f00 + aj * (1.0 - ai) * f10 +
                          (1.0 - aj) * ai * f01 + aj * ai * f11;
        }
    }
    return out;
}

// (ny+1) x (nx+1) node lattice: rows lat = 90 - 180*j/ny (j=0..ny),
// cols lon = -180 + 360*i/nx (i=0..nx).
inline std::vector<std::vector<double>> nodeGrid(const std::vector<std::vector<double>>& field2d) {
    const int ny = static_cast<int>(field2d.size());
    if (ny <= 0) throw std::invalid_argument("node_grid: empty field");
    const int nx = static_cast<int>(field2d[0].size());
    if (nx <= 0) throw std::invalid_argument("node_grid: empty field row");
    std::vector<double> lats(static_cast<std::size_t>(ny) + 1);
    std::vector<double> lons(static_cast<std::size_t>(nx) + 1);
    for (int j = 0; j <= ny; ++j)
        lats[static_cast<std::size_t>(j)] = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
    for (int i = 0; i <= nx; ++i)
        lons[static_cast<std::size_t>(i)] = -180.0 + 360.0 * static_cast<double>(i) / static_cast<double>(nx);
    return _sample_points(field2d, lats, lons);
}

inline std::vector<std::vector<double>> node_grid(const std::vector<std::vector<double>>& field2d) {
    return nodeGrid(field2d);
}

// ---------------------------------------------------------------------------
// GeoJSON feature + antimeridian helpers.
// ---------------------------------------------------------------------------

namespace detail_poly {

inline double roundCoord(double v) {
    return std::nearbyint(v * 1e4) / 1e4;
}

inline worldsim::JsonValue lonLatJson(double lon, double lat) {
    worldsim::JsonArray pt;
    pt.push_back(lon);
    pt.push_back(lat);
    return worldsim::JsonValue(std::move(pt));
}

} // namespace detail_poly

// Port of _feature(polygons, props): MultiPolygon geometry with lon clamped
// to [-180, 180] / lat to [-90, 90] and rounded to 4 decimals; properties are
// copied verbatim. Key order: type, geometry{type, coordinates}, properties.
inline worldsim::JsonValue featureJson(const std::vector<PolygonPiece>& polygons,
                                       const worldsim::JsonValue& props) {
    worldsim::JsonArray coords;
    for (const PolygonPiece& polygon : polygons) {
        worldsim::JsonArray rings;
        for (const Ring& ring : polygon) {
            worldsim::JsonArray pts;
            for (const LonLat& p : ring) {
                const double lon = std::max(-180.0, std::min(180.0, p.lon));
                const double lat = std::max(-90.0, std::min(90.0, p.lat));
                pts.push_back(detail_poly::lonLatJson(detail_poly::roundCoord(lon),
                                                      detail_poly::roundCoord(lat)));
            }
            rings.push_back(worldsim::JsonValue(std::move(pts)));
        }
        coords.push_back(worldsim::JsonValue(std::move(rings)));
    }
    worldsim::JsonValue geometry(worldsim::JsonObject{});
    geometry.set("type", "MultiPolygon");
    geometry.set("coordinates", worldsim::JsonValue(std::move(coords)));
    worldsim::JsonValue feature(worldsim::JsonObject{});
    feature.set("type", "Feature");
    feature.set("geometry", geometry);
    feature.set("properties", props);
    return feature;
}

inline worldsim::JsonValue _feature(const std::vector<PolygonPiece>& polygons,
                                    const worldsim::JsonValue& props) {
    return featureJson(polygons, props);
}

// Delegates to the vector_regions port of the same helper (the Python version
// lives in climate.polygons and reuses spherical_ops clip logic).
inline std::vector<PolygonPiece> _antimeridian_safe_pieces(const PolygonPiece& piece) {
    return vector_regions::antimeridianSafePieces(piece);
}

// ---------------------------------------------------------------------------
// Raster collections ([G] cell-quad simplification, no isobands).
// ---------------------------------------------------------------------------

// Port of categorical_collection: one Feature per distinct code (sorted),
// color by sorted unique code index, props {code, label, color, level}.
// land_mask: optional pointer, true = land; cells with false are excluded.
inline worldsim::JsonValue categorical_collection(
    const std::vector<std::vector<int>>& codes,
    const std::function<std::string(int)>& labeler,
    double tolerance_deg = 0.06,
    double lat_limit_deg = 90.0,
    const std::vector<std::vector<bool>>* land_mask = nullptr) {
    (void)tolerance_deg;  // [G] no contour smoothing (cell quads)
    (void)lat_limit_deg;  // [G]
    const int ny = static_cast<int>(codes.size());
    if (ny <= 0) throw std::invalid_argument("categorical_collection: empty grid");
    const int nx = static_cast<int>(codes[0].size());
    if (nx <= 0) throw std::invalid_argument("categorical_collection: empty grid row");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(codes[static_cast<std::size_t>(j)].size()) != nx)
            throw std::invalid_argument("categorical_collection: ragged grid");
    }
    if (land_mask != nullptr) {
        if (static_cast<int>(land_mask->size()) != ny)
            throw std::invalid_argument("categorical_collection: land_mask shape mismatch");
        for (int j = 0; j < ny; ++j)
            if (static_cast<int>((*land_mask)[static_cast<std::size_t>(j)].size()) != nx)
                throw std::invalid_argument("categorical_collection: land_mask shape mismatch");
    }
    std::vector<int> values;
    values.reserve(static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) values.push_back(codes[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]);
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());

    worldsim::JsonArray features;
    const int total = static_cast<int>(values.size());
    for (int idx = 0; idx < total; ++idx) {
        const int code = values[static_cast<std::size_t>(idx)];
        std::vector<PolygonPiece> polygons;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                if (codes[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] != code) continue;
                if (land_mask != nullptr &&
                    !(*land_mask)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) continue;
                polygons.push_back(detail_poly::cellQuad(j, i, ny, nx));
            }
        }
        if (polygons.empty()) continue;
        const std::string name = labeler ? labeler(code) : std::to_string(code);
        worldsim::JsonValue props(worldsim::JsonObject{});
        props.set("code", code);
        props.set("label", name);
        props.set("color", colorHex(idx, total));
        props.set("level", code);
        features.push_back(featureJson(polygons, props));
    }
    worldsim::JsonValue fc(worldsim::JsonObject{});
    fc.set("type", "FeatureCollection");
    fc.set("features", worldsim::JsonValue(std::move(features)));
    return fc;
}

// Port of banded_collection: continuous field -> bands with raster-like step
// adjustment, props {level, high, label, color, unit}.
// [G] Geometry is per-cell quads classified into bands (no isobands contours).
inline worldsim::JsonValue banded_collection(
    const std::vector<std::vector<double>>& grid,
    double step,
    const std::string& units,
    double tolerance_deg = 0.06,
    double lat_limit_deg = 90.0,
    const std::vector<std::vector<bool>>* land_mask = nullptr) {
    (void)tolerance_deg;  // [G]
    (void)lat_limit_deg;  // [G]
    const int ny = static_cast<int>(grid.size());
    if (ny <= 0) throw std::invalid_argument("banded_collection: empty grid");
    const int nx = static_cast<int>(grid[0].size());
    if (nx <= 0) throw std::invalid_argument("banded_collection: empty grid row");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(grid[static_cast<std::size_t>(j)].size()) != nx)
            throw std::invalid_argument("banded_collection: ragged grid");
    }
    if (land_mask != nullptr) {
        if (static_cast<int>(land_mask->size()) != ny)
            throw std::invalid_argument("banded_collection: land_mask shape mismatch");
        for (int j = 0; j < ny; ++j) {
            if (static_cast<int>((*land_mask)[static_cast<std::size_t>(j)].size()) != nx)
                throw std::invalid_argument("banded_collection: land_mask shape mismatch");
        }
    }
    bool any = false;
    double vmin = 0.0;
    double vmax = 0.0;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (land_mask != nullptr && !(*land_mask)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) continue;
            const double v = grid[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (!any) {
                vmin = v;
                vmax = v;
                any = true;
            } else {
                if (v < vmin) vmin = v;
                if (v > vmax) vmax = v;
            }
        }
    }
    if (!any) return detail_poly::emptyCollection();
    if (step <= 0.0 || vmax - vmin < step) {
        step = std::max(1e-6, (vmax - vmin) / 4.0);
    }
    const double lo = std::floor(vmin / step) * step;
    const double hi = std::ceil(vmax / step) * step;
    const int n_bands = std::max(0, static_cast<int>(std::nearbyint((hi - lo) / step)));
    std::vector<double> levels(static_cast<std::size_t>(n_bands) + 1);
    for (int i = 0; i <= n_bands; ++i)
        levels[static_cast<std::size_t>(i)] = roundDecimals(lo + static_cast<double>(i) * step, 6);

    worldsim::JsonArray features;
    for (int k = 0; k < n_bands; ++k) {
        std::vector<PolygonPiece> polygons;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                if (land_mask != nullptr && !(*land_mask)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) continue;
                const double v = grid[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                int band = static_cast<int>(std::upper_bound(levels.begin(), levels.end(), v) - levels.begin()) - 1;
                if (band < 0) band = 0;
                if (band > n_bands - 1) band = n_bands - 1;
                if (band != k) continue;
                polygons.push_back(detail_poly::cellQuad(j, i, ny, nx));
            }
        }
        if (polygons.empty()) continue;
        const double low = levels[static_cast<std::size_t>(k)];
        const double high = levels[static_cast<std::size_t>(k + 1)];
        const double t = (low - lo) / std::max(1e-9, hi - lo);
        worldsim::JsonValue props(worldsim::JsonObject{});
        props.set("level", roundDecimals(low, 4));
        props.set("high", roundDecimals(high, 4));
        props.set("label", formatGeneral(low) + "..." + formatGeneral(high) + " " + units);
        props.set("color", bandColor(t));
        props.set("unit", units);
        features.push_back(featureJson(polygons, props));
    }
    worldsim::JsonValue fc(worldsim::JsonObject{});
    fc.set("type", "FeatureCollection");
    fc.set("features", worldsim::JsonValue(std::move(features)));
    return fc;
}

} // namespace riftfall::sgm::climate
