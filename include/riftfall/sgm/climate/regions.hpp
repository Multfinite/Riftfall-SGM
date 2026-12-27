#pragma once

// climate/regions.hpp
// PORT of planetgen/climate/regions.py (T05, deterministic).
//
// Builds connected regions of mesh cells with the same class code and
// labels the original cells back by region id. Source of truth:
//   tools/planet-gen/planetgen/climate/regions.py
// Python tests (checks ported/adapted):
//   tools/planet-gen/tests/test_climate_classify_mesh.py (regions section)
//
// Ported 1:1 (semantics preserved):
//   _mesh_cells / _mesh_neighbors / _cell_metrics / _copy_polygon
//   _normalize_lon / _region_center
//   build_regions(mesh, codes, include_polygons, min_cells)
//   merge_regions == build_regions (alias)
//   region_labels(regions, n_cells)
//
// [G] Simplifications / C++ notes (documented deviations):
//   1. Codes are accepted as std::vector<int> (also any integral vector via
//      the templated overload). Python accepts any integer ndarray.
//   2. Region is a plain struct (not a dict). Fields mirror the Python
//      dict keys: id, class_code, min_cell_id, cells, n_cells, area_m2,
//      center_lon/center_lat (center dict flattened for C++ ergonomics) and
//      polygon. toJson() emits the Python-compatible shape with nested
//      center {"lon","lat"} and GeoJSON-like polygon [[[lon,lat],...]].
//      has_polygon is false when include_polygons==false (polygon empty).
//   3. region_labels returns std::vector<int64_t> filled with -1 (like
//      numpy int64). Validation errors throw std::invalid_argument (Python
//      ValueError).
//   4. Polygon validation/copy matches Python: closed ring (first==last),
//      finite coords, points as [lon,lat] pairs, at least 4 points/ring.
//      The MultiPolygon structure is vector<PolygonPiece> (Piece=vector<Ring>,
//      Ring=vector<LonLat>) as used by climate::Mesh.
//   5. Deterministic: cells visited in 0..N-1 order, neighbor scan in the
//      sorted neighbor list, component cells sorted, regions ordered by
//      first seen (min cell id) and ids renumbered 0..R-1 after min_cells
//      filtering. Area sum is accumulated in that fixed (sorted cell id)
//      order (matches Python math.fsum order of the generator).
//   6. No floating nondeterminism: center uses double atan2/asin/cos/sin
//      same as Python; normalizeLon matches wrap into [-180,180) with
//      180 -> -180.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::climate {

inline constexpr const char* REGIONS_SCHEMA = "planet.climate-regions/1";
inline constexpr int REGIONS_VERSION = 1;

struct RegionCenter {
    double lon = 0.0;
    double lat = 0.0;
};

struct Region {
    int id = 0;
    int class_code = 0;
    int min_cell_id = 0;
    std::vector<int> cells;
    int n_cells = 0;
    double area_m2 = 0.0;
    RegionCenter center;
    std::vector<vector_regions::PolygonPiece> polygon;
    bool has_polygon = false;

    worldsim::JsonValue toJson() const {
        worldsim::JsonValue r(worldsim::JsonObject{});
        r.set("id", id);
        r.set("class_code", class_code);
        r.set("min_cell_id", min_cell_id);
        worldsim::JsonArray cells_arr;
        for (int c : cells) cells_arr.push_back(c);
        r.set("cells", worldsim::JsonValue(std::move(cells_arr)));
        r.set("n_cells", n_cells);
        r.set("area_m2", area_m2);
        worldsim::JsonValue cobj(worldsim::JsonObject{});
        cobj.set("lon", center.lon);
        cobj.set("lat", center.lat);
        r.set("center", cobj);
        if (has_polygon) {
            worldsim::JsonArray poly;
            for (const auto& piece : polygon) {
                worldsim::JsonArray piece_arr;
                for (const auto& ring : piece) {
                    worldsim::JsonArray ring_arr;
                    for (const auto& pt : ring) {
                        worldsim::JsonArray ptarr;
                        ptarr.push_back(pt.lon);
                        ptarr.push_back(pt.lat);
                        ring_arr.push_back(worldsim::JsonValue(std::move(ptarr)));
                    }
                    piece_arr.push_back(worldsim::JsonValue(std::move(ring_arr)));
                }
                poly.push_back(worldsim::JsonValue(std::move(piece_arr)));
            }
            r.set("polygon", worldsim::JsonValue(std::move(poly)));
        }
        return r;
    }
    worldsim::JsonValue to_json() const { return toJson(); }
};

