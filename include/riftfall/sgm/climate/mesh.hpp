#pragma once

// climate/mesh.hpp — header-only port of
//   tools/planet-gen/planetgen/climate/mesh.py (planet.climate-mesh/1, T02)
//   and tests/test_climate_mesh.py -> tests/test_climate_mesh.cpp
//
// Header-only, std-only, deterministic. Coordinate convention matches the
// Python reference: lon/lat in degrees, xyz unit vectors on the sphere.
//
// Ported surface: constants, Cell/Edge/Mesh, geometry helpers, icosahedral
// geodesic grid, red-green adaptive refinement (refine_scores / refine_field),
// dual centroids, antimeridian/polar polygon clipping, lookup index and
// spherical point-in-polygon (boundary -> min cell id, nearest-center
// fallback), toDict/fromDict (JSON schema), validate(), polygon/field helpers.
//
// [G] Intentional C++/std-only adaptations (no numpy/npz):
//   [G1] Mesh persistence uses the logical JSON document (toDict/fromDict)
//        instead of the Python .npz archive. saveMesh/loadMesh write/read that
//        JSON; the npz `compressed` option and archive key layout do not exist.
//   [G2] Fields in toDict/saveFields are normalized to the schema shape
//        {"dtype": "float64"|"uint8", "values": [...]}. C++ callers may pass a
//        plain array (implicit float64) or an explicit {dtype, values} object.
//        loadFields returns map<string, vector<double>> (uint8 is losslessly
//        represented as double); dtype checks are applied on read/write.
//   [G3] Cell::polygon uses vector_regions::PolygonPiece / Ring / LonLat
//        (std::vector<LonLat>, {lon,lat}) instead of Python nested lists, so
//        the climate mesh plugs into vector_regions without changing
//        mesh_adapter.hpp/domain_graph.hpp.
//   [G4] buildMesh takes refine_scores via std::optional<std::vector<double>>
//        and refine_field via std::function on xyz points; refine_scores and
//        refine_field remain mutually exclusive. `seed` is stored in params.
//   [G5] validate() returns MeshValidateReport (struct with the same fields
//        as the Python dict, including `schema`) instead of a dict.
//   [G6] lookupInBin returns int (-1 = no hit) instead of Optional[int].
//   [G7] packMeshArrays(mesh, fields=nullptr) returns a JsonValue object with
//        the same named arrays as the Python _pack_mesh_arrays (arrays as JSON
//        lists), not npz: "meta" is an object (not a 0-d JSON string array),
//        fields are stored under "fields/<name>" and "fields_meta" is an object.
//   [G8] Mesh::toCellGraph() is a C++ bridge to vector_regions::DomainGraph
//        (not present in the Python mesh.py; used by downstream vector code).
//   [G9] polygonFromJson throws std::invalid_argument on malformed input (as
//        Python _polygon_from_json); `_polygon_from_json(polygon, pos)` uses
//        pos only in error messages.
//   [G10] saveMesh/loadMesh/saveFields/loadFields write/read the logical JSON
//        document with a max_digits10 double writer (json_lite::dump rounds to
//        6 decimals and is not used for files); loadFields accepts plain arrays
//        (implicit float64) or {dtype, values} entries.
//   [G11] saveFields accepts an optional per-field `meta` JsonValue written as
//        "fieldsMeta"; loadFields ignores it (Python npz uses fields_meta).
//
// Aliases: snake_case and camelCase entry points are provided side by side.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"
#include "riftfall/sgm/vector_regions/mesh_adapter.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::climate {

inline constexpr const char* SCHEMA = "planet.climate-mesh/1";
inline constexpr int VERSION = 1;
inline constexpr const char* GRID_STRATEGY = "icosahedral_geodesic";
inline constexpr double DEFAULT_RADIUS_KM = 6371.0;
inline constexpr int DEFAULT_FREQ = 64;
inline constexpr int DEFAULT_REFINE_LEVELS = 2;
inline constexpr double DEFAULT_REFINE_THRESHOLD = 0.85;
inline constexpr const char* LOOKUP_METHOD = "spherical-point-in-polygon";
inline constexpr const char* NEAREST_METHOD = "nearest-center";
inline constexpr const char* TIE_RULE = "min-cell-id";
inline constexpr double INDEX_BIN_DEG = 5.0;
inline constexpr double AREA_REL_TOL = 1e-9;
inline constexpr const char* SOLVER_DECISION = "own-cg";
inline constexpr const char* FIELD_DTYPES[2] = {"float64", "uint8"};
inline constexpr const char* FIELD_NAME_RE = "^[a-z0-9_]+$";
inline constexpr double _FOUR_PI = 4.0 * kPi;
inline constexpr double _DEG = kPi / 180.0;
inline constexpr double _BOUNDARY_EPS = 1e-9;

struct Cell {
    int id = 0;
    double center_lon = 0.0;
    double center_lat = 0.0;
    double area_m2 = 0.0;
    std::vector<vector_regions::PolygonPiece> polygon;
    std::vector<int> neighbors;
};

struct Edge {
    int a = 0;
    int b = 0;
    double length_m = 0.0;
    double shared_length_m = 0.0;
};

struct MeshValidateReport {
    std::string schema = SCHEMA;
    bool ok = false;
    int n_cells = 0;
    int n_edges = 0;
    int n_faces = 0;
    double area_sum_m2 = 0.0;
    double sphere_area_m2 = 0.0;
    double area_rel_error = 0.0;
    int neighbors_min = 0;
    double neighbors_mean = 0.0;
    int neighbors_max = 0;
    int cells_lt3 = 0;
    bool ids_ok = false;
    bool neighbors_symmetric = false;
    bool edge_orientation_ok = false;
    bool edges_match_cells = false;
    bool polygons_ok = false;
    bool centers_inside = false;
};

struct LookupIndex {
    struct BinEntry {
        std::vector<int> cells;
        std::vector<int> edge_idx;
        std::vector<int> offsets;
        std::vector<double> areas_sr;
    };
    int n_lat = 0;
    int n_lon = 0;
    double bin_deg = INDEX_BIN_DEG;
    std::map<std::pair<int,int>, BinEntry> bins;
    std::vector<std::array<double,3>> edges_a;
    std::vector<std::array<double,3>> edges_b;
    std::vector<std::array<double,3>> edge_normals;
    std::vector<char> valid_edge;
    std::vector<char> boundary_ok;
    std::vector<double> boundary_len;
};

struct ClipNode { double u; std::array<double,3> xyz; double lat; };

inline bool centerInsidePolygon(const Cell& c, bool check_valid=true);
inline bool checkCellPolygon(const Cell& c, double radius_m);
inline std::pair<bool, double> checkCellPolygonArea(const Cell& c);
using RefineFieldFn = std::function<std::vector<double>(const std::vector<std::array<double,3>>&)>;
struct Mesh {
    double radius_m = kEarthRadiusM;
    std::string strategy = GRID_STRATEGY;
    worldsim::JsonValue params = worldsim::JsonValue(worldsim::JsonObject{});
    std::vector<Cell> cells;
    std::vector<Edge> edges;
    std::vector<std::array<double,3>> centers_xyz;
    std::optional<LookupIndex> index;

    int nCells() const noexcept { return static_cast<int>(cells.size()); }
    int n_cells() const noexcept { return nCells(); }
    int nEdges() const noexcept { return static_cast<int>(edges.size()); }
    int n_edges() const noexcept { return nEdges(); }
    std::vector<int> neighbors(int i) const {
        if (i < 0 || static_cast<std::size_t>(i) >= cells.size()) return {};
        return cells[static_cast<std::size_t>(i)].neighbors;
    }
    std::vector<std::array<double,3>>& ensureCentersXyz();
    std::vector<std::array<double,3>>& _ensure_centers_xyz() { return ensureCentersXyz(); }

    LookupIndex& ensureIndex();
    LookupIndex& _ensure_index() { return ensureIndex(); }

    int cellIndex(double lat, double lon);
    int cell_index(double lat, double lon) { return cellIndex(lat, lon); }
    int nearestCenterIndex(double lat, double lon);
    int nearest_center_index(double lat, double lon) { return nearestCenterIndex(lat, lon); }

    worldsim::JsonValue toDict(bool include_polygons = true, const worldsim::JsonValue* fields = nullptr) const;
    worldsim::JsonValue to_dict(bool include_polygons = true, const worldsim::JsonValue* fields = nullptr) const { return toDict(include_polygons, fields); }

    static Mesh fromDict(const worldsim::JsonValue& data);
    static Mesh from_dict(const worldsim::JsonValue& data) { return fromDict(data); }

    MeshValidateReport validate() const;

    vector_regions::DomainGraph toCellGraph() const;
    vector_regions::DomainGraph to_cell_graph() const { return toCellGraph(); }
};

inline double normalizeLon(double lon) {
    double v = std::fmod(lon + 180.0, 360.0);
    if (v < 0.0) v += 360.0;
    v -= 180.0;
    if (v == 180.0) v = -180.0;
    return v;
}
inline double _normalize_lon(double lon) { return normalizeLon(lon); }

inline std::array<double,3> xyzScalar(double lon_deg, double lat_deg) {
    double lon = lon_deg * _DEG;
    double lat = lat_deg * _DEG;
    double cl = std::cos(lat);
    return {cl*std::cos(lon), cl*std::sin(lon), std::sin(lat)};
}
inline std::array<double,3> _xyz_scalar(double lon_deg, double lat_deg) { return xyzScalar(lon_deg,lat_deg); }

inline std::vector<std::array<double,3>> xyzFromLonLat(const std::vector<double>& lon_deg, const std::vector<double>& lat_deg) {
    std::size_t n = lon_deg.size();
    std::vector<std::array<double,3>> out(n);
    for (std::size_t i=0;i<n;++i) out[i]=xyzScalar(lon_deg[i], lat_deg[i]);
    return out;
}
inline std::vector<std::array<double,3>> _xyz_from_lonlat(const std::vector<double>& lon_deg, const std::vector<double>& lat_deg) { return xyzFromLonLat(lon_deg,lat_deg); }

inline std::pair<std::vector<double>,std::vector<double>> lonlatFromXyz(const std::vector<std::array<double,3>>& xyz) {
    std::size_t n = xyz.size();
    std::vector<double> lon(n), lat(n);
    for (std::size_t i=0;i<n;++i) {
        double x=xyz[i][0],y=xyz[i][1],z=xyz[i][2];
        lon[i] = normalizeLon(std::atan2(y,x)*kRadToDeg);
        lat[i] = std::asin(std::max(-1.0,std::min(1.0,z))) * kRadToDeg;
    }
    return {lon,lat};
}
inline auto _lonlat_from_xyz(const std::vector<std::array<double,3>>& xyz) { return lonlatFromXyz(xyz); }

inline std::vector<std::array<double,3>> normalizeRows(const std::vector<std::array<double,3>>& v) {
    std::vector<std::array<double,3>> out = v;
    for (auto& a : out) {
        double n = std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);
        if (n > 0.0) { a[0]/=n; a[1]/=n; a[2]/=n; }
    }
    return out;
}
inline std::vector<std::array<double,3>> _normalize_rows(const std::vector<std::array<double,3>>& v) { return normalizeRows(v); }

inline std::vector<std::array<double,3>> cross3(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) {
    std::size_t n = a.size();
    std::vector<std::array<double,3>> out(n);
    for (std::size_t i=0;i<n;++i) {
        out[i][0] = a[i][1]*b[i][2] - a[i][2]*b[i][1];
        out[i][1] = a[i][2]*b[i][0] - a[i][0]*b[i][2];
        out[i][2] = a[i][0]*b[i][1] - a[i][1]*b[i][0];
    }
    return out;
}
inline std::vector<std::array<double,3>> _cross3(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) { return cross3(a,b); }

inline std::vector<double> dot3(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) {
    std::size_t n = a.size();
    std::vector<double> out(n);
    for (std::size_t i=0;i<n;++i) out[i]=a[i][0]*b[i][0]+a[i][1]*b[i][1]+a[i][2]*b[i][2];
    return out;
}
inline std::vector<double> _dot3(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) { return dot3(a,b); }

inline std::vector<double> triSolidAngle(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b, const std::vector<std::array<double,3>>& c) {
    std::size_t n = a.size();
    std::vector<double> out(n);
    for (std::size_t i=0;i<n;++i) {
        double cx = b[i][1]*c[i][2] - b[i][2]*c[i][1];
        double cy = b[i][2]*c[i][0] - b[i][0]*c[i][2];
        double cz = b[i][0]*c[i][1] - b[i][1]*c[i][0];
        double num = std::fabs(a[i][0]*cx + a[i][1]*cy + a[i][2]*cz);
        double d = 1.0 + (a[i][0]*b[i][0]+a[i][1]*b[i][1]+a[i][2]*b[i][2])
                  + (b[i][0]*c[i][0]+b[i][1]*c[i][1]+b[i][2]*c[i][2])
                  + (c[i][0]*a[i][0]+c[i][1]*a[i][1]+c[i][2]*a[i][2]);
        out[i] = 2.0*std::atan2(num, d);
    }
    return out;
}
inline std::vector<double> _tri_solid_angle(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b, const std::vector<std::array<double,3>>& c) { return triSolidAngle(a,b,c); }

inline std::vector<double> signedFanAngle(const std::vector<std::array<double,3>>& q, const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) {
    std::size_t n = q.size();
    std::vector<double> out(n);
    for (std::size_t i=0;i<n;++i) {
        double cx = a[i][1]*b[i][2] - a[i][2]*b[i][1];
        double cy = a[i][2]*b[i][0] - a[i][0]*b[i][2];
        double cz = a[i][0]*b[i][1] - a[i][1]*b[i][0];
        double det = q[i][0]*cx + q[i][1]*cy + q[i][2]*cz;
        double den = 1.0 + (q[i][0]*a[i][0]+q[i][1]*a[i][1]+q[i][2]*a[i][2])
                   + (a[i][0]*b[i][0]+a[i][1]*b[i][1]+a[i][2]*b[i][2])
                   + (b[i][0]*q[i][0]+b[i][1]*q[i][1]+b[i][2]*q[i][2]);
        out[i] = 2.0*std::atan2(det, den);
    }
    return out;
}
inline std::vector<double> _signed_fan_angle(const std::vector<std::array<double,3>>& q, const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) { return signedFanAngle(q,a,b); }

inline std::vector<double> arcAngle(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) {
    std::size_t n = a.size();
    std::vector<double> out(n);
    for (std::size_t i=0;i<n;++i) {
        double cx = a[i][1]*b[i][2]-a[i][2]*b[i][1];
        double cy = a[i][2]*b[i][0]-a[i][0]*b[i][2];
        double cz = a[i][0]*b[i][1]-a[i][1]*b[i][0];
        double cr = std::sqrt(cx*cx+cy*cy+cz*cz);
        double d = a[i][0]*b[i][0]+a[i][1]*b[i][1]+a[i][2]*b[i][2];
        out[i] = std::atan2(cr, d);
    }
    return out;
}
inline std::vector<double> _arc_angle(const std::vector<std::array<double,3>>& a, const std::vector<std::array<double,3>>& b) { return arcAngle(a,b); }

inline int nFaces(int n_cells) { return (n_cells >= 2) ? 2*n_cells - 4 : 0; }
inline int _n_faces(int n_cells) { return nFaces(n_cells); }
// icosahedron + orient
inline std::pair<std::vector<std::array<double,3>>, std::vector<std::array<int,3>>> icosahedron() {
    double phi = (1.0+std::sqrt(5.0))/2.0;
    std::vector<std::array<double,3>> v = {
        {{-1,phi,0}},{{1,phi,0}},{{-1,-phi,0}},{{1,-phi,0}},
        {{0,-1,phi}},{{0,1,phi}},{{0,-1,-phi}},{{0,1,-phi}},
        {{phi,0,-1}},{{phi,0,1}},{{-phi,0,-1}},{{-phi,0,1}}
    };
    for (auto& a : v) { double n=std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]); a[0]/=n; a[1]/=n; a[2]/=n; }
    std::vector<std::array<int,3>> f = {
        {{0,11,5}},{{0,5,1}},{{0,1,7}},{{0,7,10}},{{0,10,11}},
        {{1,5,9}},{{5,11,4}},{{11,10,2}},{{10,7,6}},{{7,1,8}},
        {{3,9,4}},{{3,4,2}},{{3,2,6}},{{3,6,8}},{{3,8,9}},
        {{4,9,5}},{{2,4,11}},{{6,2,10}},{{8,6,7}},{{9,8,1}}
    };
    std::vector<std::array<int,3>> t = f;
    for (std::size_t fi=0; fi<t.size(); ++fi) {
        auto& tri = t[fi];
        std::array<double,3> a=v[tri[0]], b=v[tri[1]], c=v[tri[2]];
        double nx=(b[1]-a[1])*(c[2]-a[2])-(b[2]-a[2])*(c[1]-a[1]);
        double ny=(b[2]-a[2])*(c[0]-a[0])-(b[0]-a[0])*(c[2]-a[2]);
        double nz=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
        double cx=a[0]+b[0]+c[0], cy=a[1]+b[1]+c[1], cz=a[2]+b[2]+c[2];
        if (nx*cx+ny*cy+nz*cz < 0.0) std::swap(tri[1],tri[2]);
    }
    return {v,t};
}
inline auto _icosahedron() { return icosahedron(); }

