#pragma once

// vector_regions/domain_climate.hpp
// PORT of planetgen/vector_regions/domain_climate.py (VEC-V3b-4, additive).
// Header-only, std-only.
//
// Classifies each non-water domain of a DomainGraph into a climate code
// (Koppen u8 by default, Whittaker biome id, or aridity index) from aggregated
// domain attributes (height), centroid latitude/longitude and optional
// provided temperature / precipitation inputs. The actual classification is
// delegated to the C++ ports of climate.classify (classifyCells,
// monthlyPrecipClimatologyCells, koppen_str, biome_name) and
// climate.insolation (monthlyFluxCells).
//
// Inputs mirror the Python coercion rules:
//   height_m / temperature_c / precipitation_mm_yr  (DomainInput variant)
//       - double                         scalar broadcast to all domains
//       - std::vector<double>            aligned (len n) or len 1 broadcast
//       - std::vector<std::vector<double>>  2D raster (ny rows x nx cols,
//                                       rows north->south, >=2 x >=2, finite)
//                                       aggregated onto domain polygons
//       - std::map<int,double>           sparse domain_id -> value
//   is_water  (WaterInput variant)
//       - bool, std::vector<bool>, std::vector<double>, 2D raster 0/1,
//         std::map<int,bool>, or monostate (domain.is_water / kind).
//   Domain kinds "ocean", "shelf", "lake", "water" are always water.
//   Domains whose resolved height < sea_level are water (Python rule).
//
// [G] Simplifications / documented deviations:
//   1. There is no C++ domain_aggregation.hpp: a minimal deterministic
//      area-weighted 2D raster aggregation lives in detail_raster below.
//      Raster cell centres are assigned to the first domain whose polygon
//      (outer ring, holes) contains the centre (spherical winding test);
//      cells outside every domain stay unassigned. Weights are
//      (sin(lat_N)-sin(lat_S)) * dlon(rad), normalized per domain.
//      No centroid/nearest fallback is applied (Python default fallback="none").
//   2. Typed variants replace Python duck typing. A 1D vector with length
//      other than n or 1 raises std::invalid_argument (Python accidentally
//      fell through to truthiness); ragged/NaN 2D rasters raise
//      std::invalid_argument; a water_mask 2D raster must contain only 0/1.
//      1D NaN entries are treated as missing (None) like Python.
//   3. Map inputs are keyed by integer domain id only (no str(id) alias, no
//      per-domain dict code wrappers in export).
//   4. Python round() is half-even: std::nearbyint is used (FE_TONEAREST).

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <map>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "riftfall/sgm/climate/classify.hpp"
#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/insolation.hpp"
#include "riftfall/sgm/climate/polygons.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::vector_regions {

// Flexible per-domain input (see header comment). monostate = absent.
using DomainInput = std::variant<std::monostate, double, std::vector<double>,
                                 std::vector<std::vector<double>>, std::map<int, double>>;

// Flexible water-mask input. monostate = derive from domain.is_water/kind.
using WaterInput = std::variant<std::monostate, bool, std::vector<bool>, std::vector<double>,
                                std::vector<std::vector<double>>, std::map<int, bool>>;

inline bool hasInput(const DomainInput& input) {
    return !std::holds_alternative<std::monostate>(input);
}

inline bool hasWaterInput(const WaterInput& input) {
    return !std::holds_alternative<std::monostate>(input);
}

struct ClimateProxyThresholds {
    double base_temp_c = 28.0;      // latitude-0 sea-level proxy MAT, deg C
    double lapse_rate_c_per_m = 0.0065;
    double seasonal_amplitude = 0.0; // deg C; > 0 adds cos(2*pi*(m-6)/12)
    double tilt_deg = 23.5;          // insolation axial tilt
    double s0 = 1361.0;              // solar constant, W/m^2
};

struct ClassifyDomainsOptions {
    DomainInput height_m{};
    DomainInput temperature_c{};
    DomainInput precipitation_mm_yr{};
    WaterInput is_water{};
    double sea_level = 0.0;
    ClimateProxyThresholds thresholds{};
    std::string scheme = "koppen"; // koppen | biome | aridity (aliases below)
};

struct ClimateProxyProvenance {
    double base_temp_c = 28.0;
    double lapse_rate_c_per_m = 0.0065;
    double latitude_effect_c_per_deg = 0.6;
    std::string seasonality = "none (MAT constant across months)";
    std::string sbar_w_m2 = "monthly_insolation (insolation.monthly_flux_cells)";
    std::string precip_month = "monthly_precip_climatology_cells";
    std::string precip_if_missing = "zeros";
    std::string note =
        "documented proxy for missing T/precip inputs; classification uses monthly insolation+precip climatology";
};

