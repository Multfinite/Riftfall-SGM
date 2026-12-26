#pragma once

// vector_regions/spherical_ops.hpp
// PORT/ADAPT of planetgen/vector_regions/spherical_ops.py and the geometry
// helpers of dissolve.py WITHOUT spherely (header-only, std-only).
//
// Polygons: GeoJSON-like pieces = [outer_ring, hole_ring...], rings closed,
// lon/lat in DEGREES. Edges are great-circle arcs (S2/geodesic semantics).
//
// [G] Area: exact signed solid angle of a geodesic polygon computed by
//     reference-point triangulation:
//       tri(R,a,b) = 2*atan2(det(R,a,b), 1 + R.a + a.b + b.R)
//     with R = normalized vertex sum (inside convex cells; winding identity
//     holds for any simple ring as long as the fan does not wrap the sphere).
//     For oriented=false: area = |shell| - sum|hole| (clamped >= 0).
//     Verified against spherely 0.1.1 to ~1e-15 relative on convex quads,
//     lunes, tetrahedron faces, antimeridian-crossing quads and concave rings.
// [G] Centroid: area-weighted spherical-triangle-fan centroid vectors
//     (normalized(a+b+c) weighted by signed triangle solid angle) -> unit xyz
//     -> lon/lat. Matches spherely centroid to ~1e-9 deg on 1 deg cells; the
//     small deviation from S2's exact vector integral is accepted (see tests).
// [G] Perimeter/boundary length: sum of haversine great-circle edges.
// [G] Shared boundary: common edges are counted ONCE (min multiplicity).
//     spherely 0.1.1 intersection(boundary(A), boundary(B)) returns a
//     there-and-back LINESTRING for adjacent cells and doubles the length;
//     we report the geometric length of the shared boundary.
// [G] antimeridianSafePieces: exact port of climate.polygons
//     (_ring_jumps / _clip_ring_half / _antimeridian_safe_pieces): rings with
//     a longitude jump > 180 deg are clipped at the 0-deg meridian into
//     lon <= 0 and lon >= 0 halves (planar Sutherland-Hodgman, as in Python).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"