inline std::vector<std::array<int,3>> orientTris(const std::vector<std::array<double,3>>& verts, const std::vector<std::array<int,3>>& tris) {
    std::vector<std::array<int,3>> t = tris;
    for (std::size_t fi=0; fi<t.size(); ++fi) {
        auto tri = t[fi];
        auto a=verts[tri[0]], b=verts[tri[1]], c=verts[tri[2]];
        double nx=(b[1]-a[1])*(c[2]-a[2])-(b[2]-a[2])*(c[1]-a[1]);
        double ny=(b[2]-a[2])*(c[0]-a[0])-(b[0]-a[0])*(c[2]-a[2]);
        double nz=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
        double cx=a[0]+b[0]+c[0], cy=a[1]+b[1]+c[1], cz=a[2]+b[2]+c[2];
        if (nx*cx+ny*cy+nz*cz < 0.0) std::swap(t[fi][1], t[fi][2]);
    }
    return t;
}
inline std::vector<std::array<int,3>> _orient_tris(const std::vector<std::array<double,3>>& verts, const std::vector<std::array<int,3>>& tris) { return orientTris(verts,tris); }
inline std::pair<std::vector<std::array<double,3>>, std::vector<std::array<int,3>>> icosaGrid(int freq) {
    if (freq < 1) throw std::invalid_argument("freq must be >=1");
    auto [base_v, base_f] = icosahedron();
    std::vector<int> ii, jj;
    for (int i=0;i<=freq;++i) for (int j=0;j<=freq-i;++j) { ii.push_back(i); jj.push_back(j); }
    int m = (int)ii.size();
    std::vector<std::vector<int>> gid_all(20, std::vector<int>(m));
    std::vector<std::array<double,3>> all_pts; all_pts.reserve(20*m);
    for (int fi=0; fi<20; ++fi) {
        auto A=base_v[base_f[fi][0]], B=base_v[base_f[fi][1]], C=base_v[base_f[fi][2]];
        for (int k=0;k<m;++k) {
            double w0 = ii[k]/(double)freq;
            double w1 = jj[k]/(double)freq;
            double w2 = (freq-ii[k]-jj[k])/(double)freq;
            std::array<double,3> pt = {w0*A[0]+w1*B[0]+w2*C[0],
                                      w0*A[1]+w1*B[1]+w2*C[1],
                                      w0*A[2]+w1*B[2]+w2*C[2]};
            double n=std::sqrt(pt[0]*pt[0]+pt[1]*pt[1]+pt[2]*pt[2]);
            pt[0]/=n; pt[1]/=n; pt[2]/=n;
            all_pts.push_back(pt);
        }
    }
    std::vector<long long> keys(all_pts.size());
    for (std::size_t k=0;k<all_pts.size();++k) {
        long long qx = (long long)std::llround(all_pts[k][0]*1e6) + 1000000;
        long long qy = (long long)std::llround(all_pts[k][1]*1e6) + 1000000;
        long long qz = (long long)std::llround(all_pts[k][2]*1e6) + 1000000;
        keys[k] = (qx*2000001 + qy)*2000001 + qz;
    }
    std::vector<long long> sorted_keys = keys;
    std::sort(sorted_keys.begin(), sorted_keys.end());
    sorted_keys.erase(std::unique(sorted_keys.begin(), sorted_keys.end()), sorted_keys.end());
    std::map<long long,int> keyToVert;
    for (std::size_t i=0;i<sorted_keys.size();++i) keyToVert[sorted_keys[i]] = (int)i;
    std::vector<std::array<double,3>> verts(sorted_keys.size());
    std::vector<int> inverse(all_pts.size());
    std::vector<char> seen_vert(sorted_keys.size(), 0);
    for (std::size_t k=0;k<keys.size();++k) {
        int idx = keyToVert[keys[k]];
        inverse[k] = idx;
        // Python np.unique(keys, return_index=True) keeps the FIRST point per
        // quantized key; preserve that choice for bit-level parity.
        if (!seen_vert[static_cast<std::size_t>(idx)]) {
            verts[static_cast<std::size_t>(idx)] = all_pts[k];
            seen_vert[static_cast<std::size_t>(idx)] = 1;
        }
    }
    for (auto& a : verts) { double n=std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]); a[0]/=n; a[1]/=n; a[2]/=n; }
    for (int fi=0; fi<20; ++fi) for (int k=0;k<m;++k) gid_all[fi][k] = inverse[fi*m + k];
    std::vector<int> lut((freq+1)*(freq+1), -1);
    auto LUT = [&](int i,int j)->int& { return lut[i*(freq+1)+j]; };
    for (int k=0;k<m;++k) LUT(ii[k],jj[k]) = k;
    std::vector<int> up_i, up_j, dn_i, dn_j;
    for (int k=0;k<m;++k) {
        if (ii[k]+jj[k] <= freq-1) { up_i.push_back(ii[k]); up_j.push_back(jj[k]); }
        if (ii[k]+jj[k] <= freq-2) { dn_i.push_back(ii[k]); dn_j.push_back(jj[k]); }
    }
    std::vector<std::array<int,3>> tris;
    for (int fi=0; fi<20; ++fi) {
        for (std::size_t t=0;t<up_i.size();++t) {
            int i=up_i[t], j=up_j[t];
            int a = LUT(i,j); int b = LUT(i+1,j); int c = LUT(i,j+1);
            tris.push_back({ gid_all[fi][a], gid_all[fi][b], gid_all[fi][c] });
        }
        for (std::size_t t=0;t<dn_i.size();++t) {
            int i=dn_i[t], j=dn_j[t];
            int a = LUT(i+1,j); int b = LUT(i,j+1); int c = LUT(i+1,j+1);
            tris.push_back({ gid_all[fi][a], gid_all[fi][b], gid_all[fi][c] });
        }
    }
    tris = orientTris(verts, tris);
    return {verts, tris};
}
inline auto _icosa_grid(int freq) { return icosaGrid(freq); }

struct RefineResult {
    std::vector<std::array<double,3>> verts;
    std::vector<std::array<int,3>> tris;
    std::vector<std::array<int,2>> new_edge_pairs;
};

// Port of _refine_triangles(): red-green refinement of marked triangles
// (no T-junctions). Order of new vertices/triangles matches the numpy version.
inline RefineResult refineTriangles(const std::vector<std::array<double,3>>& verts,
                                    const std::vector<std::array<int,3>>& tris,
                                    const std::vector<char>& marked) {
    const int m_tri = static_cast<int>(tris.size());
    if (static_cast<int>(marked.size()) != m_tri)
        throw std::invalid_argument("marked: wrong shape");
    std::map<std::pair<int,int>, int> edge_index;
    auto sortedEdge = [&](int t, int k) {
        int a = tris[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)];
        int b = tris[static_cast<std::size_t>(t)][static_cast<std::size_t>((k + 1) % 3)];
        if (a > b) std::swap(a, b);
        return std::make_pair(a, b);
    };
    for (int t = 0; t < m_tri; ++t)
        for (int k = 0; k < 3; ++k)
            edge_index.emplace(sortedEdge(t, k), 0);
    int n_edges = 0;
    for (auto& kv : edge_index) kv.second = n_edges++;
    std::vector<std::array<int,3>> inv(static_cast<std::size_t>(m_tri));
    for (int t = 0; t < m_tri; ++t)
        for (int k = 0; k < 3; ++k)
            inv[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)] =
                edge_index[sortedEdge(t, k)];
    std::vector<char> mark_e(static_cast<std::size_t>(n_edges), 0);
    for (int t = 0; t < m_tri; ++t) {
        if (!marked[static_cast<std::size_t>(t)]) continue;
        for (int k = 0; k < 3; ++k)
            mark_e[static_cast<std::size_t>(inv[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)])] = 1;
    }
    bool any_mark = false;
    for (char m : mark_e) if (m) { any_mark = true; break; }
    if (!any_mark) {
        RefineResult rr;
        rr.verts = verts;
        rr.tris = tris;
        return rr;
    }
    std::vector<int> mid_of_edge(static_cast<std::size_t>(n_edges), -1);
    std::vector<std::array<double,3>> new_verts = verts;
    std::vector<std::array<int,2>> marked_keys;
    marked_keys.reserve(static_cast<std::size_t>(n_edges));
    const int n_v = static_cast<int>(verts.size());
    for (const auto& kv : edge_index) {
        int ei = kv.second;
        if (!mark_e[static_cast<std::size_t>(ei)]) continue;
        int a = kv.first.first;
        int b = kv.first.second;
        std::array<double,3> p = {
            verts[static_cast<std::size_t>(a)][0] + verts[static_cast<std::size_t>(b)][0],
            verts[static_cast<std::size_t>(a)][1] + verts[static_cast<std::size_t>(b)][1],
            verts[static_cast<std::size_t>(a)][2] + verts[static_cast<std::size_t>(b)][2]
        };
        double n = std::sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
        if (n > 0.0) { p[0] /= n; p[1] /= n; p[2] /= n; }
        mid_of_edge[static_cast<std::size_t>(ei)] =
            n_v + static_cast<int>(marked_keys.size());
        marked_keys.push_back({a, b});
        new_verts.push_back(p);
    }
    std::vector<std::array<int,3>> out;
    out.reserve(static_cast<std::size_t>(m_tri) * 2);
    auto T = [&](int t, int k) {
        return tris[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)];
    };
    auto M = [&](int t, int k) {
        return mid_of_edge[static_cast<std::size_t>(
            inv[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)])];
    };
    auto EM = [&](int t, int k) -> bool {
        return mark_e[static_cast<std::size_t>(
            inv[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)])] != 0;
    };
    // cnt == 0: keep original triangles.
    for (int t = 0; t < m_tri; ++t) {
        int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
        if (cnt == 0) out.push_back(tris[static_cast<std::size_t>(t)]);
    }
    // cnt == 3: 4-way split.
    for (int t = 0; t < m_tri; ++t) {
        int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
        if (cnt != 3) continue;
        int a = T(t,0), b = T(t,1), c = T(t,2);
        int m01 = M(t,0), m12 = M(t,1), m20 = M(t,2);
        out.push_back({a, m01, m20});
        out.push_back({m01, b, m12});
        out.push_back({m20, m12, c});
        out.push_back({m01, m12, m20});
    }
    // cnt == 1: green split along the single marked edge.
    for (int k = 0; k < 3; ++k) {
        for (int t = 0; t < m_tri; ++t) {
            int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
            if (!(cnt == 1 && EM(t,k))) continue;
            int a = T(t,0), b = T(t,1), c = T(t,2);
            int m = M(t,k);
            if (k == 0) {
                out.push_back({a, m, c});
                out.push_back({m, b, c});
            } else if (k == 1) {
                out.push_back({a, b, m});
                out.push_back({a, m, c});
            } else {
                out.push_back({a, b, m});
                out.push_back({b, c, m});
            }
        }
    }
    // cnt == 2: split into 3 triangles (three rotations).
    for (int t = 0; t < m_tri; ++t) {
        int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
        if (!(cnt == 2 && !EM(t,2))) continue;
        int a = T(t,0), b = T(t,1), c = T(t,2);
        int m01 = M(t,0), m12 = M(t,1);
        out.push_back({a, m01, c});
        out.push_back({m01, m12, c});
        out.push_back({m01, b, m12});
    }
    for (int t = 0; t < m_tri; ++t) {
        int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
        if (!(cnt == 2 && !EM(t,0))) continue;
        int a = T(t,0), b = T(t,1), c = T(t,2);
        int m12 = M(t,1), m20 = M(t,2);
        out.push_back({b, m12, a});
        out.push_back({m12, m20, a});
        out.push_back({m12, c, m20});
    }
    for (int t = 0; t < m_tri; ++t) {
        int cnt = (EM(t,0)?1:0) + (EM(t,1)?1:0) + (EM(t,2)?1:0);
        if (!(cnt == 2 && !EM(t,1))) continue;
        int a = T(t,0), b = T(t,1), c = T(t,2);
        int m20 = M(t,2), m01 = M(t,0);
        out.push_back({c, m20, b});
        out.push_back({m20, m01, b});
        out.push_back({m20, a, m01});
    }
    out = orientTris(new_verts, out);
    RefineResult rr;
    rr.verts = std::move(new_verts);
    rr.tris = std::move(out);
    rr.new_edge_pairs = std::move(marked_keys);
    return rr;
}
inline RefineResult _refine_triangles(const std::vector<std::array<double,3>>& verts,
                                      const std::vector<std::array<int,3>>& tris,
                                      const std::vector<char>& marked) {
    return refineTriangles(verts, tris, marked);
}