namespace detail_regions {

inline double normalizeLon(double lon) {
    double v = std::fmod(static_cast<double>(lon) + 180.0, 360.0);
    if (v < 0.0) v += 360.0;
    v -= 180.0;
    if (v == 180.0) v = -180.0;
    return v;
}

inline void meshCellsCheck(const Mesh& mesh) {
    const auto& cells = mesh.cells;
    if (cells.empty()) {
        throw std::invalid_argument("regions: mesh has no cells");
    }
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& cell = cells[i];
        if (cell.id != static_cast<int>(i)) {
            throw std::invalid_argument(
                "regions: mesh.cells[" + std::to_string(i) + "].id=" + std::to_string(cell.id) +
                " != " + std::to_string(i) + " (contract: id == index)");
        }
    }
}

inline std::vector<std::vector<int>> meshNeighbors(const Mesh& mesh) {
    const int n = static_cast<int>(mesh.cells.size());
    std::vector<std::vector<int>> rows;
    rows.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const Cell& cell = mesh.cells[static_cast<std::size_t>(i)];
        std::vector<int> row;
        row.reserve(cell.neighbors.size());
        std::vector<char> seen(static_cast<std::size_t>(n), 0);
        for (std::size_t k = 0; k < cell.neighbors.size(); ++k) {
            const int j = cell.neighbors[k];
            if (j < 0 || j >= n) {
                throw std::invalid_argument(
                    "regions: neighbors[" + std::to_string(i) + "] value " + std::to_string(j) +
                    " out of [0, " + std::to_string(n - 1) + "]");
            }
            if (j == i) {
                throw std::invalid_argument(
                    "regions: neighbors[" + std::to_string(i) + "] contains self id " + std::to_string(i));
            }
            if (seen[static_cast<std::size_t>(j)] != 0) {
                throw std::invalid_argument(
                    "regions: neighbors[" + std::to_string(i) + "] contains duplicate " + std::to_string(j));
            }
            seen[static_cast<std::size_t>(j)] = 1;
            row.push_back(j);
        }
        std::sort(row.begin(), row.end());
        rows[static_cast<std::size_t>(i)] = std::move(row);
    }
    // symmetry check
    for (int i = 0; i < n; ++i) {
        const auto& row = rows[static_cast<std::size_t>(i)];
        for (int j : row) {
            const auto& back = rows[static_cast<std::size_t>(j)];
            if (!std::binary_search(back.begin(), back.end(), i)) {
                throw std::invalid_argument(
                    "regions: asymmetric neighbors: (" + std::to_string(i) + ", " + std::to_string(j) + ")");
            }
        }
    }
    return rows;
}

struct CellMetrics {
    std::vector<double> areas;
    std::vector<double> lats;
    std::vector<double> lons;
};

inline CellMetrics cellMetrics(const Mesh& mesh) {
    const int n = static_cast<int>(mesh.cells.size());
    CellMetrics m;
    m.areas.assign(static_cast<std::size_t>(n), 0.0);
    m.lats.assign(static_cast<std::size_t>(n), 0.0);
    m.lons.assign(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const Cell& cell = mesh.cells[static_cast<std::size_t>(i)];
        const double a = cell.area_m2;
        const double lat = cell.center_lat;
        const double lon = cell.center_lon;
        if (!std::isfinite(a) || a <= 0.0) {
            throw std::invalid_argument(
                "regions: mesh.cells[" + std::to_string(i) + "].area_m2 must be finite > 0");
        }
        if (!std::isfinite(lat) || !std::isfinite(lon)) {
            throw std::invalid_argument(
                "regions: mesh.cells[" + std::to_string(i) + "] center_lat/center_lon must be finite");
        }
        if (lat < -90.0 || lat > 90.0) {
            throw std::invalid_argument(
                "regions: mesh.cells[" + std::to_string(i) + "].center_lat out of [-90, 90]");
        }
        m.areas[static_cast<std::size_t>(i)] = a;
        m.lats[static_cast<std::size_t>(i)] = lat;
        m.lons[static_cast<std::size_t>(i)] = lon;
    }
    return m;
}

