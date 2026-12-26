#pragma once

// vector_regions/mesh_adapter.hpp
// PORT/ADAPT of planetgen/vector_regions/mesh_adapter.py.
// Read-only adapter: mesh-like cells (CellGraph + polygons + neighbors) ->
// DomainGraph with strategy "mesh-adapter" (legacy mesh provenance; never
// claims "relief-anchored"). Header-only, std-only.
//
// [G] The Python adapter reads Mesh.cells[].polygon and Mesh.cells[].neighbors.
//     climate::CellGraph has no polygons, so the C++ adapter takes the pieces
//     as a parallel vector (and derives neighbors from edges when the
//     CellGraph neighbors array is absent/empty).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

inline constexpr const char* MESH_ADAPTER_STRATEGY = "mesh-adapter";

// Local azimuth from A to B on the sphere: degrees from north, east-positive,
// in [0, 360). Exact port of mesh_adapter._normal_azimuth_deg_a_to_b.
inline double normalAzimuthDegAToB(double lon_a, double lat_a, double lon_b,
                                   double lat_b) noexcept {
    const double lon1 = lon_a * climate::kDegToRad;
    const double lat1 = lat_a * climate::kDegToRad;
    const double lon2 = lon_b * climate::kDegToRad;
    const double lat2 = lat_b * climate::kDegToRad;
    const double dlon = lon2 - lon1;
    const double x = std::sin(dlon) * std::cos(lat2);
    const double y = std::cos(lat1) * std::sin(lat2) -
                     std::sin(lat1) * std::cos(lat2) * std::cos(dlon);
    double az = std::atan2(x, y) * climate::kRadToDeg;
    az = std::fmod(az + 360.0, 360.0);
    if (az < 0.0) az += 360.0;
    return az;
}

// Mesh-like inputs accepted by the adapter.
struct MeshCell {
    int id = 0;
    double center_lon = 0.0;
    double center_lat = 0.0;
    double area_m2 = 0.0;
    std::vector<PolygonPiece> polygon; // Python: list of pieces
    std::vector<int> neighbors;
};

struct MeshEdge {
    int a = 0;
    int b = 0;
    double length_m = 0.0;
    double shared_length_m = 0.0;
};

struct MeshLike {
    double radius_m = EARTH_RADIUS_M;
    std::string strategy;
    std::vector<MeshCell> cells;
    std::vector<MeshEdge> edges;
    std::map<std::string, std::string> params;
};

// Adapter from a MeshLike (cells + polygons + neighbors + edges).
// Optional arrays mirror mesh_adapter.mesh_to_domain_graph kwargs
// (is_water / landform_class / height_m); length mismatches throw
// std::invalid_argument like the Python ValueError.
inline DomainGraph meshToDomainGraph(const MeshLike& mesh,
                                     const std::vector<bool>* is_water = nullptr,
                                     const std::vector<int>* landform_class = nullptr,
                                     const std::vector<double>* height_m = nullptr,
                                     const std::string& strategy = MESH_ADAPTER_STRATEGY) {
    const std::size_t n = mesh.cells.size();
    if (is_water != nullptr && is_water->size() != n) {
        throw std::invalid_argument("is_water length mismatch");
    }
    if (landform_class != nullptr && landform_class->size() != n) {
        throw std::invalid_argument("landform_class length mismatch");
    }
    if (height_m != nullptr && height_m->size() != n) {
        throw std::invalid_argument("height_m length mismatch");
    }

    DomainGraph graph;
    graph.radius_m = mesh.radius_m;
    graph.strategy = strategy;
    graph.params = mesh.params;
    if (graph.params.find("source_schema") == graph.params.end()) {
        graph.params["source_schema"] = "planet.climate-mesh/1";
    }
    if (!mesh.strategy.empty() && graph.params.find("source_strategy") == graph.params.end()) {
        graph.params["source_strategy"] = mesh.strategy;
    }

    graph.domains.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const MeshCell& c = mesh.cells[i];
        Domain d;
        d.id = c.id;
        d.centroid_lon = c.center_lon;
        d.centroid_lat = c.center_lat;
        d.area_m2 = c.area_m2;
        d.polygon = c.polygon;
        d.neighbors = c.neighbors;
        std::sort(d.neighbors.begin(), d.neighbors.end());
        d.neighbors.erase(std::unique(d.neighbors.begin(), d.neighbors.end()),
                          d.neighbors.end());

        const bool have_water = is_water != nullptr;
        const bool water = have_water ? (*is_water)[i] : false;
        if (have_water) {
            d.is_water = water;
            d.kind = water ? "ocean" : "land";
        } else {
            d.kind = "unknown";
        }
        if (height_m != nullptr) {
            const double elev = (*height_m)[i];
            d.elevation_min_m = elev;
            d.elevation_max_m = elev;
            d.elevation_mean_m = elev;
        }
        if (landform_class != nullptr) {
            d.landform_class = (*landform_class)[i];
        }
        d.representative_xyz = climate::lonLatToXyz(c.center_lon, c.center_lat);
        graph.domains.push_back(std::move(d));
    }

    graph.edges.reserve(mesh.edges.size());
    for (const MeshEdge& e : mesh.edges) {
        if (e.a < 0 || e.b < 0 || static_cast<std::size_t>(e.a) >= n ||
            static_cast<std::size_t>(e.b) >= n) {
            throw std::invalid_argument("edge index out of range");
        }
        const MeshCell& ca = mesh.cells[static_cast<std::size_t>(e.a)];
        const MeshCell& cb = mesh.cells[static_cast<std::size_t>(e.b)];
        BoundaryEdge be;
        be.a = e.a;
        be.b = e.b;
        be.length_m = e.length_m;
        be.shared_length_m = e.shared_length_m;
        be.normal_azimuth_deg_a_to_b =
            normalAzimuthDegAToB(ca.center_lon, ca.center_lat, cb.center_lon, cb.center_lat);
        be.kind = "internal";
        graph.edges.push_back(std::move(be));
    }
    return graph;
}

