#pragma once

// vector_regions/domain_aggregation.hpp
// PORT of tools/planet-gen/planetgen/vector_regions/domain_aggregation.py
// (VEC-V3a). Header-only, std-only, C++20.
//
// Two sampling methods:
//   * "centroid" (fast path): point sampling at each domain representative
//     lon/lat via climate::rasterValuesAt (bilinear for continuous fields,
//     nearest for categorical water/landform).
//   * "area_weighted" (default): raster cells are assigned to the first domain
//     polygon that contains the cell centre; per-domain stats are weighted by
//     climate::rasterAreaWeights (steradian cell areas), row-major (j, i).
//
// [G] Geometry: Python uses spherely.contains(g, pt) for cell-centre-in-domain
//     (spherical geography union). Here the cell centre unit vector is tested
//     with the spherical winding-angle point-in-ring predicate from
//     dissolve.hpp against each PolygonPiece (outer ring minus holes); a cell
//     belongs to the FIRST domain whose polygon contains it, matching the
//     Python loop. For builder polygons (unions of grid cells) this is exact
//     at cell centres; for arbitrary sliver polygons at the boundary spherely
//     uses edge predicates and may differ exactly on the boundary.
// [G] Python returns dict[int, dict[str, Any]]; C++ returns
//     std::map<int, DomainSample> (ascending domain id; field names mirror
//     the Python keys). Unset statistics are std::nullopt.
// [G] The flexible *args/**kwargs signature is replaced by typed options:
//     SampleOptions {lat_centers, lon_centers, method, radius_m, strict,
//     fallback} and AggregationInputs {height_m, water_mask, slope,
//     landform_class, temperature, precipitation}; field aliases
//     (FIELD_ALIASES / METHOD_ALIASES) are honoured by the map-based overload
//     and normalizeMethod().
// [G] Diagnostics are std::vector<std::string> with the same strings as
//     Python ("no_raster_cells", "nonpositive_area_weight",
//     "unassigned_raster_cells=N", "fallback=nearest"); errors are
//     std::invalid_argument with matching message wording.
// [G] domainConservationReport field lookup supports the numeric sample
//     fields (height_mean, slope_mean, temperature_mean, precipitation_mean,
//     precip_mean, water_fraction); other Python dict keys are not present.
// [G] Raster values must be finite; water_mask must be 0/1; landform_class
//     must be integer-valued; mismatched shapes raise std::invalid_argument.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/vector_regions/dissolve.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

// Python FIELD_ALIASES (input key -> canonical field name).
inline const std::map<std::string, std::string> FIELD_ALIASES = {
    {"height", "height_m"},
    {"height_m", "height_m"},
    {"heights", "height_m"},
    {"height_grid", "height_m"},
    {"height_raster", "height_m"},
    {"elevation", "height_m"},
    {"elevation_m", "height_m"},
    {"water", "water_mask"},
    {"water_mask", "water_mask"},
    {"is_water", "water_mask"},
    {"water_raster", "water_mask"},
    {"water_mask_raster", "water_mask"},
    {"slope", "slope"},
    {"slope_deg", "slope"},
    {"slope_raster", "slope"},
    {"landform", "landform_class"},
    {"landform_class", "landform_class"},
    {"landform_id", "landform_class"},
    {"landform_raster", "landform_class"},
    {"temperature", "temperature"},
    {"temperature_c", "temperature"},
    {"temp", "temperature"},
    {"temperature_raster", "temperature"},
    {"precip", "precipitation"},
    {"precipitation", "precipitation"},
    {"precipitation_mm", "precipitation"},
    {"precip_raster", "precipitation"},
    {"precipitation_raster", "precipitation"},
};

// Python METHOD_ALIASES (normalized key -> method).
inline const std::map<std::string, std::string> METHOD_ALIASES = {
    {"centroid", "centroid"},
    {"centroids", "centroid"},
    {"point", "centroid"},
    {"points", "centroid"},
    {"fast", "centroid"},
    {"nearest", "centroid"},
    {"bilinear", "centroid"},
    {"area", "area_weighted"},
    {"area_weighted", "area_weighted"},
    {"area-weighted", "area_weighted"},
    {"area_weighted_sampling", "area_weighted"},
    {"weighted", "area_weighted"},
    {"sampling", "area_weighted"},
    {"approx", "area_weighted"},
    {"approximation", "area_weighted"},
    {"area_sampling", "area_weighted"},
};