inline double arcLonDelta(const std::array<double,3>& p0, const std::array<double,3>& p1) {
    std::array<double,3> mid = {p0[0]+p1[0], p0[1]+p1[1], p0[2]+p1[2]};
    double n = std::sqrt(mid[0]*mid[0]+mid[1]*mid[1]+mid[2]*mid[2]);
    if (n > 0.0) { mid[0]/=n; mid[1]/=n; mid[2]/=n; }
    double lon0 = std::atan2(p0[1], p0[0])*kRadToDeg;
    double lonm = std::atan2(mid[1], mid[0])*kRadToDeg;
    double lon1 = std::atan2(p1[1], p1[0])*kRadToDeg;
    double d0 = std::fmod(lonm - lon0 + 180.0, 360.0); if (d0<0) d0+=360.0; d0 -= 180.0;
    double d1 = std::fmod(lon1 - lonm + 180.0, 360.0); if (d1<0) d1+=360.0; d1 -= 180.0;
    return d0 + d1;
}
inline double _arc_lon_delta(const std::array<double,3>& p0, const std::array<double,3>& p1) { return arcLonDelta(p0,p1); }
inline std::vector<std::array<double,3>> dualCentroids(const std::vector<std::array<double,3>>& verts, const std::vector<std::array<int,3>>& tris, int max_iter=4, double tol=1e-11) {
    int ntri = (int)tris.size();
    std::vector<std::array<double,3>> A(ntri), B(ntri), C(ntri);
    for (int t=0;t<ntri;++t){ A[t]=verts[tris[t][0]]; B[t]=verts[tris[t][1]]; C[t]=verts[tris[t][2]]; }
    std::vector<double> face_area(ntri);
    for (int t=0;t<ntri;++t) {
        double cx=B[t][1]*C[t][2]-B[t][2]*C[t][1];
        double cy=B[t][2]*C[t][0]-B[t][0]*C[t][2];
        double cz=B[t][0]*C[t][1]-B[t][1]*C[t][0];
        double num=std::fabs(A[t][0]*cx+A[t][1]*cy+A[t][2]*cz);
        double d=1.0+(A[t][0]*B[t][0]+A[t][1]*B[t][1]+A[t][2]*B[t][2])
                +(B[t][0]*C[t][0]+B[t][1]*C[t][1]+B[t][2]*C[t][2])
                +(C[t][0]*A[t][0]+C[t][1]*A[t][1]+C[t][2]*A[t][2]);
        face_area[t]=2.0*std::atan2(num,d);
    }
    auto norm = [](std::array<double,3> x){ double n=std::sqrt(x[0]*x[0]+x[1]*x[1]+x[2]*x[2]); if(n>0){x[0]/=n;x[1]/=n;x[2]/=n;} return x; };
    std::vector<std::array<double,3>> m_ab(ntri), m_bc(ntri), m_ca(ntri), base(ntri);
    for (int t=0;t<ntri;++t) {
        m_ab[t]=norm({A[t][0]+B[t][0], A[t][1]+B[t][1], A[t][2]+B[t][2]});
        m_bc[t]=norm({B[t][0]+C[t][0], B[t][1]+C[t][1], B[t][2]+C[t][2]});
        m_ca[t]=norm({C[t][0]+A[t][0], C[t][1]+A[t][1], C[t][2]+A[t][2]});
        base[t]=norm({A[t][0]+B[t][0]+C[t][0], A[t][1]+B[t][1]+C[t][1], A[t][2]+B[t][2]+C[t][2]});
    }
    std::vector<std::array<double,3>> ref(ntri), e1(ntri), e2(ntri);
    for (int t=0;t<ntri;++t) {
        if (std::fabs(base[t][2]) < 0.9) ref[t]={0,0,1}; else ref[t]={1,0,0};
        double cx=ref[t][1]*base[t][2]-ref[t][2]*base[t][1];
        double cy=ref[t][2]*base[t][0]-ref[t][0]*base[t][2];
        double cz=ref[t][0]*base[t][1]-ref[t][1]*base[t][0];
        double n=std::sqrt(cx*cx+cy*cy+cz*cz);
        if (n>0){cx/=n;cy/=n;cz/=n;}
        e1[t]={cx,cy,cz};
        e2[t]={base[t][1]*e1[t][2]-base[t][2]*e1[t][1],
               base[t][2]*e1[t][0]-base[t][0]*e1[t][2],
               base[t][0]*e1[t][1]-base[t][1]*e1[t][0]};
    }
    std::vector<double> s(ntri,0.0), tt(ntri,0.0);
    std::vector<double> target(ntri);
    for (int t=0;t<ntri;++t) target[t]=face_area[t]/3.0;
    auto evalPoint = [&](const std::vector<double>& sv, const std::vector<double>& tv,
                        std::vector<std::array<double,3>>& gout,
                        std::vector<double>& qa_out, std::vector<double>& qb_out) {
        for (int t=0;t<ntri;++t) {
            std::array<double,3> g = { base[t][0] + sv[t]*e1[t][0] + tv[t]*e2[t][0],
                                       base[t][1] + sv[t]*e1[t][1] + tv[t]*e2[t][1],
                                       base[t][2] + sv[t]*e1[t][2] + tv[t]*e2[t][2] };
            double n=std::sqrt(g[0]*g[0]+g[1]*g[1]+g[2]*g[2]);
            if (n>0){g[0]/=n;g[1]/=n;g[2]/=n;}
            gout[t]=g;
            auto triSA = [&](const std::array<double,3>& X, const std::array<double,3>& Y, const std::array<double,3>& Z) {
                double cx=Y[1]*Z[2]-Y[2]*Z[1];
                double cy=Y[2]*Z[0]-Y[0]*Z[2];
                double cz=Y[0]*Z[1]-Y[1]*Z[0];
                double num=std::fabs(X[0]*cx+X[1]*cy+X[2]*cz);
                double d=1.0+(X[0]*Y[0]+X[1]*Y[1]+X[2]*Y[2])
                        +(Y[0]*Z[0]+Y[1]*Z[1]+Y[2]*Z[2])
                        +(Z[0]*X[0]+Z[1]*X[1]+Z[2]*X[2]);
                return 2.0*std::atan2(num,d);
            };
            double qa = triSA(A[t], m_ab[t], g) + triSA(A[t], g, m_ca[t]);
            double qb = triSA(B[t], m_bc[t], g) + triSA(B[t], g, m_ab[t]);
            qa_out[t]=qa; qb_out[t]=qb;
        }
    };
    for (int iter=0; iter<max_iter; ++iter) {
        std::vector<std::array<double,3>> g(ntri);
        std::vector<double> qa(ntri), qb(ntri);
        evalPoint(s, tt, g, qa, qb);
        std::vector<double> ra(ntri), rb(ntri);
        double err=0;
        for (int t=0;t<ntri;++t){ ra[t]=qa[t]-target[t]; rb[t]=qb[t]-target[t];
            double e1v=std::fabs(ra[t]/face_area[t]); double e2v=std::fabs(rb[t]/face_area[t]);
            err=std::max(err, std::max(e1v,e2v)); }
        if (err <= tol) return g;
        double h=1e-5;
        std::vector<double> sp=s, tp=tt;
        for (int t=0;t<ntri;++t) sp[t]=s[t]+h;
        std::vector<std::array<double,3>> g1(ntri); std::vector<double> qa1(ntri),qb1(ntri);
        evalPoint(sp, tt, g1, qa1, qb1);
        for (int t=0;t<ntri;++t) sp[t]=s[t];
        for (int t=0;t<ntri;++t) tp[t]=tt[t]+h;
        std::vector<std::array<double,3>> g2(ntri); std::vector<double> qa2(ntri),qb2(ntri);
        evalPoint(s, tp, g2, qa2, qb2);
        for (int t=0;t<ntri;++t) {
            double j11=(qa1[t]-qa[t])/h;
            double j21=(qb1[t]-qb[t])/h;
            double j12=(qa2[t]-qa[t])/h;
            double j22=(qb2[t]-qb[t])/h;
            double det=j11*j22 - j12*j21;
            double safe= (std::fabs(det)>1e-30)?det:1.0;
            double ds=-(j22*ra[t]-j12*rb[t])/safe;
            double dt= -(-j21*ra[t]+j11*rb[t])/safe;
            double step=std::hypot(ds,dt);
            double scale=std::min(1.0, 0.2/std::max(step,1e-30));
            s[t]+=ds*scale;
            tt[t]+=dt*scale;
        }
    }
    std::vector<std::array<double,3>> g(ntri);
    std::vector<double> qa(ntri), qb(ntri);
    evalPoint(s, tt, g, qa, qb);
    return g;
}
inline auto _dual_centroids(const std::vector<std::array<double,3>>& v, const std::vector<std::array<int,3>>& t, int max_iter=4, double tol=1e-11) { return dualCentroids(v,t,max_iter,tol); }
inline std::optional<std::array<double,3>> meridianCrossing(const std::array<double,3>& p0, const std::array<double,3>& p1) {
    std::array<double,3> n = {p0[1]*p1[2]-p0[2]*p1[1], p0[2]*p1[0]-p0[0]*p1[2], p0[0]*p1[1]-p0[1]*p1[0]};
    std::array<double,3> d = {-n[2], 0.0, n[1]};
    double nd = std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if (nd < 1e-15) return std::nullopt;
    d[0]/=nd; d[1]/=nd; d[2]/=nd;
    if (d[0] > 0.0) { d[0]=-d[0]; d[1]=-d[1]; d[2]=-d[2]; }
    if (d[0] >= -1e-15) return std::nullopt;
    auto angle = [](const std::array<double,3>& a, const std::array<double,3>& b) {
        double c = std::sqrt((a[1]*b[2]-a[2]*b[1])*(a[1]*b[2]-a[2]*b[1]) +
                             (a[2]*b[0]-a[0]*b[2])*(a[2]*b[0]-a[0]*b[2]) +
                             (a[0]*b[1]-a[1]*b[0])*(a[0]*b[1]-a[1]*b[0]));
        double dd = a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
        return std::atan2(c, dd);
    };
    double a0 = angle(p0, d);
    double a1 = angle(d, p1);
    double tot = angle(p0, p1);
    if (std::fabs((a0+a1)-tot) > 1e-7) return std::nullopt;
    return d;
}
inline auto _meridian_crossing(const std::array<double,3>& p0, const std::array<double,3>& p1) { return meridianCrossing(p0,p1); }

inline double angleBetween(const std::array<double,3>& a, const std::array<double,3>& b) {
    double c = std::sqrt((a[1]*b[2]-a[2]*b[1])*(a[1]*b[2]-a[2]*b[1]) +
                         (a[2]*b[0]-a[0]*b[2])*(a[2]*b[0]-a[0]*b[2]) +
                         (a[0]*b[1]-a[1]*b[0])*(a[0]*b[1]-a[1]*b[0]));
    double d = a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    return std::atan2(c, d);
}
inline double _angle(const std::array<double,3>& a, const std::array<double,3>& b) { return angleBetween(a,b); }
inline std::vector<vector_regions::PolygonPiece> ringTouchPoleToPieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& lon, const std::vector<double>& lat, const std::vector<char>& pole_mask);

inline std::vector<vector_regions::PolygonPiece> polarPiece(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u, double center_lat);

inline std::vector<vector_regions::PolygonPiece> splitRingPieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u);

inline std::optional<ClipNode> intersectBoundary(const ClipNode& prev, const ClipNode& cur, double bound);

inline std::vector<vector_regions::PolygonPiece> clipNodes(const std::vector<ClipNode>& nodesIn);

inline std::vector<vector_regions::PolygonPiece> ringToPieces(const std::vector<std::array<double,3>>& ring_xyz, double center_lat) {
    int m = (int)ring_xyz.size();
    if (m < 3) return {};
    std::vector<double> lon(m), lat(m);
    for (int k=0;k<m;++k) {
        lon[k] = normalizeLon(std::atan2(ring_xyz[k][1], ring_xyz[k][0])*kRadToDeg);
        lat[k] = std::asin(std::max(-1.0,std::min(1.0,ring_xyz[k][2])))*kRadToDeg;
    }
    std::vector<double> raw_diff(m);
    for (int k=0;k<m;++k) {
        if (k==m-1) raw_diff[k] = lon[0]-lon[k];
        else raw_diff[k] = lon[k+1]-lon[k];
    }
    std::vector<double> wrapped(m);
    for (int k=0;k<m;++k) { double w = std::fmod(raw_diff[k]+180.0,360.0); if (w<0) w+=360.0; w-=180.0; wrapped[k]=w; }
    double total_wrap=0; for (double w: wrapped) total_wrap+=w;
    bool crossing=false;
    for (int k=0;k<m;++k) if (std::fabs(raw_diff[k])>180.0) crossing=true;
    if (!crossing && std::fabs(total_wrap)<1.0) {
        vector_regions::Ring ring;
        for (int k=0;k<m;++k) ring.push_back(vector_regions::LonLat{lon[k], lat[k]});
        ring.push_back(ring.front());
        vector_regions::PolygonPiece piece; piece.push_back(ring);
        return {piece};
    }
    std::vector<char> pole_mask(m,0);
    for (int k=0;k<m;++k) if (std::fabs(std::fabs(lat[k])-90.0) <= 1e-9) pole_mask[k]=1;
    bool has_pole = false; for (char c: pole_mask) if (c) has_pole=true;
    if (has_pole && std::fabs(std::fabs(center_lat)-90.0) > 1e-9) {
        return ringTouchPoleToPieces(ring_xyz, lon, lat, pole_mask);
    }
    std::vector<double> u(m);
    u[0]=lon[0];
    for (int k=1;k<m;++k) u[k]=u[k-1]+arcLonDelta(ring_xyz[k-1], ring_xyz[k]);
    double u_close = u[m-1] + arcLonDelta(ring_xyz[m-1], ring_xyz[0]);
    double total = u_close - u[0];
    if (std::fabs(std::fabs(center_lat)-90.0) <= 1e-9 && std::fabs(std::fabs(total)-360.0) < 1.0) {
        return polarPiece(ring_xyz, u, center_lat);
    }
    return splitRingPieces(ring_xyz, u);
}
inline auto _ring_to_pieces(const std::vector<std::array<double,3>>& ring_xyz, double center_lat) { return ringToPieces(ring_xyz, center_lat); }
inline std::vector<vector_regions::PolygonPiece> ringTouchPoleToPieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& lon, const std::vector<double>& lat, const std::vector<char>& pole_mask) {
    int m = (int)ring_xyz.size();
    int start=0;
    for (int k=0;k<m;++k) if (!pole_mask[k]) { start=k; break; }
    std::vector<int> order;
    for (int t=0;t<m;++t) order.push_back((start+t)%m);
    struct Entry { double u; std::array<double,3> xyz; double lat; };
    std::vector<Entry> entries;
    std::array<double,3> prev_xyz = {0,0,0};
    double cur_u=0;
    bool cur_set=false;
    bool skip_delta=false;
    for (std::size_t pos=0; pos<order.size(); ++pos) {
        int idx=order[pos];
        if (pole_mask[idx]) {
            double pole_lat = (ring_xyz[idx][2] > 0) ? 90.0 : -90.0;
            std::array<double,3> pole_xyz = {0.0,0.0, (pole_lat>0?1.0:-1.0)};
            double u_prev = cur_u;
            int nxt_idx = order[(pos+1)%order.size()];
            double lon_next = lon[nxt_idx];
            double delta = std::fmod(lon_next - u_prev + 180.0, 360.0); if (delta<0) delta+=360.0; delta-=180.0;
            if (std::fabs(std::fabs(delta)-180.0) < 1e-9) {
                double cand_plus = u_prev + 180.0;
                double cand_minus = u_prev - 180.0;
                delta = (std::fabs(cand_plus) <= std::fabs(cand_minus)) ? 180.0 : -180.0;
            }
            double u_next = u_prev + delta;
            entries.push_back({u_prev, pole_xyz, pole_lat});
            entries.push_back({u_next, pole_xyz, pole_lat});
            cur_u = u_next;
            skip_delta = true;
            prev_xyz = pole_xyz;
            if (!cur_set) cur_set=true;
            continue;
        }
        if (!cur_set) { cur_u = lon[idx]; cur_set=true; }
        else if (!skip_delta) { cur_u = cur_u + arcLonDelta(prev_xyz, ring_xyz[idx]); }
        skip_delta = false;
        entries.push_back({cur_u, ring_xyz[idx], lat[idx]});
        prev_xyz = ring_xyz[idx];
    }
    std::array<double,3> first_xyz = entries[0].xyz;
    if (std::fabs(prev_xyz[2]) < 1.0 - 1e-12) {
        double delta_close = arcLonDelta(prev_xyz, first_xyz);
        cur_u = cur_u + delta_close;
    }
    std::vector<ClipNode> nodes;
    for (auto& e : entries) nodes.push_back({e.u, e.xyz, e.lat});
    return clipNodes(nodes);
}
inline auto _ring_touch_pole_to_pieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& lon, const std::vector<double>& lat, const std::vector<char>& pole_mask) { return ringTouchPoleToPieces(ring_xyz, lon, lat, pole_mask); }
inline std::optional<ClipNode> intersectBoundary(const ClipNode& prev, const ClipNode& cur, double bound);

inline std::vector<vector_regions::PolygonPiece> clipNodes(const std::vector<ClipNode>& nodesIn) {
    int m = (int)nodesIn.size();
    std::vector<double> u_all(m);
    for (int k=0;k<m;++k) u_all[k]=nodesIn[k].u;
    double u_min=*std::min_element(u_all.begin(),u_all.end());
    double u_max=*std::max_element(u_all.begin(),u_all.end());
    std::vector<vector_regions::PolygonPiece> pieces;
    int m_lo = (int)std::floor((u_min - 180.0)/360.0);
    int m_hi = (int)std::ceil((u_max + 180.0)/360.0);
    for (int m_shift=m_lo; m_shift<=m_hi; ++m_shift) {
        double L = -180.0 + 360.0*m_shift;
        double R = 180.0 + 360.0*m_shift;
        if (u_max < L - 1e-12 || u_min > R + 1e-12) continue;
        std::vector<ClipNode> clipped;
        {
            std::vector<ClipNode> out;
            int n=(int)nodesIn.size();
            for (int k=0;k<n;++k) {
                ClipNode prev = nodesIn[(k-1+n)%n];
                ClipNode cur = nodesIn[k];
                bool in_prev = (prev.u >= L - 1e-13);
                bool in_cur = (cur.u >= L - 1e-13);
                if (in_cur) {
                    if (!in_prev) {
                        auto inter = intersectBoundary(prev, cur, L);
                        if (inter) out.push_back(*inter);
                    }
                    out.push_back(cur);
                } else if (in_prev) {
                    auto inter = intersectBoundary(prev, cur, L);
                    if (inter) out.push_back(*inter);
                }
            }
            clipped = out;
        }
        if ((int)clipped.size() < 3) continue;
        {
            std::vector<ClipNode> out;
            int n=(int)clipped.size();
            for (int k=0;k<n;++k) {
                ClipNode prev = clipped[(k-1+n)%n];
                ClipNode cur = clipped[k];
                bool in_prev = (prev.u <= R + 1e-13);
                bool in_cur = (cur.u <= R + 1e-13);
                if (in_cur) {
                    if (!in_prev) {
                        auto inter = intersectBoundary(prev, cur, R);
                        if (inter) out.push_back(*inter);
                    }
                    out.push_back(cur);
                } else if (in_prev) {
                    auto inter = intersectBoundary(prev, cur, R);
                    if (inter) out.push_back(*inter);
                }
            }
            clipped = out;
        }
        if ((int)clipped.size() < 3) continue;
        vector_regions::Ring ring;
        for (auto& nd : clipped) {
            double lon_v = nd.u - 360.0*m_shift;
            lon_v = std::max(-180.0, std::min(180.0, lon_v));
            if (std::fabs(lon_v+180.0)<1e-12) lon_v=-180.0;
            else if (std::fabs(lon_v-180.0)<1e-12) lon_v=180.0;
            if (ring.empty() || std::fabs(ring.back().lon-lon_v)>1e-13 || std::fabs(ring.back().lat-nd.lat)>1e-13) {
                ring.push_back(vector_regions::LonLat{lon_v, nd.lat});
            }
        }
        if ((int)ring.size() < 3) continue;
        if (std::fabs(ring.front().lon-ring.back().lon)>1e-13 || std::fabs(ring.front().lat-ring.back().lat)>1e-13) {
            ring.push_back(ring.front());
        }
        double s=0;
        for (std::size_t k=0;k+1<ring.size();++k) s += ring[k].lon*ring[k+1].lat - ring[k+1].lon*ring[k].lat;
        s = 0.5*s;
        if (std::fabs(s) <= 1e-12) continue;
        vector_regions::PolygonPiece piece; piece.push_back(ring);
        pieces.push_back(piece);
    }
    return pieces;
}
inline auto _clip_nodes(const std::vector<ClipNode>& nodes) { return clipNodes(nodes); }

