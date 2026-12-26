#pragma once

// vector_regions/domain_graph.hpp
// PORT of planetgen/vector_regions/domain_graph.py (VEC-0/V1).
// Header-only, std-only, no spherely.
//
// Units: lon/lat are DEGREES on the sphere of radius `radius_m` meters
// (Python vector_regions convention; do NOT mix with core/CylCoord radians).
//
// DomainGraph::validate() mirrors the Python report 1:1: same checks, same
// boolean fields and the same error strings ("ids-not-sequential",
// "centroid-nonfinite:<id>", "edge-range:(a, b)", ...).
//
// [G] params/anchors/provenance are std::map<std::string,std::string> (typed
// minimal seam; schema codecs layer their own JSON on top).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"

namespace riftfall::sgm::vector_regions {

inline constexpr double EARTH_RADIUS_M = 6371000.0;
inline constexpr double AREA_REL_TOL = 1e-9;

struct LonLat {
    double lon = 0.0; // degrees [-180, 180]
    double lat = 0.0; // degrees [-90, 90]
};

// One closed ring of lon/lat points (first == last for conforming rings).
using Ring = std::vector<LonLat>;
// One polygon piece: [outer_ring, hole_ring...] (GeoJSON Polygon-like).
using PolygonPiece = std::vector<Ring>;
using LonLatPiece = PolygonPiece;

// Mirrors domain_graph.Domain (field names kept in snake_case).
struct Domain {
    int id = 0;
    double centroid_lon = 0.0;
    double centroid_lat = 0.0;
    double area_m2 = 0.0;
    std::vector<PolygonPiece> polygon;
    std::vector<int> neighbors;
    std::string kind = "unknown";
    std::optional<double> elevation_min_m;
    std::optional<double> elevation_max_m;
    std::optional<double> elevation_mean_m;
    std::optional<int> landform_class;
    std::optional<climate::Vec3> representative_xyz;
    std::optional<bool> is_water;
    bool internal_water = false;
    // Python: list of [j, i] cell pairs (internal water cells).
    std::vector<std::pair<int, int>> internal_water_cells;

    // Python properties center_lon / center_lat.
    double center_lon() const noexcept { return centroid_lon; }
    double center_lat() const noexcept { return centroid_lat; }
};

struct BoundaryEdge {
    int a = 0;
    int b = 0;
    double length_m = 0.0;
    double shared_length_m = 0.0;
    std::optional<double> normal_azimuth_deg_a_to_b;
    std::string kind = "internal";
};

// Mirrors the Python validate() dict.
struct ValidationReport {
    bool ok = false;
    int n_domains = 0;
    int n_edges = 0;
    double area_sum_m2 = 0.0;
    double sphere_area_m2 = 0.0;
    double area_rel_error = 0.0;
    bool ids_ok = false;
    bool coords_ok = false;
    bool neighbors_symmetric = false;
    bool edge_orientation_ok = false;
    bool edges_match_cells = false;
    bool lengths_ok = false;
    std::vector<std::string> errors;
};

namespace detail {

inline std::string pairString(int a, int b) {
    return "(" + std::to_string(a) + ", " + std::to_string(b) + ")";
}

inline bool containsInt(const std::vector<int>& v, int value) {
    return std::find(v.begin(), v.end(), value) != v.end();
}

} // namespace detail

struct DomainGraph {
    double radius_m = EARTH_RADIUS_M;
    std::string strategy = "relief-anchored";
    std::vector<Domain> domains;
    std::vector<BoundaryEdge> edges;
    std::map<std::string, std::string> params;
    std::map<std::string, std::string> anchors;
    std::map<std::string, std::string> provenance;

    int n_domains() const noexcept { return static_cast<int>(domains.size()); }
    int n_edges() const noexcept { return static_cast<int>(edges.size()); }

