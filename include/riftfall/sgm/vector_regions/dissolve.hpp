#pragma once

// vector_regions/dissolve.hpp
// PORT/ADAPT of planetgen/vector_regions/dissolve.py WITHOUT spherely.
// Header-only, std-only.
//
// [G] dissolve = combinatorial union of spherical pieces sharing geodesic
//     edges: ring orientations are normalized (shell CCW, holes CW), boundary
//     edges appearing in opposite directions cancel, remaining directed
//     boundary edges are stitched into closed rings (CCW = outer, CW = hole),
//     holes are assigned to the outer ring containing their centroid.
//     Area of the union equals the sum of piece areas (big-circle additivity)
//     which is what areaConservation() checks. Regions whose boundaries cross
//     transversally (no shared full edges) are NOT split by this union; mesh
//     cells / domains / antimeridian-split pieces always share full edges.
// [G] The Python spherely union of the antimeridian split produces multipolygon
//     pieces; our port returns a list of pieces (Geography = vector<Piece>).
// [G] dissolveCentroid = area-weighted unit-xyz centroid of the dissolved
//     pieces (fallback: area-weighted xyz of input pieces), lon/lat derived
//     from the unit vector.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/policy.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

using Geography = std::vector<PolygonPiece>;

namespace detail {

// ---------------------------------------------------------------------------
// Quantized vertex/edge keys for boundary stitching ([G] grid 1e-7 deg ~ 1 cm).
// ---------------------------------------------------------------------------
struct VertexKey {
    long long x = 0;
    long long y = 0;
    bool operator==(const VertexKey& o) const noexcept { return x == o.x && y == o.y; }
    bool operator!=(const VertexKey& o) const noexcept { return !(*this == o); }
    bool operator<(const VertexKey& o) const noexcept {
        return x < o.x || (x == o.x && y < o.y);
    }
};

inline VertexKey vertexKeyOf(const LonLat& p) noexcept {
    return VertexKey{static_cast<long long>(std::llround(p.lon * 1e7)),
                     static_cast<long long>(std::llround(p.lat * 1e7))};
}

struct DissolveEdgeKey {
    VertexKey lo;
    VertexKey hi;
    bool operator<(const DissolveEdgeKey& o) const noexcept {
        if (lo < o.lo) return true;
        if (o.lo < lo) return false;
        return hi < o.hi;
    }
};

struct DissolveEdgeInfo {
    int ab = 0; // traversed lo -> hi
    int ba = 0; // traversed hi -> lo
    LonLat lo_ll;
    LonLat hi_ll;
    double length_m = 0.0;
};

// Point-in-spherical-ring via winding angle around p in the tangent plane at p.
inline bool pointInRingUnit(const climate::Vec3& p, const Ring& ring) {
    const std::vector<climate::Vec3> vs = ringUniqueVecs(ring);
    const std::size_t n = vs.size();
    if (n < 3) return false;
    const climate::Vec3 pu = vnormalize(p);
    double total = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const climate::Vec3& a = vs[i];
        const climate::Vec3& b = vs[(i + 1) % n];
        const climate::Vec3 ta = vsub(a, vmul(pu, vdot(a, pu)));
        const climate::Vec3 tb = vsub(b, vmul(pu, vdot(b, pu)));
        const double crossTerm = vdot(pu, vcross(ta, tb));
        const double dotTerm = vdot(ta, tb);
        total += std::atan2(crossTerm, dotTerm);
    }
    return std::fabs(total) > std::numbers::pi;
}

// Snap all ring vertices to a multiple of tol_deg (exact port of _snap_piece).
inline PolygonPiece snapPolygonPiece(const PolygonPiece& piece, double tol_deg) {
    if (!(tol_deg > 0.0)) return piece;
    PolygonPiece out;
    out.reserve(piece.size());
    for (const Ring& ring : piece) {
        Ring rr;
        rr.reserve(ring.size());
        for (const LonLat& p : ring) {
            rr.push_back(LonLat{std::nearbyint(p.lon / tol_deg) * tol_deg,
                                std::nearbyint(p.lat / tol_deg) * tol_deg});
        }
        out.push_back(std::move(rr));
    }
    return out;
}