inline std::optional<ClipNode> intersectBoundary(const ClipNode& prev, const ClipNode& cur, double bound) {
    auto pt = meridianCrossing(prev.xyz, cur.xyz);
    if (!pt) {
        if (std::fabs(prev.u - bound) <= 1e-10) return ClipNode{bound, prev.xyz, prev.lat};
        if (std::fabs(cur.u - bound) <= 1e-10) return ClipNode{bound, cur.xyz, cur.lat};
        double du = cur.u - prev.u;
        if (std::fabs(du) < 1e-15) return std::nullopt;
        double t = (bound - prev.u)/du;
        t = std::max(0.0, std::min(1.0, t));
        std::array<double,3> xyz = { prev.xyz[0]*(1-t)+cur.xyz[0]*t,
                                     prev.xyz[1]*(1-t)+cur.xyz[1]*t,
                                     prev.xyz[2]*(1-t)+cur.xyz[2]*t };
        double n = std::sqrt(xyz[0]*xyz[0]+xyz[1]*xyz[1]+xyz[2]*xyz[2]);
        if (n>0) { xyz[0]/=n; xyz[1]/=n; xyz[2]/=n; }
        double latv = std::asin(std::max(-1.0,std::min(1.0,xyz[2])))*kRadToDeg;
        return ClipNode{bound, xyz, latv};
    }
    double latv = std::asin(std::max(-1.0,std::min(1.0,(*pt)[2])))*kRadToDeg;
    return ClipNode{bound, *pt, latv};
}
inline auto _intersect_boundary(const ClipNode& prev, const ClipNode& cur, double bound) { return intersectBoundary(prev,cur,bound); }

inline std::vector<vector_regions::PolygonPiece> polarPiece(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u, double center_lat) {
    int m = (int)ring_xyz.size();
    double u_close = u[m-1] + arcLonDelta(ring_xyz[m-1], ring_xyz[0]);
    int cross_edge=-1;
    std::optional<std::array<double,3>> cross_point;
    bool found=false;
    for (int k=0;k<m && !found;++k) {
        int k2=(k+1)%m;
        double a_u = u[k];
        double b_u = (k2==0) ? u_close : u[k2];
        double lo = std::min(a_u,b_u), hi=std::max(a_u,b_u);
        int k0 = (int)std::floor((lo-180.0)/360.0);
        std::vector<double> candidates = {180.0+360.0*k0, 180.0+360.0*(k0+1), 180.0+360.0*(k0+2)};
        for (double boundary : candidates) {
            if (lo < boundary && boundary < hi) {
                auto pt = meridianCrossing(ring_xyz[k], ring_xyz[k2]);
                if (pt) { cross_edge=k; cross_point=pt; found=true; break; }
            } else if (std::fabs(a_u-boundary)<=1e-10 || std::fabs(b_u-boundary)<=1e-10) {
                cross_edge=k;
                cross_point = (std::fabs(a_u-boundary)<=1e-10) ? ring_xyz[k] : ring_xyz[k2];
                found=true; break;
            }
        }
    }
    if (!found || !cross_point) {
        std::vector<ClipNode> nodes;
        std::vector<double> lat(m);
        for (int k=0;k<m;++k) lat[k]=std::asin(std::max(-1.0,std::min(1.0,ring_xyz[k][2])))*kRadToDeg;
        for (int k=0;k<m;++k) nodes.push_back({u[k], ring_xyz[k], lat[k]});
        return clipNodes(nodes);
    }
    std::array<double,3> xyz = *cross_point;
    double lat_c = std::asin(std::max(-1.0,std::min(1.0,xyz[2])))*kRadToDeg;
    std::vector<std::array<double,3>> chain_xyz; chain_xyz.push_back(xyz);
    std::vector<double> chain_u; chain_u.push_back(0.0);
    std::array<double,3> prev = xyz;
    for (int t=0;t<m;++t) {
        auto v = ring_xyz[(cross_edge+1+t)%m];
        chain_u.push_back(chain_u.back() + arcLonDelta(prev, v));
        chain_xyz.push_back(v);
        prev = v;
    }
    chain_u.push_back(chain_u.back() + arcLonDelta(prev, xyz));
    chain_xyz.push_back(xyz);
    double total_chain = chain_u.back();
    double sgn = (total_chain > 0) ? 1.0 : -1.0;
    std::vector<std::pair<double,double>> pts;
    int last_idx = (int)chain_xyz.size()-1;
    for (std::size_t k=0;k<chain_xyz.size();++k) {
        double lon_k, lat_k;
        if (k==0) { lon_k = (sgn>0)? -180.0 : 180.0; lat_k = lat_c; }
        else if (k==(std::size_t)last_idx) { lon_k = (sgn>0)? 180.0 : -180.0; lat_k = lat_c; }
        else {
            double u_k = ((sgn>0)? -180.0 : 180.0) + chain_u[k];
            lon_k = std::max(-180.0, std::min(180.0, u_k));
            lat_k = std::asin(std::max(-1.0,std::min(1.0,chain_xyz[k][2])))*kRadToDeg;
        }
        pts.push_back({lon_k, lat_k});
    }
    std::vector<std::pair<double,double>> cleaned;
    for (auto& p : pts) {
        if (cleaned.empty() || std::fabs(cleaned.back().first-p.first)>1e-12 || std::fabs(cleaned.back().second-p.second)>1e-12) cleaned.push_back(p);
    }
    pts = cleaned;
    double pole_lat = (center_lat >= 0.0) ? 90.0 : -90.0;
    auto last = pts.back();
    auto first = pts.front();
    pts.push_back({last.first, pole_lat});
    pts.push_back({first.first, pole_lat});
    pts.push_back({first.first, first.second});
    vector_regions::Ring ring;
    for (auto& p : pts) ring.push_back(vector_regions::LonLat{p.first, p.second});
    vector_regions::PolygonPiece piece; piece.push_back(ring);
    return {piece};
}
inline auto _polar_piece(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u, double center_lat) { return polarPiece(ring_xyz, u, center_lat); }

inline std::vector<vector_regions::PolygonPiece> splitRingPieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u) {
    int m = (int)ring_xyz.size();
    std::vector<double> lat(m);
    for (int k=0;k<m;++k) lat[k]=std::asin(std::max(-1.0,std::min(1.0,ring_xyz[k][2])))*kRadToDeg;
    std::vector<ClipNode> nodes;
    for (int k=0;k<m;++k) nodes.push_back({u[k], ring_xyz[k], lat[k]});
    return clipNodes(nodes);
}
inline auto _split_ring_pieces(const std::vector<std::array<double,3>>& ring_xyz, const std::vector<double>& u) { return splitRingPieces(ring_xyz, u); }
inline bool pointInRingXyz(const std::array<double,3>& q, const std::vector<std::array<double,3>>& ring_xyz) {
    std::array<double,3> ref = (std::fabs(q[2]) < 0.9) ? std::array<double,3>{0,0,1} : std::array<double,3>{1,0,0};
    std::array<double,3> e1 = {ref[1]*q[2]-ref[2]*q[1], ref[2]*q[0]-ref[0]*q[2], ref[0]*q[1]-ref[1]*q[0]};
    double n1 = std::sqrt(e1[0]*e1[0]+e1[1]*e1[1]+e1[2]*e1[2]);
    if (n1 <= 0.0) return false;
    e1[0]/=n1; e1[1]/=n1; e1[2]/=n1;
    std::array<double,3> e2 = {q[1]*e1[2]-q[2]*e1[1], q[2]*e1[0]-q[0]*e1[2], q[0]*e1[1]-q[1]*e1[0]};
    int n = (int)ring_xyz.size();
    if (n < 2) return false;
    double sum=0;
    for (int i=0;i<n-1;++i) {
        const auto& a = ring_xyz[i];
        const auto& b = ring_xyz[i+1];
        double qa = a[0]*q[0]+a[1]*q[1]+a[2]*q[2];
        double qb = b[0]*q[0]+b[1]*q[1]+b[2]*q[2];
        bool good = (qa > 1e-12) && (qb > 1e-12);
        if (!good) continue;
        double ax = (a[0]*e1[0]+a[1]*e1[1]+a[2]*e1[2])/qa;
        double ay = (a[0]*e2[0]+a[1]*e2[1]+a[2]*e2[2])/qa;
        double bx = (b[0]*e1[0]+b[1]*e1[1]+b[2]*e1[2])/qb;
        double by = (b[0]*e2[0]+b[1]*e2[1]+b[2]*e2[2])/qb;
        double ang = std::atan2(ax*by - ay*bx, ax*bx + ay*by);
        sum += ang;
    }
    double wind = sum/(2.0*kPi);
    return std::fabs(wind) > 0.5;
}
inline bool _point_in_ring_xyz(const std::array<double,3>& q, const std::vector<std::array<double,3>>& ring_xyz) { return pointInRingXyz(q, ring_xyz); }
inline Mesh buildMesh(double radius_km = DEFAULT_RADIUS_KM,
                      int freq = DEFAULT_FREQ,
                      int refine_levels = DEFAULT_REFINE_LEVELS,
                      double refine_threshold = DEFAULT_REFINE_THRESHOLD,
                      const std::optional<std::vector<double>>& refine_scores = std::nullopt,
                      const RefineFieldFn& refine_field = RefineFieldFn{},
                      int seed = 0) {
    if (freq < 1) throw std::invalid_argument("freq must be >=1");
    if (refine_levels < 0) throw std::invalid_argument("refine_levels must be >=0");
    if (!std::isfinite(radius_km) || radius_km <= 0.0) throw std::invalid_argument("radius_km must be >0");
    if (refine_scores.has_value() && refine_field) throw std::invalid_argument("refine_scores and refine_field are mutually exclusive");
    double radius_m = radius_km * 1000.0;
    auto [verts, tris] = icosaGrid(freq);
    verts = normalizeRows(verts);
    tris = orientTris(verts, tris);

    // Adaptive red-green refinement (Python build_mesh loop).
    std::optional<std::vector<double>> vertex_scores;
    if (refine_scores.has_value()) {
        const std::vector<double>& arr = *refine_scores;
        if (arr.size() != verts.size())
            throw std::invalid_argument("refine_scores: wrong shape");
        for (double v : arr)
            if (!std::isfinite(v)) throw std::invalid_argument("refine_scores contains NaN/inf");
        vertex_scores = arr;
    }
    for (int level = 0; level < refine_levels; ++level) {
        if (!vertex_scores.has_value() && !refine_field) break;
        const std::size_t ntri = tris.size();
        std::vector<std::array<double,3>> centroids(ntri);
        for (std::size_t t = 0; t < ntri; ++t) {
            const auto& a = verts[static_cast<std::size_t>(tris[t][0])];
            const auto& b = verts[static_cast<std::size_t>(tris[t][1])];
            const auto& c = verts[static_cast<std::size_t>(tris[t][2])];
            double x = (a[0] + b[0] + c[0]) / 3.0;
            double y = (a[1] + b[1] + c[1]) / 3.0;
            double z = (a[2] + b[2] + c[2]) / 3.0;
            double nrm = std::sqrt(x*x + y*y + z*z);
            if (nrm > 0.0) { x /= nrm; y /= nrm; z /= nrm; }
            centroids[t] = {x, y, z};
        }
        std::vector<double> sc(ntri);
        if (vertex_scores.has_value()) {
            const auto& vs = *vertex_scores;
            for (std::size_t t = 0; t < ntri; ++t) {
                sc[t] = (vs[static_cast<std::size_t>(tris[t][0])] +
                         vs[static_cast<std::size_t>(tris[t][1])] +
                         vs[static_cast<std::size_t>(tris[t][2])]) / 3.0;
            }
        } else {
            sc = refine_field(centroids);
            if (sc.size() != ntri)
                throw std::invalid_argument("refine_field: wrong shape");
            for (double v : sc)
                if (!std::isfinite(v)) throw std::invalid_argument("refine_field returned NaN/inf");
        }
        std::vector<char> marked(ntri, 0);
        bool any_marked = false;
        for (std::size_t t = 0; t < ntri; ++t) {
            if (sc[t] >= refine_threshold) { marked[t] = 1; any_marked = true; }
        }
        if (!any_marked) break;
        RefineResult rr = refineTriangles(verts, tris, marked);
        if (vertex_scores.has_value()) {
            const auto& vs = *vertex_scores;
            std::vector<double> old_scores = vs;
            std::vector<double> new_scores;
            new_scores.reserve(rr.new_edge_pairs.size());
            for (const auto& pr : rr.new_edge_pairs) {
                new_scores.push_back(0.5 * (old_scores[static_cast<std::size_t>(pr[0])] +
                                            old_scores[static_cast<std::size_t>(pr[1])]));
            }
            old_scores.insert(old_scores.end(), new_scores.begin(), new_scores.end());
            vertex_scores = std::move(old_scores);
        }
        verts = std::move(rr.verts);
        tris = std::move(rr.tris);
    }
    verts = normalizeRows(verts);
    tris = orientTris(verts, tris);
    int n = (int)verts.size();
    int f = (int)tris.size();

    // areas
    std::vector<double> face_area_sr(f);
    for (int t=0;t<f;++t) {
        auto a=verts[tris[t][0]], b=verts[tris[t][1]], c=verts[tris[t][2]];
        double cx=b[1]*c[2]-b[2]*c[1];
        double cy=b[2]*c[0]-b[0]*c[2];
        double cz=b[0]*c[1]-b[1]*c[0];
        double num=std::fabs(a[0]*cx+a[1]*cy+a[2]*cz);
        double d=1.0+(a[0]*b[0]+a[1]*b[1]+a[2]*b[2])
                +(b[0]*c[0]+b[1]*c[1]+b[2]*c[2])
                +(c[0]*a[0]+c[1]*a[1]+c[2]*a[2]);
        face_area_sr[t]=2.0*std::atan2(num,d);
    }
    std::vector<double> cell_area_sr(n,0.0);
    for (int t=0;t<f;++t) {
        double share = face_area_sr[t]/3.0;
        for (int k=0;k<3;++k) cell_area_sr[tris[t][k]] += share;
    }
    std::vector<double> areas_m2(n);
    for (int i=0;i<n;++i) areas_m2[i]=cell_area_sr[i]*radius_m*radius_m;

    auto [centers_lon, centers_lat] = lonlatFromXyz(verts);

    // raw edges
    std::vector<std::pair<int,int>> raw_edges;
    raw_edges.reserve(f*3);
    for (int t=0;t<f;++t) {
        std::array<std::pair<int,int>,3> es = {std::make_pair(tris[t][0],tris[t][1]),
            {tris[t][1],tris[t][2]}, {tris[t][2],tris[t][0]}};
        for (int k=0;k<3;++k) {
            int a=es[k].first, b=es[k].second;
            if (a>b) std::swap(a,b);
            raw_edges.push_back({a,b});
        }
    }
    // unique edges sorted
    std::vector<std::pair<int,int>> edges_ab = raw_edges;
    std::sort(edges_ab.begin(), edges_ab.end());
    edges_ab.erase(std::unique(edges_ab.begin(), edges_ab.end()), edges_ab.end());
    int e = (int)edges_ab.size();

    // mid and dual centroids
    std::vector<std::array<double,3>> mid(e);
    for (int k=0;k<e;++k) {
        mid[k] = normalizeRows({{verts[edges_ab[k].first][0]+verts[edges_ab[k].second][0],
                                verts[edges_ab[k].first][1]+verts[edges_ab[k].second][1],
                                verts[edges_ab[k].first][2]+verts[edges_ab[k].second][2]}})[0];
    }
    auto cen = dualCentroids(verts, tris);

    std::vector<double> edge_length_sr(e), edge_length_m(e);
    for (int k=0;k<e;++k) {
        edge_length_sr[k] = arcAngle({verts[edges_ab[k].first]},{verts[edges_ab[k].second]})[0];
        edge_length_m[k] = edge_length_sr[k]*radius_m;
    }
    // shared length
    // inv mapping from raw edge to unique edge
    // build map pair->edge id
    std::map<std::pair<int,int>,int> edgeId;
    for (int k=0;k<e;++k) edgeId[edges_ab[k]]=k;
    std::vector<int> inv_raw(raw_edges.size());
    for (std::size_t r=0;r<raw_edges.size();++r) inv_raw[r]=edgeId[raw_edges[r]];
    // faces for each raw edge: t*3 + k
    std::vector<int> flat_eid = inv_raw; // length f*3
    std::vector<int> flat_face(raw_edges.size());
    for (int t=0;t<f;++t) for (int k=0;k<3;++k) flat_face[t*3+k]=t;
    // shared_sr bincount
    std::vector<double> shared_sr(e,0.0);
    for (std::size_t r=0;r<raw_edges.size();++r) {
        int eid = flat_eid[r];
        int face = flat_face[r];
        // mid[eid], cen[face]
        double ang = arcAngle({mid[eid]},{cen[face]})[0];
        shared_sr[eid] += ang;
    }
    std::vector<double> shared_length_m(e);
    for (int k=0;k<e;++k) shared_length_m[k]=shared_sr[k]*radius_m;

    // neighbors (sorted)
    // build adjacency
    std::vector<std::vector<int>> neighbors(n);
    for (int k=0;k<e;++k) {
        neighbors[edges_ab[k].first].push_back(edges_ab[k].second);
        neighbors[edges_ab[k].second].push_back(edges_ab[k].first);
    }
    for (int i=0;i<n;++i) {
        std::sort(neighbors[i].begin(), neighbors[i].end());
        neighbors[i].erase(std::unique(neighbors[i].begin(), neighbors[i].end()), neighbors[i].end());
    }

    // polygon construction: slow/fast
    // offsets_b per cell for point_s
    // Collect point_all
    std::vector<std::array<double,3>> point_all;
    point_all.reserve(e*2 + f*3);
    for (int k=0;k<e;++k) { point_all.push_back(mid[k]); point_all.push_back(mid[k]); }
    for (int t=0;t<f;++t) { point_all.push_back(cen[t]); point_all.push_back(cen[t]); point_all.push_back(cen[t]); }
    std::vector<int> cell_all;
    cell_all.reserve(point_all.size());
    for (int k=0;k<e;++k) { cell_all.push_back(edges_ab[k].first); cell_all.push_back(edges_ab[k].second); }
    for (int t=0;t<f;++t) { cell_all.push_back(tris[t][0]); cell_all.push_back(tris[t][1]); cell_all.push_back(tris[t][2]); }

    // sort point_all by cell then angle
    // compute angle
    std::vector<double> angs(point_all.size());
    for (std::size_t p=0;p<point_all.size();++p) {
        int ci = cell_all[p];
        auto center = verts[ci];
        std::array<double,3> ref = (std::fabs(center[2]) < 0.9) ? std::array<double,3>{0,0,1} : std::array<double,3>{1,0,0};
        // e1 = normalize(cross(ref, center))
        std::array<double,3> e1 = {ref[1]*center[2]-ref[2]*center[1], ref[2]*center[0]-ref[0]*center[2], ref[0]*center[1]-ref[1]*center[0]};
        double nrm=std::sqrt(e1[0]*e1[0]+e1[1]*e1[1]+e1[2]*e1[2]);
        if (nrm>0){e1[0]/=nrm;e1[1]/=nrm;e1[2]/=nrm;}
        std::array<double,3> e2 = {center[1]*e1[2]-center[2]*e1[1], center[2]*e1[0]-center[0]*e1[2], center[0]*e1[1]-center[1]*e1[0]};
        double uu = point_all[p][0]*e1[0]+point_all[p][1]*e1[1]+point_all[p][2]*e1[2];
        double vv = point_all[p][0]*e2[0]+point_all[p][1]*e2[1]+point_all[p][2]*e2[2];
        angs[p] = std::atan2(vv, uu);
    }
    // lexsort by cell then ang: sort indices
    std::vector<std::size_t> order(point_all.size());
    for (std::size_t i=0;i<order.size();++i) order[i]=i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (cell_all[a] != cell_all[b]) return cell_all[a] < cell_all[b];
        return angs[a] < angs[b];
    });
    std::vector<int> cell_s(point_all.size());
    std::vector<std::array<double,3>> point_s(point_all.size());
    std::vector<double> ang_s(point_all.size());
    for (std::size_t i=0;i<order.size();++i) {
        cell_s[i]=cell_all[order[i]];
        point_s[i]=point_all[order[i]];
        ang_s[i]=angs[order[i]];
    }
    // offsets_b
    std::vector<int> counts_b(n+1,0);
    for (int c : cell_s) counts_b[c+1]++;
    // cumulative
    for (int i=1;i<=n;++i) counts_b[i]+=counts_b[i-1];
    // offsets_b size n+1
    std::vector<int> offsets_b(n+1,0);
    for (int i=0;i<n;++i) offsets_b[i+1]=counts_b[i+1];
    // is_slow
    std::vector<char> is_slow(n,0);
    for (int i=0;i<n;++i) {
        int start=offsets_b[i];
        int end=offsets_b[i+1];
        if (start>=end) { is_slow[i]=0; continue; }
        // total_w = sum wrapped diffs of lon
        // compute lon of point_s slice
        double total_w=0;
        double max_abs_raw=0;
        for (int k=start;k<end;++k) {
            int k2 = (k+1<end)? k+1 : start;
            // lon
            auto lonOf = [](const std::array<double,3>& p){ return normalizeLon(std::atan2(p[1],p[0])*kRadToDeg); };
            double lon_k = lonOf(point_s[k]);
            double lon_k2 = lonOf(point_s[k2]);
            double raw = lon_k2 - lon_k;
            double wrapped = std::fmod(raw+180.0,360.0); if (wrapped<0) wrapped+=360.0; wrapped-=180.0;
            total_w += wrapped;
            max_abs_raw = std::max(max_abs_raw, std::fabs(raw));
        }
        is_slow[i] = (max_abs_raw > 180.0) || (std::fabs(std::fabs(total_w)-360.0) < 1.0);
    }

    // build cells
    std::vector<Cell> cells(n);
    for (int i=0;i<n;++i) {
        int start=offsets_b[i];
        int end=offsets_b[i+1];
        std::vector<std::array<double,3>> ring_xyz(point_s.begin()+start, point_s.begin()+end);
        std::vector<vector_regions::PolygonPiece> pieces;
        if (is_slow[i]) {
            pieces = ringToPieces(ring_xyz, centers_lat[i]);
        } else {
            vector_regions::Ring ring;
            for (int k=start;k<end;++k) {
                double lon_v = normalizeLon(std::atan2(point_s[k][1], point_s[k][0])*kRadToDeg);
                double lat_v = std::asin(std::max(-1.0,std::min(1.0,point_s[k][2])))*kRadToDeg;
                ring.push_back(vector_regions::LonLat{lon_v, lat_v});
            }
            if (!ring.empty()) ring.push_back(ring.front());
            vector_regions::PolygonPiece piece; piece.push_back(ring);
            pieces = {piece};
        }
        cells[i].id = i;
        cells[i].center_lon = centers_lon[i];
        cells[i].center_lat = centers_lat[i];
        cells[i].area_m2 = areas_m2[i];
        cells[i].polygon = pieces;
        cells[i].neighbors = neighbors[i];
    }

    std::vector<Edge> edges(e);
    for (int k=0;k<e;++k) {
        edges[k].a = edges_ab[k].first;
        edges[k].b = edges_ab[k].second;
        edges[k].length_m = edge_length_m[k];
        edges[k].shared_length_m = shared_length_m[k];
    }

    Mesh mesh;
    mesh.radius_m = radius_m;
    mesh.strategy = GRID_STRATEGY;
    worldsim::JsonValue params(worldsim::JsonObject{});
    params.set("freq", freq);
    params.set("refineLevels", refine_levels);
    params.set("refineThreshold", refine_threshold);
    params.set("seed", seed);
    mesh.params = params;
    mesh.cells = std::move(cells);
    mesh.edges = std::move(edges);
    mesh.centers_xyz = verts;
    mesh.index = std::nullopt;
    mesh.ensureIndex();
    return mesh;
}
inline Mesh build_mesh(double radius_km = DEFAULT_RADIUS_KM,
                      int freq = DEFAULT_FREQ,
                      int refine_levels = DEFAULT_REFINE_LEVELS,
                      double refine_threshold = DEFAULT_REFINE_THRESHOLD,
                      const std::optional<std::vector<double>>& refine_scores = std::nullopt,
                      const RefineFieldFn& refine_field = RefineFieldFn{},
                      int seed = 0) {
    return buildMesh(radius_km, freq, refine_levels, refine_threshold,
                     refine_scores, refine_field, seed);
}
// _flatten_polygons helper
struct FlatPolygons {
    std::vector<int> cell_offsets;
    std::vector<int> piece_offsets;
    std::vector<int> ring_sizes;
    std::vector<std::array<double,2>> lonlat;
};

