#pragma once

// vector_regions/transport.hpp
// PORT of planetgen/vector_regions/transport.py (VEC-V3b-1 transport bridge).
// Header-only, std-only, namespace riftfall::sgm::vector_regions.
//
// The geometry + conservative flux/divergence adapter layer over a
// DomainGraph. Reuses the read-only C++ climate solver
// (climate/solver.hpp: GraphOperators, meshGraph, divergence, edgeDifference,
// edgeGradient, gradient, weightedLaplacian, poissonSolve, projectFlux,
// velocityToFlux, fluxToVelocity, projectVelocity) through
// toCellGraph(graph) (vector_regions/domain_graph.hpp).
//
// Boundary enrichment (enrichBoundaryEdges):
//   - normal_azimuth_deg_a_to_b: kept if present, else computed with
//     normalAzimuthDegAToB (mesh_adapter.hpp);
//   - shared_length_m: recomputed via sharedBoundaryLengthM(polygon pieces,
//     radius) when recompute_shared or the stored value is non-finite/<= 0,
//     and only replaced when the candidate is finite and > 0 (Python rule);
//   - length_m: kept if finite > 0, else haversine(centroids, radius), else
//     max(shared, 1.0).
//
// [G] simplifications vs Python:
//   - enrichBoundaryEdges returns a new DomainGraph by value (Python default
//     inplace=False); the C++ API has no inplace mode / duck-typed graphs;
//     inputs are always DomainGraph.
//   - the Python GraphOperators cache is omitted (operators are rebuilt per
//     call, pure value semantics; see climate/solver.hpp).
//   - Python ValueError -> std::invalid_argument.
//   - sharedBoundaryLengthM without spherely matches the Python spherely
//     result up to the tolerance documented in spherical_ops.hpp.
//   - normalAzimuths emits quiet NaN for absent/non-finite normals like
//     Python (float("nan"), no exception).
//   - velocity fields are climate::Vec3Field (vector<array<double,3>>).

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/mesh_adapter.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

// ---------------------------------------------------------------------------
// Boundary geometry enrichment (shared length + normal azimuth).
// ---------------------------------------------------------------------------

// Shared boundary length (m) between two domains via polygon pieces.
// Python: except Exception -> 0.0.
inline double computeSharedBoundaryLength(const Domain& domain_a, const Domain& domain_b,
                                          double radius_m) {
    try {
        return sharedBoundaryLengthM(domain_a.polygon, domain_b.polygon, radius_m);
    } catch (...) {
        return 0.0;
    }
}

// Reuse mesh_adapter azimuth helper (degrees from north, east-positive).
inline double computeNormalAzimuthDeg(double lon_a, double lat_a, double lon_b,
                                      double lat_b) noexcept {
    return normalAzimuthDegAToB(lon_a, lat_a, lon_b, lat_b);
}

// Python transport._haversine (degrees in, metres out).
inline double transportHaversine(double lon1, double lat1, double lon2, double lat2,
                                 double radius) noexcept {
    return climate::haversineM(lon1, lat1, lon2, lat2, radius);
}

// Fill normal_azimuth_deg_a_to_b (and optionally shared length).
// Returns a new DomainGraph; the input is not mutated (Python inplace=False).
inline DomainGraph enrichBoundaryEdges(const DomainGraph& graph,
                                       bool recompute_shared = false) {
    DomainGraph g = graph;
    std::vector<BoundaryEdge> new_edges;
    new_edges.reserve(g.edges.size());
    for (const BoundaryEdge& ed : g.edges) {
        if (ed.a < 0 || ed.b < 0 || static_cast<std::size_t>(ed.a) >= g.domains.size() ||
            static_cast<std::size_t>(ed.b) >= g.domains.size()) {
            throw std::invalid_argument("enrich_boundary_edges: edge index out of range");
        }
        const Domain& a = g.domains[static_cast<std::size_t>(ed.a)];
        const Domain& b = g.domains[static_cast<std::size_t>(ed.b)];
        std::optional<double> normal = ed.normal_azimuth_deg_a_to_b;
        if (!normal.has_value()) {
            normal = computeNormalAzimuthDeg(a.centroid_lon, a.centroid_lat,
                                             b.centroid_lon, b.centroid_lat);
        }
        double shared = ed.shared_length_m;
        if (recompute_shared || !(std::isfinite(shared) && shared > 0.0)) {
            const double cand = computeSharedBoundaryLength(a, b, g.radius_m);
            if (std::isfinite(cand) && cand > 0.0) shared = cand;
        }
        double length = ed.length_m;
        if (!(std::isfinite(length) && length > 0.0)) {
            length = transportHaversine(a.centroid_lon, a.centroid_lat,
                                        b.centroid_lon, b.centroid_lat, g.radius_m);
            if (!(std::isfinite(length) && length > 0.0)) {
                length = shared > 1.0 ? shared : 1.0;
            }
        }
        BoundaryEdge out;
        out.a = ed.a;
        out.b = ed.b;
        out.length_m = length;
        out.shared_length_m = shared;
        out.normal_azimuth_deg_a_to_b = normal;
        out.kind = ed.kind;
        new_edges.push_back(std::move(out));
    }
    g.edges = std::move(new_edges);
    return g;
}