struct ClimateProvenance {
    std::string temperatureSource;
    std::string precipitationSource;
    std::string heightSource;
    std::string waterSource;
    std::string scheme;
    double sea_level = 0.0;
    ClimateProxyProvenance proxy;
    std::string method = "classify_cells (planetgen.climate.classify) on domain aggregates";
};

struct ClimateSummary {
    int n_domains = 0;
    int n_land = 0;
    int n_water = 0;
    int n_classified = 0;
    std::map<int, int> code_counts; // code -> count (ascending code)
    std::string temperatureSource;
    std::string precipitationSource;
    std::string scheme;
    double sea_level = 0.0;
};

struct ClimateDomainsResult {
    std::map<int, int> codes;                  // domain_id -> code
    std::map<int, int> biome_codes;            // domain_id -> Whittaker biome id
    std::map<int, std::string> labels;         // domain_id -> label
    std::map<int, std::string> palette;        // code -> "#rrggbb"
    ClimateSummary summary;
    ClimateProvenance provenance;
    std::string temperatureSource;
    std::string precipitationSource;
    std::string scheme;
};

using ClimateResult = ClimateDomainsResult;

// ---------------------------------------------------------------------------
// detail_raster: minimal deterministic 2D raster aggregation (no spherely).
// Shared with vector_export.hpp.
// ---------------------------------------------------------------------------

namespace detail_raster {

inline std::string lowerAscii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

// Python: str(kind).lower() in ("ocean", "shelf", "lake", "water").
inline bool kindIsWater(const std::string& kind) {
    const std::string k = lowerAscii(kind);
    return k == "ocean" || k == "shelf" || k == "lake" || k == "water";
}

// Spherical winding test (same math as spherical_ops/dissolve point-in-ring):
// true when the point lies inside the simple closed ring.
inline bool ringContainsPoint(const climate::Vec3& p, const Ring& ring) {
    const std::vector<climate::Vec3> vs = ringUniqueVecs(ring);
    const std::size_t n = vs.size();
    if (n < 3) return false;
    const double pn = detail::vnorm(p);
    if (!(pn > 0.0)) return false;
    const climate::Vec3 pu = detail::vnormalize(p);
    double total = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const climate::Vec3& a = vs[i];
        const climate::Vec3& b = vs[(i + 1) % n];
        const climate::Vec3 ta = detail::vsub(a, detail::vmul(pu, detail::vdot(a, pu)));
        const climate::Vec3 tb = detail::vsub(b, detail::vmul(pu, detail::vdot(b, pu)));
        const double cross_term = detail::vdot(pu, detail::vcross(ta, tb));
        const double dot_term = detail::vdot(ta, tb);
        total += std::atan2(cross_term, dot_term);
    }
    return std::fabs(total) > std::numbers::pi;
}

// Piece = [outer, hole...]; inside outer and outside every hole.
inline bool pieceContainsPoint(const climate::Vec3& p, const PolygonPiece& piece) {
    if (piece.empty()) return false;
    if (!ringContainsPoint(p, piece[0])) return false;
    for (std::size_t h = 1; h < piece.size(); ++h) {
        if (ringContainsPoint(p, piece[h])) return false;
    }
    return true;
}

inline bool domainContainsPoint(const Domain& d, const climate::Vec3& p) {
    for (const PolygonPiece& piece : d.polygon) {
        if (pieceContainsPoint(p, piece)) return true;
    }
    return false;
}

// Python raster validation: 2D, ny>=2, nx>=2, finite; water mask only 0/1.
inline void validateRasterGrid(const std::vector<std::vector<double>>& grid,
                               const std::string& name, bool binary) {
    const int ny = static_cast<int>(grid.size());
    if (ny < 2) throw std::invalid_argument(name + ": grid must have ny>=2 and nx>=2");
    const int nx = static_cast<int>(grid[0].size());
    if (nx < 2) throw std::invalid_argument(name + ": grid must have ny>=2 and nx>=2");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(grid[static_cast<std::size_t>(j)].size()) != nx)
            throw std::invalid_argument(name + ": ragged raster shape");
        for (int i = 0; i < nx; ++i) {
            const double v = grid[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (!std::isfinite(v))
                throw std::invalid_argument(name + ": values must be finite (NaN/inf not allowed)");
            if (binary && v != 0.0 && v != 1.0)
                throw std::invalid_argument(name + ": mask must contain only 0/1");
        }
    }
}