inline FlatPolygons flattenPolygons(const Mesh& mesh) {
    FlatPolygons out;
    out.cell_offsets.push_back(0);
    out.piece_offsets.push_back(0);
    for (const Cell& c : mesh.cells) {
        const auto& poly = c.polygon;
        for (const auto& piece : poly) {
            if (piece.size() != 1)
                throw std::invalid_argument("polygon piece must have one ring");
            const auto& ring = piece[0];
            out.ring_sizes.push_back((int)ring.size());
            for (const auto& pt : ring) out.lonlat.push_back({pt.lon, pt.lat});
            out.piece_offsets.push_back((int)out.lonlat.size());
        }
        out.cell_offsets.push_back((int)out.ring_sizes.size());
    }
    return out;
}
inline FlatPolygons _flatten_polygons(const Mesh& mesh) { return flattenPolygons(mesh); }
inline LookupIndex buildLookupIndex(const Mesh& mesh) {
    LookupIndex idx;
    int n = (int)mesh.cells.size();
    FlatPolygons flat = flattenPolygons(mesh);
    int p_count = (int)flat.ring_sizes.size();
    // xyz of lonlat
    std::vector<std::array<double,3>> xyz(flat.lonlat.size());
    for (std::size_t i=0;i<flat.lonlat.size();++i) {
        xyz[i] = xyzScalar(flat.lonlat[i][0], flat.lonlat[i][1]);
    }
    // pieces_edge_counts
    std::vector<int> pieces_edge_counts(p_count);
    for (int p=0;p<p_count;++p) pieces_edge_counts[p] = std::max(flat.ring_sizes[p]-1, 0);
    // total_edges
    int total_edges = 0; for (int c : pieces_edge_counts) total_edges += c;
    // edge_piece
    std::vector<int> edge_piece; edge_piece.reserve(total_edges);
    std::vector<int> edge_local; edge_local.reserve(total_edges);
    for (int p=0;p<p_count;++p) {
        for (int k=0;k<pieces_edge_counts[p];++k) {
            edge_piece.push_back(p);
            edge_local.push_back(k);
        }
    }
    // v0_idx, v1_idx
    std::vector<int> v0_idx(total_edges), v1_idx(total_edges);
    for (int e=0;e<total_edges;++e) {
        int p = edge_piece[e];
        // piece offset in lonlat
        // Actually piece_offsets[p] is start index for piece p
        int v0 = flat.piece_offsets[p] + edge_local[e];
        int v1 = v0 + 1;
        v0_idx[e]=v0;
        v1_idx[e]=v1;
    }
    // piece_to_cell
    std::vector<int> piece_to_cell(p_count);
    {
        for (int i=0;i<n;++i) {
            int npieces = flat.cell_offsets[i+1]-flat.cell_offsets[i];
            for (int k=0;k<npieces;++k) piece_to_cell[flat.cell_offsets[i]+k] = i;
        }
    }
    // edge_cell
    std::vector<int> edge_cell(total_edges);
    for (int e=0;e<total_edges;++e) edge_cell[e] = piece_to_cell[edge_piece[e]];
    // cell_edge_counts
    std::vector<int> cell_edge_counts(n,0);
    for (int c : edge_cell) if (c>=0 && c<n) cell_edge_counts[c]++;
    std::vector<int> cell_edge_starts(n+1,0);
    for (int i=0;i<n;++i) cell_edge_starts[i+1]=cell_edge_starts[i]+cell_edge_counts[i];
    // Global edge indices per cell (ascending; edges are generated in cell order).
    std::vector<std::vector<int>> cell_edges(n);
    for (int e=0;e<total_edges;++e) {
        int c = edge_cell[e];
        if (c >= 0 && c < n) cell_edges[c].push_back(e);
    }
    for (int i=0;i<n;++i) std::sort(cell_edges[i].begin(), cell_edges[i].end());

    // edges_a/b
    idx.edges_a.resize(total_edges);
    idx.edges_b.resize(total_edges);
    for (int e=0;e<total_edges;++e) {
        idx.edges_a[e] = xyz[v0_idx[e]];
        idx.edges_b[e] = xyz[v1_idx[e]];
    }
    // normals = cross(edges_a, edges_b)
    idx.edge_normals.resize(total_edges);
    for (int e=0;e<total_edges;++e) {
        auto a=idx.edges_a[e], b=idx.edges_b[e];
        idx.edge_normals[e] = {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    }
    // valid_edge
    idx.valid_edge.resize(total_edges);
    idx.boundary_len.resize(total_edges);
    for (int e=0;e<total_edges;++e) {
        double len = std::sqrt(idx.edge_normals[e][0]*idx.edge_normals[e][0]+idx.edge_normals[e][1]*idx.edge_normals[e][1]+idx.edge_normals[e][2]*idx.edge_normals[e][2]);
        idx.boundary_len[e]=len;
        idx.valid_edge[e] = (len > 1e-15) ? 1 : 0;
    }
    // boundary_ok = valid_edge, minus artificial pole closures (port of the
    // Python mask: edges of a clamp-through-pole closure are not boundaries).
    idx.boundary_ok = idx.valid_edge;
    if (total_edges > 0 && !flat.lonlat.empty()) {
        std::vector<char> is_pole_vert(flat.lonlat.size(), 0);
        for (std::size_t i = 0; i < flat.lonlat.size(); ++i)
            if (std::fabs(std::fabs(flat.lonlat[i][1]) - 90.0) <= 1e-12) is_pole_vert[i] = 1;
        std::vector<char> pp_edge(total_edges, 0);
        for (int e = 0; e < total_edges; ++e) {
            if (is_pole_vert[static_cast<std::size_t>(v0_idx[e])] &&
                is_pole_vert[static_cast<std::size_t>(v1_idx[e])])
                pp_edge[e] = 1;
        }
        std::vector<int> piece_edge_starts(p_count, 0);
        {
            int acc = 0;
            for (int p = 0; p < p_count; ++p) {
                piece_edge_starts[p] = acc;
                acc += pieces_edge_counts[p];
            }
        }
        for (int p = 0; p < p_count; ++p) {
            const int base = piece_edge_starts[p];
            bool any_pp = false;
            for (int loc = 0; loc < pieces_edge_counts[p]; ++loc)
                if (pp_edge[static_cast<std::size_t>(base + loc)]) { any_pp = true; break; }
            if (!any_pp) continue;
            const int v0 = flat.piece_offsets[p];
            const int n_pts = flat.ring_sizes[p];
            if (n_pts < 4) continue;
            std::vector<char> pole_loc(static_cast<std::size_t>(n_pts), 0);
            for (int k = 0; k < n_pts; ++k)
                if (std::fabs(std::fabs(flat.lonlat[static_cast<std::size_t>(v0 + k)][1]) - 90.0) <= 1e-12)
                    pole_loc[static_cast<std::size_t>(k)] = 1;
            for (int k = 0; k < n_pts - 2; ++k) {
                if (!(pole_loc[static_cast<std::size_t>(k)] &&
                      pole_loc[static_cast<std::size_t>(k + 1)])) continue;
                int prev_pos = (k > 0) ? k - 1 : n_pts - 2;
                int next_pos = k + 2;
                if (next_pos >= n_pts) continue;
                const auto& p_prev = flat.lonlat[static_cast<std::size_t>(v0 + prev_pos)];
                const auto& p_next = flat.lonlat[static_cast<std::size_t>(v0 + next_pos)];
                auto x_prev = xyzScalar(p_prev[0], p_prev[1]);
                auto x_next = xyzScalar(p_next[0], p_next[1]);
                double dot = x_prev[0]*x_next[0] + x_prev[1]*x_next[1] + x_prev[2]*x_next[2];
                if (dot > 1.0 - 1e-18) {
                    std::set<int> artificial_loc;
                    artificial_loc.insert(k);
                    if (prev_pos <= n_pts - 2) artificial_loc.insert(prev_pos);
                    if (next_pos <= n_pts - 2) artificial_loc.insert(next_pos);
                    for (int loc : artificial_loc) {
                        int gi = base + loc;
                        if (gi >= 0 && gi < static_cast<int>(idx.boundary_ok.size()))
                            idx.boundary_ok[static_cast<std::size_t>(gi)] = 0;
                    }
                }
            }
        }
    }

    // bins
    idx.n_lat = (int)std::ceil(180.0/INDEX_BIN_DEG);
    idx.n_lon = (int)std::ceil(360.0/INDEX_BIN_DEG);
    // bbox per piece
    // map piece->cell
    // bin cells
    std::map<std::pair<int,int>, std::set<int>> bin_cells;
    for (int p=0;p<p_count;++p) {
        int cid = piece_to_cell[p];
        // bbox of piece ring
        int v0 = flat.piece_offsets[p];
        int v1 = flat.piece_offsets[p+1];
        if (v1<=v0) continue;
        double minlon=flat.lonlat[v0][0], maxlon=flat.lonlat[v0][0];
        double minlat=flat.lonlat[v0][1], maxlat=flat.lonlat[v0][1];
        for (int k=v0;k<v1;++k) {
            minlon=std::min(minlon, flat.lonlat[k][0]);
            maxlon=std::max(maxlon, flat.lonlat[k][0]);
            minlat=std::min(minlat, flat.lonlat[k][1]);
            maxlat=std::max(maxlat, flat.lonlat[k][1]);
        }
        double pad=0.05;
        double lat_lo=std::max(-90.0, minlat-pad);
        double lat_hi=std::min(90.0, maxlat+pad);
        double lon_lo=std::max(-180.0, minlon-pad);
        double lon_hi=std::min(180.0, maxlon+pad);
        int i_lat0=std::max(0,std::min(idx.n_lat-1,(int)std::floor((lat_lo+90.0)/INDEX_BIN_DEG)));
        int i_lat1=std::max(0,std::min(idx.n_lat-1,(int)std::floor((lat_hi+90.0)/INDEX_BIN_DEG)));
        int i_lon0=std::max(0,std::min(idx.n_lon-1,(int)std::floor((lon_lo+180.0)/INDEX_BIN_DEG)));
        int i_lon1=std::max(0,std::min(idx.n_lon-1,(int)std::floor((lon_hi+180.0)/INDEX_BIN_DEG)));
        for (int il=i_lat0; il<=i_lat1; ++il)
            for (int io=i_lon0; io<=i_lon1; ++io)
                bin_cells[{il,io}].insert(cid);
    }
    // For each bin, build BinEntry
    for (auto& kv : bin_cells) {
        LookupIndex::BinEntry entry;
        std::vector<int> cells_b(kv.second.begin(), kv.second.end());
        std::sort(cells_b.begin(), cells_b.end());
        entry.cells = cells_b;
        // counts per cell
        std::vector<int> counts_b(cells_b.size());
        for (std::size_t ci=0; ci<cells_b.size(); ++ci) counts_b[ci]=cell_edge_counts[cells_b[ci]];
        int total_b=0; for (int c : counts_b) total_b+=c;
        if (total_b == 0) continue;
        // offsets
        entry.offsets.resize(cells_b.size()+1);
        entry.offsets[0]=0;
        for (std::size_t ci=0; ci<cells_b.size(); ++ci) entry.offsets[ci+1]=entry.offsets[ci]+counts_b[ci];
        entry.edge_idx.reserve(total_b);
        for (std::size_t ci=0; ci<cells_b.size(); ++ci) {
            for (int ge : cell_edges[static_cast<std::size_t>(cells_b[ci])])
                entry.edge_idx.push_back(ge);
        }
        // areas_sr
        entry.areas_sr.resize(cells_b.size());
        for (std::size_t ci=0; ci<cells_b.size(); ++ci) {
            entry.areas_sr[ci] = mesh.cells[cells_b[ci]].area_m2 / (mesh.radius_m*mesh.radius_m);
        }
        idx.bins[kv.first] = entry;
    }
    return idx;
}
inline LookupIndex& Mesh::ensureIndex() {
    if (!index) index = buildLookupIndex(*this);
    return *index;
}
inline int lookupInBin(const LookupIndex::BinEntry& entry, const LookupIndex& idx, const std::array<double,3>& q) {
    // Exact hit among bin candidates: point on a boundary arc -> min cell id,
    // otherwise the cell whose boundary winds around q. Returns -1 if none.
    const auto& cells = entry.cells;
    if (cells.empty()) return -1;
    std::array<double,3> ref = (std::fabs(q[2]) < 0.9)
        ? std::array<double,3>{0.0, 0.0, 1.0}
        : std::array<double,3>{1.0, 0.0, 0.0};
    std::array<double,3> e1 = {ref[1]*q[2]-ref[2]*q[1],
                               ref[2]*q[0]-ref[0]*q[2],
                               ref[0]*q[1]-ref[1]*q[0]};
    double n1 = std::sqrt(e1[0]*e1[0] + e1[1]*e1[1] + e1[2]*e1[2]);
    if (n1 <= 0.0) return -1;
    e1[0]/=n1; e1[1]/=n1; e1[2]/=n1;
    std::array<double,3> e2 = {q[1]*e1[2]-q[2]*e1[1],
                               q[2]*e1[0]-q[0]*e1[2],
                               q[0]*e1[1]-q[1]*e1[0]};
    int first_boundary = -1;
    int first_inside = -1;
    for (std::size_t ci=0; ci<cells.size(); ++ci) {
        int c = cells[ci];
        int s = entry.offsets[ci];
        int e = entry.offsets[ci+1];
        double sum = 0.0;
        int bcount = 0;
        for (int ei=s; ei<e; ++ei) {
            int gi = entry.edge_idx[static_cast<std::size_t>(ei)];
            if (!idx.valid_edge[static_cast<std::size_t>(gi)]) continue;
            const auto& a = idx.edges_a[static_cast<std::size_t>(gi)];
            const auto& b = idx.edges_b[static_cast<std::size_t>(gi)];
            double qa = a[0]*q[0]+a[1]*q[1]+a[2]*q[2];
            double qb = b[0]*q[0]+b[1]*q[1]+b[2]*q[2];
            if (qa > 1e-12 && qb > 1e-12) {
                double ax = (a[0]*e1[0]+a[1]*e1[1]+a[2]*e1[2])/qa;
                double ay = (a[0]*e2[0]+a[1]*e2[1]+a[2]*e2[2])/qa;
                double bx = (b[0]*e1[0]+b[1]*e1[1]+b[2]*e1[2])/qb;
                double by = (b[0]*e2[0]+b[1]*e2[1]+b[2]*e2[2])/qb;
                sum += std::atan2(ax*by - ay*bx, ax*bx + ay*by);
            }
            if (idx.boundary_ok[static_cast<std::size_t>(gi)]) {
                const auto& nn = idx.edge_normals[static_cast<std::size_t>(gi)];
                double bl = idx.boundary_len[static_cast<std::size_t>(gi)];
                double det = nn[0]*q[0] + nn[1]*q[1] + nn[2]*q[2];
                if (std::fabs(det) <= _BOUNDARY_EPS * bl && bl > 0.0) {
                    double nn_len2 = bl * bl;
                    double factor = det / nn_len2;
                    std::array<double,3> cc = {q[0]-factor*nn[0],
                                               q[1]-factor*nn[1],
                                               q[2]-factor*nn[2]};
                    double cn = std::sqrt(cc[0]*cc[0]+cc[1]*cc[1]+cc[2]*cc[2]);
                    if (cn > 0.0) { cc[0]/=cn; cc[1]/=cn; cc[2]/=cn; }
                    double ab_dot = a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
                    double ca = cc[0]*a[0]+cc[1]*a[1]+cc[2]*a[2];
                    double cb = cc[0]*b[0]+cc[1]*b[1]+cc[2]*b[2];
                    if (ca >= ab_dot - 1e-12 && cb >= ab_dot - 1e-12) bcount++;
                }
            }
        }
        if (bcount > 0 && first_boundary == -1) first_boundary = c;
        double wind = sum/(2.0*kPi);
        if (std::fabs(wind) > 0.5 && first_inside == -1) first_inside = c;
    }
    if (first_boundary != -1) return first_boundary;
    if (first_inside != -1) return first_inside;
    return -1;
}
inline int _lookup_in_bin(const LookupIndex::BinEntry& entry, const LookupIndex& idx, const std::array<double,3>& q) { return lookupInBin(entry, idx, q); }
inline int Mesh::cellIndex(double lat, double lon) {
    if (cells.empty()) throw std::invalid_argument("cell_index: empty mesh");
    if (!std::isfinite(lat) || !std::isfinite(lon)) throw std::invalid_argument("cell_index: non-finite");
    if (lat < -90.0 || lat > 90.0) throw std::invalid_argument("cell_index: lat out of range");
    lon = normalizeLon(lon);
    auto q = xyzScalar(lon, lat);
    LookupIndex& idx = ensureIndex();
    int lat_i = (int)std::floor((std::max(-90.0,std::min(90.0,lat)) + 90.0)/INDEX_BIN_DEG);
    lat_i = std::max(0, std::min(idx.n_lat-1, lat_i));
    int lon_i = (int)std::floor((lon + 180.0)/INDEX_BIN_DEG);
    lon_i = std::max(0, std::min(idx.n_lon-1, lon_i));
    auto it = idx.bins.find({lat_i, lon_i});
    if (it != idx.bins.end()) {
        int hit = lookupInBin(it->second, idx, q);
        if (hit != -1) return hit;
    }
    return nearestCenterIndex(lat, lon);
}

inline int Mesh::nearestCenterIndex(double lat, double lon) {
    if (cells.empty()) throw std::invalid_argument("nearest_center_index: empty mesh");
    if (!std::isfinite(lat) || !std::isfinite(lon)) throw std::invalid_argument("nearest_center_index: non-finite");
    if (lat < -90.0 || lat > 90.0) throw std::invalid_argument("nearest_center_index: lat out of range");
    auto q = xyzScalar(normalizeLon(lon), lat);
    auto& cx = ensureCentersXyz();
    int best = 0; double bestDot = -1e300;
    for (std::size_t i=0;i<cx.size();++i) {
        double d = cx[i][0]*q[0]+cx[i][1]*q[1]+cx[i][2]*q[2];
        if (d > bestDot) { bestDot=d; best=(int)i; }
    }
    return best;
}

namespace mesh_detail {

inline bool isValidFieldName(const std::string& name) {
    if (name.empty()) return false;
    for (char ch : name) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_'))
            return false;
    }
    return true;
}

// Validates and normalizes a field to {"dtype": "float64"|"uint8", "values": [...]}.
// A plain JSON array is accepted as implicit float64. [G2]
inline worldsim::JsonValue normalizeFieldJson(const std::string& name,
                                              const worldsim::JsonValue& raw,
                                              int expected_n,
                                              bool check_length = true) {
    if (!isValidFieldName(name))
        throw std::invalid_argument("invalid field name: " + name);
    std::string dtype = "float64";
    const worldsim::JsonValue* values = nullptr;
    if (raw.is_array()) {
        values = &raw;
    } else if (raw.is_object()) {
        const worldsim::JsonValue* dtv = raw.find("dtype");
        if (!dtv || !dtv->is_string())
            throw std::invalid_argument("field " + name + ": missing dtype");
        dtype = dtv->as_string();
        if (dtype != "float64" && dtype != "uint8")
            throw std::invalid_argument("field " + name + ": unsupported dtype " + dtype);
        const worldsim::JsonValue* vp = raw.find("values");
        if (!vp || !vp->is_array())
            throw std::invalid_argument("field " + name + ": missing values");
        values = vp;
    } else {
        throw std::invalid_argument("field " + name + ": expected array or {dtype, values}");
    }
    const auto& arr = values->as_array();
    if (check_length && expected_n >= 0 && static_cast<int>(arr.size()) != expected_n)
        throw std::invalid_argument("field " + name + ": length mismatch");
    for (const auto& v : arr) {
        if (!v.is_number())
            throw std::invalid_argument("field " + name + ": non-numeric value");
        double d = v.as_number();
        if (!std::isfinite(d))
            throw std::invalid_argument("field " + name + ": NaN/inf not allowed");
        if (dtype == "uint8") {
            if (std::floor(d) != d || d < 0.0 || d > 255.0)
                throw std::invalid_argument("field " + name + ": uint8 value out of range");
        }
    }
    worldsim::JsonValue obj(worldsim::JsonObject{});
    obj.set("dtype", dtype);
    obj.set("values", *values);
    return obj;
}

inline double requireNumber(const worldsim::JsonValue& v, const std::string& what) {
    if (!v.is_number())
        throw std::invalid_argument("from_dict: " + what + " must be a number");
    double d = v.as_number();
    if (!std::isfinite(d))
        throw std::invalid_argument("from_dict: " + what + " must be finite");
    return d;
}

// Strict port of _polygon_from_json(); pos < 0 omits the cell index in messages.
inline std::vector<vector_regions::PolygonPiece> parsePolygonStrict(const worldsim::JsonValue& polygon,
                                                                    int pos) {
    auto where = [pos]() {
        return pos >= 0 ? ("cells[" + std::to_string(pos) + "].polygon")
                        : std::string("polygon");
    };
    if (!polygon.is_array() || polygon.as_array().empty())
        throw std::invalid_argument("from_dict: " + where() + " empty/not list");
    std::vector<vector_regions::PolygonPiece> out;
    for (const auto& piecev : polygon.as_array()) {
        if (!piecev.is_array() || piecev.as_array().empty())
            throw std::invalid_argument("from_dict: " + where() + " empty piece");
        vector_regions::PolygonPiece piece;
        for (const auto& ringv : piecev.as_array()) {
            if (!ringv.is_array())
                throw std::invalid_argument("from_dict: " + where() + " ring not list");
            vector_regions::Ring ring;
            for (const auto& ptv : ringv.as_array()) {
                if (!ptv.is_array() || ptv.as_array().size() < 2)
                    throw std::invalid_argument("from_dict: " + where() + " point not [lon,lat]");
                if (!ptv.as_array()[0].is_number() || !ptv.as_array()[1].is_number())
                    throw std::invalid_argument("from_dict: " + where() + " point not [lon,lat]");
                vector_regions::LonLat pt;
                pt.lon = ptv.as_array()[0].as_number();
                pt.lat = ptv.as_array()[1].as_number();
                ring.push_back(pt);
            }
            piece.push_back(ring);
        }
        out.push_back(piece);
    }
    return out;
}

// Precise JSON writer for file persistence: json_lite::dump prints doubles via
// std::to_string (6 decimals), which loses geometry precision; here doubles use
// max_digits10 (17 significant digits) and round-trip exactly through parse().
inline std::string formatDoubleJson(double d) {
    if (!std::isfinite(d)) return "null";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10) << d;
    return os.str();
}