// Combinatorial union of pieces sharing full edges -> dissolved pieces.
inline Geography dissolveUnion(const std::vector<PolygonPiece>& pieces, double radius_m) {
    std::map<DissolveEdgeKey, DissolveEdgeInfo> edges;
    for (const PolygonPiece& piece : pieces) {
        for (std::size_t ri = 0; ri < piece.size(); ++ri) {
            Ring ring = piece[ri];
            const double signedArea = ringSignedAreaUnit(ring);
            const bool want_ccw = (ri == 0);
            if (want_ccw ? (signedArea < 0.0) : (signedArea > 0.0)) {
                std::reverse(ring.begin(), ring.end());
            }
            const std::vector<LonLat> pts = cleanRingPoints(ring);
            const std::size_t m = pts.size();
            if (m < 2) continue;
            for (std::size_t k = 0; k < m; ++k) {
                const LonLat& a = pts[k];
                const LonLat& b = pts[(k + 1) % m];
                const VertexKey ka = vertexKeyOf(a);
                const VertexKey kb = vertexKeyOf(b);
                if (ka == kb) continue;
                DissolveEdgeKey ek;
                bool lo_to_hi = false;
                if (ka < kb) {
                    ek.lo = ka;
                    ek.hi = kb;
                    lo_to_hi = true;
                } else {
                    ek.lo = kb;
                    ek.hi = ka;
                    lo_to_hi = false;
                }
                DissolveEdgeInfo& info = edges[ek];
                if (lo_to_hi) {
                    ++info.ab;
                    info.lo_ll = a;
                    info.hi_ll = b;
                } else {
                    ++info.ba;
                    info.lo_ll = b;
                    info.hi_ll = a;
                }
                info.length_m = arcLengthM(a, b, radius_m);
            }
        }
    }

    struct DirectedEdge {
        VertexKey from;
        VertexKey to;
        LonLat from_ll;
        LonLat to_ll;
    };
    std::vector<DirectedEdge> directed;
    directed.reserve(edges.size());
    for (const auto& kv : edges) {
        const DissolveEdgeInfo& in = kv.second;
        if (in.ab > in.ba) {
            directed.push_back(DirectedEdge{kv.first.lo, kv.first.hi, in.lo_ll, in.hi_ll});
        } else if (in.ba > in.ab) {
            directed.push_back(DirectedEdge{kv.first.hi, kv.first.lo, in.hi_ll, in.lo_ll});
        }
    }
    if (directed.empty()) return Geography{};

    std::sort(directed.begin(), directed.end(),
              [](const DirectedEdge& a, const DirectedEdge& b) {
                  if (!(a.from == b.from)) return a.from < b.from;
                  return a.to < b.to;
              });

    std::map<VertexKey, std::vector<std::size_t>> outgoing;
    for (std::size_t i = 0; i < directed.size(); ++i) {
        outgoing[directed[i].from].push_back(i);
    }

    std::vector<char> used(directed.size(), 0);
    std::vector<Ring> rings;
    for (std::size_t s = 0; s < directed.size(); ++s) {
        if (used[s]) continue;
        Ring ring;
        std::size_t cur = s;
        const VertexKey start = directed[s].from;
        bool closed = false;
        for (std::size_t step = 0; step <= directed.size(); ++step) {
            if (used[cur]) break;
            used[cur] = 1;
            ring.push_back(directed[cur].from_ll);
            const VertexKey nxt = directed[cur].to;
            if (nxt == start) {
                closed = true;
                break;
            }
            const auto it = outgoing.find(nxt);
            if (it == outgoing.end()) break;
            std::size_t chosen = directed.size(); // sentinel: none
            for (std::size_t cand : it->second) {
                if (!used[cand]) {
                    chosen = cand;
                    break;
                }
            }
            if (chosen == directed.size()) break;
            cur = chosen;
        }
        if (!closed || ring.size() < 3) continue;
        ring.push_back(ring.front());
        rings.push_back(std::move(ring));
    }

    struct RingItem {
        double signed_area = 0.0;
        Ring ring;
        VertexKey start_key;
    };
    std::vector<RingItem> outers;
    std::vector<RingItem> holes;
    for (Ring& ring : rings) {
        const double sa = ringSignedAreaUnit(ring);
        if (std::fabs(sa) <= 1e-18) continue;
        RingItem item;
        item.signed_area = sa;
        item.start_key = vertexKeyOf(ring.front());
        item.ring = std::move(ring);
        if (sa > 0.0) {
            outers.push_back(std::move(item));
        } else {
            holes.push_back(std::move(item));
        }
    }
    const auto cmp = [](const RingItem& a, const RingItem& b) {
        if (!(a.start_key == b.start_key)) return a.start_key < b.start_key;
        return a.ring.size() < b.ring.size();
    };
    std::sort(outers.begin(), outers.end(), cmp);
    std::sort(holes.begin(), holes.end(), cmp);

    Geography result;
    result.reserve(outers.size());
    for (const RingItem& o : outers) result.push_back(PolygonPiece{o.ring});
    for (const RingItem& h : holes) {
        const climate::Vec3 c = ringCentroidXyz(h.ring);
        bool attached = false;
        for (std::size_t oi = 0; oi < outers.size(); ++oi) {
            if (pointInRingUnit(c, outers[oi].ring)) {
                result[oi].push_back(h.ring);
                attached = true;
                break;
            }
        }
        if (!attached && !result.empty()) result[0].push_back(h.ring);
    }
    return result;
}

} // namespace detail

