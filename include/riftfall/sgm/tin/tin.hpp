#pragma once

// TIN over the cylinder (spec v2.0 Stage 2, §4.1, invariants B1/B5).
//
// HEADER-ONLY / std-only (W8 M2-prep): no .cpp, no flecs, no raster/D8/
// priority-flood. All definitions are inline so the offline GLOB build can
// compile tests/test_tin_flow.cpp as a standalone TU.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented, spec leaves room or uses raster wording)
// ---------------------------------------------------------------------------
//
// 1. Vertex identity. build() normalizes vertex ids to their vector index
//    (vertices[i].id = i) so "id == index" (spec Stage 3 code: v is the vector
//    index). Callers may leave ids default-initialized.
//
// 2. Coordinate normalization (B5). build() validates that lon/lat/z and
//    baseElevation are finite, then calls pos.wrap(): lon -> [0, 2*pi),
//    lat clamped to [-pi/2, pi/2]. Non-finite coordinates/heights are a
//    validation failure. Edges/faces store only indices; face validity is
//    checked with seam-unwrapped planar coordinates (shortest arc relative to
//    the first vertex). A face is rejected as ambiguous on the cylinder when
//    its FULL longitude span (unwrapped relative to the first vertex, i.e.
//    max(0,dlonB,dlonC) - min(0,dlonB,dlonC)) is >= pi, or when any pairwise
//    shortest arc is >= pi. The full-span criterion catches faces that wrap
//    around the cylinder even though every pairwise shortest arc is < pi.
//
// 3. Degenerate faces/edges. A face must have three pairwise distinct indices,
//    finite coordinates, non-zero twice-area (|area| > 1e-14 in lon/lat
//    radians after seam unwrap) and every face edge must have positive
//    wrap-aware length. Errors carry face index and offending vertex indices.
//
// 4. Edges. Undirected unique edges are deduplicated and stored canonically
//    with u < v, sorted by (u, v). length = pos.distanceTo (wrap-aware,
//    CylCoord metric). Duplicate faces/collinear shared edges collapse into
//    one edge. neighbors(v) is the sorted unique adjacency by TIN edges; a
//    face across the seam (lon ~ 2*pi and lon ~ 0) links its vertices because
//    adjacency is purely topological and distanceTo wraps.
//
// 5. steepestDescent(v). Among neighbors strictly lower (exact float `<`
//    comparison, no epsilon) pick the lowest baseElevation; equal lowest
//    heights are broken by smaller vertex id. If no neighbor is strictly
//    lower, v itself is returned (terrain local minimum). Pure function: it
//    never modifies elevations (breaching is virtual, see flow_graph.hpp).
//
// 6. locateFace(p). p.lat outside [-pi/2, pi/2], or non-finite p, -> nullopt.
//    Each face is tested with barycentric coordinates in seam-unwrapped
//    lon/lat (shortest signed arc from the face's first vertex to the other
//    two vertices and to p). Boundary is INCLUSIVE with tolerance 1e-12 on
//    each barycentric weight; because faces are scanned in ascending index
//    order and the first containing face is returned, a point on a shared
//    edge/vertex resolves to exactly one deterministic face (no double pick).
//    A point outside every face returns nullopt.
//
// 7. interpolateHeight(face, p). Linear barycentric interpolation of the
//    three baseElevation values. Out-of-face points are CLAMPED: negative
//    barycentric weights are clamped to 0 and the weights renormalized, so
//    the result is always the height of the closest point in barycentric
//    space (finite for finite p). Invalid face index or non-finite p returns
//    NaN (no exception channel). sample(p) = locateFace(p) + interpolateHeight.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"