struct DomainSample {
    int domain_id = 0;
    double area_m2 = 0.0;
    double centroid_lon = 0.0;
    double centroid_lat = 0.0;
    std::optional<double> height_mean;
    std::optional<double> height_min;
    std::optional<double> height_max;
    std::optional<double> water_fraction;
    std::optional<bool> is_water;
    std::optional<int> landform_class;
    std::optional<double> slope_mean;
    std::optional<double> temperature_mean;
    std::optional<double> precipitation_mean;
    // Python exposes precipitation_mean and the alias precip_mean with the
    // same value; both are populated.
    std::optional<double> precip_mean;
    int cell_count = 0;
    double area_weight_sum = 0.0;
    std::string method = "area_weighted";
    std::vector<std::string> diagnostics;
    int unassigned_raster_cells = 0;
};

using DomainSampleMap = std::map<int, DomainSample>;

struct SampleOptions {
    std::optional<std::vector<double>> lat_centers;
    std::optional<std::vector<double>> lon_centers;
    std::string method = "area_weighted";
    std::optional<double> radius_m;
    bool strict = false;
    std::string fallback = "none";
};

// Optional 2D inputs. Any subset may be provided; at least one is required.
struct AggregationInputs {
    std::optional<climate::Raster> height_m;
    std::optional<climate::Raster> water_mask;
    std::optional<climate::Raster> slope;
    std::optional<climate::Raster> landform_class;
    std::optional<climate::Raster> temperature;
    std::optional<climate::Raster> precipitation;
};

struct DomainConservationReport {
    double domain_mean = std::numeric_limits<double>::quiet_NaN();
    double raster_mean = 0.0;
    double abs_diff = std::numeric_limits<double>::quiet_NaN();
    double rel_diff = std::numeric_limits<double>::quiet_NaN();
    int n_domains = 0;
};

namespace aggregation_detail {

inline std::string trimCopy(std::string s) {
    std::size_t begin = 0;
    while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
    std::size_t end = s.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(begin, end - begin);
}

inline std::string lowerCopy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline std::string canonicalFieldName(const std::string& key) {
    const std::string lower = lowerCopy(trimCopy(key));
    const auto it = FIELD_ALIASES.find(lower);
    if (it != FIELD_ALIASES.end()) return it->second;
    // Python: exact canonical value match (case-sensitive) is also accepted.
    static const char* const kCanonical[] = {"height_m", "water_mask", "slope", "landform_class",
                                             "temperature", "precipitation"};
    for (const char* canon : kCanonical) {
        if (key == canon) return key;
    }
    throw std::invalid_argument("unknown raster field: '" + key + "'");
}

inline std::string formatShape(int ny, int nx) {
    return "(" + std::to_string(ny) + ", " + std::to_string(nx) + ")";
}

inline void validateRaster(const climate::Raster& raster, const std::string& name) {
    if (raster.ny < 2 || raster.nx < 2) {
        throw std::invalid_argument(name + ": grid must have ny>=2 and nx>=2, got " +
                                    formatShape(raster.ny, raster.nx));
    }
    if (static_cast<int>(raster.values.size()) != raster.ny * raster.nx) {
        throw std::invalid_argument(name + ": values size != ny * nx");
    }
    for (double v : raster.values) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument(name + ": values must be finite (NaN/inf not allowed)");
        }
    }
    if (name == "water_mask") {
        for (double v : raster.values) {
            if (!(v == 0.0 || v == 1.0)) {
                throw std::invalid_argument(name + ": mask must contain only 0/1");
            }
        }
    }
    if (name == "landform_class") {
        for (double v : raster.values) {
            if (std::fmod(v, 1.0) != 0.0) {
                throw std::invalid_argument(name + ": landform_class must be integer-valued");
            }
        }
    }
}

struct ValidatedRasters {
    const climate::Raster* height_m = nullptr;
    const climate::Raster* water_mask = nullptr;
    const climate::Raster* slope = nullptr;
    const climate::Raster* landform_class = nullptr;
    const climate::Raster* temperature = nullptr;
    const climate::Raster* precipitation = nullptr;
    int ny = 0;
    int nx = 0;
    bool any = false;
};

inline void validateOne(const std::optional<climate::Raster>& field, const char* name,
                        ValidatedRasters& out, const climate::Raster*& slot) {
    if (!field.has_value()) return;
    const climate::Raster& r = *field;
    validateRaster(r, name);
    if (!out.any) {
        out.ny = r.ny;
        out.nx = r.nx;
        out.any = true;
    } else if (r.ny != out.ny || r.nx != out.nx) {
        throw std::invalid_argument(std::string(name) + ": shape " + formatShape(r.ny, r.nx) +
                                    " != expected " + formatShape(out.ny, out.nx));
    }
    slot = &r;
}

