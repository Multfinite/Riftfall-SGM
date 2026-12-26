#pragma once

// vector_regions/coverage.hpp
// PORT/ADAPT of planetgen/vector_regions/coverage.py WITHOUT spherely.
// Header-only, std-only.
//
// [G] Overlap area between two domains: convex half-space clipping of one
//     outer ring against the great-circle edge planes of the other
//     (Sutherland-Hodgman on the sphere). Exact for convex rings (mesh cells,
//     lunes, lat-lon/dissolved domains); holes of the clipped-against piece
//     are ignored and non-convex rings are clipped as their outer ring only.
//     Shared edges/touching boundaries yield ~0 area (below the 1 m^2 default
//     overlap tolerance).
// [G] overlap tolerance mirrors Python:
//     max(overlap_tolerance_m2 or 1.0, overlap_tolerance or 1.0, min_area_m2).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/policy.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

struct CoverageReport {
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
    bool coverage_checked = false;
    bool overlaps_checked = false;
    bool coverage_ok = false;
    std::vector<std::tuple<int, int, double>> overlap_pairs; // (i, j, area_m2)
    std::vector<std::string> errors;
};

// Port of remove_duplicate_edges(): drop self-loops, canonicalize a < b and
// keep the first edge of each undirected pair. Mutates and returns the graph.
inline DomainGraph& removeDuplicateEdges(DomainGraph& graph) {
    std::set<std::pair<int, int>> seen;
    std::vector<BoundaryEdge> new_edges;
    new_edges.reserve(graph.edges.size());
    for (const BoundaryEdge& e : graph.edges) {
        int a = e.a;
        int b = e.b;
        if (a == b) continue;
        if (a > b) std::swap(a, b);
        if (!seen.insert(std::make_pair(a, b)).second) continue;
        if (e.a != a) {
            BoundaryEdge ne;
            ne.a = a;
            ne.b = b;
            ne.length_m = e.length_m;
            ne.shared_length_m = e.shared_length_m;
            ne.normal_azimuth_deg_a_to_b = e.normal_azimuth_deg_a_to_b;
            ne.kind = e.kind;
            new_edges.push_back(std::move(ne));
        } else {
            new_edges.push_back(e);
        }
    }
    graph.edges = std::move(new_edges);
    return graph;
}

inline DomainGraph& cleanEdges(DomainGraph& graph) { return removeDuplicateEdges(graph); }

namespace detail {

// Clip a unit-sphere polygon ring by one great-circle half-space dot(n, p) >= 0.
inline std::vector<climate::Vec3> clipRingByHalfSpace(
    const std::vector<climate::Vec3>& poly, const climate::Vec3& normal) {
    std::vector<climate::Vec3> out;
    if (poly.empty()) return out;
    const std::size_t m = poly.size();
    const double eps = 1e-13;
    out.reserve(m + 2);
    for (std::size_t i = 0; i < m; ++i) {
        const climate::Vec3& p = poly[i];
        const climate::Vec3& q = poly[(i + 1) % m];
        const double dp = vdot(normal, p);
        const double dq = vdot(normal, q);
        const bool pin = dp >= -eps;
        const bool qin = dq >= -eps;
        if (pin) out.push_back(p);
        if (pin != qin) {
            // Chord intersection with the edge plane, projected to the sphere.
            const climate::Vec3 x = vsub(vmul(q, dp), vmul(p, dq));
            const double nx = vnorm(x);
            if (nx > 1e-15) out.push_back(vmul(x, 1.0 / nx));
        }
    }
    std::vector<climate::Vec3> dedup;
    dedup.reserve(out.size());
    for (const climate::Vec3& v : out) {
        if (dedup.empty() || vnorm(vsub(v, dedup.back())) > 1e-12) dedup.push_back(v);
    }
    while (dedup.size() > 1 && vnorm(vsub(dedup.front(), dedup.back())) <= 1e-12) {
        dedup.pop_back();
    }
    return dedup;
}

// True when every vertex lies on one great circle (zero-area/degenerate
// clipped result, e.g. the shared meridian of two adjacent lunes).
inline bool allOnOneGreatCircle(const std::vector<climate::Vec3>& vs, double tol) {
    for (std::size_t i = 0; i < vs.size(); ++i) {
        for (std::size_t j = i + 1; j < vs.size(); ++j) {
            climate::Vec3 n = vcross(vs[i], vs[j]);
            const double nn = vnorm(n);
            if (nn > 1e-12) {
                n = vmul(n, 1.0 / nn);
                for (const climate::Vec3& v : vs) {
                    if (std::fabs(vdot(n, v)) > tol) return false;
                }
                return true;
            }
        }
    }
    return true;
}

// Overlap area (m^2) of two polygon pieces: clip outer ring of `a` by each
// inward half-space of the (convex, CCW-normalized) outer ring of `b`.
inline double overlapPieceM2(const PolygonPiece& a, const PolygonPiece& b, double radius_m) {
    if (a.empty() || b.empty()) return 0.0;
    std::vector<climate::Vec3> poly = ringUniqueVecs(a[0]);
    if (poly.size() < 3) return 0.0;
    Ring b_ring = b[0];
    if (ringSignedAreaUnit(b_ring) < 0.0) std::reverse(b_ring.begin(), b_ring.end());
    const std::vector<climate::Vec3> bp = ringUniqueVecs(b_ring);
    const std::size_t nb = bp.size();
    if (nb < 3) return 0.0;
    for (std::size_t i = 0; i < nb && poly.size() >= 3; ++i) {
        climate::Vec3 n = vcross(bp[i], bp[(i + 1) % nb]);
        const double nn = vnorm(n);
        if (nn < 1e-15) continue;
        n = vmul(n, 1.0 / nn);
        poly = clipRingByHalfSpace(poly, n);
    }
    if (poly.size() < 3) return 0.0;
    // A clip that only touches the boundary (shared edge/vertex) leaves a
    // zero-area ring lying on one great circle; its signed-triangle fan can
    // otherwise produce a spurious +/-pi from a nearly antipodal edge pair.
    if (allOnOneGreatCircle(poly, 1e-9)) return 0.0;
    const double solid = ringSignedAreaUnitVecs(poly);
    return std::fabs(solid) * radius_m * radius_m;
}

inline double overlapPiecesAreaM2(const std::vector<PolygonPiece>& a,
                                  const std::vector<PolygonPiece>& b, double radius_m) {
    double total = 0.0;
    for (const PolygonPiece& pa : a) {
        for (const PolygonPiece& pb : b) {
            total += overlapPieceM2(pa, pb, radius_m);
        }
    }
    return total;
}

} // namespace detail