namespace riftfall::sgm::tin {

namespace detail {

// Shortest signed angular difference in (-pi, pi].
inline double wrapDiffSigned(double d) noexcept {
    d = std::fmod(d, core::kTwoPi);
    if (d <= -core::kPi) {
        d += core::kTwoPi;
    } else if (d > core::kPi) {
        d -= core::kTwoPi;
    }
    return d;
}

// Barycentric weights of p in triangle (pa, pb, pc) using seam-unwrapped
// longitude relative to pa. Returns false for degenerate/non-finite input.
inline bool barycentric(const core::CylCoord& pa, const core::CylCoord& pb,
                        const core::CylCoord& pc, const core::CylCoord& p,
                        double& w0, double& w1, double& w2) noexcept {
    if (!std::isfinite(pa.lon) || !std::isfinite(pa.lat) || !std::isfinite(pb.lon) ||
        !std::isfinite(pb.lat) || !std::isfinite(pc.lon) || !std::isfinite(pc.lat) ||
        !std::isfinite(p.lon) || !std::isfinite(p.lat)) {
        return false;
    }
    const double ax = pa.lon;
    const double ay = pa.lat;
    const double bx = ax + wrapDiffSigned(pb.lon - pa.lon);
    const double by = pb.lat;
    const double cx = ax + wrapDiffSigned(pc.lon - pa.lon);
    const double cy = pc.lat;
    const double px = ax + wrapDiffSigned(p.lon - pa.lon);
    const double py = p.lat;

    const double det = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
    if (det == 0.0 || !std::isfinite(det)) {
        return false;
    }
    w0 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / det;
    w1 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / det;
    w2 = 1.0 - w0 - w1;
    return std::isfinite(w0) && std::isfinite(w1) && std::isfinite(w2);
}

} // namespace detail

struct TinVertex {
    std::uint32_t id = 0;
    core::CylCoord pos;  // lon in [0, 2*pi), lat in [-pi/2, pi/2] (B5)
    float baseElevation = 0.0f;
    core::NodeKind kind = core::NodeKind::Regular;
};

struct TinFace {
    std::uint32_t v0 = 0;
    std::uint32_t v1 = 0;
    std::uint32_t v2 = 0;
};

struct TinEdge {
    std::uint32_t u = 0;  // canonical u < v
    std::uint32_t v = 0;
    double length = 0.0;  // CylCoord::distanceTo, wrap-aware
};

class Tin {
public:
    std::vector<TinVertex> vertices;
    std::vector<TinFace> faces;

    // Validate + construct a TIN. See header [G] 1-4.
    static core::Result<Tin> build(std::vector<TinVertex> inVertices,
                                   std::vector<TinFace> inFaces) {
        if (inVertices.empty()) {
            return core::Result<Tin>::failure("tin.build: no vertices");
        }
        if (inVertices.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
            return core::Result<Tin>::failure("tin.build: too many vertices");
        }

        Tin t;
        t.vertices.reserve(inVertices.size());
        for (std::size_t i = 0; i < inVertices.size(); ++i) {
            TinVertex v = inVertices[i];
            if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat) || !std::isfinite(v.pos.z)) {
                return core::Result<Tin>::failure("tin.build: vertex " + std::to_string(i) +
                                                  " has non-finite coordinates");
            }
            if (!std::isfinite(v.baseElevation)) {
                return core::Result<Tin>::failure("tin.build: vertex " + std::to_string(i) +
                                                  " has non-finite baseElevation");
            }
            v.pos.wrap();  // B5: lon in [0, 2*pi), lat clamped
            v.id = static_cast<std::uint32_t>(i);
            t.vertices.push_back(v);
        }