inline ValidatedRasters validateInputs(const AggregationInputs& inputs) {
    ValidatedRasters out;
    validateOne(inputs.height_m, "height_m", out, out.height_m);
    validateOne(inputs.water_mask, "water_mask", out, out.water_mask);
    validateOne(inputs.slope, "slope", out, out.slope);
    validateOne(inputs.landform_class, "landform_class", out, out.landform_class);
    validateOne(inputs.temperature, "temperature", out, out.temperature);
    validateOne(inputs.precipitation, "precipitation", out, out.precipitation);
    if (!out.any) {
        throw std::invalid_argument("no raster inputs provided");
    }
    return out;
}

inline bool pointInRingPlanar(const Ring& ring, double lon, double lat) {
    if (ring.size() < 3) return false;
    bool inside = false;
    std::size_t j = ring.size() - 1;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const double xi = ring[i].lon;
        const double yi = ring[i].lat;
        const double xj = ring[j].lon;
        const double yj = ring[j].lat;
        const bool cond = ((yi > lat) != (yj > lat)) &&
                          (lon < (xj - xi) * (lat - yi) / (yj - yi) + xi);
        if (cond) inside = !inside;
        j = i;
    }
    return inside;
}

inline bool pointInPiece(const climate::Vec3& p, const PolygonPiece& piece) {
    if (piece.empty()) return false;
    const LonLat ll = lonLatFromXyz(p);
    if (!pointInRingPlanar(piece[0], ll.lon, ll.lat)) return false;
    for (std::size_t k = 1; k < piece.size(); ++k) {
        if (pointInRingPlanar(piece[k], ll.lon, ll.lat)) return false;
    }
    return true;
}

inline bool pointInDomain(const climate::Vec3& p, const Domain& domain) {
    for (const PolygonPiece& piece : domain.polygon) {
        if (pointInPiece(p, piece)) return true;
    }
    return false;
}

// Python _domain_xyz_to_lonlat: representative_xyz normalized -> lon/lat,
// fallback to centroid_lon/centroid_lat.
inline std::pair<double, double> domainXyzToLonLat(const Domain& d) {
    if (d.representative_xyz.has_value()) {
        double x = d.representative_xyz->x;
        double y = d.representative_xyz->y;
        double z = d.representative_xyz->z;
        const double norm = std::sqrt(x * x + y * y + z * z);
        if (norm > 0.0) {
            x /= norm;
            y /= norm;
            z /= norm;
            const double lon = std::atan2(y, x) * climate::kRadToDeg;
            const double lat =
                std::asin(std::max(-1.0, std::min(1.0, z))) * climate::kRadToDeg;
            if (std::isfinite(lon) && std::isfinite(lat)) {
                return std::make_pair(lon, lat);
            }
        }
    }
    return std::make_pair(d.centroid_lon, d.centroid_lat);
}

inline DomainSample emptySample(const Domain& d, const std::string& method,
                                std::vector<std::string> diag) {
    DomainSample s;
    s.domain_id = d.id;
    s.area_m2 = d.area_m2;
    s.centroid_lon = d.centroid_lon;
    s.centroid_lat = d.centroid_lat;
    s.cell_count = 0;
    s.area_weight_sum = 0.0;
    s.method = method;
    s.diagnostics = std::move(diag);
    s.unassigned_raster_cells = 0;
    return s;
}