inline void dumpJsonPreciseImpl(const worldsim::JsonValue& v, std::string& out) {
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
    if (v.is_number()) { out += formatDoubleJson(v.as_number()); return; }
    if (v.is_string()) { out += worldsim::dump(v); return; }
    if (v.is_array()) {
        const auto& a = v.as_array();
        out += '[';
        for (std::size_t k = 0; k < a.size(); ++k) {
            if (k) out += ',';
            dumpJsonPreciseImpl(a[k], out);
        }
        out += ']';
        return;
    }
    if (v.is_object()) {
        const auto& o = v.as_object();
        out += '{';
        for (std::size_t k = 0; k < o.size(); ++k) {
            if (k) out += ',';
            out += worldsim::dump(worldsim::JsonValue(o[k].first));
            out += ':';
            dumpJsonPreciseImpl(o[k].second, out);
        }
        out += '}';
        return;
    }
    out += "null";
}

inline std::string dumpJsonPrecise(const worldsim::JsonValue& v) {
    std::string out;
    dumpJsonPreciseImpl(v, out);
    return out;
}

} // namespace mesh_detail

// toDict
inline worldsim::JsonValue Mesh::toDict(bool include_polygons, const worldsim::JsonValue* fields) const {
    int n = static_cast<int>(cells.size());
    int e = static_cast<int>(edges.size());
    worldsim::JsonValue doc(worldsim::JsonObject{});
    doc.set("schema", SCHEMA);
    doc.set("version", VERSION);
    worldsim::JsonValue body(worldsim::JsonObject{});
    body.set("radiusKm", radius_m / 1000.0);
    if (!strategy.empty()) body.set("strategy", strategy);
    if (!params.is_object() || !params.as_object().empty()) body.set("params", params);
    doc.set("body", body);
    worldsim::JsonValue counts(worldsim::JsonObject{});
    counts.set("cells", (long long)n);
    counts.set("edges", (long long)e);
    counts.set("faces", nFaces(n));
    doc.set("counts", counts);
    worldsim::JsonArray cells_arr;
    cells_arr.reserve(cells.size());
    for (const Cell& c : cells) {
        worldsim::JsonValue item(worldsim::JsonObject{});
        item.set("id", c.id);
        worldsim::JsonValue center(worldsim::JsonObject{});
        center.set("lon", c.center_lon);
        center.set("lat", c.center_lat);
        item.set("center", center);
        item.set("areaM2", c.area_m2);
        if (include_polygons) {
            worldsim::JsonArray poly;
            for (const auto& piece : c.polygon) {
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
            item.set("polygon", worldsim::JsonValue(std::move(poly)));
        }
        worldsim::JsonArray nbrs;
        for (int v : c.neighbors) nbrs.push_back(v);
        item.set("neighbors", worldsim::JsonValue(std::move(nbrs)));
        cells_arr.push_back(item);
    }
    doc.set("cells", worldsim::JsonValue(std::move(cells_arr)));
    worldsim::JsonArray edges_arr;
    edges_arr.reserve(edges.size());
    for (const Edge& ed : edges) {
        worldsim::JsonValue ev(worldsim::JsonObject{});
        ev.set("a", ed.a);
        ev.set("b", ed.b);
        ev.set("lengthM", ed.length_m);
        ev.set("sharedLengthM", ed.shared_length_m);
        edges_arr.push_back(ev);
    }
    doc.set("edges", worldsim::JsonValue(std::move(edges_arr)));
    worldsim::JsonValue index(worldsim::JsonObject{});
    index.set("method", LOOKUP_METHOD);
    index.set("binDeg", INDEX_BIN_DEG);
    doc.set("index", index);
    worldsim::JsonValue fields_doc(worldsim::JsonObject{});
    if (fields) {
        if (!fields->is_object())
            throw std::invalid_argument("to_dict: fields must be mapping");
        for (const auto& kv : fields->as_object()) {
            fields_doc.set(kv.first,
                           mesh_detail::normalizeFieldJson(kv.first, kv.second, n));
        }
    }
    doc.set("fields", fields_doc);
    return doc;
}

// fromDict
inline Mesh Mesh::fromDict(const worldsim::JsonValue& data) {
    if (!data.is_object())
        throw std::invalid_argument("from_dict: expected mapping");
    if (!data.contains("schema") || !data.get("schema").is_string() ||
        data.get("schema").as_string() != SCHEMA)
        throw std::invalid_argument("from_dict: schema mismatch");
    if (!data.contains("version"))
        throw std::invalid_argument("from_dict: missing version");
    {
        const auto& vv = data.get("version");
        if (!vv.is_number() || !std::isfinite(vv.as_number()) ||
            std::floor(vv.as_number()) != vv.as_number() ||
            static_cast<int>(vv.as_number()) != VERSION)
            throw std::invalid_argument("from_dict: unsupported version");
    }
    const worldsim::JsonValue* bodyp = data.find("body");
    if (!bodyp || !bodyp->is_object() || !bodyp->contains("radiusKm"))
        throw std::invalid_argument("from_dict: missing body.radiusKm");
    const worldsim::JsonValue& body = *bodyp;
    double radius_km = mesh_detail::requireNumber(body.get("radiusKm"), "body.radiusKm");
    if (!std::isfinite(radius_km) || radius_km <= 0.0)
        throw std::invalid_argument("from_dict: body.radiusKm must be > 0");
    const worldsim::JsonValue* cells_p = data.find("cells");
    const worldsim::JsonValue* edges_p = data.find("edges");
    if (!cells_p || !cells_p->is_array())
        throw std::invalid_argument("from_dict: missing cells list");
    if (!edges_p || !edges_p->is_array())
        throw std::invalid_argument("from_dict: missing edges list");

    Mesh mesh;
    mesh.radius_m = radius_km * 1000.0;
    if (body.contains("strategy")) {
        if (!body.get("strategy").is_string())
            throw std::invalid_argument("from_dict: body.strategy must be string");
        mesh.strategy = body.get("strategy").as_string();
    } else {
        mesh.strategy = GRID_STRATEGY;
    }
    if (body.contains("params")) {
        const auto& pr = body.get("params");
        if (pr.is_object())
            mesh.params = pr;
        else if (pr.is_null())
            mesh.params = worldsim::JsonValue(worldsim::JsonObject{});
        else
            throw std::invalid_argument("from_dict: body.params must be object");
    }
    const auto& cells_raw = cells_p->as_array();
    for (std::size_t pos = 0; pos < cells_raw.size(); ++pos) {
        const worldsim::JsonValue& raw = cells_raw[pos];
        if (!raw.is_object())
            throw std::invalid_argument("from_dict: cells[" + std::to_string(pos) + "] not object");
        for (const char* key : {"id", "center", "areaM2", "neighbors"}) {
            if (!raw.contains(key))
                throw std::invalid_argument("from_dict: cells[" + std::to_string(pos) +
                                            "] missing " + key);
        }
        const worldsim::JsonValue& center = raw.get("center");
        if (!center.is_object() || !center.contains("lon") || !center.contains("lat"))
            throw std::invalid_argument("from_dict: cells[" + std::to_string(pos) +
                                        "].center missing lon/lat");
        Cell c;
        c.id = static_cast<int>(mesh_detail::requireNumber(raw.get("id"), "cell id"));
        c.center_lon = mesh_detail::requireNumber(center.get("lon"), "cell center.lon");
        c.center_lat = mesh_detail::requireNumber(center.get("lat"), "cell center.lat");
        c.area_m2 = mesh_detail::requireNumber(raw.get("areaM2"), "cell areaM2");
        if (raw.contains("polygon")) {
            c.polygon = mesh_detail::parsePolygonStrict(raw.get("polygon"),
                                                        static_cast<int>(pos));
        } else {
            c.polygon.clear();
        }
        const worldsim::JsonValue& nbrs = raw.get("neighbors");
        if (!nbrs.is_array())
            throw std::invalid_argument("from_dict: cells[" + std::to_string(pos) +
                                        "].neighbors not list");
        for (const auto& nv : nbrs.as_array())
            c.neighbors.push_back(static_cast<int>(
                mesh_detail::requireNumber(nv, "cell neighbor")));
        mesh.cells.push_back(std::move(c));
    }
    const auto& edges_raw = edges_p->as_array();
    for (std::size_t pos = 0; pos < edges_raw.size(); ++pos) {
        const worldsim::JsonValue& raw = edges_raw[pos];
        if (!raw.is_object())
            throw std::invalid_argument("from_dict: edges[" + std::to_string(pos) + "] not object");
        for (const char* key : {"a", "b", "lengthM", "sharedLengthM"}) {
            if (!raw.contains(key))
                throw std::invalid_argument("from_dict: edges[" + std::to_string(pos) +
                                            "] missing " + key);
        }
        Edge e;
        e.a = static_cast<int>(mesh_detail::requireNumber(raw.get("a"), "edge a"));
        e.b = static_cast<int>(mesh_detail::requireNumber(raw.get("b"), "edge b"));
        e.length_m = mesh_detail::requireNumber(raw.get("lengthM"), "edge lengthM");
        e.shared_length_m = mesh_detail::requireNumber(raw.get("sharedLengthM"),
                                                       "edge sharedLengthM");
        mesh.edges.push_back(e);
    }
    mesh.ensureCentersXyz();
    return mesh;
}

// validate
inline MeshValidateReport Mesh::validate() const {
    MeshValidateReport rep;
    rep.schema = SCHEMA;
    int n = static_cast<int>(cells.size());
    int e = static_cast<int>(edges.size());
    rep.n_cells = n;
    rep.n_edges = e;
    rep.n_faces = nFaces(n);

    // ids
    bool ids_ok = true;
    for (int i = 0; i < n; ++i) {
        if (cells[static_cast<std::size_t>(i)].id != i) { ids_ok = false; break; }
    }
    rep.ids_ok = ids_ok;

    // neighbor counts
    std::vector<int> nb_counts(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        nb_counts[static_cast<std::size_t>(i)] =
            static_cast<int>(cells[static_cast<std::size_t>(i)].neighbors.size());
    int neighbors_min = n ? nb_counts[0] : 0;
    int neighbors_max = n ? nb_counts[0] : 0;
    long long nb_sum = 0;
    for (int i = 0; i < n; ++i) {
        neighbors_min = std::min(neighbors_min, nb_counts[static_cast<std::size_t>(i)]);
        neighbors_max = std::max(neighbors_max, nb_counts[static_cast<std::size_t>(i)]);
        nb_sum += nb_counts[static_cast<std::size_t>(i)];
    }
    int cells_lt3 = 0;
    for (int i = 0; i < n; ++i)
        if (nb_counts[static_cast<std::size_t>(i)] < 3) ++cells_lt3;
    rep.neighbors_min = neighbors_min;
    rep.neighbors_max = neighbors_max;
    rep.neighbors_mean = n ? static_cast<double>(nb_sum) / static_cast<double>(n) : 0.0;
    rep.cells_lt3 = cells_lt3;

    // neighbor symmetry + pair_set
    bool neighbors_symmetric = true;
    std::set<std::pair<int,int>> pair_set;
    for (int i = 0; i < n; ++i) {
        const auto& nbrs = cells[static_cast<std::size_t>(i)].neighbors;
        std::vector<int> sorted = nbrs;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        if (sorted != nbrs ||
            std::find(nbrs.begin(), nbrs.end(), i) != nbrs.end())
            neighbors_symmetric = false;
        for (int j : nbrs) {
            if (j < 0 || j >= n) {
                neighbors_symmetric = false;
                continue;
            }
            pair_set.insert(i < j ? std::make_pair(i, j) : std::make_pair(j, i));
        }
    }
    if (neighbors_symmetric) {
        for (int i = 0; i < n && neighbors_symmetric; ++i) {
            for (int j : cells[static_cast<std::size_t>(i)].neighbors) {
                const auto& nj = cells[static_cast<std::size_t>(j)].neighbors;
                if (std::find(nj.begin(), nj.end(), i) == nj.end()) {
                    neighbors_symmetric = false;
                    break;
                }
            }
        }
    }
    rep.neighbors_symmetric = neighbors_symmetric;

    // edges
    bool edge_orientation_ok = true;
    std::vector<std::pair<int,int>> edge_pairs;
    edge_pairs.reserve(edges.size());
    bool have_prev = false;
    std::pair<int,int> prev_pair{0, 0};
    for (const Edge& ed : edges) {
        int a = ed.a, b = ed.b;
        if (!(0 <= a && a < b && b < n)) edge_orientation_ok = false;
        std::pair<int,int> pair{a, b};
        if (have_prev && !(prev_pair < pair)) edge_orientation_ok = false;
        prev_pair = pair;
        have_prev = true;
        edge_pairs.push_back(pair);
    }
    std::set<std::pair<int,int>> edge_set(edge_pairs.begin(), edge_pairs.end());
    if (edge_set.size() != edge_pairs.size()) edge_orientation_ok = false;
    bool edges_match_cells =
        (edge_set == pair_set) && (edge_pairs.size() == pair_set.size());
    if (edges_match_cells) {
        for (const Edge& ed : edges) {
            if (!std::isfinite(ed.length_m) || !std::isfinite(ed.shared_length_m) ||
                ed.length_m <= 0.0 || ed.shared_length_m <= 0.0) {
                edges_match_cells = false;
                break;
            }
        }
    }
    rep.edge_orientation_ok = edge_orientation_ok;
    rep.edges_match_cells = edges_match_cells;

    // areas
    double area_sum = 0.0;
    bool areas_ok = true;
    for (const Cell& c : cells) {
        if (!std::isfinite(c.area_m2) || c.area_m2 <= 0.0) areas_ok = false;
        area_sum += c.area_m2;
    }
    double r2 = radius_m * radius_m;
    double sphere_area = _FOUR_PI * r2;
    double area_rel_error =
        (sphere_area > 0.0 && std::isfinite(area_sum))
            ? std::fabs(area_sum - sphere_area) / sphere_area
            : std::numeric_limits<double>::infinity();
    rep.area_sum_m2 = area_sum;
    rep.sphere_area_m2 = sphere_area;
    rep.area_rel_error = area_rel_error;
    bool area_ok = std::isfinite(area_rel_error) && area_rel_error <= AREA_REL_TOL;

    // polygons and centers (order matches Python: centers first with check_valid=areas_ok)
    bool centers_inside = true;
    int sample_step = (n <= 3000) ? 1 : std::max(1, n / 3000);
    for (int i = 0; i < n; ++i) {
        if (i % sample_step == 0) {
            if (!centerInsidePolygon(cells[static_cast<std::size_t>(i)], areas_ok))
                centers_inside = false;
        }
    }
    bool polygons_ok = true;
    if (areas_ok) {
        for (const Cell& c : cells) {
            auto pr = checkCellPolygonArea(c);
            if (!pr.first) {
                polygons_ok = false;
                break;
            }
        }
    } else {
        polygons_ok = false;
    }
    rep.polygons_ok = polygons_ok;
    rep.centers_inside = centers_inside;

    rep.ok = ids_ok && area_ok && cells_lt3 == 0 && neighbors_symmetric &&
             edge_orientation_ok && edges_match_cells && polygons_ok && centers_inside;
    return rep;
}

// toCellGraph
inline vector_regions::DomainGraph Mesh::toCellGraph() const {
    vector_regions::DomainGraph g;
    g.radius_m = radius_m;
    g.strategy = strategy;
    if (params.is_object()) for (auto& kv : params.as_object()) g.params[kv.first] = kv.second.is_string()? kv.second.as_string() : std::to_string(kv.second.as_number());
    int n = (int)cells.size();
    g.domains.reserve(n);
    for (int i=0;i<n;++i) {
        vector_regions::Domain d;
        d.id = cells[i].id;
        d.centroid_lon = cells[i].center_lon;
        d.centroid_lat = cells[i].center_lat;
        d.area_m2 = cells[i].area_m2;
        d.polygon = cells[i].polygon;
        d.neighbors = cells[i].neighbors;
        std::sort(d.neighbors.begin(), d.neighbors.end());
        d.neighbors.erase(std::unique(d.neighbors.begin(), d.neighbors.end()), d.neighbors.end());
        d.representative_xyz = lonLatToXyz(cells[i].center_lon, cells[i].center_lat);
        g.domains.push_back(d);
    }
    int e = (int)edges.size();
    g.edges.reserve(e);
    for (int k=0;k<e;++k) {
        vector_regions::BoundaryEdge be;
        be.a = edges[k].a;
        be.b = edges[k].b;
        be.length_m = edges[k].length_m;
        be.shared_length_m = edges[k].shared_length_m;
        // normal azimuth
        be.normal_azimuth_deg_a_to_b = vector_regions::normalAzimuthDegAToB(cells[edges[k].a].center_lon, cells[edges[k].a].center_lat, cells[edges[k].b].center_lon, cells[edges[k].b].center_lat);
        be.kind = "internal";
        g.edges.push_back(be);
    }
    return g;
}
// jsonable not needed for C++ (JsonValue already JSON).

inline void saveMesh(const Mesh& mesh, const std::string& path, const worldsim::JsonValue* fields = nullptr) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    worldsim::JsonValue doc = mesh.toDict(true, fields);
    std::ofstream out(p, std::ios::binary);
    if (!out) throw std::runtime_error("save_mesh: cannot open file");
    out << mesh_detail::dumpJsonPrecise(doc);
    out.close();
}
inline void save_mesh(const Mesh& mesh, const std::string& path, const worldsim::JsonValue* fields = nullptr) { saveMesh(mesh, path, fields); }

inline Mesh loadMesh(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("load_mesh: cannot open file");
    std::stringstream ss;
    ss << in.rdbuf();
    worldsim::JsonValue doc = worldsim::parse(ss.str());
    return Mesh::fromDict(doc);
}
inline Mesh load_mesh(const std::string& path) { return loadMesh(path); }

inline void saveFields(const std::string& path,
                       const worldsim::JsonValue& fields,
                       const worldsim::JsonValue* meta = nullptr) {
    if (!fields.is_object() || fields.as_object().empty())
        throw std::invalid_argument("save_fields: fields must be a non-empty mapping");
    worldsim::JsonObject normalized;
    int n = -1;
    for (const auto& kv : fields.as_object()) {
        worldsim::JsonValue norm =
            mesh_detail::normalizeFieldJson(kv.first, kv.second, -1, false);
        int len = static_cast<int>(norm.get("values").size());
        if (n < 0) n = len;
        else if (len != n)
            throw std::invalid_argument("save_fields: fields of different lengths");
        normalized.push_back({kv.first, std::move(norm)});
    }
    worldsim::JsonValue doc(worldsim::JsonObject{});
    doc.set("schema", SCHEMA);
    doc.set("version", VERSION);
    worldsim::JsonValue counts(worldsim::JsonObject{});
    counts.set("cells", (long long)n);
    doc.set("counts", counts);
    worldsim::JsonValue fdoc(worldsim::JsonObject{});
    for (auto& kv : normalized) fdoc.set(kv.first, kv.second);
    doc.set("fields", fdoc);
    if (meta) {
        if (!meta->is_object())
            throw std::invalid_argument("save_fields: meta must be mapping");
        doc.set("fieldsMeta", *meta);
    }
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    if (!out) throw std::runtime_error("save_fields: cannot open file");
    out << mesh_detail::dumpJsonPrecise(doc);
    out.close();
}
inline void save_fields(const std::string& path,
                        const worldsim::JsonValue& fields,
                        const worldsim::JsonValue* meta = nullptr) {
    saveFields(path, fields, meta);
}

inline std::map<std::string, std::vector<double>> loadFields(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("load_fields: cannot open file");
    std::stringstream ss;
    ss << in.rdbuf();
    worldsim::JsonValue doc = worldsim::parse(ss.str());
    if (!doc.is_object())
        throw std::invalid_argument("load_fields: root must be object");
    int expected_n = -1;
    if (const worldsim::JsonValue* counts = doc.find("counts")) {
        if (counts->is_object() && counts->contains("cells")) {
            const auto& cv = counts->get("cells");
            if (!cv.is_number() || !std::isfinite(cv.as_number()) ||
                std::floor(cv.as_number()) != cv.as_number() || cv.as_number() < 0.0)
                throw std::invalid_argument("load_fields: bad counts.cells");
            expected_n = static_cast<int>(cv.as_number());
        }
    }
    const worldsim::JsonValue* fields = doc.find("fields");
    if (!fields || !fields->is_object())
        throw std::invalid_argument("load_fields: no fields in file");
    std::map<std::string, std::vector<double>> out;
    std::size_t common_len = 0;
    bool first_field = true;
    for (const auto& kv : fields->as_object()) {
        worldsim::JsonValue norm = mesh_detail::normalizeFieldJson(
            kv.first, kv.second, expected_n, expected_n >= 0);
        const worldsim::JsonValue* valsp = norm.find("values");
        const auto& vals = valsp->as_array();
        std::vector<double> arr;
        arr.reserve(vals.size());
        for (const auto& v : vals) arr.push_back(v.as_number());
        if (first_field) {
            common_len = arr.size();
            first_field = false;
        } else if (arr.size() != common_len) {
            throw std::invalid_argument("load_fields: fields of different lengths");
        }
        out[kv.first] = std::move(arr);
    }
    if (out.empty())
        throw std::invalid_argument("load_fields: no fields in file");
    return out;
}
inline auto load_fields(const std::string& path) { return loadFields(path); }

// Port of _check_cell_polygon(): validates polygon structure/range/closure and
// returns (ok, signed spherical fan area in steradians).
inline std::pair<bool, double> checkCellPolygonArea(const Cell& c) {
    if (c.polygon.empty()) return {false, 0.0};
    double clon = c.center_lon;
    double clat = c.center_lat;
    if (!std::isfinite(clon) || !std::isfinite(clat)) return {false, 0.0};
    if (clat < -90.0 || clat > 90.0 || clon < -180.0 || clon > 180.0)
        return {false, 0.0};
    double total_area = 0.0;
    for (const auto& piece : c.polygon) {
        if (piece.size() != 1) return {false, 0.0};
        const auto& ring = piece[0];
        if (ring.size() < 4) return {false, 0.0};
        std::size_t m = ring.size();
        std::vector<double> lons(m), lats(m);
        for (std::size_t k = 0; k < m; ++k) {
            double lon = ring[k].lon;
            double lat = ring[k].lat;
            if (!std::isfinite(lon) || !std::isfinite(lat)) return {false, 0.0};
            if (lon < -180.0 - 1e-12 || lon > 180.0 + 1e-12 ||
                lat < -90.0 - 1e-12 || lat > 90.0 + 1e-12)
                return {false, 0.0};
            lons[k] = std::max(-180.0, std::min(180.0, lon));
            lats[k] = std::max(-90.0, std::min(90.0, lat));
        }
        if (!(lons[0] == lons[m - 1] && lats[0] == lats[m - 1]))
            return {false, 0.0};
        std::vector<std::array<double,3>> xyz(m);
        for (std::size_t k = 0; k < m; ++k)
            xyz[k] = xyzScalar(lons[k], lats[k]);
        // Signed fan from xyz[0]: triangles (q=xyz[0], a=xyz[i], b=xyz[i+1]),
        // i = 1 .. m-3 (same slices as _signed_fan_angle(xyz[0], xyz[1:-2], xyz[2:-1])).
        const auto& q = xyz[0];
        double piece_area = 0.0;
        for (std::size_t i = 1; i + 2 < m; ++i) {
            const auto& a = xyz[i];
            const auto& b = xyz[i + 1];
            double cx = a[1] * b[2] - a[2] * b[1];
            double cy = a[2] * b[0] - a[0] * b[2];
            double cz = a[0] * b[1] - a[1] * b[0];
            double det = q[0] * cx + q[1] * cy + q[2] * cz;
            double den = 1.0 + (q[0] * a[0] + q[1] * a[1] + q[2] * a[2])
                        + (a[0] * b[0] + a[1] * b[1] + a[2] * b[2])
                        + (b[0] * q[0] + b[1] * q[1] + b[2] * q[2]);
            piece_area += 2.0 * std::atan2(det, den);
        }
        if (!std::isfinite(piece_area) || piece_area <= 0.0) return {false, 0.0};
        total_area += piece_area;
    }
    return {true, total_area};
}

inline bool checkCellPolygon(const Cell& c, double radius_m) {
    (void)radius_m;
    return checkCellPolygonArea(c).first;
}
inline bool _check_cell_polygon(const Cell& c, double radius_m) { return checkCellPolygon(c, radius_m); }

inline bool centerInsidePolygon(const Cell& c, bool check_valid) {
    if (check_valid) {
        if (!checkCellPolygonArea(c).first) return false;
    }
    if (!std::isfinite(c.center_lon) || !std::isfinite(c.center_lat)) return false;
    auto q = xyzScalar(c.center_lon, c.center_lat);
    auto ringXyz = [](const vector_regions::Ring& ring) {
        std::vector<std::array<double,3>> rx;
        rx.reserve(ring.size());
        for (const auto& pt : ring) rx.push_back(xyzScalar(pt.lon, pt.lat));
        return rx;
    };
    for (const auto& piece : c.polygon) {
        if (piece.empty()) return false;
        std::vector<std::array<double,3>> ring_xyz = ringXyz(piece[0]);
        if (pointInRingXyz(q, ring_xyz)) return true;
    }
    // Center lies on the ±180° seam (artificial cut inside a cell): probe a
    // small shift in both directions, matching Python _center_inside_polygon.
    if (std::fabs(c.center_lon + 180.0) < 1e-9 && c.polygon.size() > 1) {
        for (double shift : {-1e-6, 1e-6}) {
            double lon_p = normalizeLon(c.center_lon + shift);
            auto q2 = xyzScalar(lon_p, c.center_lat);
            for (const auto& piece : c.polygon) {
                if (piece.empty()) return false;
                std::vector<std::array<double,3>> ring_xyz = ringXyz(piece[0]);
                if (pointInRingXyz(q2, ring_xyz)) return true;
            }
        }
    }
    return false;
}
inline bool _center_inside_polygon(const Cell& c, bool check_valid=true) { return centerInsidePolygon(c, check_valid); }

// polygon json helpers
inline worldsim::JsonValue polygonToJson(const std::vector<vector_regions::PolygonPiece>& polygon) {
    worldsim::JsonArray out;
    for (const auto& piece : polygon) {
        worldsim::JsonArray out_piece;
        for (const auto& ring : piece) {
            worldsim::JsonArray ring_arr;
            for (const auto& pt : ring) {
                worldsim::JsonArray ptarr;
                ptarr.push_back(pt.lon);
                ptarr.push_back(pt.lat);
                ring_arr.push_back(worldsim::JsonValue(std::move(ptarr)));
            }
            out_piece.push_back(worldsim::JsonValue(std::move(ring_arr)));
        }
        out.push_back(worldsim::JsonValue(std::move(out_piece)));
    }
    return worldsim::JsonValue(std::move(out));
}
inline auto _polygon_to_json(const std::vector<vector_regions::PolygonPiece>& polygon) { return polygonToJson(polygon); }

inline std::vector<vector_regions::PolygonPiece> polygonFromJson(const worldsim::JsonValue& polygon) {
    return mesh_detail::parsePolygonStrict(polygon, -1);
}
inline auto _polygon_from_json(const worldsim::JsonValue& polygon, int pos) {
    return mesh_detail::parsePolygonStrict(polygon, pos);
}

// validate_field_array: validates a float64 field (name, length, finiteness).
inline std::vector<double> validateFieldArray(const std::string& name,
                                              const std::vector<double>& arr,
                                              int n_cells) {
    if (!mesh_detail::isValidFieldName(name))
        throw std::invalid_argument("invalid field name: " + name);
    if (static_cast<int>(arr.size()) != n_cells)
        throw std::invalid_argument("field " + name + ": length mismatch");
    for (double v : arr)
        if (!std::isfinite(v))
            throw std::invalid_argument("field " + name + ": NaN/inf not allowed");
    return arr;
}
inline std::vector<double> _validate_field_array(const std::string& name,
                                                 const std::vector<double>& arr,
                                                 int n_cells) {
    return validateFieldArray(name, arr, n_cells);
}

// mesh_meta
inline worldsim::JsonValue meshMeta(const Mesh& mesh) {
    worldsim::JsonValue meta(worldsim::JsonObject{});
    meta.set("schema", SCHEMA);
    meta.set("version", VERSION);
    worldsim::JsonValue body(worldsim::JsonObject{});
    body.set("radiusKm", mesh.radius_m / 1000.0);
    body.set("strategy", mesh.strategy);
    body.set("params", mesh.params);
    meta.set("body", body);
    worldsim::JsonValue counts(worldsim::JsonObject{});
    counts.set("cells", (long long)mesh.cells.size());
    counts.set("edges", (long long)mesh.edges.size());
    counts.set("faces", nFaces(static_cast<int>(mesh.cells.size())));
    meta.set("counts", counts);
    worldsim::JsonValue index(worldsim::JsonObject{});
    index.set("method", LOOKUP_METHOD);
    index.set("binDeg", INDEX_BIN_DEG);
    meta.set("index", index);
    return meta;
}
inline worldsim::JsonValue _mesh_meta(const Mesh& mesh) { return meshMeta(mesh); }

// pack_mesh_arrays: JSON adaptation of the Python npz array packer ([G7]).
// Keys match _pack_mesh_arrays() (arrays as JSON lists; "meta" is an object
// instead of a JSON-encoded 0-d string array, "fields_meta" is an object).
inline worldsim::JsonValue packMeshArrays(const Mesh& mesh,
                                          const worldsim::JsonValue* fields = nullptr) {
    int n = static_cast<int>(mesh.cells.size());
    FlatPolygons flat = flattenPolygons(mesh);
    worldsim::JsonValue doc(worldsim::JsonObject{});
    doc.set("meta", meshMeta(mesh));

    worldsim::JsonArray centers_lonlat;
    centers_lonlat.reserve(mesh.cells.size());
    worldsim::JsonArray areas_m2;
    areas_m2.reserve(mesh.cells.size());
    worldsim::JsonArray neighbors_offsets;
    neighbors_offsets.reserve(mesh.cells.size() + 1);
    worldsim::JsonArray neighbors_ids;
    neighbors_offsets.push_back(0);
    for (const Cell& c : mesh.cells) {
        worldsim::JsonArray pt;
        pt.push_back(c.center_lon);
        pt.push_back(c.center_lat);
        centers_lonlat.push_back(worldsim::JsonValue(std::move(pt)));
        areas_m2.push_back(c.area_m2);
        for (int v : c.neighbors) neighbors_ids.push_back(v);
        neighbors_offsets.push_back((long long)neighbors_ids.size());
    }
    doc.set("centers_lonlat", worldsim::JsonValue(std::move(centers_lonlat)));
    doc.set("areas_m2", worldsim::JsonValue(std::move(areas_m2)));
    doc.set("neighbors_offsets", worldsim::JsonValue(std::move(neighbors_offsets)));
    doc.set("neighbors_ids", worldsim::JsonValue(std::move(neighbors_ids)));

    std::vector<std::array<double,3>> cxyz = mesh.centers_xyz;
    if (cxyz.size() != mesh.cells.size()) {
        cxyz.resize(mesh.cells.size());
        for (std::size_t i = 0; i < mesh.cells.size(); ++i)
            cxyz[i] = xyzScalar(mesh.cells[i].center_lon, mesh.cells[i].center_lat);
    }
    worldsim::JsonArray centers_xyz;
    centers_xyz.reserve(cxyz.size());
    for (const auto& p : cxyz) {
        worldsim::JsonArray arr;
        arr.push_back(p[0]);
        arr.push_back(p[1]);
        arr.push_back(p[2]);
        centers_xyz.push_back(worldsim::JsonValue(std::move(arr)));
    }
    doc.set("centers_xyz", worldsim::JsonValue(std::move(centers_xyz)));

    worldsim::JsonArray edges_ab;
    edges_ab.reserve(mesh.edges.size());
    worldsim::JsonArray edges_length_m;
    edges_length_m.reserve(mesh.edges.size());
    worldsim::JsonArray edges_shared_length_m;
    edges_shared_length_m.reserve(mesh.edges.size());
    for (const Edge& ed : mesh.edges) {
        worldsim::JsonArray ab;
        ab.push_back(ed.a);
        ab.push_back(ed.b);
        edges_ab.push_back(worldsim::JsonValue(std::move(ab)));
        edges_length_m.push_back(ed.length_m);
        edges_shared_length_m.push_back(ed.shared_length_m);
    }
    doc.set("edges_ab", worldsim::JsonValue(std::move(edges_ab)));
    doc.set("edges_length_m", worldsim::JsonValue(std::move(edges_length_m)));
    doc.set("edges_shared_length_m", worldsim::JsonValue(std::move(edges_shared_length_m)));

    worldsim::JsonArray poly_offsets, poly_piece_offsets, poly_ring_sizes, poly_lonlat;
    for (int v : flat.cell_offsets) poly_offsets.push_back(v);
    for (int v : flat.piece_offsets) poly_piece_offsets.push_back(v);
    for (int v : flat.ring_sizes) poly_ring_sizes.push_back(v);
    for (const auto& p : flat.lonlat) {
        worldsim::JsonArray pt;
        pt.push_back(p[0]);
        pt.push_back(p[1]);
        poly_lonlat.push_back(worldsim::JsonValue(std::move(pt)));
    }
    doc.set("polygon_offsets", worldsim::JsonValue(std::move(poly_offsets)));
    doc.set("polygon_piece_offsets", worldsim::JsonValue(std::move(poly_piece_offsets)));
    doc.set("polygon_ring_sizes", worldsim::JsonValue(std::move(poly_ring_sizes)));
    doc.set("polygon_lonlat", worldsim::JsonValue(std::move(poly_lonlat)));

    if (fields) {
        if (!fields->is_object())
            throw std::invalid_argument("pack_mesh_arrays: fields must be mapping");
        worldsim::JsonObject fields_meta;
        for (const auto& kv : fields->as_object()) {
            worldsim::JsonValue norm =
                mesh_detail::normalizeFieldJson(kv.first, kv.second, n);
            std::string key = "fields/" + kv.first;
            const worldsim::JsonValue* vp = norm.find("values");
            doc.set(key, *vp);
            const worldsim::JsonValue* dp = norm.find("dtype");
            worldsim::JsonValue fm(worldsim::JsonObject{});
            fm.set("dtype", dp->as_string());
            fields_meta.push_back({kv.first, std::move(fm)});
        }
        if (!fields_meta.empty())
            doc.set("fields_meta", worldsim::JsonValue(std::move(fields_meta)));
    }
    return doc;
}
inline worldsim::JsonValue _pack_mesh_arrays(const Mesh& mesh,
                                             const worldsim::JsonValue* fields = nullptr) {
    return packMeshArrays(mesh, fields);
}

// point-in-ring xyz already defined.

// close namespace
inline std::vector<std::array<double,3>>& Mesh::ensureCentersXyz() {
    if (centers_xyz.empty() && !cells.empty()) {
        centers_xyz.resize(cells.size());
        for (std::size_t i=0;i<cells.size();++i) {
            double lon = cells[i].center_lon * _DEG;
            double lat = cells[i].center_lat * _DEG;
            double cl = std::cos(lat);
            centers_xyz[i] = {cl*std::cos(lon), cl*std::sin(lon), std::sin(lat)};
        }
    }
    return centers_xyz;
}
} // namespace riftfall::sgm::climate