        const std::size_t n = t.vertices.size();
        t.faces.reserve(inFaces.size());
        for (std::size_t fi = 0; fi < inFaces.size(); ++fi) {
            const TinFace f = inFaces[fi];
            if (f.v0 >= n || f.v1 >= n || f.v2 >= n) {
                return core::Result<Tin>::failure("tin.build: face " + std::to_string(fi) +
                                                  " index out of range (v0=" + std::to_string(f.v0) +
                                                  ", v1=" + std::to_string(f.v1) +
                                                  ", v2=" + std::to_string(f.v2) +
                                                  ", vertices=" + std::to_string(n) + ")");
            }
            if (f.v0 == f.v1 || f.v1 == f.v2 || f.v0 == f.v2) {
                return core::Result<Tin>::failure("tin.build: face " + std::to_string(fi) +
                                                  " has duplicate vertices (" +
                                                  std::to_string(f.v0) + "," +
                                                  std::to_string(f.v1) + "," +
                                                  std::to_string(f.v2) + ")");
            }
            const core::CylCoord& a = t.vertices[f.v0].pos;
            const core::CylCoord& b = t.vertices[f.v1].pos;
            const core::CylCoord& c = t.vertices[f.v2].pos;
            const double dlonB = detail::wrapDiffSigned(b.lon - a.lon);
            const double dlonC = detail::wrapDiffSigned(c.lon - a.lon);
            const double dlonBC = detail::wrapDiffSigned(c.lon - b.lon);
            const double kPiTol = core::kPi - 1e-9;
            // Full face longitude span after unwrapping around vertex a.
            // Pairwise shortest arcs alone miss faces that loop around the
            // cylinder (e.g. lon {0, 2.5, -2.5}, all pairs < pi, span 5 rad).
            // [W24/F9] Pole fan triangles legitimately contain a vertex whose
            // longitude is degenerate (all longitudes meet at +-pi/2): a ring
            // vertex can be antipodal to the pole's arbitrary lon=0, and the
            // flat unwrap span is not an ambiguity. Skip the antipodal/span
            // rejection for faces touching a pole; seam-wrap and area checks
            // still apply, and Fix-R5 loop faces without poles stay rejected.
            const bool hasPoleVertex =
                std::abs(a.lat) >= core::kHalfPi - 1e-9 ||
                std::abs(b.lat) >= core::kHalfPi - 1e-9 ||
                std::abs(c.lat) >= core::kHalfPi - 1e-9;
            const double minDlon = std::min(0.0, std::min(dlonB, dlonC));
            const double maxDlon = std::max(0.0, std::max(dlonB, dlonC));
            if (!hasPoleVertex &&
                (std::abs(dlonB) >= kPiTol || std::abs(dlonC) >= kPiTol ||
                 std::abs(dlonBC) >= kPiTol || (maxDlon - minDlon) >= kPiTol)) {
                return core::Result<Tin>::failure("tin.build: face " + std::to_string(fi) +
                                                  " spans >= pi longitude (ambiguous on cylinder)");
            }
            // [W24/F9] For pole fan triangles the pole longitude is
            // degenerate: ring vertices antipodal to lon=0 wrap independently
            // and the flat cross product can flip sign. Use edge-consistent
            // unwrap c' = b' + wrap(c-b) for the area sign on cap faces.
            const double dlonCConsistent = hasPoleVertex ? (dlonB + dlonBC) : dlonC;
            const double area2 = dlonB * (c.lat - a.lat) -
                                 dlonCConsistent * (b.lat - a.lat);
            if (!std::isfinite(area2) || std::abs(area2) <= 1e-14) {
                return core::Result<Tin>::failure("tin.build: face " + std::to_string(fi) +
                                                  " is degenerate (area ~ 0)");
            }
            t.faces.push_back(f);
        }

        // Unique undirected edges + adjacency.
        std::vector<TinEdge> edges;
        edges.reserve(t.faces.size() * 3);
        std::vector<std::vector<std::uint32_t>> adj(n);
        auto addEdge = [&](std::uint32_t x, std::uint32_t y) -> core::Result<void> {
            const std::uint32_t u = std::min(x, y);
            const std::uint32_t v = std::max(x, y);
            const double len = t.vertices[u].pos.distanceTo(t.vertices[v].pos);
            if (!std::isfinite(len) || len <= 0.0) {
                return core::Result<void>::failure("tin.build: zero/non-finite edge length between " +
                                                   std::to_string(u) + " and " + std::to_string(v));
            }
            edges.push_back(TinEdge{u, v, len});
            adj[x].push_back(y);
            adj[y].push_back(x);
            return core::Result<void>::success();
        };
        for (const TinFace& f : t.faces) {
            core::Result<void> r = addEdge(f.v0, f.v1);
            if (!r.ok()) return core::Result<Tin>::failure(r.error());
            r = addEdge(f.v0, f.v2);
            if (!r.ok()) return core::Result<Tin>::failure(r.error());
            r = addEdge(f.v1, f.v2);
            if (!r.ok()) return core::Result<Tin>::failure(r.error());
        }
        std::sort(edges.begin(), edges.end(), [](const TinEdge& x, const TinEdge& y) {
            return x.u != y.u ? x.u < y.u : x.v < y.v;
        });
        edges.erase(std::unique(edges.begin(), edges.end(),
                                [](const TinEdge& x, const TinEdge& y) {
                                    return x.u == y.u && x.v == y.v;
                                }),
                    edges.end());