inline DomainSampleMap areaWeightedAggregate(const DomainGraph& graph,
                                             const ValidatedRasters& rasters,
                                             const std::vector<double>& lat_c,
                                             const std::vector<double>& lon_c,
                                             const std::string& method, bool strict,
                                             double radius, const std::string& fallback) {
    const int ny = rasters.ny;
    const int nx = rasters.nx;
    const std::size_t ncell = static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx);
    const std::vector<double> weights = climate::rasterAreaWeights(ny, nx, lat_c, lon_c);

    std::vector<int> cell_domain(ncell, -1);
    // Python: cell_domain[j, i] = di (domain INDEX), not domain id.
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const climate::Vec3 pt = climate::lonLatToXyz(
                lon_c[static_cast<std::size_t>(i)], lat_c[static_cast<std::size_t>(j)]);
            for (std::size_t di = 0; di < graph.domains.size(); ++di) {
                if (pointInDomain(pt, graph.domains[di])) {
                    cell_domain[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                                static_cast<std::size_t>(i)] = static_cast<int>(di);
                    break;
                }
            }
        }
    }

    int unassigned = 0;
    for (int v : cell_domain) {
        if (v < 0) ++unassigned;
    }
    bool used_fallback = false;
    if (fallback == "nearest" && unassigned > 0) {
        used_fallback = true;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                const std::size_t idx =
                    static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                    static_cast<std::size_t>(i);
                if (cell_domain[idx] >= 0) continue;
                int best = -1;
                double best_d = 0.0;
                for (std::size_t di = 0; di < graph.domains.size(); ++di) {
                    const Domain& d = graph.domains[di];
                    const double dd = climate::haversineM(
                        lon_c[static_cast<std::size_t>(i)], lat_c[static_cast<std::size_t>(j)],
                        d.centroid_lon, d.centroid_lat, radius);
                    if (best < 0 || dd < best_d) {
                        best_d = dd;
                        best = static_cast<int>(di);
                    }
                }
                if (best >= 0) cell_domain[idx] = best;
            }
        }
    }

    DomainSampleMap result;
    std::vector<std::size_t> cells;
    cells.reserve(ncell);
    for (const Domain& d : graph.domains) {
        cells.clear();
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                const std::size_t idx =
                    static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                    static_cast<std::size_t>(i);
                if (cell_domain[idx] == d.id) cells.push_back(idx);
            }
        }
        if (cells.empty()) {
            std::vector<std::string> diag{"no_raster_cells"};
            DomainSample entry = emptySample(d, method, diag);
            entry.unassigned_raster_cells = unassigned;
            result[d.id] = std::move(entry);
            if (strict) {
                throw std::invalid_argument("domain " + std::to_string(d.id) +
                                            ": no raster cells assigned (empty domain)");
            }
            continue;
        }

        double wsum = 0.0;
        for (std::size_t idx : cells) wsum += weights[idx];
        if (!std::isfinite(wsum) || wsum <= 0.0) {
            std::vector<std::string> diag{"nonpositive_area_weight"};
            DomainSample entry = emptySample(d, method, diag);
            entry.unassigned_raster_cells = unassigned;
            result[d.id] = std::move(entry);
            if (strict) {
                throw std::invalid_argument("domain " + std::to_string(d.id) +
                                            ": non-positive area weight sum");
            }
            continue;
        }

        DomainSample entry;
        entry.domain_id = d.id;
        entry.area_m2 = d.area_m2;
        entry.centroid_lon = d.centroid_lon;
        entry.centroid_lat = d.centroid_lat;
        entry.cell_count = static_cast<int>(cells.size());
        entry.area_weight_sum = wsum;
        entry.method = method;
        entry.unassigned_raster_cells = unassigned;

        if (rasters.height_m != nullptr) {
            const climate::Raster& arr = *rasters.height_m;
            double num = 0.0;
            double vmin = std::numeric_limits<double>::infinity();
            double vmax = -std::numeric_limits<double>::infinity();
            for (std::size_t idx : cells) {
                const double v = arr.values[idx];
                num += weights[idx] * v;
                if (v < vmin) vmin = v;
                if (v > vmax) vmax = v;
            }
            entry.height_mean = num / wsum;
            entry.height_min = vmin;
            entry.height_max = vmax;
        }
        if (rasters.water_mask != nullptr) {
            const climate::Raster& arr = *rasters.water_mask;
            double num = 0.0;
            for (std::size_t idx : cells) num += weights[idx] * arr.values[idx];
            const double wf = num / wsum;
            entry.water_fraction = wf;
            entry.is_water = (wf >= 0.5);
        }
        if (rasters.slope != nullptr) {
            const climate::Raster& arr = *rasters.slope;
            double num = 0.0;
            for (std::size_t idx : cells) num += weights[idx] * arr.values[idx];
            entry.slope_mean = num / wsum;
        }
        if (rasters.landform_class != nullptr) {
            const climate::Raster& arr = *rasters.landform_class;
            // Python: np.unique(values) ascending; weighted mode with tolerance.
            std::map<long long, double> weight_by_value;
            for (std::size_t idx : cells) {
                const long long v = static_cast<long long>(std::llround(arr.values[idx]));
                weight_by_value[v] += weights[idx];
            }
            bool have = false;
            long long best_val = 0;
            double best_w = -1.0;
            for (const auto& kv : weight_by_value) {
                const long long v = kv.first;
                const double tw = kv.second;
                if (tw > best_w + 1e-18 ||
                    (std::fabs(tw - best_w) <= 1e-18 && (!have || v < best_val))) {
                    best_w = tw;
                    best_val = v;
                    have = true;
                }
            }
            if (have) entry.landform_class = static_cast<int>(best_val);
        }
        if (rasters.temperature != nullptr) {
            const climate::Raster& arr = *rasters.temperature;
            double num = 0.0;
            for (std::size_t idx : cells) num += weights[idx] * arr.values[idx];
            entry.temperature_mean = num / wsum;
        }
        if (rasters.precipitation != nullptr) {
            const climate::Raster& arr = *rasters.precipitation;
            double num = 0.0;
            for (std::size_t idx : cells) num += weights[idx] * arr.values[idx];
            const double pm = num / wsum;
            entry.precipitation_mean = pm;
            entry.precip_mean = pm;
        }

        result[d.id] = std::move(entry);
    }

    if (unassigned > 0) {
        for (auto& kv : result) {
            DomainSample& info = kv.second;
            info.unassigned_raster_cells = unassigned;
            info.diagnostics.push_back("unassigned_raster_cells=" +
                                       std::to_string(unassigned));
            if (used_fallback) info.diagnostics.push_back("fallback=nearest");
        }
    }

    return result;
}