// Overlap area (m^2) between two domain polygons (see [G] above).
inline double overlapAreaM2(const Domain& a, const Domain& b,
                            double radius_m = EARTH_RADIUS_M) {
    return detail::overlapPiecesAreaM2(a.polygon, b.polygon, radius_m);
}

// Port of validate_coverage(): graph.validate() + optional pairwise overlap
// check. Defaults (check_overlaps=false, small_mesh=false) skip the overlap
// pass; policy.check_overlaps turns it on; small_mesh forces it on.
inline CoverageReport validateCoverage(const DomainGraph& graph, bool check_overlaps = false,
                                       bool small_mesh = false,
                                       const CoveragePolicy& policy = CoveragePolicy(),
                                       double radius_m = EARTH_RADIUS_M) {
    const CoveragePolicy pol = policy.normalized();
    const ValidationReport vr = graph.validate();
    CoverageReport rep;
    rep.ok = vr.ok;
    rep.n_domains = vr.n_domains;
    rep.n_edges = vr.n_edges;
    rep.area_sum_m2 = vr.area_sum_m2;
    rep.sphere_area_m2 = vr.sphere_area_m2;
    rep.area_rel_error = vr.area_rel_error;
    rep.ids_ok = vr.ids_ok;
    rep.coords_ok = vr.coords_ok;
    rep.neighbors_symmetric = vr.neighbors_symmetric;
    rep.edge_orientation_ok = vr.edge_orientation_ok;
    rep.edges_match_cells = vr.edges_match_cells;
    rep.lengths_ok = vr.lengths_ok;
    rep.errors = vr.errors;

    const bool overlaps_checked = check_overlaps || small_mesh || pol.check_overlaps;
    const int n = graph.n_domains();
    if (overlaps_checked) {
        const double ov_m2 = pol.overlap_tolerance_m2 != 0.0 ? pol.overlap_tolerance_m2 : 1.0;
        const double ov = pol.overlap_tolerance != 0.0 ? pol.overlap_tolerance : 1.0;
        const double min_a = pol.min_area_m2 != 0.0 ? pol.min_area_m2 : 0.0;
        const double tol = std::max(std::max(ov_m2, ov), min_a);
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                const double ia = detail::overlapPiecesAreaM2(
                    graph.domains[static_cast<std::size_t>(i)].polygon,
                    graph.domains[static_cast<std::size_t>(j)].polygon, radius_m);
                if (ia > tol) {
                    rep.overlap_pairs.emplace_back(i, j, ia);
                    rep.errors.push_back("overlap:" + std::to_string(i) + "-" +
                                         std::to_string(j));
                }
            }
        }
    }
    rep.coverage_checked = true;
    rep.overlaps_checked = overlaps_checked;
    rep.coverage_ok = rep.overlap_pairs.empty();
    rep.ok = rep.errors.empty();
    return rep;
}

inline CoverageReport validateTopology(const DomainGraph& graph, bool check_overlaps = false,
                                       bool small_mesh = false,
                                       const CoveragePolicy& policy = CoveragePolicy(),
                                       double radius_m = EARTH_RADIUS_M) {
    return validateCoverage(graph, check_overlaps, small_mesh, policy, radius_m);
}

// snake_case aliases (Python module names).
inline DomainGraph& remove_duplicate_edges(DomainGraph& graph) {
    return removeDuplicateEdges(graph);
}
inline DomainGraph& clean_edges(DomainGraph& graph) { return cleanEdges(graph); }
inline CoverageReport validate_coverage(const DomainGraph& graph, bool check_overlaps = false,
                                        bool small_mesh = false,
                                        const CoveragePolicy& policy = CoveragePolicy(),
                                        double radius_m = EARTH_RADIUS_M) {
    return validateCoverage(graph, check_overlaps, small_mesh, policy, radius_m);
}
inline CoverageReport validate_topology(const DomainGraph& graph, bool check_overlaps = false,
                                        bool small_mesh = false,
                                        const CoveragePolicy& policy = CoveragePolicy(),
                                        double radius_m = EARTH_RADIUS_M) {
    return validateTopology(graph, check_overlaps, small_mesh, policy, radius_m);
}

} // namespace riftfall::sgm::vector_regions