// ---------------------------------------------------------------------------
// Public dissolve API.
// ---------------------------------------------------------------------------

// Port of dissolve_pieces(). Pieces sharing full edges are merged; returns
// the dissolved pieces (one per connected outer region, holes attached).
// `policy` aliases are normalized; `snap_tolerance_deg` / `min_area` override
// policy values when provided (Python kwargs of the same names).
inline Geography dissolvePieces(const std::vector<PolygonPiece>& pieces,
                                const CoveragePolicy& policy = CoveragePolicy(),
                                bool oriented = false, bool antimeridian_safe = true,
                                std::optional<double> snap_tolerance_deg = std::nullopt,
                                std::optional<double> min_area = std::nullopt) {
    (void)oriented; // [G] orientation is normalized per ring inside dissolveUnion
    const CoveragePolicy pol = policy.normalized();
    const double snap_tol = snap_tolerance_deg ? *snap_tolerance_deg : pol.snap_tolerance_deg;
    const double min_area_val = min_area ? *min_area : pol.min_area_m2;
    const bool use_antimeridian = antimeridian_safe && pol.antimeridian_safe;

    std::vector<PolygonPiece> working;
    for (const PolygonPiece& piece : pieces) {
        if (piece.empty()) continue;
        PolygonPiece spiece = detail::snapPolygonPiece(piece, snap_tol);
        if (use_antimeridian) {
            for (PolygonPiece& sp : antimeridianSafePieces(spiece)) {
                working.push_back(std::move(sp));
            }
        } else {
            working.push_back(std::move(spiece));
        }
    }

    // Policy min_area filter; safe fallback: if every piece falls below the
    // threshold keep all (do not silently drop the region).
    if (min_area_val > 0.0 && !working.empty()) {
        std::vector<PolygonPiece> filtered;
        for (PolygonPiece& p : working) {
            if (pieceAreaM2(p, EARTH_RADIUS_M) >= min_area_val) {
                filtered.push_back(std::move(p));
            }
        }
        if (!filtered.empty()) working = std::move(filtered);
    }

    if (working.empty()) return Geography{};
    return detail::dissolveUnion(working, EARTH_RADIUS_M);
}

// dissolve_centroid(): (lon, lat, unit xyz) of the dissolved region.
inline CentroidResult dissolveCentroid(const std::vector<PolygonPiece>& pieces,
                                       const CoveragePolicy& policy = CoveragePolicy(),
                                       bool oriented = false, bool antimeridian_safe = true) {
    const Geography geom = dissolvePieces(pieces, policy, oriented, antimeridian_safe);
    if (!geom.empty()) {
        const CentroidResult c = piecesCentroid(geom);
        if (std::isfinite(c.lon_deg) && std::isfinite(c.lat_deg) &&
            detail::vnorm(c.xyz) > 0.5) {
            return c;
        }
    }
    return piecesCentroid(pieces);
}

struct AreaConservationReport {
    double input_area_m2 = 0.0;
    double merged_area_m2 = 0.0;
    double rel_error = std::numeric_limits<double>::infinity();
    bool ok = false;
};

// Port of area_conservation(): input piece area sum vs dissolved area.
inline AreaConservationReport areaConservation(const std::vector<PolygonPiece>& pieces,
                                               bool oriented = false,
                                               const CoveragePolicy& policy = CoveragePolicy(),
                                               double radius_m = EARTH_RADIUS_M) {
    AreaConservationReport rep;
    for (const PolygonPiece& p : pieces) rep.input_area_m2 += pieceAreaM2(p, radius_m);
    const Geography merged = dissolvePieces(pieces, policy, oriented);
    rep.merged_area_m2 = piecesAreaM2(merged, radius_m);
    rep.rel_error = rep.merged_area_m2 > 0.0
                        ? std::fabs(rep.input_area_m2 - rep.merged_area_m2) / rep.merged_area_m2
                        : std::numeric_limits<double>::infinity();
    rep.ok = rep.rel_error <= 1e-5;
    return rep;
}