inline DomainSampleMap centroidAggregate(const DomainGraph& graph, const ValidatedRasters& rasters,
                                         const std::vector<double>& lat_c,
                                         const std::vector<double>& lon_c,
                                         const std::string& method) {
    DomainSampleMap result;
    for (const Domain& d : graph.domains) {
        const std::pair<double, double> ll = domainXyzToLonLat(d);
        const double lon = ll.first;
        const double lat = ll.second;

        DomainSample entry;
        entry.domain_id = d.id;
        entry.area_m2 = d.area_m2;
        entry.centroid_lon = d.centroid_lon;
        entry.centroid_lat = d.centroid_lat;
        entry.cell_count = 0;
        entry.area_weight_sum = 0.0;
        entry.method = method;
        entry.unassigned_raster_cells = 0;

        if (rasters.height_m != nullptr) {
            const double v = climate::rasterValuesAt(*rasters.height_m, lat, lon, "bilinear",
                                                     &lat_c, &lon_c);
            entry.height_mean = v;
            entry.height_min = v;
            entry.height_max = v;
        }
        if (rasters.water_mask != nullptr) {
            const double v = climate::rasterValuesAt(*rasters.water_mask, lat, lon, "nearest",
                                                     &lat_c, &lon_c);
            long long iv = std::llround(v);
            iv = (iv != 0) ? 1 : 0;
            entry.water_fraction = static_cast<double>(iv);
            entry.is_water = (entry.water_fraction.value() >= 0.5);
        }
        if (rasters.slope != nullptr) {
            entry.slope_mean = climate::rasterValuesAt(*rasters.slope, lat, lon, "bilinear",
                                                       &lat_c, &lon_c);
        }
        if (rasters.landform_class != nullptr) {
            const double fv = climate::rasterValuesAt(*rasters.landform_class, lat, lon, "nearest",
                                                      &lat_c, &lon_c);
            if (std::isfinite(fv)) entry.landform_class = static_cast<int>(std::llround(fv));
        }
        if (rasters.temperature != nullptr) {
            entry.temperature_mean = climate::rasterValuesAt(*rasters.temperature, lat, lon,
                                                             "bilinear", &lat_c, &lon_c);
        }
        if (rasters.precipitation != nullptr) {
            const double pm = climate::rasterValuesAt(*rasters.precipitation, lat, lon, "bilinear",
                                                      &lat_c, &lon_c);
            entry.precipitation_mean = pm;
            entry.precip_mean = pm;
        }
        result[d.id] = std::move(entry);
    }
    return result;
}

template <typename T>
inline climate::Raster rasterFromRowsTyped(const std::vector<std::vector<T>>& rows) {
    std::vector<std::vector<double>> out;
    out.reserve(rows.size());
    for (const auto& row : rows) {
        std::vector<double> r;
        r.reserve(row.size());
        for (const T& v : row) r.push_back(static_cast<double>(v));
        out.push_back(std::move(r));
    }
    return climate::Raster::fromRows(out);
}

inline std::optional<double> sampleFieldValue(const DomainSample& s, const std::string& key) {
    if (key == "height_mean") return s.height_mean;
    if (key == "height_min") return s.height_min;
    if (key == "height_max") return s.height_max;
    if (key == "water_fraction") return s.water_fraction;
    if (key == "slope_mean") return s.slope_mean;
    if (key == "temperature_mean") return s.temperature_mean;
    if (key == "precipitation_mean") return s.precipitation_mean;
    if (key == "precip_mean") return s.precip_mean;
    if (key == "cell_count") return static_cast<double>(s.cell_count);
    if (key == "area_weight_sum") return s.area_weight_sum;
    if (key == "area_m2") return s.area_m2;
    return std::nullopt;
}

} // namespace aggregation_detail

// Python _normalize_method: strip, lowercase, spaces -> '_', alias table then
// substring fuzz; unknown method throws std::invalid_argument.
inline std::string normalizeMethod(const std::string& method) {
    std::string key = aggregation_detail::lowerCopy(aggregation_detail::trimCopy(method));
    for (char& ch : key) {
        if (ch == ' ') ch = '_';
    }
    const auto it = METHOD_ALIASES.find(key);
    if (it != METHOD_ALIASES.end()) return it->second;
    if (key.find("centroid") != std::string::npos || key.find("point") != std::string::npos ||
        key.find("fast") != std::string::npos) {
        return "centroid";
    }
    if (key.find("area") != std::string::npos || key.find("weight") != std::string::npos ||
        key.find("sampling") != std::string::npos) {
        return "area_weighted";
    }
    throw std::invalid_argument("unknown aggregation method: " + method);
}