struct RasterGrid {
    int ny = 0;
    int nx = 0;
    std::vector<double> lat_c; // ny cell-centre latitudes (north -> south)
    std::vector<double> lon_c; // nx cell-centre longitudes (west -> east)
    std::vector<double> w_row; // ny weights: sin(lat_N) - sin(lat_S)
    std::vector<double> w_col; // nx weights: dlon in radians
};

// Port of climate.sampling._prepare_grid defaults + _raster_area_weights for
// the default regular centres:
//   lat_c[j] = 90 - (j + 0.5) * 180 / ny
//   lon_c[i] = -180 + (i + 0.5) * 360 / nx
inline RasterGrid makeRasterGrid(int ny, int nx) {
    RasterGrid rg;
    rg.ny = ny;
    rg.nx = nx;
    rg.lat_c.resize(static_cast<std::size_t>(ny));
    rg.lon_c.resize(static_cast<std::size_t>(nx));
    for (int j = 0; j < ny; ++j)
        rg.lat_c[static_cast<std::size_t>(j)] =
            90.0 - (static_cast<double>(j) + 0.5) * (180.0 / static_cast<double>(ny));
    for (int i = 0; i < nx; ++i)
        rg.lon_c[static_cast<std::size_t>(i)] =
            -180.0 + (static_cast<double>(i) + 0.5) * (360.0 / static_cast<double>(nx));

    rg.w_row.resize(static_cast<std::size_t>(ny));
    rg.w_col.resize(static_cast<std::size_t>(nx));
    std::vector<double> lat_e(static_cast<std::size_t>(ny) + 1, 0.0);
    lat_e[0] = std::min(90.0, rg.lat_c[0] + 0.5 * (rg.lat_c[0] - rg.lat_c[1]));
    for (int j = 1; j < ny; ++j)
        lat_e[static_cast<std::size_t>(j)] =
            0.5 * (rg.lat_c[static_cast<std::size_t>(j - 1)] + rg.lat_c[static_cast<std::size_t>(j)]);
    lat_e[static_cast<std::size_t>(ny)] =
        std::max(-90.0, rg.lat_c[static_cast<std::size_t>(ny - 1)] -
                            0.5 * (rg.lat_c[static_cast<std::size_t>(ny - 2)] -
                                   rg.lat_c[static_cast<std::size_t>(ny - 1)]));
    for (int j = 0; j < ny; ++j) {
        const double w = std::sin(lat_e[static_cast<std::size_t>(j)] * climate::kDegToRad) -
                         std::sin(lat_e[static_cast<std::size_t>(j + 1)] * climate::kDegToRad);
        if (!(w > 0.0))
            throw std::invalid_argument("lat_centers: area weights must be positive (rows distinct, north to south)");
        rg.w_row[static_cast<std::size_t>(j)] = w;
    }
    std::vector<double> lon_off(static_cast<std::size_t>(nx), 0.0);
    for (int i = 0; i < nx; ++i)
        lon_off[static_cast<std::size_t>(i)] =
            rg.lon_c[static_cast<std::size_t>(i)] - rg.lon_c[0];
    for (int i = 0; i < nx; ++i) {
        const double prev_c = lon_off[static_cast<std::size_t>((i + nx - 1) % nx)] - (i == 0 ? 360.0 : 0.0);
        const double next_c = lon_off[static_cast<std::size_t>((i + 1) % nx)] + (i == nx - 1 ? 360.0 : 0.0);
        const double right_edge = 0.5 * (lon_off[static_cast<std::size_t>(i)] + next_c);
        const double left_edge = 0.5 * (prev_c + lon_off[static_cast<std::size_t>(i)]);
        const double w = right_edge - left_edge;
        if (!(w > 0.0))
            throw std::invalid_argument("lon_centers: area weights must be positive (strictly increasing)");
        rg.w_col[static_cast<std::size_t>(i)] = w * climate::kDegToRad;
    }
    return rg;
}