namespace riftfall::sgm::vector_regions {

// ---------------------------------------------------------------------------
// Small vector helpers on climate::Vec3 (unit-sphere xyz).
// ---------------------------------------------------------------------------
namespace detail {

inline double vdot(const climate::Vec3& a, const climate::Vec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline climate::Vec3 vcross(const climate::Vec3& a, const climate::Vec3& b) noexcept {
    return climate::Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline climate::Vec3 vadd(const climate::Vec3& a, const climate::Vec3& b) noexcept {
    return climate::Vec3{a.x + b.x, a.y + b.y, a.z + b.z};
}

inline climate::Vec3 vsub(const climate::Vec3& a, const climate::Vec3& b) noexcept {
    return climate::Vec3{a.x - b.x, a.y - b.y, a.z - b.z};
}

inline climate::Vec3 vmul(const climate::Vec3& a, double s) noexcept {
    return climate::Vec3{a.x * s, a.y * s, a.z * s};
}

inline double vnorm(const climate::Vec3& a) noexcept { return std::sqrt(vdot(a, a)); }

inline climate::Vec3 vnormalize(const climate::Vec3& a) noexcept {
    const double n = vnorm(a);
    if (!(n > 0.0) || !std::isfinite(n)) return climate::Vec3{0.0, 0.0, 0.0};
    return climate::Vec3{a.x / n, a.y / n, a.z / n};
}

// Signed solid angle (steradians) of the spherical triangle (a, b, c).
// Van Oosterom & Strackee: tan(E/2) = det(a,b,c) / (1 + a.b + b.c + c.a).
inline double signedTriangleSolidAngle(const climate::Vec3& a, const climate::Vec3& b,
                                       const climate::Vec3& c) noexcept {
    const double det = vdot(a, vcross(b, c));
    const double den = 1.0 + vdot(a, b) + vdot(b, c) + vdot(c, a);
    return 2.0 * std::atan2(det, den);
}

} // namespace detail

// ---------------------------------------------------------------------------
// Unit vectors, lon/lat conversion.
// ---------------------------------------------------------------------------
inline climate::Vec3 unitVecFromLonLat(double lon_deg, double lat_deg) noexcept {
    return climate::lonLatToXyz(lon_deg, lat_deg);
}

// Unit vector -> lon/lat degrees (lon in [-180, 180], lat in [-90, 90]).
inline LonLat lonLatFromXyz(const climate::Vec3& v) {
    const climate::Vec3 u = detail::vnormalize(v);
    LonLat out;
    out.lon = std::atan2(u.y, u.x) * climate::kRadToDeg;
    const double z = std::max(-1.0, std::min(1.0, u.z));
    out.lat = std::asin(z) * climate::kRadToDeg;
    return out;
}

// Unique, non-closing unit vectors of a ring (consecutive duplicates and the
// closing vertex dropped).
inline std::vector<climate::Vec3> ringUniqueVecs(const Ring& ring) {
    std::vector<climate::Vec3> vs;
    vs.reserve(ring.size());
    for (const LonLat& p : ring) {
        const climate::Vec3 v = climate::lonLatToXyz(p.lon, p.lat);
        if (!vs.empty() && detail::vnorm(detail::vsub(v, vs.back())) < 1e-12) continue;
        vs.push_back(v);
    }
    while (vs.size() > 1 && detail::vnorm(detail::vsub(vs.front(), vs.back())) < 1e-12) {
        vs.pop_back();
    }
    return vs;
}

// Signed solid angle (steradians) of a simple closed geodesic ring.
// Positive for counter-clockwise rings seen from outside the sphere.
inline double ringSignedAreaUnitVecs(const std::vector<climate::Vec3>& vs) {
    const std::size_t n = vs.size();
    if (n < 3) return 0.0;

    climate::Vec3 ref{0.0, 0.0, 0.0};
    for (const climate::Vec3& v : vs) {
        ref.x += v.x;
        ref.y += v.y;
        ref.z += v.z;
    }
    if (detail::vnorm(ref) > 1e-12) {
        ref = detail::vnormalize(ref);
    } else {
        // Degenerate vertex sum: choose the axis least aligned with the ring.
        const climate::Vec3 cands[6] = {
            climate::Vec3{1.0, 0.0, 0.0}, climate::Vec3{-1.0, 0.0, 0.0},
            climate::Vec3{0.0, 1.0, 0.0}, climate::Vec3{0.0, -1.0, 0.0},
            climate::Vec3{0.0, 0.0, 1.0}, climate::Vec3{0.0, 0.0, -1.0}};
        double bestScore = 0.0;
        bool haveBest = false;
        for (const climate::Vec3& cand : cands) {
            double worst = 0.0;
            for (const climate::Vec3& v : vs) {
                const double d = std::fabs(detail::vdot(cand, v));
                if (d > worst) worst = d;
            }
            if (!haveBest || worst < bestScore) {
                haveBest = true;
                bestScore = worst;
                ref = cand;
            }
        }
    }

    double total = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        total += detail::signedTriangleSolidAngle(ref, vs[i], vs[(i + 1) % n]);
    }
    return total;
}

// Signed solid angle of a ring given in lon/lat degrees.
inline double ringSignedAreaUnit(const Ring& ring) {
    return ringSignedAreaUnitVecs(ringUniqueVecs(ring));
}

// Absolute area of a ring on a sphere of radius radius_m (m^2).
inline double ringAreaM2(const Ring& ring, double radius_m = EARTH_RADIUS_M) {
    return std::fabs(ringSignedAreaUnit(ring)) * radius_m * radius_m;
}

// Area of one polygon piece [shell, holes...] (m^2).
// oriented=false mirrors spherely oriented=false: the shell is taken as the
// smaller region (abs) and holes are subtracted (abs each), clamped >= 0.
// oriented=true keeps signed ring orientations (signed result, no abs).
inline double pieceAreaM2(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M,
                          bool oriented = false) {
    if (piece.empty()) return 0.0;
    const double shell = ringSignedAreaUnit(piece[0]);
    double holes = 0.0;
    for (std::size_t k = 1; k < piece.size(); ++k) {
        holes += ringSignedAreaUnit(piece[k]);
    }
    double unit = 0.0;
    if (oriented) {
        unit = shell - holes;
    } else {
        unit = std::fabs(shell) - std::fabs(holes);
        if (unit < 0.0) unit = 0.0;
    }
    return unit * radius_m * radius_m;
}

// Alias matching polygon-level phrasing.
inline double polygonAreaM2(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M,
                            bool oriented = false) {
    return pieceAreaM2(piece, radius_m, oriented);
}

// Sum of piece areas (m^2) for a Geography (list of pieces).
inline double piecesAreaM2(const std::vector<PolygonPiece>& pieces,
                           double radius_m = EARTH_RADIUS_M, bool oriented = false) {
    double total = 0.0;
    for (const PolygonPiece& piece : pieces) total += pieceAreaM2(piece, radius_m, oriented);
    return total;
}

// ---------------------------------------------------------------------------
// Centroids (area-weighted xyz -> lon/lat).
// ---------------------------------------------------------------------------
struct CentroidResult {
    double lon_deg = 0.0;
    double lat_deg = 0.0;
    climate::Vec3 xyz{0.0, 0.0, 0.0};
};

// Unit direction of the area-weighted centroid of one ring.
inline climate::Vec3 ringCentroidXyz(const Ring& ring) {
    const std::vector<climate::Vec3> vs = ringUniqueVecs(ring);
    const std::size_t n = vs.size();
    if (n == 0) return climate::Vec3{0.0, 0.0, 0.0};
    if (n < 3) return detail::vnormalize(vs[0]);

    climate::Vec3 sum{0.0, 0.0, 0.0};
    for (const climate::Vec3& v : vs) sum = detail::vadd(sum, v);
    climate::Vec3 c = detail::vnorm(sum) > 1e-12 ? detail::vnormalize(sum)
                                                  : detail::vnormalize(vs[0]);

    const double signedArea = ringSignedAreaUnitVecs(vs);
    const double sgn = signedArea >= 0.0 ? 1.0 : -1.0;
    climate::Vec3 acc{0.0, 0.0, 0.0};
    for (std::size_t i = 0; i < n; ++i) {
        const climate::Vec3& a = vs[i];
        const climate::Vec3& b = vs[(i + 1) % n];
        const double w = detail::signedTriangleSolidAngle(c, a, b);
        if (w == 0.0) continue;
        const climate::Vec3 t = detail::vadd(detail::vadd(c, a), b);
        if (detail::vnorm(t) < 1e-15) continue;
        acc = detail::vadd(acc, detail::vmul(detail::vnormalize(t), sgn * w));
    }
    if (detail::vnorm(acc) < 1e-15) return c;
    return detail::vnormalize(acc);
}

// Unit direction of the centroid of one polygon piece (holes subtracted).
inline climate::Vec3 pieceCentroidXyz(const PolygonPiece& piece) {
    if (piece.empty()) return climate::Vec3{0.0, 0.0, 0.0};
    const double shellArea = std::fabs(ringSignedAreaUnit(piece[0]));
    climate::Vec3 acc = detail::vmul(ringCentroidXyz(piece[0]), shellArea);
    for (std::size_t k = 1; k < piece.size(); ++k) {
        const double holeArea = std::fabs(ringSignedAreaUnit(piece[k]));
        acc = detail::vsub(acc, detail::vmul(ringCentroidXyz(piece[k]), holeArea));
    }
    if (detail::vnorm(acc) < 1e-15) return ringCentroidXyz(piece[0]);
    return detail::vnormalize(acc);
}

inline CentroidResult centroidResultFromXyz(const climate::Vec3& xyz) {
    CentroidResult out;
    out.xyz = detail::vnormalize(xyz);
    const LonLat ll = lonLatFromXyz(out.xyz);
    out.lon_deg = ll.lon;
    out.lat_deg = ll.lat;
    return out;
}

// Centroid of one polygon piece as lon/lat + unit xyz.
inline CentroidResult pieceCentroid(const PolygonPiece& piece) {
    return centroidResultFromXyz(pieceCentroidXyz(piece));
}

// Area-weighted centroid of a list of pieces (same as dissolve_centroid's
// fallback `_area_weighted_xyz`: weights = piece areas, then normalized).
inline CentroidResult piecesCentroid(const std::vector<PolygonPiece>& pieces,
                                     double radius_m = EARTH_RADIUS_M) {
    climate::Vec3 acc{0.0, 0.0, 0.0};
    double wsum = 0.0;
    for (const PolygonPiece& piece : pieces) {
        const double area = pieceAreaM2(piece, radius_m);
        const double weight = area > 0.0 ? area : 1.0;
        acc = detail::vadd(acc, detail::vmul(pieceCentroidXyz(piece), weight));
        wsum += weight;
    }
    if (!(wsum > 0.0)) return CentroidResult{};
    return centroidResultFromXyz(acc);
}

// ---------------------------------------------------------------------------
// Arc lengths, perimeters, shared boundary length.
// ---------------------------------------------------------------------------
inline double arcLengthM(const LonLat& a, const LonLat& b,
                         double radius_m = EARTH_RADIUS_M) noexcept {
    return climate::haversineM(a.lon, a.lat, b.lon, b.lat, radius_m);
}

namespace detail {

inline std::vector<LonLat> cleanRingPoints(const Ring& ring) {
    std::vector<LonLat> pts;
    pts.reserve(ring.size());
    for (const LonLat& p : ring) {
        if (!pts.empty() && std::fabs(p.lon - pts.back().lon) <= 1e-12 &&
            std::fabs(p.lat - pts.back().lat) <= 1e-12) {
            continue;
        }
        pts.push_back(p);
    }
    while (pts.size() > 1 && std::fabs(pts.front().lon - pts.back().lon) <= 1e-12 &&
           std::fabs(pts.front().lat - pts.back().lat) <= 1e-12) {
        pts.pop_back();
    }
    return pts;
}

} // namespace detail

// Perimeter of one ring (closed; great-circle edge lengths, meters).
inline double ringPerimeterM(const Ring& ring, double radius_m = EARTH_RADIUS_M) {
    const std::vector<LonLat> pts = detail::cleanRingPoints(ring);
    const std::size_t n = pts.size();
    if (n < 2) return 0.0;
    double total = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        total += arcLengthM(pts[i], pts[(i + 1) % n], radius_m);
    }
    return total;
}

// Boundary length of one polygon piece = sum of ring perimeters (outer +
// holes); matches spherely perimeter(polygon, radius) and the boundary length
// of its linework.
inline double piecePerimeterM(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M) {
    double total = 0.0;
    for (const Ring& ring : piece) total += ringPerimeterM(ring, radius_m);
    return total;
}

inline double polygonPerimeterM(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M) {
    return piecePerimeterM(piece, radius_m);
}

inline double boundaryLengthM(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M) {
    return piecePerimeterM(piece, radius_m);
}

inline double piecesPerimeterM(const std::vector<PolygonPiece>& pieces,
                               double radius_m = EARTH_RADIUS_M) {
    double total = 0.0;
    for (const PolygonPiece& piece : pieces) total += piecePerimeterM(piece, radius_m);
    return total;
}

namespace detail {

struct QPoint {
    long long x = 0;
    long long y = 0;
    bool operator<(const QPoint& o) const noexcept {
        return x < o.x || (x == o.x && y < o.y);
    }
    bool operator==(const QPoint& o) const noexcept { return x == o.x && y == o.y; }
};

inline QPoint quantizePoint(const LonLat& p, double scale) noexcept {
    return QPoint{static_cast<long long>(std::llround(p.lon * scale)),
                  static_cast<long long>(std::llround(p.lat * scale))};
}

struct UEdgeKey {
    QPoint a;
    QPoint b;
    bool operator<(const UEdgeKey& o) const noexcept {
        if (a < o.a) return true;
        if (o.a < a) return false;
        return b < o.b;
    }
};

struct EdgeLenCount {
    int count = 0;
    double length_m = 0.0;
};

// Map of undirected quantized edges of a piece -> (multiplicity, edge length).
inline std::map<UEdgeKey, EdgeLenCount> pieceBoundaryEdges(const PolygonPiece& piece,
                                                           double radius_m, double tol_deg) {
    const double scale = tol_deg > 0.0 ? 1.0 / tol_deg : 1e9;
    std::map<UEdgeKey, EdgeLenCount> edges;
    for (const Ring& ring : piece) {
        const std::vector<LonLat> pts = cleanRingPoints(ring);
        const std::size_t n = pts.size();
        if (n < 2) continue;
        for (std::size_t i = 0; i < n; ++i) {
            const LonLat& p = pts[i];
            const LonLat& q = pts[(i + 1) % n];
            const QPoint kp = quantizePoint(p, scale);
            const QPoint kq = quantizePoint(q, scale);
            if (kp == kq) continue;
            UEdgeKey key;
            if (kq < kp) {
                key.a = kq;
                key.b = kp;
            } else {
                key.a = kp;
                key.b = kq;
            }
            const double len = arcLengthM(p, q, radius_m);
            auto it = edges.find(key);
            if (it == edges.end()) {
                EdgeLenCount rec;
                rec.count = 1;
                rec.length_m = len;
                edges.emplace(key, rec);
            } else {
                ++it->second.count;
            }
        }
    }
    return edges;
}

} // namespace detail

// Shared boundary length (m) of two polygon pieces: sum over common edges of
// min(multiplicity_A, multiplicity_B) * edge_length. Each common edge counted
// once [G]. Tolerance tol_deg (default 1e-6 deg ~ 0.11 m) snaps endpoints into
// an integer grid key; mesh/domain edges share exact vertices.
inline double sharedBoundaryLengthM(const PolygonPiece& a, const PolygonPiece& b,
                                    double radius_m = EARTH_RADIUS_M,
                                    double tol_deg = 1e-6) {
    const auto ea = detail::pieceBoundaryEdges(a, radius_m, tol_deg);
    const auto eb = detail::pieceBoundaryEdges(b, radius_m, tol_deg);
    double total = 0.0;
    for (const auto& kv : ea) {
        const auto it = eb.find(kv.first);
        if (it == eb.end()) continue;
        const int shared = std::min(kv.second.count, it->second.count);
        total += static_cast<double>(shared) * kv.second.length_m;
    }
    return total;
}

inline double sharedBoundaryLengthM(const std::vector<PolygonPiece>& as,
                                    const std::vector<PolygonPiece>& bs,
                                    double radius_m = EARTH_RADIUS_M,
                                    double tol_deg = 1e-6) {
    double total = 0.0;
    for (const PolygonPiece& a : as) {
        for (const PolygonPiece& b : bs) {
            total += sharedBoundaryLengthM(a, b, radius_m, tol_deg);
        }
    }
    return total;
}

// ---------------------------------------------------------------------------
// Antimeridian-safe pieces (exact port of climate.polygons helpers).
// ---------------------------------------------------------------------------
namespace detail {

// True if any consecutive longitude pair in the closed ring jumps > 180 deg.
inline bool ringHasLonJump(const Ring& ring) {
    for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
        if (std::fabs(ring[i + 1].lon - ring[i].lon) > 180.0) return true;
    }
    return false;
}

// Sutherland-Hodgman clip of a lon/lat ring by lon <= 0 (left) or lon >= 0.
// Returns a closed ring, or empty if the clipped piece is degenerate.
inline Ring clipRingHalf(const Ring& ring, bool left) {
    const auto inside = [left](const LonLat& p) noexcept {
        return left ? (p.lon <= 0.0) : (p.lon >= 0.0);
    };
    if (ring.size() < 2) return Ring{};
    Ring out;
    out.reserve(ring.size() + 2);
    for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
        const LonLat& cur = ring[i];
        const LonLat& nxt = ring[i + 1];
        const bool cin = inside(cur);
        const bool nin = inside(nxt);
        if (cin) out.push_back(cur);
        if (cin != nin) {
            const double x0 = cur.lon;
            const double y0 = cur.lat;
            const double x1 = nxt.lon;
            const double y1 = nxt.lat;
            const double t = (0.0 - x0) / (x1 - x0);
            out.push_back(LonLat{0.0, y0 + t * (y1 - y0)});
        }
    }
    Ring dedup;
    dedup.reserve(out.size());
    for (const LonLat& pt : out) {
        if (dedup.empty() || std::fabs(pt.lon - dedup.back().lon) > 1e-12 ||
            std::fabs(pt.lat - dedup.back().lat) > 1e-12) {
            dedup.push_back(pt);
        }
    }
    if (dedup.size() >= 2 && std::fabs(dedup.front().lon - dedup.back().lon) <= 1e-12 &&
        std::fabs(dedup.front().lat - dedup.back().lat) <= 1e-12) {
        dedup.pop_back();
    }
    if (dedup.size() < 3) return Ring{};
    dedup.push_back(dedup.front());
    double planar_area = 0.0;
    for (std::size_t i = 0; i + 1 < dedup.size(); ++i) {
        planar_area += dedup[i].lon * dedup[i + 1].lat - dedup[i + 1].lon * dedup[i].lat;
    }
    if (std::fabs(planar_area) <= 1e-12) return Ring{};
    return dedup;
}

} // namespace detail