inline std::vector<vector_regions::PolygonPiece> copyPolygon(
        const std::vector<vector_regions::PolygonPiece>& polygon, int cell_id) {
    if (polygon.empty()) {
        throw std::invalid_argument(
            "regions: mesh.cells[" + std::to_string(cell_id) + "].polygon is empty/not a list");
    }
    std::vector<vector_regions::PolygonPiece> out;
    out.reserve(polygon.size());
    for (const auto& piece : polygon) {
        if (piece.empty()) {
            throw std::invalid_argument(
                "regions: mesh.cells[" + std::to_string(cell_id) + "].polygon has empty piece");
        }
        vector_regions::PolygonPiece out_piece;
        out_piece.reserve(piece.size());
        for (const auto& ring : piece) {
            if (ring.size() < 4) {
                throw std::invalid_argument(
                    "regions: mesh.cells[" + std::to_string(cell_id) + "].polygon ring must have >= 4 points");
            }
            vector_regions::Ring out_ring;
            out_ring.reserve(ring.size());
            for (const auto& pt : ring) {
                const double lon = static_cast<double>(pt.lon);
                const double lat = static_cast<double>(pt.lat);
                if (!std::isfinite(lon) || !std::isfinite(lat)) {
                    throw std::invalid_argument(
                        "regions: mesh.cells[" + std::to_string(cell_id) + "].polygon has non-finite coords");
                }
                out_ring.push_back(vector_regions::LonLat{lon, lat});
            }
            if ((out_ring.front().lon != out_ring.back().lon) ||
                (out_ring.front().lat != out_ring.back().lat)) {
                throw std::invalid_argument(
                    "regions: mesh.cells[" + std::to_string(cell_id) + "].polygon ring is not closed");
            }
            out_piece.push_back(std::move(out_ring));
        }
        out.push_back(std::move(out_piece));
    }
    return out;
}

inline RegionCenter regionCenter(const std::vector<int>& cell_ids,
                                 const std::vector<double>& areas,
                                 const std::vector<double>& lats,
                                 const std::vector<double>& lons) {
    double sx = 0.0;
    double sy = 0.0;
    double sz = 0.0;
    for (int i : cell_ids) {
        const std::size_t idx = static_cast<std::size_t>(i);
        const double lat_r = lats[idx] * (kPi / 180.0);
        const double lon_r = lons[idx] * (kPi / 180.0);
        const double cl = std::cos(lat_r);
        const double w = areas[idx];
        sx += w * cl * std::cos(lon_r);
        sy += w * cl * std::sin(lon_r);
        sz += w * std::sin(lat_r);
    }
    const double norm = std::sqrt(sx * sx + sy * sy + sz * sz);
    if (norm <= 0.0) {
        const std::size_t first = static_cast<std::size_t>(cell_ids.front());
        RegionCenter c;
        c.lon = normalizeLon(lons[first]);
        c.lat = lats[first];
        return c;
    }
    const double x = sx / norm;
    const double y = sy / norm;
    const double z = sz / norm;
    RegionCenter c;
    c.lon = normalizeLon(std::atan2(y, x) * (180.0 / kPi));
    c.lat = std::asin(std::max(-1.0, std::min(1.0, z))) * (180.0 / kPi);
    return c;
}

inline double sumAreaDeterministic(const std::vector<int>& cell_ids, const std::vector<double>& areas) {
    // Deterministic order: cell_ids is already sorted ascending (component order).
    double s = 0.0;
    for (int i : cell_ids) s += areas[static_cast<std::size_t>(i)];
    return s;
}

} // namespace detail_regions

inline std::vector<Region> buildRegions(
        const Mesh& mesh,
        const std::vector<int>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    detail_regions::meshCellsCheck(mesh);
    const int n = static_cast<int>(mesh.cells.size());
    if (min_cells < 1) {
        throw std::invalid_argument("min_cells must be an integer >= 1");
    }
    if (static_cast<int>(codes.size()) != n) {
        throw std::invalid_argument(
            "codes: expected shape (" + std::to_string(n) + ",), got (" + std::to_string(codes.size()) + ")");
    }
    const std::vector<std::vector<int>> neighbors = detail_regions::meshNeighbors(mesh);
    const detail_regions::CellMetrics metrics = detail_regions::cellMetrics(mesh);

    std::vector<std::vector<vector_regions::PolygonPiece>> polygons;
    if (include_polygons) {
        polygons.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            polygons[static_cast<std::size_t>(i)] = detail_regions::copyPolygon(
                mesh.cells[static_cast<std::size_t>(i)].polygon, i);
        }
    }

    std::vector<Region> regions;
    regions.clear();
    std::vector<char> visited(static_cast<std::size_t>(n), 0);
    std::vector<int> stack;
    stack.reserve(static_cast<std::size_t>(n));
    for (int start = 0; start < n; ++start) {
        if (visited[static_cast<std::size_t>(start)] != 0) continue;
        const int klass = codes[static_cast<std::size_t>(start)];
        visited[static_cast<std::size_t>(start)] = 1;
        stack.clear();
        stack.push_back(start);
        std::vector<int> comp;
        comp.clear();
        while (!stack.empty()) {
            const int u = stack.back();
            stack.pop_back();
            comp.push_back(u);
            const auto& nbrs = neighbors[static_cast<std::size_t>(u)];
            for (int v : nbrs) {
                if (visited[static_cast<std::size_t>(v)] == 0 &&
                    codes[static_cast<std::size_t>(v)] == klass) {
                    visited[static_cast<std::size_t>(v)] = 1;
                    stack.push_back(v);
                }
            }
        }
        std::sort(comp.begin(), comp.end());
        if (static_cast<int>(comp.size()) < min_cells) continue;
        Region region;
        region.id = static_cast<int>(regions.size());
        region.class_code = klass;
        region.min_cell_id = comp.front();
        region.cells = comp;
        region.n_cells = static_cast<int>(comp.size());
        region.area_m2 = detail_regions::sumAreaDeterministic(comp, metrics.areas);
        region.center = detail_regions::regionCenter(comp, metrics.areas, metrics.lats, metrics.lons);
        if (include_polygons) {
            region.has_polygon = true;
            region.polygon.clear();
            // Reserve rough size not known; just append.
            for (int cid : comp) {
                const auto& src = polygons[static_cast<std::size_t>(cid)];
                region.polygon.insert(region.polygon.end(), src.begin(), src.end());
            }
        } else {
            region.has_polygon = false;
            region.polygon.clear();
        }
        regions.push_back(std::move(region));
    }
    return regions;
}