// Cell index -> index into graph.domains (first containing domain), or -1.
inline std::vector<int> assignCellsToDomains(const DomainGraph& g, const RasterGrid& rg) {
    const int nd = g.n_domains();
    std::vector<int> cell_domain(static_cast<std::size_t>(rg.ny) * static_cast<std::size_t>(rg.nx), -1);
    if (nd == 0) return cell_domain;
    for (int j = 0; j < rg.ny; ++j) {
        for (int i = 0; i < rg.nx; ++i) {
            const climate::Vec3 pt = climate::lonLatToXyz(rg.lon_c[static_cast<std::size_t>(i)],
                                                          rg.lat_c[static_cast<std::size_t>(j)]);
            for (int di = 0; di < nd; ++di) {
                if (domainContainsPoint(g.domains[static_cast<std::size_t>(di)], pt)) {
                    cell_domain[static_cast<std::size_t>(j * rg.nx + i)] = di;
                    break;
                }
            }
        }
    }
    return cell_domain;
}

struct RasterDomainStats {
    bool has_cells = false;
    int cell_count = 0;
    double weight_sum = 0.0;
    double mean = 0.0;
    double vmin = 0.0;
    double vmax = 0.0;
};

// Area-weighted per-domain statistics of a 2D raster (indexed like
// graph.domains). Domains without assigned cells have has_cells=false.
inline std::vector<RasterDomainStats> aggregateRasterToDomains(
    const DomainGraph& g, const std::vector<std::vector<double>>& grid,
    const std::string& name, bool binary) {
    validateRasterGrid(grid, name, binary);
    const int ny = static_cast<int>(grid.size());
    const int nx = static_cast<int>(grid[0].size());
    const RasterGrid rg = makeRasterGrid(ny, nx);
    const std::vector<int> cell_domain = assignCellsToDomains(g, rg);
    const int nd = g.n_domains();
    std::vector<RasterDomainStats> out(static_cast<std::size_t>(nd));
    for (int di = 0; di < nd; ++di) {
        double wsum = 0.0;
        double sum = 0.0;
        double vmin = 0.0;
        double vmax = 0.0;
        int count = 0;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                if (cell_domain[static_cast<std::size_t>(j * nx + i)] != di) continue;
                const double w = rg.w_row[static_cast<std::size_t>(j)] * rg.w_col[static_cast<std::size_t>(i)];
                const double v = grid[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                if (count == 0) {
                    vmin = v;
                    vmax = v;
                } else {
                    if (v < vmin) vmin = v;
                    if (v > vmax) vmax = v;
                }
                sum += w * v;
                wsum += w;
                ++count;
            }
        }
        RasterDomainStats& st = out[static_cast<std::size_t>(di)];
        st.cell_count = count;
        st.weight_sum = wsum;
        if (count > 0 && wsum > 0.0) {
            st.has_cells = true;
            st.mean = sum / wsum;
            st.vmin = vmin;
            st.vmax = vmax;
        }
    }
    return out;
}

// Port of domain_climate._coerce_per_domain for the typed DomainInput.
// Returns nullopt for domains without a value (missing map key, cell-less
// raster domain, 1D NaN). Caller always gets a vector of size n.
inline std::vector<std::optional<double>> coercePerDomain(
    const DomainGraph& g, const DomainInput& input, const std::string& field,
    const std::string& agg_error_prefix) {
    const int n = g.n_domains();
    std::vector<std::optional<double>> out(static_cast<std::size_t>(n));
    if (std::holds_alternative<std::monostate>(input)) return out;
    if (const double* sc = std::get_if<double>(&input)) {
        for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = *sc;
        return out;
    }
    if (const auto* vec = std::get_if<std::vector<double>>(&input)) {
        if (static_cast<int>(vec->size()) == n) {
            for (int i = 0; i < n; ++i) {
                const double v = (*vec)[static_cast<std::size_t>(i)];
                out[static_cast<std::size_t>(i)] = std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
            }
            return out;
        }
        if (vec->size() == 1) {
            // Python `arr * n` replicates the raw entry (NaN stays NaN, and is
            // later rejected by classify_cells rather than zero-filled).
            for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = (*vec)[0];
            return out;
        }
        throw std::invalid_argument(field + ": shape mismatch (expected " + std::to_string(n) +
                                    " or 1 values, got " + std::to_string(vec->size()) + ")");
    }
    if (const auto* grid = std::get_if<std::vector<std::vector<double>>>(&input)) {
        std::vector<RasterDomainStats> st;
        try {
            st = aggregateRasterToDomains(g, *grid, field, false);
        } catch (const std::exception& exc) {
            throw std::invalid_argument(agg_error_prefix + ": " + exc.what());
        }
        for (int i = 0; i < n; ++i)
            if (st[static_cast<std::size_t>(i)].has_cells)
                out[static_cast<std::size_t>(i)] = st[static_cast<std::size_t>(i)].mean;
        return out;
    }
    if (const auto* mp = std::get_if<std::map<int, double>>(&input)) {
        for (int i = 0; i < n; ++i) {
            const auto it = mp->find(g.domains[static_cast<std::size_t>(i)].id);
            if (it != mp->end()) out[static_cast<std::size_t>(i)] = it->second;
        }
        return out;
    }
    return out;
}