// Port of build_dissolved_domain(): Domain with antimeridian-safe polygon,
// dissolved area and centroid.
inline Domain buildDissolvedDomain(const std::vector<PolygonPiece>& pieces,
                                   int domain_id = 0, double radius_m = EARTH_RADIUS_M,
                                   const std::string& kind = "unknown",
                                   const CoveragePolicy& policy = CoveragePolicy(),
                                   bool oriented = false, bool antimeridian_safe = true) {
    std::vector<PolygonPiece> safe_pieces;
    if (antimeridian_safe) {
        for (const PolygonPiece& p : pieces) {
            for (PolygonPiece& sp : antimeridianSafePieces(p)) {
                safe_pieces.push_back(std::move(sp));
            }
        }
    } else {
        safe_pieces = pieces;
    }
    if (safe_pieces.empty()) safe_pieces = pieces;

    const Geography geom = dissolvePieces(pieces, policy, oriented, antimeridian_safe);
    const CentroidResult c = dissolveCentroid(pieces, policy, oriented, antimeridian_safe);

    Domain d;
    d.id = domain_id;
    d.centroid_lon = c.lon_deg;
    d.centroid_lat = c.lat_deg;
    d.area_m2 = piecesAreaM2(geom, radius_m);
    d.polygon = std::move(safe_pieces);
    d.kind = kind;
    d.representative_xyz = c.xyz;
    return d;
}

// geography_to_pieces() / polygon_count(): our Geography already is a piece
// list (spherely WKT round-trip is replaced by the typed representation).
inline Geography geographyToPieces(const Geography& geog) { return geog; }
inline int polygonCount(const Geography& geog) { return static_cast<int>(geog.size()); }

// Common aliases (dissolve.py aliases).
inline Geography dissolve(const std::vector<PolygonPiece>& pieces,
                          const CoveragePolicy& policy = CoveragePolicy(),
                          bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline Geography dissolveRegion(const std::vector<PolygonPiece>& pieces,
                                const CoveragePolicy& policy = CoveragePolicy(),
                                bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline Geography dissolveCells(const std::vector<PolygonPiece>& pieces,
                               const CoveragePolicy& policy = CoveragePolicy(),
                               bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline Geography unionPieces(const std::vector<PolygonPiece>& pieces,
                             const CoveragePolicy& policy = CoveragePolicy(),
                             bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline Geography mergePieces(const std::vector<PolygonPiece>& pieces,
                             const CoveragePolicy& policy = CoveragePolicy(),
                             bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline Geography dissolvePolygons(const std::vector<PolygonPiece>& pieces,
                                  const CoveragePolicy& policy = CoveragePolicy(),
                                  bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}

// snake_case aliases (Python names).
inline Geography dissolve_pieces(const std::vector<PolygonPiece>& pieces,
                                 const CoveragePolicy& policy = CoveragePolicy(),
                                 bool oriented = false, bool antimeridian_safe = true) {
    return dissolvePieces(pieces, policy, oriented, antimeridian_safe);
}
inline CentroidResult dissolve_centroid(const std::vector<PolygonPiece>& pieces,
                                        const CoveragePolicy& policy = CoveragePolicy(),
                                        bool oriented = false, bool antimeridian_safe = true) {
    return dissolveCentroid(pieces, policy, oriented, antimeridian_safe);
}
inline AreaConservationReport area_conservation(const std::vector<PolygonPiece>& pieces,
                                                bool oriented = false,
                                                const CoveragePolicy& policy = CoveragePolicy(),
                                                double radius_m = EARTH_RADIUS_M) {
    return areaConservation(pieces, oriented, policy, radius_m);
}
inline Geography geography_to_pieces(const Geography& geog) { return geographyToPieces(geog); }
inline int polygon_count(const Geography& geog) { return polygonCount(geog); }
inline Domain build_dissolved_domain(const std::vector<PolygonPiece>& pieces,
                                     int domain_id = 0, double radius_m = EARTH_RADIUS_M,
                                     const std::string& kind = "unknown",
                                     const CoveragePolicy& policy = CoveragePolicy(),
                                     bool oriented = false, bool antimeridian_safe = true) {
    return buildDissolvedDomain(pieces, domain_id, radius_m, kind, policy, oriented,
                                antimeridian_safe);
}

} // namespace riftfall::sgm::vector_regions