// Templated convenience overload for integral code vectors (e.g. vector<uint8_t>).
template <typename T, typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
inline std::vector<Region> buildRegions(
        const Mesh& mesh,
        const std::vector<T>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    std::vector<int> converted;
    converted.resize(codes.size());
    for (std::size_t i = 0; i < codes.size(); ++i) converted[i] = static_cast<int>(codes[i]);
    return buildRegions(mesh, converted, include_polygons, min_cells);
}

inline std::vector<Region> mergeRegions(
        const Mesh& mesh,
        const std::vector<int>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return buildRegions(mesh, codes, include_polygons, min_cells);
}

template <typename T, typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
inline std::vector<Region> mergeRegions(
        const Mesh& mesh,
        const std::vector<T>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return buildRegions(mesh, codes, include_polygons, min_cells);
}

// camelCase aliases
inline std::vector<Region> build_regions(
        const Mesh& mesh,
        const std::vector<int>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return buildRegions(mesh, codes, include_polygons, min_cells);
}
template <typename T, typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
inline std::vector<Region> build_regions(
        const Mesh& mesh,
        const std::vector<T>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return buildRegions(mesh, codes, include_polygons, min_cells);
}
inline std::vector<Region> merge_regions(
        const Mesh& mesh,
        const std::vector<int>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return mergeRegions(mesh, codes, include_polygons, min_cells);
}
template <typename T, typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
inline std::vector<Region> merge_regions(
        const Mesh& mesh,
        const std::vector<T>& codes,
        bool include_polygons = true,
        int min_cells = 1) {
    return mergeRegions(mesh, codes, include_polygons, min_cells);
}

inline std::vector<std::int64_t> regionLabels(const std::vector<Region>& regions, int n_cells) {
    if (n_cells < 0) {
        throw std::invalid_argument("n_cells must be an integer >= 0");
    }
    std::vector<std::int64_t> out(static_cast<std::size_t>(n_cells), static_cast<std::int64_t>(-1));
    std::vector<char> seen_id;
    // track seen ids (ids may be sparse? but in our build they are 0..R-1; still validate duplicates)
    // Use a small map-like check via sorted vector for determinism/simplicity.
    std::vector<int> seen_ids;
    seen_ids.clear();
    for (std::size_t pos = 0; pos < regions.size(); ++pos) {
        const Region& region = regions[pos];
        const int rid = region.id;
        if (std::find(seen_ids.begin(), seen_ids.end(), rid) != seen_ids.end()) {
            throw std::invalid_argument(
                "regions[" + std::to_string(pos) + "]: duplicate region id " + std::to_string(rid));
        }
        seen_ids.push_back(rid);
        for (std::size_t k = 0; k < region.cells.size(); ++k) {
            const int cid = region.cells[k];
            if (cid < 0 || cid >= n_cells) {
                throw std::invalid_argument(
                    "regions[" + std::to_string(pos) + "].cells: id " + std::to_string(cid) +
                    " out of [0, " + std::to_string(n_cells - 1) + "]");
            }
            if (out[static_cast<std::size_t>(cid)] != static_cast<std::int64_t>(-1)) {
                throw std::invalid_argument(
                    "regions[" + std::to_string(pos) + "].cells: cell " + std::to_string(cid) +
                    " already in another region");
            }
            out[static_cast<std::size_t>(cid)] = static_cast<std::int64_t>(rid);
        }
    }
    return out;
}

inline std::vector<std::int64_t> region_labels(const std::vector<Region>& regions, int n_cells) {
    return regionLabels(regions, n_cells);
}

} // namespace riftfall::sgm::climate