// Port of domain_climate._water_flags / vector_export._is_water_list.
// Kinds ocean/shelf/lake/water always force water=true.
inline std::vector<bool> coerceWaterFlags(const DomainGraph& g, const WaterInput& input,
                                          const std::string& agg_error_prefix) {
    const int n = g.n_domains();
    std::vector<bool> out(static_cast<std::size_t>(n), false);
    const auto kwOf = [&g](int i) { return kindIsWater(g.domains[static_cast<std::size_t>(i)].kind); };
    if (std::holds_alternative<std::monostate>(input)) {
        for (int i = 0; i < n; ++i) {
            const bool kw = kwOf(i);
            const bool iw = g.domains[static_cast<std::size_t>(i)].is_water.value_or(false);
            out[static_cast<std::size_t>(i)] = iw || kw;
        }
        return out;
    }
    if (const bool* sc = std::get_if<bool>(&input)) {
        for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = (*sc) || kwOf(i);
        return out;
    }
    if (const auto* vb = std::get_if<std::vector<bool>>(&input)) {
        if (static_cast<int>(vb->size()) == n) {
            for (int i = 0; i < n; ++i)
                out[static_cast<std::size_t>(i)] = (*vb)[static_cast<std::size_t>(i)] || kwOf(i);
            return out;
        }
        if (vb->size() == 1) {
            const bool v = (*vb)[0];
            for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = v || kwOf(i);
            return out;
        }
        throw std::invalid_argument("is_water shape mismatch");
    }
    if (const auto* vd = std::get_if<std::vector<double>>(&input)) {
        if (static_cast<int>(vd->size()) == n) {
            for (int i = 0; i < n; ++i)
                out[static_cast<std::size_t>(i)] = ((*vd)[static_cast<std::size_t>(i)] != 0.0) || kwOf(i);
            return out;
        }
        if (vd->size() == 1) {
            const bool v = ((*vd)[0] != 0.0);
            for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = v || kwOf(i);
            return out;
        }
        throw std::invalid_argument("is_water shape mismatch");
    }
    if (const auto* grid = std::get_if<std::vector<std::vector<double>>>(&input)) {
        std::vector<RasterDomainStats> st;
        try {
            st = aggregateRasterToDomains(g, *grid, "water_mask", true);
        } catch (const std::exception& exc) {
            throw std::invalid_argument(agg_error_prefix + ": " + exc.what());
        }
        for (int i = 0; i < n; ++i) {
            const bool kw = kwOf(i);
            const RasterDomainStats& s = st[static_cast<std::size_t>(i)];
            out[static_cast<std::size_t>(i)] = s.has_cells ? ((s.mean >= 0.5) || kw) : kw;
        }
        return out;
    }
    if (const auto* mp = std::get_if<std::map<int, bool>>(&input)) {
        for (int i = 0; i < n; ++i) {
            const bool kw = kwOf(i);
            const auto it = mp->find(g.domains[static_cast<std::size_t>(i)].id);
            if (it == mp->end()) {
                const bool iw = g.domains[static_cast<std::size_t>(i)].is_water.value_or(false);
                out[static_cast<std::size_t>(i)] = iw || kw;
            } else {
                out[static_cast<std::size_t>(i)] = it->second || kw;
            }
        }
        return out;
    }
    return out;
}

} // namespace detail_raster

// ---------------------------------------------------------------------------
// Classification.
// ---------------------------------------------------------------------------