// Alias (Python: enrich_shared_lengths = lambda g, **kw: enrich(..., recompute_shared=True)).
inline DomainGraph enrichSharedLengths(const DomainGraph& graph) {
    return enrichBoundaryEdges(graph, true);
}

// ---------------------------------------------------------------------------
// Graph operators (reuse climate.solver GraphOperators).
// ---------------------------------------------------------------------------
inline climate::GraphOperators toGraphOperators(const DomainGraph& graph) {
    return climate::meshGraph(toCellGraph(graph));
}

namespace transport_detail {

inline climate::GraphOperators ops(const DomainGraph& graph) {
    return toGraphOperators(graph);
}

inline constexpr double kAllcloseRtol = 1e-5;
inline constexpr double kAllcloseAtol = 1e-8;

inline bool allcloseVec(const std::vector<double>& a, const std::vector<double>& b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) {
            if (!(a[i] == b[i])) return false; // NaN != NaN -> false like numpy
            continue;
        }
        if (std::fabs(a[i] - b[i]) > kAllcloseAtol + kAllcloseRtol * std::fabs(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace transport_detail

// ---------------------------------------------------------------------------
// Reused finite-volume operators (climate.solver signatures).
// ---------------------------------------------------------------------------
#ifndef RFT_VECTOR_DIVERGENCE_DEFINED
#define RFT_VECTOR_DIVERGENCE_DEFINED
inline std::vector<double> divergence(const DomainGraph& graph,
                                      const std::vector<double>& flux) {
    return climate::divergence(transport_detail::ops(graph), flux);
}
#endif

inline std::vector<double> edgeDifference(const DomainGraph& graph,
                                          const std::vector<double>& phi) {
    return climate::edgeDifference(transport_detail::ops(graph), phi);
}

inline std::vector<double> edgeGradient(const DomainGraph& graph,
                                        const std::vector<double>& phi) {
    return climate::edgeGradient(transport_detail::ops(graph), phi);
}

inline std::vector<double> gradient(const DomainGraph& graph,
                                    const std::vector<double>& phi) {
    return climate::gradient(transport_detail::ops(graph), phi);
}

inline std::vector<double> weightedLaplacian(const DomainGraph& graph,
                                             const std::vector<double>& phi) {
    return climate::weightedLaplacian(transport_detail::ops(graph), phi);
}

inline std::vector<double> laplacian(const DomainGraph& graph,
                                     const std::vector<double>& phi) {
    return weightedLaplacian(graph, phi);
}

inline climate::PoissonResult poissonSolve(
    const DomainGraph& graph, const std::vector<double>& rhs,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner,
    const std::vector<double>* x0 = nullptr) {
    return climate::poissonSolve(transport_detail::ops(graph), rhs, tol, max_iter,
                                 preconditioner, x0);
}

inline climate::ProjectFluxResult projectFlux(
    const DomainGraph& graph, const std::vector<double>& flux,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner) {
    return climate::projectFlux(transport_detail::ops(graph), flux, tol, max_iter,
                                preconditioner);
}

inline std::vector<double> velocityToFlux(const DomainGraph& graph,
                                          const climate::Vec3Field& velocity) {
    return climate::velocityToFlux(toCellGraph(graph), velocity);
}

inline climate::Vec3Field fluxToVelocity(const DomainGraph& graph,
                                         const std::vector<double>& flux) {
    return climate::fluxToVelocity(toCellGraph(graph), flux);
}

inline climate::ProjectVelocityResult projectVelocity(
    const DomainGraph& graph, const climate::Vec3Field& velocity,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner) {
    return climate::projectVelocity(toCellGraph(graph), velocity, tol, max_iter,
                                    preconditioner);
}

// ---------------------------------------------------------------------------
// Minimal local operators / diagnostics.
// ---------------------------------------------------------------------------

// k_e = shared_length_m / length_m for each edge (Python transport.conductance).
#ifndef RFT_VECTOR_CONDUCTANCE_DEFINED
#define RFT_VECTOR_CONDUCTANCE_DEFINED
inline std::vector<double> conductance(const DomainGraph& graph) {
    std::vector<double> out;
    const std::size_t ne = graph.edges.size();
    out.resize(ne);
    for (std::size_t i = 0; i < ne; ++i) {
        out[i] = graph.edges[i].shared_length_m / graph.edges[i].length_m;
    }
    return out;
}
#endif

inline std::vector<double> edgeLengths(const DomainGraph& graph) {
    std::vector<double> out(graph.edges.size());
    for (std::size_t i = 0; i < graph.edges.size(); ++i) out[i] = graph.edges[i].length_m;
    return out;
}

inline std::vector<double> sharedLengths(const DomainGraph& graph) {
    std::vector<double> out(graph.edges.size());
    for (std::size_t i = 0; i < graph.edges.size(); ++i) {
        out[i] = graph.edges[i].shared_length_m;
    }
    return out;
}

// Python: float(v) if v is not None and isfinite(v) else NaN.
inline std::vector<double> normalAzimuths(const DomainGraph& graph) {
    std::vector<double> out(graph.edges.size());
    for (std::size_t i = 0; i < graph.edges.size(); ++i) {
        const std::optional<double>& v = graph.edges[i].normal_azimuth_deg_a_to_b;
        out[i] = (v.has_value() && std::isfinite(*v))
                     ? *v
                     : std::numeric_limits<double>::quiet_NaN();
    }
    return out;
}

inline std::vector<int> edgeA(const DomainGraph& graph) {
    std::vector<int> out(graph.edges.size());
    for (std::size_t i = 0; i < graph.edges.size(); ++i) out[i] = graph.edges[i].a;
    return out;
}

inline std::vector<int> edgeB(const DomainGraph& graph) {
    std::vector<int> out(graph.edges.size());
    for (std::size_t i = 0; i < graph.edges.size(); ++i) out[i] = graph.edges[i].b;
    return out;
}

inline std::vector<double> areas(const DomainGraph& graph) {
    std::vector<double> out(graph.domains.size());
    for (std::size_t i = 0; i < graph.domains.size(); ++i) out[i] = graph.domains[i].area_m2;
    return out;
}

inline std::vector<double> zeroFlux(const DomainGraph& graph) {
    return std::vector<double>(graph.edges.size(), 0.0);
}

inline std::vector<double> onesFlux(const DomainGraph& graph) {
    return std::vector<double>(graph.edges.size(), 1.0);
}

// sum_i area_i * div_i (should be ~0 for any flux on a closed graph).
#ifndef RFT_VECTOR_FLUX_RESIDUAL_SUM_DEFINED
#define RFT_VECTOR_FLUX_RESIDUAL_SUM_DEFINED
inline double fluxResidualSum(const DomainGraph& graph, const std::vector<double>& flux) {
    const std::vector<double> div = divergence(graph, flux);
    const std::vector<double> a = areas(graph);
    double sum = 0.0;
    const std::size_t n = a.size();
    for (std::size_t i = 0; i < n; ++i) sum += a[i] * div[i];
    return sum;
}
#endif

// Linear antisymmetry: negating flux negates divergence (numpy.allclose).
#ifndef RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
#define RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
inline bool antisymmetryCheck(const DomainGraph& graph, const std::vector<double>& flux) {
    const std::vector<double> d1 = divergence(graph, flux);
    std::vector<double> neg(flux.size());
    for (std::size_t i = 0; i < flux.size(); ++i) neg[i] = -flux[i];
    const std::vector<double> d2 = divergence(graph, neg);
    std::vector<double> nd2(d2.size());
    for (std::size_t i = 0; i < d2.size(); ++i) nd2[i] = -d2[i];
    return transport_detail::allcloseVec(d1, nd2);
}
#endif

// Exact port of transport.is_finite_graph.
inline bool isFiniteGraph(const DomainGraph& graph) {
    if (!(std::isfinite(graph.radius_m) && graph.radius_m > 0.0)) return false;
    for (const Domain& d : graph.domains) {
        if (!(std::isfinite(d.centroid_lon) && std::isfinite(d.centroid_lat) &&
              std::isfinite(d.area_m2) && d.area_m2 > 0.0)) {
            return false;
        }
        if (d.representative_xyz.has_value()) {
            const climate::Vec3& xyz = *d.representative_xyz;
            if (!(std::isfinite(xyz.x) && std::isfinite(xyz.y) && std::isfinite(xyz.z))) {
                return false;
            }
        }
    }
    for (const BoundaryEdge& e : graph.edges) {
        if (!(std::isfinite(e.length_m) && e.length_m > 0.0 &&
              std::isfinite(e.shared_length_m) && e.shared_length_m > 0.0)) {
            return false;
        }
        if (e.normal_azimuth_deg_a_to_b.has_value() &&
            !std::isfinite(*e.normal_azimuth_deg_a_to_b)) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// snake_case aliases (Python module names).
// ---------------------------------------------------------------------------
inline DomainGraph enrich_boundary_edges(const DomainGraph& graph,
                                         bool recompute_shared = false) {
    return enrichBoundaryEdges(graph, recompute_shared);
}
inline DomainGraph enrich_shared_lengths(const DomainGraph& graph) {
    return enrichSharedLengths(graph);
}
inline climate::GraphOperators to_graph_operators(const DomainGraph& graph) {
    return toGraphOperators(graph);
}
inline std::vector<double> edge_difference(const DomainGraph& graph,
                                           const std::vector<double>& phi) {
    return edgeDifference(graph, phi);
}
inline std::vector<double> edge_gradient(const DomainGraph& graph,
                                         const std::vector<double>& phi) {
    return edgeGradient(graph, phi);
}
inline std::vector<double> weighted_laplacian(const DomainGraph& graph,
                                              const std::vector<double>& phi) {
    return weightedLaplacian(graph, phi);
}
inline climate::PoissonResult poisson_solve(
    const DomainGraph& graph, const std::vector<double>& rhs,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner,
    const std::vector<double>* x0 = nullptr) {
    return poissonSolve(graph, rhs, tol, max_iter, preconditioner, x0);
}
inline climate::ProjectFluxResult project_flux(
    const DomainGraph& graph, const std::vector<double>& flux,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner) {
    return projectFlux(graph, flux, tol, max_iter, preconditioner);
}
inline std::vector<double> velocity_to_flux(const DomainGraph& graph,
                                            const climate::Vec3Field& velocity) {
    return velocityToFlux(graph, velocity);
}
inline climate::Vec3Field flux_to_velocity(const DomainGraph& graph,
                                           const std::vector<double>& flux) {
    return fluxToVelocity(graph, flux);
}
inline climate::ProjectVelocityResult project_velocity(
    const DomainGraph& graph, const climate::Vec3Field& velocity,
    double tol = climate::kSolverDefaultTol,
    int max_iter = climate::kSolverDefaultMaxIter,
    const std::string& preconditioner = climate::kSolverDefaultPreconditioner) {
    return projectVelocity(graph, velocity, tol, max_iter, preconditioner);
}
inline std::vector<double> edge_lengths(const DomainGraph& graph) { return edgeLengths(graph); }
inline std::vector<double> shared_lengths(const DomainGraph& graph) { return sharedLengths(graph); }
inline std::vector<double> normal_azimuths(const DomainGraph& graph) { return normalAzimuths(graph); }
inline std::vector<int> edge_a(const DomainGraph& graph) { return edgeA(graph); }
inline std::vector<int> edge_b(const DomainGraph& graph) { return edgeB(graph); }
inline std::vector<double> zero_flux(const DomainGraph& graph) { return zeroFlux(graph); }
inline std::vector<double> ones_flux(const DomainGraph& graph) { return onesFlux(graph); }
inline double flux_residual_sum(const DomainGraph& graph, const std::vector<double>& flux) {
    return fluxResidualSum(graph, flux);
}
#ifndef RFT_VECTOR_ANTISYMMETRY_CHECK_SNAKE_DEFINED
#define RFT_VECTOR_ANTISYMMETRY_CHECK_SNAKE_DEFINED
inline bool antisymmetry_check(const DomainGraph& graph, const std::vector<double>& flux) {
    return antisymmetryCheck(graph, flux);
}
#endif
inline bool is_finite_graph(const DomainGraph& graph) { return isFiniteGraph(graph); }
inline double compute_shared_boundary_length(const Domain& a, const Domain& b, double radius_m) {
    return computeSharedBoundaryLength(a, b, radius_m);
}
inline double compute_normal_azimuth_deg(double lon_a, double lat_a, double lon_b, double lat_b) {
    return computeNormalAzimuthDeg(lon_a, lat_a, lon_b, lat_b);
}

} // namespace riftfall::sgm::vector_regions