// Adapter from climate::CellGraph + polygon pieces. `neighbors` come from
// CellGraph::neighbors when sized like nCells(), otherwise derived from the
// edge list (sorted unique).
inline DomainGraph meshToDomainGraph(const climate::CellGraph& mesh,
                                     const std::vector<PolygonPiece>& polygons,
                                     const std::vector<bool>* is_water = nullptr,
                                     const std::vector<int>* landform_class = nullptr,
                                     const std::vector<double>* height_m = nullptr,
                                     const std::string& strategy = MESH_ADAPTER_STRATEGY) {
    const std::size_t n = static_cast<std::size_t>(mesh.nCells());
    if (polygons.size() != n) {
        throw std::invalid_argument("polygons length mismatch");
    }
    if (mesh.area_m2.size() != n || mesh.center_lon_deg.size() != n ||
        mesh.center_lat_deg.size() != n) {
        throw std::invalid_argument("CellGraph cell arrays length mismatch");
    }
    const std::size_t ne = static_cast<std::size_t>(mesh.nEdges());
    if (mesh.edge_b.size() != ne || mesh.edge_length_m.size() != ne ||
        mesh.edge_shared_m.size() != ne) {
        throw std::invalid_argument("CellGraph edge arrays length mismatch");
    }

    MeshLike like;
    like.radius_m = mesh.radius_m;
    like.cells.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        MeshCell& c = like.cells[i];
        c.id = static_cast<int>(i);
        c.center_lon = mesh.center_lon_deg[i];
        c.center_lat = mesh.center_lat_deg[i];
        c.area_m2 = mesh.area_m2[i];
        c.polygon = {polygons[i]};
    }
    const bool have_neighbors = mesh.neighbors.size() == n;
    if (have_neighbors) {
        for (std::size_t i = 0; i < n; ++i) like.cells[i].neighbors = mesh.neighbors[i];
    }
    like.edges.resize(ne);
    for (std::size_t e = 0; e < ne; ++e) {
        like.edges[e].a = mesh.edge_a[e];
        like.edges[e].b = mesh.edge_b[e];
        like.edges[e].length_m = mesh.edge_length_m[e];
        like.edges[e].shared_length_m = mesh.edge_shared_m[e];
        if (!have_neighbors) {
            const int a = mesh.edge_a[e];
            const int b = mesh.edge_b[e];
            if (a >= 0 && b >= 0 && static_cast<std::size_t>(a) < n &&
                static_cast<std::size_t>(b) < n) {
                like.cells[static_cast<std::size_t>(a)].neighbors.push_back(b);
                like.cells[static_cast<std::size_t>(b)].neighbors.push_back(a);
            }
        }
    }
    return meshToDomainGraph(like, is_water, landform_class, height_m, strategy);
}

// snake_case aliases (Python names).
inline double normal_azimuth_deg_a_to_b(double lon_a, double lat_a, double lon_b,
                                        double lat_b) noexcept {
    return normalAzimuthDegAToB(lon_a, lat_a, lon_b, lat_b);
}
inline DomainGraph mesh_to_domain_graph(const MeshLike& mesh,
                                        const std::vector<bool>* is_water = nullptr,
                                        const std::vector<int>* landform_class = nullptr,
                                        const std::vector<double>* height_m = nullptr,
                                        const std::string& strategy = MESH_ADAPTER_STRATEGY) {
    return meshToDomainGraph(mesh, is_water, landform_class, height_m, strategy);
}
inline DomainGraph mesh_to_domain_graph(const climate::CellGraph& mesh,
                                        const std::vector<PolygonPiece>& polygons,
                                        const std::vector<bool>* is_water = nullptr,
                                        const std::vector<int>* landform_class = nullptr,
                                        const std::vector<double>* height_m = nullptr,
                                        const std::string& strategy = MESH_ADAPTER_STRATEGY) {
    return meshToDomainGraph(mesh, polygons, is_water, landform_class, height_m, strategy);
}

} // namespace riftfall::sgm::vector_regions