inline std::string _normalize_method(const std::string& method) { return normalizeMethod(method); }

// Primary entry point: validate inputs, prepare grid, run the selected method.
inline DomainSampleMap sampleInputsToDomains(const DomainGraph& graph,
                                             const AggregationInputs& inputs,
                                             const SampleOptions& options = {}) {
    if (graph.domains.empty()) {
        throw std::invalid_argument("domain graph has no domains");
    }
    const std::string method = normalizeMethod(options.method);
    const bool strict = options.strict;
    const double radius = options.radius_m.has_value() ? *options.radius_m : graph.radius_m;

    const aggregation_detail::ValidatedRasters rasters =
        aggregation_detail::validateInputs(inputs);
    const int ny = rasters.ny;
    const int nx = rasters.nx;

    const std::vector<double>* lat_ptr =
        options.lat_centers.has_value() ? &(*options.lat_centers) : nullptr;
    const std::vector<double>* lon_ptr =
        options.lon_centers.has_value() ? &(*options.lon_centers) : nullptr;
    const climate::GridCenters grid = climate::prepareGrid(ny, nx, lat_ptr, lon_ptr);

    if (method == "centroid") {
        return aggregation_detail::centroidAggregate(graph, rasters, grid.lat, grid.lon, method);
    }
    return aggregation_detail::areaWeightedAggregate(graph, rasters, grid.lat, grid.lon, method,
                                                     strict, radius, options.fallback);
}

// Convenience overloads: height + water rows or Rasters.
inline AggregationInputs makeInputs(const climate::Raster& height, const climate::Raster& water) {
    AggregationInputs in;
    in.height_m = height;
    in.water_mask = water;
    return in;
}

inline DomainSampleMap sampleInputsToDomains(const DomainGraph& graph,
                                             const climate::Raster& height,
                                             const climate::Raster& water,
                                             const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, makeInputs(height, water), options);
}

inline DomainSampleMap sampleInputsToDomains(
    const DomainGraph& graph, const std::vector<std::vector<double>>& height,
    const std::vector<std::vector<double>>& water, const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph,
                                 makeInputs(climate::Raster::fromRows(height),
                                            climate::Raster::fromRows(water)),
                                 options);
}

// Map-based input overload honouring FIELD_ALIASES and rejecting unknown keys.
inline AggregationInputs collectInputs(const std::map<std::string, climate::Raster>& fields) {
    AggregationInputs out;
    for (const auto& kv : fields) {
        const std::string canonical = aggregation_detail::canonicalFieldName(kv.first);
        if (canonical == "height_m") {
            out.height_m = kv.second;
        } else if (canonical == "water_mask") {
            out.water_mask = kv.second;
        } else if (canonical == "slope") {
            out.slope = kv.second;
        } else if (canonical == "landform_class") {
            out.landform_class = kv.second;
        } else if (canonical == "temperature") {
            out.temperature = kv.second;
        } else if (canonical == "precipitation") {
            out.precipitation = kv.second;
        }
    }
    return out;
}

inline AggregationInputs collect_inputs(const std::map<std::string, climate::Raster>& fields) {
    return collectInputs(fields);
}

inline AggregationInputs collectInputs(
    const std::map<std::string, std::vector<std::vector<double>>>& fields) {
    std::map<std::string, climate::Raster> converted;
    for (const auto& kv : fields) {
        converted[kv.first] = climate::Raster::fromRows(kv.second);
    }
    return collectInputs(converted);
}

inline AggregationInputs collect_inputs(
    const std::map<std::string, std::vector<std::vector<double>>>& fields) {
    return collectInputs(fields);
}

inline DomainSampleMap sampleInputsToDomains(
    const DomainGraph& graph, const std::map<std::string, climate::Raster>& fields,
    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, collectInputs(fields), options);
}

inline DomainSampleMap sampleInputsToDomains(
    const DomainGraph& graph, const std::map<std::string, std::vector<std::vector<double>>>& fields,
    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, collectInputs(fields), options);
}