namespace detail_dc {

inline std::string trimLower(const std::string& raw) {
    std::size_t a = 0;
    std::size_t b = raw.size();
    while (a < b && std::isspace(static_cast<unsigned char>(raw[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(raw[b - 1]))) --b;
    std::string s = raw.substr(a, b - a);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Python str(float) for provenance strings ("5.0", "2.5").
inline std::string pyFloatStr(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0.0 ? "-inf" : "inf";
    if (v == 0.0) return std::signbit(v) ? "-0.0" : "0.0";
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    std::string s(buf, res.ptr);
    if (s.find('e') == std::string::npos && s.find('E') == std::string::npos &&
        s.find('.') == std::string::npos) {
        s += ".0";
    }
    return s;
}

} // namespace detail_dc

inline ClimateDomainsResult classifyDomains(const DomainGraph& graph,
                                            const ClassifyDomainsOptions& options = ClassifyDomainsOptions{}) {
    using namespace detail_raster;
    ClimateDomainsResult out;
    const std::vector<Domain>& domains = graph.domains;
    const int n = static_cast<int>(domains.size());
    const std::string scheme = detail_dc::trimLower(options.scheme);
    const double sea_level = options.sea_level;

    // Height per domain.
    const bool height_provided = hasInput(options.height_m);
    std::vector<std::optional<double>> height_pd;
    std::string height_source;
    if (height_provided) {
        height_pd = coercePerDomain(graph, options.height_m, "height_m",
                                    "failed to aggregate 2D raster for height_m");
        height_source = "provided";
    } else {
        height_pd.assign(static_cast<std::size_t>(n), std::nullopt);
        for (int i = 0; i < n; ++i) {
            const Domain& d = domains[static_cast<std::size_t>(i)];
            if (d.elevation_mean_m.has_value()) {
                height_pd[static_cast<std::size_t>(i)] = *d.elevation_mean_m;
            } else if (d.elevation_min_m.has_value() && d.elevation_max_m.has_value()) {
                height_pd[static_cast<std::size_t>(i)] =
                    (*d.elevation_min_m + *d.elevation_max_m) / 2.0;
            }
        }
        height_source = "domain.elevation_mean_m";
    }
    std::vector<double> height(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i)
        if (height_pd[static_cast<std::size_t>(i)].has_value())
            height[static_cast<std::size_t>(i)] = *height_pd[static_cast<std::size_t>(i)];

    // Water flags (kind-based always wins); domains below sea level are water.
    std::vector<bool> water_flags =
        coerceWaterFlags(graph, options.is_water, "failed to aggregate 2D water mask");
    for (int i = 0; i < n; ++i) {
        if (height[static_cast<std::size_t>(i)] < sea_level)
            water_flags[static_cast<std::size_t>(i)] = true;
    }

    // Temperature.
    const bool temp_provided = hasInput(options.temperature_c);
    std::vector<std::optional<double>> temp_pd;
    std::string temp_source = "proxy-lapse";
    if (temp_provided) {
        temp_pd = coercePerDomain(graph, options.temperature_c, "temperature",
                                  "failed to aggregate 2D raster for temperature");
        temp_source = "provided";
    }

    // Precipitation.
    const bool precip_provided = hasInput(options.precipitation_mm_yr);
    std::vector<std::optional<double>> precip_pd;
    std::string precip_source = "none";
    if (precip_provided) {
        precip_pd = coercePerDomain(graph, options.precipitation_mm_yr, "precipitation",
                                    "failed to aggregate 2D raster for precipitation");
        precip_source = "provided";
    }

    std::vector<int> land_indices;
    for (int i = 0; i < n; ++i)
        if (!water_flags[static_cast<std::size_t>(i)]) land_indices.push_back(i);

    if (!land_indices.empty()) {
        const std::size_t nl = land_indices.size();
        std::vector<double> lat_arr(nl, 0.0);
        std::vector<double> lon_arr(nl, 0.0);
        std::vector<double> t_arr(nl, 0.0);
        std::vector<double> p_arr(nl, 0.0);
        for (std::size_t k = 0; k < nl; ++k) {
            const int i = land_indices[k];
            const Domain& d = domains[static_cast<std::size_t>(i)];
            lat_arr[k] = d.centroid_lat;
            lon_arr[k] = d.centroid_lon;
            if (temp_provided) {
                t_arr[k] = temp_pd[static_cast<std::size_t>(i)].has_value()
                               ? *temp_pd[static_cast<std::size_t>(i)]
                               : 0.0;
            } else {
                const double h = height[static_cast<std::size_t>(i)];
                t_arr[k] = (options.thresholds.base_temp_c - 0.6 * std::fabs(d.centroid_lat)) -
                           options.thresholds.lapse_rate_c_per_m * h;
            }
            if (precip_provided) {
                p_arr[k] = precip_pd[static_cast<std::size_t>(i)].has_value()
                               ? *precip_pd[static_cast<std::size_t>(i)]
                               : 0.0;
            }
        }

        // Monthly temperature (MAT constant across months + optional seasonality).
        std::vector<std::vector<double>> t_month(
            static_cast<std::size_t>(climate::MONTH_COUNT), std::vector<double>(nl, 0.0));
        const double amp = options.thresholds.seasonal_amplitude;
        if (amp > 0.0) {
            for (int m = 0; m < climate::MONTH_COUNT; ++m) {
                const double off = amp * std::cos(2.0 * climate::kPi * (static_cast<double>(m) - 6.0) / 12.0);
                for (std::size_t k = 0; k < nl; ++k)
                    t_month[static_cast<std::size_t>(m)][k] = t_arr[k] + off;
            }
        } else {
            for (int m = 0; m < climate::MONTH_COUNT; ++m) t_month[static_cast<std::size_t>(m)] = t_arr;
        }

        // Monthly insolation (flat 12*N month-major -> 12 x N) and monthly precip.
        const std::vector<double> flat = climate::insolation::monthlyFluxCells(
            lat_arr, lon_arr, options.thresholds.tilt_deg, options.thresholds.s0, 0.0);
        if (flat.size() != static_cast<std::size_t>(climate::MONTH_COUNT) * nl)
            throw std::invalid_argument("insolation: unexpected monthly flux shape");
        std::vector<std::vector<double>> sbar_month(
            static_cast<std::size_t>(climate::MONTH_COUNT), std::vector<double>(nl, 0.0));
        for (int m = 0; m < climate::MONTH_COUNT; ++m)
            for (std::size_t k = 0; k < nl; ++k)
                sbar_month[static_cast<std::size_t>(m)][k] =
                    flat[static_cast<std::size_t>(m) * nl + k];
        const std::vector<std::vector<double>> precip_month =
            climate::monthlyPrecipClimatologyCells(p_arr, t_month);

        climate::ClassifyCellsResult cres;
        try {
            cres = climate::classifyCells(t_month, p_arr, lat_arr, sbar_month,
                                          &precip_month, nullptr, nullptr, nullptr);
        } catch (const std::exception& exc) {
            throw std::invalid_argument(std::string("classify_cells failed: ") + exc.what());
        }

        const bool scheme_biome = (scheme == "biome" || scheme == "biomes" ||
                                   scheme == "biome_id" || scheme == "whittaker");
        const bool scheme_arid = (scheme == "aridity" || scheme == "arid");
        for (std::size_t k = 0; k < nl; ++k) {
            const int did = domains[static_cast<std::size_t>(land_indices[k])].id;
            const int biome_code = static_cast<int>(cres.biome_id[k]);
            const int koppen_code = static_cast<int>(cres.koppen[k]);
            const int arid_code = static_cast<int>(cres.aridity[k]);
            int code = koppen_code;
            std::string label;
            if (scheme_biome) {
                code = biome_code;
                label = climate::biome_name(code);
            } else if (scheme_arid) {
                code = arid_code;
                label = "aridity-" + std::to_string(code);
            } else {
                code = koppen_code;
                label = climate::koppen_str(code);
            }
            out.codes[did] = code;
            out.biome_codes[did] = biome_code;
            out.labels[did] = label;
        }
    }

    // Palette: hue wheel indexed over sorted unique codes.
    std::vector<int> unique_codes;
    unique_codes.reserve(out.codes.size());
    for (const auto& kv : out.codes) unique_codes.push_back(kv.second);
    std::sort(unique_codes.begin(), unique_codes.end());
    unique_codes.erase(std::unique(unique_codes.begin(), unique_codes.end()), unique_codes.end());
    const int total = static_cast<int>(unique_codes.size());
    for (int i = 0; i < total; ++i)
        out.palette[unique_codes[static_cast<std::size_t>(i)]] = climate::_color(i, total);

    // Summary.
    out.summary.n_domains = n;
    out.summary.n_land = static_cast<int>(land_indices.size());
    out.summary.n_water = n - static_cast<int>(land_indices.size());
    out.summary.n_classified = static_cast<int>(out.codes.size());
    for (const auto& kv : out.codes) out.summary.code_counts[kv.second] += 1;
    out.summary.temperatureSource = temp_source;
    out.summary.precipitationSource = precip_source;
    out.summary.scheme = scheme;
    out.summary.sea_level = sea_level;

    // Provenance.
    out.temperatureSource = temp_source;
    out.precipitationSource = precip_source;
    out.scheme = scheme;
    out.provenance.temperatureSource = temp_source;
    out.provenance.precipitationSource = precip_source;
    out.provenance.heightSource = height_source;
    out.provenance.waterSource = hasWaterInput(options.is_water) ? "provided" : "domain.is_water/kind";
    out.provenance.scheme = scheme;
    out.provenance.sea_level = sea_level;
    out.provenance.proxy.base_temp_c = options.thresholds.base_temp_c;
    out.provenance.proxy.lapse_rate_c_per_m = options.thresholds.lapse_rate_c_per_m;
    out.provenance.proxy.latitude_effect_c_per_deg = 0.6;
    out.provenance.proxy.seasonality =
        (options.thresholds.seasonal_amplitude == 0.0) ? "none (MAT constant across months)"
                     : ("amplitude=" + detail_dc::pyFloatStr(options.thresholds.seasonal_amplitude));
    out.provenance.proxy.sbar_w_m2 = "monthly_insolation (insolation.monthly_flux_cells)";
    out.provenance.proxy.precip_month = "monthly_precip_climatology_cells";
    out.provenance.proxy.precip_if_missing = (precip_source == "none") ? "zeros" : "provided";
    out.provenance.proxy.note =
        "documented proxy for missing T/precip inputs; classification uses monthly insolation+precip climatology";
    out.provenance.method = "classify_cells (planetgen.climate.classify) on domain aggregates";
    return out;
}

// Aliases for discoverability (Python module aliases).
inline ClimateDomainsResult classify_domains(const DomainGraph& graph,
                                             const ClassifyDomainsOptions& options = ClassifyDomainsOptions{}) {
    return classifyDomains(graph, options);
}
inline ClimateDomainsResult classifyDomain(const DomainGraph& graph,
                                           const ClassifyDomainsOptions& options = ClassifyDomainsOptions{}) {
    return classifyDomains(graph, options);
}

// ---------------------------------------------------------------------------
// JSON views (mirror Python to_dict / summary / provenance dicts).
// ---------------------------------------------------------------------------

namespace detail_dc_json {

inline worldsim::JsonValue intIntMapJson(const std::map<int, int>& m) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    for (const auto& kv : m) obj.set(std::to_string(kv.first), kv.second);
    return obj;
}

inline worldsim::JsonValue intStrMapJson(const std::map<int, std::string>& m) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    for (const auto& kv : m) obj.set(std::to_string(kv.first), kv.second);
    return obj;
}

} // namespace detail_dc_json

inline worldsim::JsonValue toJson(const ClimateProxyProvenance& p) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    obj.set("base_temp_c", p.base_temp_c);
    obj.set("lapse_rate_c_per_m", p.lapse_rate_c_per_m);
    obj.set("latitude_effect_c_per_deg", p.latitude_effect_c_per_deg);
    obj.set("seasonality", p.seasonality);
    obj.set("sbar_w_m2", p.sbar_w_m2);
    obj.set("precip_month", p.precip_month);
    obj.set("precip_if_missing", p.precip_if_missing);
    obj.set("note", p.note);
    return obj;
}