    // Port of DomainGraph.validate() (domain_graph.py:91-177), exact rules.
    ValidationReport validate() const {
        const int n = static_cast<int>(domains.size());
        const int ecount = static_cast<int>(edges.size());
        ValidationReport report;
        report.n_domains = n;
        report.n_edges = ecount;
        std::vector<std::string> errors;

        bool ids_ok = true;
        for (int i = 0; i < n; ++i) {
            if (domains[static_cast<std::size_t>(i)].id != i) {
                ids_ok = false;
                break;
            }
        }
        if (!ids_ok) errors.push_back("ids-not-sequential");

        bool coords_ok = true;
        double area_sum = 0.0;
        for (const Domain& d : domains) {
            const bool lon_finite = std::isfinite(d.centroid_lon);
            const bool lat_finite = std::isfinite(d.centroid_lat);
            if (!(lon_finite && lat_finite)) {
                coords_ok = false;
                errors.push_back("centroid-nonfinite:" + std::to_string(d.id));
            } else if (!(d.centroid_lon >= -180.0 && d.centroid_lon <= 180.0 &&
                         d.centroid_lat >= -90.0 && d.centroid_lat <= 90.0)) {
                coords_ok = false;
                errors.push_back("centroid-out-of-range:" + std::to_string(d.id));
            }
            if (d.representative_xyz.has_value()) {
                const climate::Vec3& xyz = *d.representative_xyz;
                if (!(std::isfinite(xyz.x) && std::isfinite(xyz.y) && std::isfinite(xyz.z))) {
                    coords_ok = false;
                    errors.push_back("representative-xyz-invalid:" + std::to_string(d.id));
                }
            }
            if (!(std::isfinite(d.area_m2) && d.area_m2 > 0.0)) {
                errors.push_back("area-invalid:" + std::to_string(d.id));
            }
            area_sum += d.area_m2;
            bool neighbor_range_bad = false;
            for (int j : d.neighbors) {
                if (j < 0 || j >= n || j == d.id) neighbor_range_bad = true;
            }
            if (neighbor_range_bad) {
                errors.push_back("neighbor-range:" + std::to_string(d.id));
            }
            bool sorted_unique = true;
            for (std::size_t k = 1; k < d.neighbors.size(); ++k) {
                if (d.neighbors[k] <= d.neighbors[k - 1]) {
                    sorted_unique = false;
                    break;
                }
            }
            if (!sorted_unique) {
                errors.push_back("neighbors-not-sorted-unique:" + std::to_string(d.id));
            }
        }

        const double four_pi = 4.0 * std::numbers::pi;
        const double sphere_area = four_pi * radius_m * radius_m;
        const double area_rel_error =
            sphere_area > 0.0
                ? std::fabs(area_sum - sphere_area) / sphere_area
                : std::numeric_limits<double>::infinity();
        if (area_rel_error > AREA_REL_TOL) {
            errors.push_back("area-sum-mismatch");
        }

        bool neighbors_symmetric = true;
        for (int i = 0; i < n; ++i) {
            const Domain& d = domains[static_cast<std::size_t>(i)];
            for (int j : d.neighbors) {
                if (j < 0 || j >= n) {
                    neighbors_symmetric = false;
                    errors.push_back("neighbor-asym:" + std::to_string(i) + "-" + std::to_string(j));
                    continue;
                }
                if (!detail::containsInt(domains[static_cast<std::size_t>(j)].neighbors, i)) {
                    neighbors_symmetric = false;
                    errors.push_back("neighbor-asym:" + std::to_string(i) + "-" + std::to_string(j));
                }
            }
        }

        bool edge_orientation_ok = true;
        bool edges_match_cells = true;
        bool lengths_ok = true;
        std::set<std::pair<int, int>> seen;
        std::set<std::pair<int, int>> pairs_from_domains;
        for (int i = 0; i < n; ++i) {
            const Domain& d = domains[static_cast<std::size_t>(i)];
            for (int j : d.neighbors) {
                if (i < j) pairs_from_domains.emplace(i, j);
            }
        }
        for (const BoundaryEdge& ed : edges) {
            const std::pair<int, int> pair(ed.a, ed.b);
            if (!(0 <= ed.a && ed.a < ed.b && ed.b < n)) {
                edge_orientation_ok = false;
                errors.push_back("edge-range:" + detail::pairString(ed.a, ed.b));
            }
            if (seen.find(pair) != seen.end()) {
                edges_match_cells = false;
                errors.push_back("edge-dup:" + detail::pairString(ed.a, ed.b));
            }
            seen.insert(pair);
            if (!(std::isfinite(ed.length_m) && ed.length_m > 0.0)) {
                lengths_ok = false;
                errors.push_back("edge-length:" + detail::pairString(ed.a, ed.b));
            }
            if (!(std::isfinite(ed.shared_length_m) && ed.shared_length_m > 0.0)) {
                lengths_ok = false;
                errors.push_back("edge-shared-length:" + detail::pairString(ed.a, ed.b));
            }
        }
        if (seen != pairs_from_domains) {
            edges_match_cells = false;
            errors.push_back("edges-do-not-match-neighbors");
        }

        report.ok = errors.empty();
        report.area_sum_m2 = area_sum;
        report.sphere_area_m2 = sphere_area;
        report.area_rel_error = area_rel_error;
        report.ids_ok = ids_ok;
        report.coords_ok = coords_ok;
        report.neighbors_symmetric = neighbors_symmetric;
        report.edge_orientation_ok = edge_orientation_ok;
        report.edges_match_cells = edges_match_cells;
        report.lengths_ok = lengths_ok;
        report.errors = std::move(errors);
        return report;
    }
};

// DomainGraph -> climate::CellGraph (areas / centers / edges / neighbors).
// Used by transport/solver wrappers. Edges are copied in graph order;
// neighbors come from Domain::neighbors (sorted unique after validate()).
inline climate::CellGraph toCellGraph(const DomainGraph& graph) {
    climate::CellGraph out;
    out.radius_m = graph.radius_m;
    const std::size_t n = graph.domains.size();
    out.area_m2.resize(n);
    out.center_lon_deg.resize(n);
    out.center_lat_deg.resize(n);
    out.neighbors.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Domain& d = graph.domains[i];
        out.area_m2[i] = d.area_m2;
        out.center_lon_deg[i] = d.centroid_lon;
        out.center_lat_deg[i] = d.centroid_lat;
        out.neighbors[i] = d.neighbors;
    }
    const std::size_t ne = graph.edges.size();
    out.edge_a.reserve(ne);
    out.edge_b.reserve(ne);
    out.edge_length_m.reserve(ne);
    out.edge_shared_m.reserve(ne);
    for (const BoundaryEdge& e : graph.edges) {
        out.edge_a.push_back(e.a);
        out.edge_b.push_back(e.b);
        out.edge_length_m.push_back(e.length_m);
        out.edge_shared_m.push_back(e.shared_length_m);
    }
    return out;
}

} // namespace riftfall::sgm::vector_regions