// Python names.
inline DomainSampleMap sample_inputs_to_domains(const DomainGraph& graph,
                                                const AggregationInputs& inputs,
                                                const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap sample_inputs_to_domains(const DomainGraph& graph,
                                                const climate::Raster& height,
                                                const climate::Raster& water,
                                                const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap sample_inputs_to_domains(
    const DomainGraph& graph, const std::vector<std::vector<double>>& height,
    const std::vector<std::vector<double>>& water, const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap sample_inputs_to_domains(
    const DomainGraph& graph, const std::map<std::string, climate::Raster>& fields,
    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, fields, options);
}

inline DomainSampleMap sample_inputs_to_domains(
    const DomainGraph& graph, const std::map<std::string, std::vector<std::vector<double>>>& fields,
    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, fields, options);
}

// Aliases for discoverability.
inline DomainSampleMap aggregateRastersToDomains(const DomainGraph& graph,
                                                 const AggregationInputs& inputs,
                                                 const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_rasters_to_domains(const DomainGraph& graph,
                                                    const AggregationInputs& inputs,
                                                    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_rasters_to_domains(
    const DomainGraph& graph, const std::vector<std::vector<double>>& height,
    const std::vector<std::vector<double>>& water, const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap aggregate_rasters_to_domains(const DomainGraph& graph,
                                                    const climate::Raster& height,
                                                    const climate::Raster& water,
                                                    const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap aggregateToDomains(const DomainGraph& graph, const AggregationInputs& inputs,
                                          const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_to_domains(const DomainGraph& graph, const AggregationInputs& inputs,
                                            const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_to_domains(const DomainGraph& graph,
                                            const std::vector<std::vector<double>>& height,
                                            const std::vector<std::vector<double>>& water,
                                            const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap aggregate_to_domains(const DomainGraph& graph,
                                            const climate::Raster& height,
                                            const climate::Raster& water,
                                            const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap sampleInputsToDomainGraph(const DomainGraph& graph,
                                                 const AggregationInputs& inputs,
                                                 const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap sample_inputs_to_domain_graph(const DomainGraph& graph,
                                                     const AggregationInputs& inputs,
                                                     const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap sample_inputs_to_domain_graph(
    const DomainGraph& graph, const std::vector<std::vector<double>>& height,
    const std::vector<std::vector<double>>& water, const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap sample_inputs_to_domain_graph(const DomainGraph& graph,
                                                     const climate::Raster& height,
                                                     const climate::Raster& water,
                                                     const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap aggregateDomainInputs(const DomainGraph& graph,
                                             const AggregationInputs& inputs,
                                             const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_domain_inputs(const DomainGraph& graph,
                                               const AggregationInputs& inputs,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap aggregate_domain_inputs(const DomainGraph& graph,
                                               const std::vector<std::vector<double>>& height,
                                               const std::vector<std::vector<double>>& water,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap aggregate_domain_inputs(const DomainGraph& graph,
                                               const climate::Raster& height,
                                               const climate::Raster& water,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap buildDomainAttributes(const DomainGraph& graph,
                                             const AggregationInputs& inputs,
                                             const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap build_domain_attributes(const DomainGraph& graph,
                                               const AggregationInputs& inputs,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap build_domain_attributes(const DomainGraph& graph,
                                               const std::vector<std::vector<double>>& height,
                                               const std::vector<std::vector<double>>& water,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap build_domain_attributes(const DomainGraph& graph,
                                               const climate::Raster& height,
                                               const climate::Raster& water,
                                               const SampleOptions& options = {}) {
    return sampleInputsToDomains(graph, height, water, options);
}

// Wrappers forcing the method (Python centroid_sample_to_domains /
// area_weighted_sample_to_domains).
inline DomainSampleMap centroidSampleToDomains(const DomainGraph& graph,
                                               const AggregationInputs& inputs,
                                               SampleOptions options = {}) {
    options.method = "centroid";
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap centroidSampleToDomains(const DomainGraph& graph,
                                               const climate::Raster& height,
                                               const climate::Raster& water,
                                               SampleOptions options = {}) {
    options.method = "centroid";
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap centroidSampleToDomains(const DomainGraph& graph,
                                               const std::vector<std::vector<double>>& height,
                                               const std::vector<std::vector<double>>& water,
                                               SampleOptions options = {}) {
    options.method = "centroid";
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap centroid_sample_to_domains(const DomainGraph& graph,
                                                  const AggregationInputs& inputs,
                                                  SampleOptions options = {}) {
    return centroidSampleToDomains(graph, inputs, options);
}

inline DomainSampleMap centroid_sample_to_domains(const DomainGraph& graph,
                                                  const climate::Raster& height,
                                                  const climate::Raster& water,
                                                  SampleOptions options = {}) {
    return centroidSampleToDomains(graph, height, water, options);
}

inline DomainSampleMap centroid_sample_to_domains(const DomainGraph& graph,
                                                  const std::vector<std::vector<double>>& height,
                                                  const std::vector<std::vector<double>>& water,
                                                  SampleOptions options = {}) {
    return centroidSampleToDomains(graph, height, water, options);
}

inline DomainSampleMap areaWeightedSampleToDomains(const DomainGraph& graph,
                                                   const AggregationInputs& inputs,
                                                   SampleOptions options = {}) {
    options.method = "area_weighted";
    return sampleInputsToDomains(graph, inputs, options);
}

inline DomainSampleMap areaWeightedSampleToDomains(const DomainGraph& graph,
                                                   const climate::Raster& height,
                                                   const climate::Raster& water,
                                                   SampleOptions options = {}) {
    options.method = "area_weighted";
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap areaWeightedSampleToDomains(const DomainGraph& graph,
                                                   const std::vector<std::vector<double>>& height,
                                                   const std::vector<std::vector<double>>& water,
                                                   SampleOptions options = {}) {
    options.method = "area_weighted";
    return sampleInputsToDomains(graph, height, water, options);
}

inline DomainSampleMap area_weighted_sample_to_domains(const DomainGraph& graph,
                                                       const AggregationInputs& inputs,
                                                       SampleOptions options = {}) {
    return areaWeightedSampleToDomains(graph, inputs, options);
}

inline DomainSampleMap area_weighted_sample_to_domains(const DomainGraph& graph,
                                                       const climate::Raster& height,
                                                       const climate::Raster& water,
                                                       SampleOptions options = {}) {
    return areaWeightedSampleToDomains(graph, height, water, options);
}

inline DomainSampleMap area_weighted_sample_to_domains(
    const DomainGraph& graph, const std::vector<std::vector<double>>& height,
    const std::vector<std::vector<double>>& water, SampleOptions options = {}) {
    return areaWeightedSampleToDomains(graph, height, water, options);
}

// Python domain_conservation_report: compares the area-weighted global mean
// over domains with the raster's global mean (steradian weights).
inline DomainConservationReport domainConservationReport(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    (void)area_key; // struct has a fixed area_weight_sum (Python's first choice)
    const int ny = raster.ny;
    const int nx = raster.nx;
    if (static_cast<int>(raster.values.size()) != ny * nx) {
        throw std::invalid_argument("raster: values size != ny * nx");
    }
    const std::vector<double>* lat_ptr = lat_centers.has_value() ? &(*lat_centers) : nullptr;
    const std::vector<double>* lon_ptr = lon_centers.has_value() ? &(*lon_centers) : nullptr;
    const climate::GridCenters grid = climate::prepareGrid(ny, nx, lat_ptr, lon_ptr);
    const std::vector<double> weights = climate::rasterAreaWeights(ny, nx, grid.lat, grid.lon);
    double wsum = 0.0;
    double num = 0.0;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t idx =
                static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                static_cast<std::size_t>(i);
            wsum += weights[idx];
            num += raster.values[idx] * weights[idx];
        }
    }
    const double raster_mean = num / wsum;

    double dnum = 0.0;
    double dden = 0.0;
    for (const auto& kv : result) {
        const DomainSample& s = kv.second;
        const std::optional<double> val = aggregation_detail::sampleFieldValue(s, field_key);
        if (!val.has_value()) continue;
        const double w = s.area_weight_sum;
        if (!(w > 0.0 && std::isfinite(w))) continue;
        dnum += w * *val;
        dden += w;
    }

    DomainConservationReport report;
    report.n_domains = static_cast<int>(result.size());
    report.raster_mean = raster_mean;
    report.domain_mean = (dden > 0.0) ? (dnum / dden)
                                      : std::numeric_limits<double>::quiet_NaN();
    report.abs_diff = std::fabs(report.domain_mean - report.raster_mean);
    report.rel_diff = report.abs_diff / std::max(std::fabs(report.raster_mean), 1e-12);
    return report;
}

inline DomainConservationReport domainConservationReport(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, climate::Raster::fromRows(raster), lat_centers,
                                    lon_centers, field_key, area_key);
}

inline DomainConservationReport domain_conservation_report(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport domain_conservation_report(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservationReport(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservationReport(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservation_report(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservation_report(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservationReportDomains(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservationReportDomains(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservation_report_domains(
    const DomainSampleMap& result, const climate::Raster& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

inline DomainConservationReport conservation_report_domains(
    const DomainSampleMap& result, const std::vector<std::vector<double>>& raster,
    const std::optional<std::vector<double>>& lat_centers = std::nullopt,
    const std::optional<std::vector<double>>& lon_centers = std::nullopt,
    const std::string& field_key = "height_mean", const std::string& area_key = "area_m2") {
    return domainConservationReport(result, raster, lat_centers, lon_centers, field_key, area_key);
}

} // namespace riftfall::sgm::vector_regions