inline worldsim::JsonValue toJson(const ClimateProvenance& p) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    obj.set("temperatureSource", p.temperatureSource);
    obj.set("precipitationSource", p.precipitationSource);
    obj.set("heightSource", p.heightSource);
    obj.set("waterSource", p.waterSource);
    obj.set("scheme", p.scheme);
    obj.set("sea_level", p.sea_level);
    obj.set("proxy", toJson(p.proxy));
    obj.set("method", p.method);
    return obj;
}

inline worldsim::JsonValue toJson(const ClimateSummary& s) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    obj.set("n_domains", s.n_domains);
    obj.set("n_land", s.n_land);
    obj.set("n_water", s.n_water);
    obj.set("n_classified", s.n_classified);
    obj.set("code_counts", detail_dc_json::intIntMapJson(s.code_counts));
    obj.set("temperatureSource", s.temperatureSource);
    obj.set("precipitationSource", s.precipitationSource);
    obj.set("scheme", s.scheme);
    obj.set("sea_level", s.sea_level);
    return obj;
}

inline worldsim::JsonValue toJson(const ClimateDomainsResult& r) {
    worldsim::JsonValue obj(worldsim::JsonObject{});
    obj.set("codes", detail_dc_json::intIntMapJson(r.codes));
    obj.set("labels", detail_dc_json::intStrMapJson(r.labels));
    obj.set("biome_codes", detail_dc_json::intIntMapJson(r.biome_codes));
    obj.set("palette", detail_dc_json::intStrMapJson(r.palette));
    obj.set("summary", toJson(r.summary));
    obj.set("provenance", toJson(r.provenance));
    obj.set("temperatureSource", r.temperatureSource);
    obj.set("precipitationSource", r.precipitationSource);
    obj.set("scheme", r.scheme);
    return obj;
}

} // namespace riftfall::sgm::vector_regions