        for (std::size_t i = 0; i < n; ++i) {
            auto& list = adj[i];
            std::sort(list.begin(), list.end());
            list.erase(std::unique(list.begin(), list.end()), list.end());
        }
        t.neighbors_ = std::move(adj);
        t.edges_ = std::move(edges);
        return core::Result<Tin>::success(std::move(t));
    }

    // Sorted unique edge-neighbors of vertex v (empty for out-of-range v).
    const std::vector<std::uint32_t>& neighbors(std::uint32_t v) const noexcept {
        static const std::vector<std::uint32_t> kEmpty;
        if (v >= vertices.size()) return kEmpty;
        return neighbors_[v];
    }

    // Unique canonical edges {u < v, length}; sorted by (u, v).
    const std::vector<TinEdge>& edges() const noexcept { return edges_; }
    std::size_t edgeCount() const noexcept { return edges_.size(); }

    // Deterministic steepest descent over TIN edges. See header [G] 5.
    std::uint32_t steepestDescent(std::uint32_t v) const noexcept {
        if (v >= vertices.size()) return v;
        const float ev = vertices[v].baseElevation;
        std::uint32_t best = v;
        for (std::uint32_t u : neighbors_[v]) {
            const float eu = vertices[u].baseElevation;
            if (!(eu < ev)) continue;  // strictly lower only
            if (best == v || eu < vertices[best].baseElevation ||
                (eu == vertices[best].baseElevation && u < best)) {
                best = u;
            }
        }
        return best;
    }

    // Face containing p on the cylinder (seam-aware, inclusive boundary, first
    // face by index). See header [G] 6.
    std::optional<std::uint32_t> locateFace(const core::CylCoord& p) const noexcept {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return std::nullopt;
        if (p.lat < -core::kHalfPi || p.lat > core::kHalfPi) return std::nullopt;
        constexpr double kEps = 1e-12;
        for (std::size_t fi = 0; fi < faces.size(); ++fi) {
            const TinFace& f = faces[fi];
            double w0 = 0.0;
            double w1 = 0.0;
            double w2 = 0.0;
            if (!detail::barycentric(vertices[f.v0].pos, vertices[f.v1].pos,
                                     vertices[f.v2].pos, p, w0, w1, w2)) {
                continue;
            }
            if (w0 >= -kEps && w1 >= -kEps && w2 >= -kEps) {
                return static_cast<std::uint32_t>(fi);
            }
        }
        // [W24/F9] Polar cap fallback: longitude degenerates at the pole, so
        // planar barycentric containment fails for fan triangles; locate by
        // angular sector + radial fraction of the cap cone.
        return locateCapFace(p);
    }

    // Barycentric linear interpolation; out-of-face points are clamped (see [G] 7).
    float interpolateHeight(std::uint32_t face, const core::CylCoord& p) const noexcept {
        if (face >= faces.size()) return std::numeric_limits<float>::quiet_NaN();
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) {
            return std::numeric_limits<float>::quiet_NaN();
        }
        const TinFace& f = faces[face];
        if (capPoleIndex(f) >= 0) {
            return interpolateCapHeight(face, p);
        }
        double w0 = 0.0;
        double w1 = 0.0;
        double w2 = 0.0;
        if (!detail::barycentric(vertices[f.v0].pos, vertices[f.v1].pos,
                                 vertices[f.v2].pos, p, w0, w1, w2)) {
            return std::numeric_limits<float>::quiet_NaN();
        }
        // Clamp to triangle in barycentric space and renormalize.
        w0 = std::max(w0, 0.0);
        w1 = std::max(w1, 0.0);
        w2 = std::max(w2, 0.0);
        const double sum = w0 + w1 + w2;
        if (!(sum > 0.0)) {
            return std::numeric_limits<float>::quiet_NaN();
        }
        w0 /= sum;
        w1 /= sum;
        w2 /= sum;
        const double h = w0 * static_cast<double>(vertices[f.v0].baseElevation) +
                         w1 * static_cast<double>(vertices[f.v1].baseElevation) +
                         w2 * static_cast<double>(vertices[f.v2].baseElevation);
        return static_cast<float>(h);
    }

    // locateFace + interpolateHeight; nullopt when p is outside every face.
    std::optional<float> sample(const core::CylCoord& p) const noexcept {
        const std::optional<std::uint32_t> face = locateFace(p);
        if (!face.has_value()) return std::nullopt;
        return interpolateHeight(*face, p);
    }