inline bool ringHasLonJump(const Ring& ring) { return detail::ringHasLonJump(ring); }

inline Ring clipRingHalf(const Ring& ring, bool left) { return detail::clipRingHalf(ring, left); }

// Split a piece whose rings jump over +/-180 (or polar rings through lon=+/-180)
// into pieces without longitude jumps > 180 deg. A piece without jumps is
// returned unchanged as a single piece.
inline std::vector<PolygonPiece> antimeridianSafePieces(const PolygonPiece& piece) {
    bool any_jump = false;
    for (const Ring& ring : piece) {
        if (detail::ringHasLonJump(ring)) {
            any_jump = true;
            break;
        }
    }
    if (!any_jump) return std::vector<PolygonPiece>{piece};

    std::vector<PolygonPiece> out;
    for (const Ring& ring : piece) {
        if (!detail::ringHasLonJump(ring)) {
            out.push_back(PolygonPiece{ring});
            continue;
        }
        const bool sides[2] = {true, false}; // left (lon <= 0), then right
        for (bool left : sides) {
            Ring clipped = detail::clipRingHalf(ring, left);
            if (!clipped.empty()) {
                out.push_back(PolygonPiece{std::move(clipped)});
            }
        }
    }
    if (out.empty()) return std::vector<PolygonPiece>{piece};
    return out;
}

inline bool antimeridianSafe(const PolygonPiece& piece) {
    for (const Ring& ring : piece) {
        if (detail::ringHasLonJump(ring)) return false;
    }
    return true;
}

// snake_case aliases mirroring the Python module names.
inline std::vector<PolygonPiece> antimeridian_safe_pieces(const PolygonPiece& piece) {
    return antimeridianSafePieces(piece);
}
inline double piece_area_m2(const PolygonPiece& piece, double radius_m = EARTH_RADIUS_M) {
    return pieceAreaM2(piece, radius_m);
}
inline double ring_area_m2(const Ring& ring, double radius_m = EARTH_RADIUS_M) {
    return ringAreaM2(ring, radius_m);
}
inline double shared_boundary_length_m(const PolygonPiece& a, const PolygonPiece& b,
                                       double radius_m = EARTH_RADIUS_M) {
    return sharedBoundaryLengthM(a, b, radius_m);
}

} // namespace riftfall::sgm::vector_regions