private:
    bool vertexIsPole(std::uint32_t id) const noexcept {
        return id < vertices.size() &&
               std::abs(vertices[id].pos.lat) >= core::kHalfPi - 1e-9;
    }

    int capPoleIndex(const TinFace& f) const noexcept {
        const std::uint32_t ids[3] = {f.v0, f.v1, f.v2};
        for (int k = 0; k < 3; ++k) {
            if (vertexIsPole(ids[k])) return k;
        }
        return -1;
    }

    // [W24/F9] Locate a query point in a polar fan by radial range and
    // wrapped angular sector. At the exact pole any fan of that hemisphere.
    std::optional<std::uint32_t> locateCapFace(const core::CylCoord& p) const noexcept {
        constexpr double kEps = 1e-9;
        for (std::size_t fi = 0; fi < faces.size(); ++fi) {
            const TinFace& f = faces[fi];
            const int pk = capPoleIndex(f);
            if (pk < 0) continue;
            const std::uint32_t ids[3] = {f.v0, f.v1, f.v2};
            const std::uint32_t poleId = ids[pk];
            std::uint32_t r0 = ids[(pk + 1) % 3];
            std::uint32_t r1 = ids[(pk + 2) % 3];
            const double poleLat = vertices[poleId].pos.lat;
            const double ringLat = vertices[r0].pos.lat;
            const bool north = poleLat > 0.0;
            if (north) {
                if (p.lat < ringLat - kEps || p.lat > core::kHalfPi + kEps) continue;
            } else {
                if (p.lat > ringLat + kEps || p.lat < -core::kHalfPi - kEps) continue;
            }
            if (std::abs(std::abs(p.lat) - core::kHalfPi) <= 1e-7) {
                return static_cast<std::uint32_t>(fi);  // exact pole
            }
            double dlon = detail::wrapDiffSigned(vertices[r1].pos.lon -
                                                 vertices[r0].pos.lon);
            if (dlon < 0.0) {
                std::swap(r0, r1);
                dlon = -dlon;
            }
            if (!(dlon > 1e-12)) continue;
            const double x = detail::wrapDiffSigned(p.lon - vertices[r0].pos.lon);
            if (x >= -kEps && x <= dlon + kEps) {
                return static_cast<std::uint32_t>(fi);
            }
        }
        return std::nullopt;
    }

    // [W24/F9] Radial fan interpolation: t from ring edge (0) to pole (1),
    // angular f along the ring edge; convex weights pole/ring endpoints.
    float interpolateCapHeight(std::uint32_t face, const core::CylCoord& p) const noexcept {
        if (face >= faces.size()) return std::numeric_limits<float>::quiet_NaN();
        const TinFace& f = faces[face];
        const int pk = capPoleIndex(f);
        if (pk < 0) return std::numeric_limits<float>::quiet_NaN();
        const std::uint32_t ids[3] = {f.v0, f.v1, f.v2};
        const std::uint32_t poleId = ids[pk];
        std::uint32_t r0 = ids[(pk + 1) % 3];
        std::uint32_t r1 = ids[(pk + 2) % 3];
        const double poleLat = vertices[poleId].pos.lat;
        const double ringLat = vertices[r0].pos.lat;
        const bool north = poleLat > 0.0;
        double dlon = detail::wrapDiffSigned(vertices[r1].pos.lon -
                                             vertices[r0].pos.lon);
        if (dlon < 0.0) {
            std::swap(r0, r1);
            dlon = -dlon;
        }
        if (!(dlon > 1e-12)) return std::numeric_limits<float>::quiet_NaN();
        double t;
        if (north) {
            t = (p.lat - ringLat) / (poleLat - ringLat);
        } else {
            t = (ringLat - p.lat) / (ringLat - poleLat);
        }
        t = std::max(0.0, std::min(1.0, t));
        const double x = detail::wrapDiffSigned(p.lon - vertices[r0].pos.lon);
        double frac = x / dlon;
        frac = std::max(0.0, std::min(1.0, frac));
        const double wPole = t;
        const double w0 = (1.0 - t) * (1.0 - frac);
        const double w1 = (1.0 - t) * frac;
        const double h = wPole * static_cast<double>(vertices[poleId].baseElevation) +
                         w0 * static_cast<double>(vertices[r0].baseElevation) +
                         w1 * static_cast<double>(vertices[r1].baseElevation);
        return std::isfinite(h) ? static_cast<float>(h)
                                : std::numeric_limits<float>::quiet_NaN();
    }

    std::vector<std::vector<std::uint32_t>> neighbors_;
    std::vector<TinEdge> edges_;
};

} // namespace riftfall::sgm::tin
