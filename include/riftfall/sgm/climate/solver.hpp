#pragma once

// W28c: PORT of tools/planet-gen/planetgen/climate/solver.py to C++20.
//
// Finite-volume operators and a Jacobi-preconditioned CG solver on the
// dual cell graph (CellGraph, see climate/common.hpp):
//
//   - edge e = (a, b) (a -> b sign convention), length_m L_e = centroid
//     distance, shared_length_m S_e = shared dual boundary length,
//     conductance k_e = S_e / L_e;
//   - B is the N x E incidence matrix: B[i, e] = +1 if i == b, -1 if i == a;
//   - divergence(F)_i = (1 / A_i) * (B F)_i;
//   - edgeDifference(phi)_e = phi_b - phi_a;
//   - edgeGradient(phi)_e = (phi_b - phi_a) / L_e;
//   - gradient(phi)_e = k_e * (phi_b - phi_a)         (flux form, K B^T phi);
//   - weightedLaplacian(phi)_i = (1 / A_i) * sum_{e~i} k_e (phi_i - phi_j);
//   - poissonSolve solves weightedLaplacian(phi) = rhs, i.e. S phi = A rhs
//     with S = B K B^T, via own PCG (Jacobi) or plain CG.  The constant
//     null mode is handled deterministically exactly as in Python: rhs is
//     shifted by its A-weighted mean (rhs_mean), the solution is calibrated
//     to A-weighted mean zero; constant rhs -> phi = 0 in 0 iterations.
//   - projectFlux: Helmholtz projection F' = F - gradient(phi) with
//     weightedLaplacian(phi) = divergence(F)  (div F' ~ 0);
//   - velocityToFlux / fluxToVelocity / projectVelocity: cell-centre
//     tangential 3D velocity <-> edge flux conversion on the unit sphere
//     from mesh centre lon/lat (CellGraph.center_lon_deg / center_lat_deg).
//
// Determinism: sums are accumulated in edge/cell index order (same order as
// numpy.bincount in the Python reference); no RNG, no unordered containers.
//
// [G] simplifications vs Python:
//   - Python accepts a Mesh or a cached GraphOperators; C++ exposes explicit
//     meshGraph(const CellGraph&) -> GraphOperators plus overloads taking
//     either CellGraph (builds operators on the fly) or GraphOperators.
//   - Python raises ValueError; C++ throws std::invalid_argument.
//   - Python's GraphOperators cache is omitted (pure value semantics).
//   - velocity fields are std::vector<std::array<double, 3>> (N entries).
//   - x0 is passed as an optional pointer (nullptr = zero initial guess).

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace riftfall::sgm::climate {

inline constexpr const char* kSolverDecision = "own-cg";
inline constexpr double kSolverDefaultTol = 1e-10;
inline constexpr int kSolverDefaultMaxIter = 2000;
inline constexpr const char* kSolverDefaultPreconditioner = "jacobi";
inline constexpr double kEdgeGeometryEpsSin = 1e-12;
inline constexpr double kSolverMinDiag = 0.0;

using Vec3Field = std::vector<std::array<double, 3>>;

struct GraphOperators {
    int n_cells = 0;
    int n_edges = 0;
    std::vector<int> edge_a;
    std::vector<int> edge_b;
    std::vector<double> area;
    std::vector<double> length_m;
    std::vector<double> shared_length_m;
    std::vector<double> conductance;
    std::vector<double> inv_area;
    std::vector<double> diag;
};

struct PoissonResult {
    std::vector<double> phi;
    int iterations = 0;
    bool converged = false;
    double rel_residual = 0.0;
    double rhs_mean = 0.0;
    double residual_norm = 0.0;
    double rhs_norm = 0.0;
    std::string method;
    double tol = kSolverDefaultTol;
    int max_iter = kSolverDefaultMaxIter;
};

struct ProjectFluxResult {
    std::vector<double> flux;
    std::vector<double> phi;
    int iterations = 0;
    bool converged = false;
    double rel_residual = 0.0;
    double rhs_mean = 0.0;
    std::string method;
    double tol = kSolverDefaultTol;
    int max_iter = kSolverDefaultMaxIter;
};

struct ProjectVelocityResult {
    Vec3Field velocity;
    std::vector<double> flux;
    std::vector<double> phi;
    int iterations = 0;
    bool converged = false;
    double rel_residual = 0.0;
    double rhs_mean = 0.0;
    std::string method;
    double tol = kSolverDefaultTol;
    int max_iter = kSolverDefaultMaxIter;
};

namespace solver_detail {

inline void requireFinite(double v, const char* message) {
    if (!std::isfinite(v)) throw std::invalid_argument(message);
}

inline double dotVec3(const std::array<double, 3>& a, const std::array<double, 3>& b) noexcept {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline double fieldDot(const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0.0;
    const std::size_t n = a.size();
    for (std::size_t i = 0; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

inline double fieldNorm(const std::vector<double>& a) {
    const double d = fieldDot(a, a);
    return std::sqrt(d > 0.0 ? d : 0.0);
}

inline void validateCellField(const GraphOperators& ops, const std::vector<double>& values,
                              const char* name) {
    if (static_cast<int>(values.size()) != ops.n_cells) {
        throw std::invalid_argument(std::string(name) + ": wrong shape, expected (n_cells,)");
    }
    for (double v : values) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
        }
    }
}

inline void validateEdgeField(const GraphOperators& ops, const std::vector<double>& values,
                              const char* name) {
    if (static_cast<int>(values.size()) != ops.n_edges) {
        throw std::invalid_argument(std::string(name) + ": wrong shape, expected (n_edges,)");
    }
    for (double v : values) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
        }
    }
}

// raw = B F: sum over edges with b == i minus sum over edges with a == i.
// Accumulation order mirrors two separate numpy.bincount calls.
inline std::vector<double> incidenceApply(const GraphOperators& ops,
                                          const std::vector<double>& edge_values) {
    std::vector<double> sum_b(static_cast<std::size_t>(ops.n_cells), 0.0);
    std::vector<double> sum_a(static_cast<std::size_t>(ops.n_cells), 0.0);
    if (ops.n_edges == 0) return sum_b;
    for (int e = 0; e < ops.n_edges; ++e) {
        const double w = edge_values[static_cast<std::size_t>(e)];
        sum_b[static_cast<std::size_t>(ops.edge_b[static_cast<std::size_t>(e)])] += w;
        sum_a[static_cast<std::size_t>(ops.edge_a[static_cast<std::size_t>(e)])] += w;
    }
    for (int i = 0; i < ops.n_cells; ++i) {
        sum_b[static_cast<std::size_t>(i)] -= sum_a[static_cast<std::size_t>(i)];
    }
    return sum_b;
}

// S x = B K B^T x  (symmetric Laplacian without the 1/A factor).
inline std::vector<double> applyS(const GraphOperators& ops, const std::vector<double>& x) {
    if (ops.n_edges == 0) {
        return std::vector<double>(static_cast<std::size_t>(ops.n_cells), 0.0);
    }
    std::vector<double> w(static_cast<std::size_t>(ops.n_edges), 0.0);
    for (int e = 0; e < ops.n_edges; ++e) {
        const std::size_t ei = static_cast<std::size_t>(e);
        const double diff = x[static_cast<std::size_t>(ops.edge_b[ei])] -
                            x[static_cast<std::size_t>(ops.edge_a[ei])];
        w[ei] = ops.conductance[ei] * diff;
    }
    return incidenceApply(ops, w);
}

inline double validateTol(double tol) {
    if (!std::isfinite(tol) || tol <= 0.0) {
        throw std::invalid_argument("tol must be > 0 and finite");
    }
    return tol;
}

inline int validateMaxIter(int max_iter) {
    if (max_iter < 0) throw std::invalid_argument("max_iter must be an integer >= 0");
    return max_iter;
}

inline bool validatePreconditioner(std::string_view preconditioner) {
    if (preconditioner == "jacobi") return true;
    if (preconditioner == "none") return false;
    throw std::invalid_argument("preconditioner must be 'jacobi' or 'none'");
}

inline std::array<std::array<double, 3>, 3> makeZero3x3() {
    return {{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}}};
}

} // namespace solver_detail

inline GraphOperators meshGraph(const CellGraph& graph) {
    const int n = graph.nCells();
    const int e = graph.nEdges();
    // centre arrays are only required by velocity conversions (validated
    // in buildEdgeGeometry); the pure operators depend on areas and edges.
    if (n <= 0) throw std::invalid_argument("mesh_graph: empty mesh (N = 0)");
    if (static_cast<int>(graph.edge_b.size()) != e ||
        static_cast<int>(graph.edge_length_m.size()) != e ||
        static_cast<int>(graph.edge_shared_m.size()) != e) {
        throw std::invalid_argument("mesh_graph: edge arrays have inconsistent lengths");
    }

    GraphOperators ops;
    ops.n_cells = n;
    ops.n_edges = e;
    ops.area.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double a = graph.area_m2[static_cast<std::size_t>(i)];
        if (!std::isfinite(a)) throw std::invalid_argument("mesh_graph: area contains NaN/inf");
        if (a <= 0.0) throw std::invalid_argument("mesh_graph: cell area <= 0");
        ops.area[static_cast<std::size_t>(i)] = a;
    }

    ops.edge_a.resize(static_cast<std::size_t>(e));
    ops.edge_b.resize(static_cast<std::size_t>(e));
    for (int k = 0; k < e; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const int a = graph.edge_a[ki];
        const int b = graph.edge_b[ki];
        if (a < 0 || b < 0 || a >= n || b >= n) {
            throw std::invalid_argument("mesh_graph: edge index out of [0, N)");
        }
        if (a == b) throw std::invalid_argument("mesh_graph: loop (a == b) in edges");
        if (!std::isfinite(graph.edge_length_m[ki]) ||
            !std::isfinite(graph.edge_shared_m[ki])) {
            throw std::invalid_argument("mesh_graph: edge length contains NaN/inf");
        }
        if (graph.edge_length_m[ki] <= 0.0 || graph.edge_shared_m[ki] <= 0.0) {
            throw std::invalid_argument("mesh_graph: length_m and shared_length_m must be > 0");
        }
        ops.edge_a[ki] = a;
        ops.edge_b[ki] = b;
    }

    ops.length_m = graph.edge_length_m;
    ops.shared_length_m = graph.edge_shared_m;
    ops.conductance.resize(static_cast<std::size_t>(e));
    for (int k = 0; k < e; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        ops.conductance[ki] = ops.shared_length_m[ki] / ops.length_m[ki];
    }
    ops.inv_area.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        ops.inv_area[static_cast<std::size_t>(i)] =
            1.0 / ops.area[static_cast<std::size_t>(i)];
    }
    ops.diag.assign(static_cast<std::size_t>(n), 0.0);
    if (e > 0) {
        std::vector<double> sum_a(static_cast<std::size_t>(n), 0.0);
        std::vector<double> sum_b(static_cast<std::size_t>(n), 0.0);
        for (int k = 0; k < e; ++k) {
            const std::size_t ki = static_cast<std::size_t>(k);
            sum_a[static_cast<std::size_t>(ops.edge_a[ki])] += ops.conductance[ki];
            sum_b[static_cast<std::size_t>(ops.edge_b[ki])] += ops.conductance[ki];
        }
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            ops.diag[ii] = sum_a[ii] + sum_b[ii];
        }
    }
    return ops;
}

// ── finite-volume operators ─────────────────────────────────────────────────

inline std::vector<double> divergence(const GraphOperators& ops,
                                      const std::vector<double>& flux) {
    solver_detail::validateEdgeField(ops, flux, "flux");
    std::vector<double> out = solver_detail::incidenceApply(ops, flux);
    for (int i = 0; i < ops.n_cells; ++i) {
        out[static_cast<std::size_t>(i)] *= ops.inv_area[static_cast<std::size_t>(i)];
    }
    return out;
}

inline std::vector<double> edgeDifference(const GraphOperators& ops,
                                          const std::vector<double>& phi) {
    solver_detail::validateCellField(ops, phi, "phi");
    std::vector<double> out(static_cast<std::size_t>(ops.n_edges), 0.0);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        out[ki] = phi[static_cast<std::size_t>(ops.edge_b[ki])] -
                  phi[static_cast<std::size_t>(ops.edge_a[ki])];
    }
    return out;
}

inline std::vector<double> edgeGradient(const GraphOperators& ops,
                                        const std::vector<double>& phi) {
    std::vector<double> diff = edgeDifference(ops, phi);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        diff[ki] /= ops.length_m[ki];
    }
    return diff;
}

inline std::vector<double> gradient(const GraphOperators& ops,
                                    const std::vector<double>& phi) {
    std::vector<double> diff = edgeDifference(ops, phi);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        diff[ki] *= ops.conductance[ki];
    }
    return diff;
}

inline std::vector<double> weightedLaplacian(const GraphOperators& ops,
                                             const std::vector<double>& phi) {
    solver_detail::validateCellField(ops, phi, "phi");
    std::vector<double> out(static_cast<std::size_t>(ops.n_cells), 0.0);
    if (ops.n_edges == 0) return out;
    std::vector<double> w(static_cast<std::size_t>(ops.n_edges), 0.0);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const double diff = phi[static_cast<std::size_t>(ops.edge_b[ki])] -
                            phi[static_cast<std::size_t>(ops.edge_a[ki])];
        w[ki] = ops.conductance[ki] * diff;
    }
    out = solver_detail::incidenceApply(ops, w);
    for (int i = 0; i < ops.n_cells; ++i) {
        out[static_cast<std::size_t>(i)] *= ops.inv_area[static_cast<std::size_t>(i)];
    }
    return out;
}

inline std::vector<double> laplacian(const GraphOperators& ops,
                                     const std::vector<double>& phi) {
    return weightedLaplacian(ops, phi);
}

// CellGraph convenience overloads (rebuild GraphOperators per call).
inline std::vector<double> divergence(const CellGraph& graph,
                                      const std::vector<double>& flux) {
    return divergence(meshGraph(graph), flux);
}
inline std::vector<double> edgeDifference(const CellGraph& graph,
                                          const std::vector<double>& phi) {
    return edgeDifference(meshGraph(graph), phi);
}
inline std::vector<double> edgeGradient(const CellGraph& graph,
                                        const std::vector<double>& phi) {
    return edgeGradient(meshGraph(graph), phi);
}
inline std::vector<double> gradient(const CellGraph& graph,
                                    const std::vector<double>& phi) {
    return gradient(meshGraph(graph), phi);
}
inline std::vector<double> weightedLaplacian(const CellGraph& graph,
                                             const std::vector<double>& phi) {
    return weightedLaplacian(meshGraph(graph), phi);
}
inline std::vector<double> laplacian(const CellGraph& graph,
                                     const std::vector<double>& phi) {
    return weightedLaplacian(graph, phi);
}

// ── Poisson solver (own PCG on the edge list) ───────────────────────────────

inline PoissonResult poissonSolve(const GraphOperators& ops,
                                  const std::vector<double>& rhs,
                                  double tol = kSolverDefaultTol,
                                  int max_iter = kSolverDefaultMaxIter,
                                  const std::string& preconditioner = kSolverDefaultPreconditioner,
                                  const std::vector<double>* x0 = nullptr) {
    solver_detail::validateCellField(ops, rhs, "rhs");
    const double tol_f = solver_detail::validateTol(tol);
    const int max_iter_i = solver_detail::validateMaxIter(max_iter);
    const bool use_jacobi = solver_detail::validatePreconditioner(preconditioner);
    const int n = ops.n_cells;

    std::vector<double> x(static_cast<std::size_t>(n), 0.0);
    if (x0 != nullptr) {
        solver_detail::validateCellField(ops, *x0, "x0");
        x = *x0;
    }

    double area_sum = 0.0;
    for (int i = 0; i < n; ++i) area_sum += ops.area[static_cast<std::size_t>(i)];
    double weighted_rhs = 0.0;
    for (int i = 0; i < n; ++i) {
        weighted_rhs += ops.area[static_cast<std::size_t>(i)] * rhs[static_cast<std::size_t>(i)];
    }
    const double rhs_mean = weighted_rhs / area_sum;

    std::vector<double> rhs_eff(static_cast<std::size_t>(n), 0.0);
    double max_abs_rhs = 0.0;
    double max_abs_eff = 0.0;
    for (int i = 0; i < n; ++i) {
        const double r = rhs[static_cast<std::size_t>(i)];
        const double ar = std::fabs(r);
        if (ar > max_abs_rhs) max_abs_rhs = ar;
        rhs_eff[static_cast<std::size_t>(i)] = r - rhs_mean;
        const double ae = std::fabs(rhs_eff[static_cast<std::size_t>(i)]);
        if (ae > max_abs_eff) max_abs_eff = ae;
    }
    const double abs_mean = std::fabs(rhs_mean);
    double scale_rhs = std::max(max_abs_rhs, abs_mean);
    scale_rhs = std::max(scale_rhs, 1e-300);
    if (max_abs_eff <= 64.0 * std::numeric_limits<double>::epsilon() * scale_rhs) {
        std::fill(rhs_eff.begin(), rhs_eff.end(), 0.0);
    }

    std::vector<double> f(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        f[static_cast<std::size_t>(i)] =
            ops.area[static_cast<std::size_t>(i)] * rhs_eff[static_cast<std::size_t>(i)];
    }
    const double bnorm = solver_detail::fieldNorm(f);
    const std::string method = use_jacobi ? "cg-jacobi" : "cg";

    PoissonResult out;
    out.method = method;
    out.tol = tol_f;
    out.max_iter = max_iter_i;
    out.rhs_mean = rhs_mean;

    if (bnorm == 0.0) {
        out.phi.assign(static_cast<std::size_t>(n), 0.0);
        out.iterations = 0;
        out.rel_residual = 0.0;
        out.converged = true;
        out.residual_norm = 0.0;
        out.rhs_norm = 0.0;
        return out;
    }

    std::vector<double> inv_diag;
    if (use_jacobi) {
        inv_diag.assign(static_cast<std::size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) {
            const double d = ops.diag[static_cast<std::size_t>(i)];
            inv_diag[static_cast<std::size_t>(i)] = d > kSolverMinDiag ? 1.0 / d : 0.0;
        }
    }
    auto apply_precond = [&](const std::vector<double>& v) {
        if (!use_jacobi) return v;
        std::vector<double> z(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) z[i] = v[i] * inv_diag[i];
        return z;
    };

    std::vector<double> s_x = solver_detail::applyS(ops, x);
    std::vector<double> r(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        r[static_cast<std::size_t>(i)] = f[static_cast<std::size_t>(i)] - s_x[static_cast<std::size_t>(i)];
    }
    const double rnorm0 = solver_detail::fieldNorm(r);
    int it = 0;
    bool converged_early = false;
    if (rnorm0 <= tol_f * bnorm) {
        converged_early = true;
    } else {
        std::vector<double> z = apply_precond(r);
        std::vector<double> p = z;
        double rz = solver_detail::fieldDot(r, z);
        while (it < max_iter_i) {
            std::vector<double> ap = solver_detail::applyS(ops, p);
            const double pap = solver_detail::fieldDot(p, ap);
            if (pap <= 0.0) break;
            const double alpha = rz / pap;
            for (int i = 0; i < n; ++i) {
                const std::size_t ii = static_cast<std::size_t>(i);
                x[ii] += alpha * p[ii];
                r[ii] -= alpha * ap[ii];
            }
            ++it;
            if (solver_detail::fieldNorm(r) <= tol_f * bnorm) break;
            z = apply_precond(r);
            const double rz_new = solver_detail::fieldDot(r, z);
            if (rz == 0.0) break;
            const double beta = rz_new / rz;
            for (std::size_t i = 0; i < p.size(); ++i) p[i] = z[i] + beta * p[i];
            rz = rz_new;
        }
    }

    double area_x = 0.0;
    for (int i = 0; i < n; ++i) {
        area_x += ops.area[static_cast<std::size_t>(i)] * x[static_cast<std::size_t>(i)];
    }
    const double shift = area_x / area_sum;
    out.phi.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out.phi[static_cast<std::size_t>(i)] = x[static_cast<std::size_t>(i)] - shift;
    }
    std::vector<double> s_phi = solver_detail::applyS(ops, out.phi);
    std::vector<double> residual(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        residual[static_cast<std::size_t>(i)] =
            f[static_cast<std::size_t>(i)] - s_phi[static_cast<std::size_t>(i)];
    }
    out.residual_norm = solver_detail::fieldNorm(residual);
    out.rel_residual = bnorm > 0.0 ? out.residual_norm / bnorm : 0.0;
    out.iterations = it;
    out.converged = converged_early || out.rel_residual <= tol_f;
    out.rhs_norm = bnorm;
    return out;
}

inline PoissonResult poissonSolve(const CellGraph& graph,
                                  const std::vector<double>& rhs,
                                  double tol = kSolverDefaultTol,
                                  int max_iter = kSolverDefaultMaxIter,
                                  const std::string& preconditioner = kSolverDefaultPreconditioner,
                                  const std::vector<double>* x0 = nullptr) {
    return poissonSolve(meshGraph(graph), rhs, tol, max_iter, preconditioner, x0);
}

// ── divergence-free projection ──────────────────────────────────────────────

inline ProjectFluxResult projectFlux(const GraphOperators& ops,
                                     const std::vector<double>& flux,
                                     double tol = kSolverDefaultTol,
                                     int max_iter = kSolverDefaultMaxIter,
                                     const std::string& preconditioner = kSolverDefaultPreconditioner) {
    solver_detail::validateEdgeField(ops, flux, "flux");
    const std::vector<double> div_before = divergence(ops, flux);
    const PoissonResult res = poissonSolve(ops, div_before, tol, max_iter, preconditioner);
    const std::vector<double> grad = gradient(ops, res.phi);
    ProjectFluxResult out;
    out.flux.resize(static_cast<std::size_t>(ops.n_edges));
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        out.flux[ki] = flux[ki] - grad[ki];
    }
    out.phi = res.phi;
    out.iterations = res.iterations;
    out.rel_residual = res.rel_residual;
    out.converged = res.converged;
    out.rhs_mean = res.rhs_mean;
    out.method = res.method;
    out.tol = res.tol;
    out.max_iter = res.max_iter;
    return out;
}

inline ProjectFluxResult projectFlux(const CellGraph& graph,
                                     const std::vector<double>& flux,
                                     double tol = kSolverDefaultTol,
                                     int max_iter = kSolverDefaultMaxIter,
                                     const std::string& preconditioner = kSolverDefaultPreconditioner) {
    return projectFlux(meshGraph(graph), flux, tol, max_iter, preconditioner);
}

// ── velocity on cell centres (3D tangent vectors) ──────────────────────────

namespace solver_detail {

struct EdgeGeometry {
    Vec3Field x;
    Vec3Field xa;
    Vec3Field xb;
    std::vector<double> c;
    std::vector<double> s;
    Vec3Field t_ab;
    Vec3Field t_ba;
};

inline Vec3Field meshCentersXyz(const CellGraph& graph, int n) {
    if (static_cast<int>(graph.center_lon_deg.size()) != n ||
        static_cast<int>(graph.center_lat_deg.size()) != n) {
        throw std::invalid_argument("centers_xyz: center lon/lat arrays must have length n_cells");
    }
    Vec3Field out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double lon = graph.center_lon_deg[ii];
        const double lat = graph.center_lat_deg[ii];
        if (!std::isfinite(lon) || !std::isfinite(lat)) {
            throw std::invalid_argument("centers_xyz: contains NaN/inf");
        }
        const Vec3 v = lonLatToXyz(lon, lat);
        const double norm = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (norm <= 0.0) throw std::invalid_argument("centers_xyz: zero centre vector");
        out[ii] = {v.x / norm, v.y / norm, v.z / norm};
    }
    return out;
}

inline EdgeGeometry buildEdgeGeometry(const CellGraph& graph, const GraphOperators& ops) {
    EdgeGeometry g;
    g.x = meshCentersXyz(graph, ops.n_cells);
    const int e = ops.n_edges;
    g.xa.resize(static_cast<std::size_t>(e));
    g.xb.resize(static_cast<std::size_t>(e));
    g.c.resize(static_cast<std::size_t>(e));
    g.s.resize(static_cast<std::size_t>(e));
    g.t_ab.resize(static_cast<std::size_t>(e));
    g.t_ba.resize(static_cast<std::size_t>(e));
    if (e == 0) return g;
    for (int k = 0; k < e; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const std::array<double, 3>& xa = g.x[static_cast<std::size_t>(ops.edge_a[ki])];
        const std::array<double, 3>& xb = g.x[static_cast<std::size_t>(ops.edge_b[ki])];
        g.xa[ki] = xa;
        g.xb[ki] = xb;
        const double c = xa[0] * xb[0] + xa[1] * xb[1] + xa[2] * xb[2];
        g.c[ki] = c;
        const double s2 = 1.0 - c * c;
        const double s = std::sqrt(s2 > 0.0 ? s2 : 0.0);
        if (s < kEdgeGeometryEpsSin) {
            throw std::invalid_argument("_edge_geometry: degenerate edge");
        }
        g.s[ki] = s;
        g.t_ab[ki] = {(xb[0] - c * xa[0]) / s, (xb[1] - c * xa[1]) / s,
                      (xb[2] - c * xa[2]) / s};
        g.t_ba[ki] = {(xa[0] - c * xb[0]) / s, (xa[1] - c * xb[1]) / s,
                      (xa[2] - c * xb[2]) / s};
    }
    return g;
}

inline void validateVelocity(const GraphOperators& ops, const Vec3Field& velocity,
                             const char* name) {
    if (static_cast<int>(velocity.size()) != ops.n_cells) {
        throw std::invalid_argument(std::string(name) + ": wrong shape, expected (n_cells, 3)");
    }
    for (const auto& v : velocity) {
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) {
            throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
        }
    }
}

inline std::vector<double> velocityToFluxWithOps(const CellGraph& graph,
                                                 const GraphOperators& ops,
                                                 const Vec3Field& velocity) {
    validateVelocity(ops, velocity, "velocity");
    std::vector<double> out(static_cast<std::size_t>(ops.n_edges), 0.0);
    if (ops.n_edges == 0) return out;
    const EdgeGeometry g = buildEdgeGeometry(graph, ops);
    std::vector<std::array<double, 3>> vt(static_cast<std::size_t>(ops.n_cells));
    for (int i = 0; i < ops.n_cells; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double radial = dotVec3(velocity[ii], g.x[ii]);
        vt[ii] = {velocity[ii][0] - radial * g.x[ii][0],
                  velocity[ii][1] - radial * g.x[ii][1],
                  velocity[ii][2] - radial * g.x[ii][2]};
    }
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const std::size_t ia = static_cast<std::size_t>(ops.edge_a[ki]);
        const std::size_t ib = static_cast<std::size_t>(ops.edge_b[ki]);
        const double va = dotVec3(vt[ia], g.t_ab[ki]);
        const double vb = dotVec3(vt[ib], g.t_ba[ki]);
        const double v_n = 0.5 * (va - vb);
        out[ki] = ops.shared_length_m[ki] * v_n;
    }
    return out;
}

inline std::array<double, 3> solve3x3(std::array<std::array<double, 3>, 3> m,
                                      std::array<double, 3> b) {
    // Gaussian elimination with partial pivoting (matches numpy.linalg.solve
    // closely enough; throws on a singular local system).
    for (int col = 0; col < 3; ++col) {
        int pivot_row = col;
        double best = std::fabs(m[static_cast<std::size_t>(col)][static_cast<std::size_t>(col)]);
        for (int r = col + 1; r < 3; ++r) {
            const double v = std::fabs(m[static_cast<std::size_t>(r)][static_cast<std::size_t>(col)]);
            if (v > best) {
                best = v;
                pivot_row = r;
            }
        }
        if (best == 0.0) {
            throw std::invalid_argument(
                "flux_to_velocity: degenerate local system (valence < 2 or collinear edges)");
        }
        if (pivot_row != col) {
            std::swap(m[static_cast<std::size_t>(col)], m[static_cast<std::size_t>(pivot_row)]);
            std::swap(b[static_cast<std::size_t>(col)], b[static_cast<std::size_t>(pivot_row)]);
        }
        const double diag = m[static_cast<std::size_t>(col)][static_cast<std::size_t>(col)];
        for (int r = col + 1; r < 3; ++r) {
            const double factor = m[static_cast<std::size_t>(r)][static_cast<std::size_t>(col)] / diag;
            if (factor == 0.0) continue;
            for (int c = col; c < 3; ++c) {
                m[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] -=
                    factor * m[static_cast<std::size_t>(col)][static_cast<std::size_t>(c)];
            }
            b[static_cast<std::size_t>(r)] -= factor * b[static_cast<std::size_t>(col)];
        }
    }
    std::array<double, 3> x = {0.0, 0.0, 0.0};
    for (int r = 2; r >= 0; --r) {
        double sum = b[static_cast<std::size_t>(r)];
        for (int c = r + 1; c < 3; ++c) {
            sum -= m[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] *
                   x[static_cast<std::size_t>(c)];
        }
        x[static_cast<std::size_t>(r)] = sum / m[static_cast<std::size_t>(r)][static_cast<std::size_t>(r)];
    }
    return x;
}

inline Vec3Field fluxToVelocityWithOps(const CellGraph& graph, const GraphOperators& ops,
                                       const std::vector<double>& flux) {
    validateEdgeField(ops, flux, "flux");
    const int n = ops.n_cells;
    Vec3Field out(static_cast<std::size_t>(n), {0.0, 0.0, 0.0});
    if (ops.n_edges == 0) return out;
    const EdgeGeometry g = buildEdgeGeometry(graph, ops);

    std::vector<std::array<double, 3>> rhs(static_cast<std::size_t>(n), {0.0, 0.0, 0.0});
    std::vector<std::array<std::array<double, 3>, 3>> m(
        static_cast<std::size_t>(n), makeZero3x3());
    // Concatenated order of the Python reference: first all edge_a with
    // target = +speed, then all edge_b with target = -speed.
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const std::size_t ia = static_cast<std::size_t>(ops.edge_a[ki]);
        const double target = flux[ki] / ops.shared_length_m[ki];
        const auto& t = g.t_ab[ki];
        for (int c = 0; c < 3; ++c) {
            const std::size_t cc = static_cast<std::size_t>(c);
            rhs[ia][cc] += target * t[cc];
            for (int l = 0; l < 3; ++l) {
                const std::size_t ll = static_cast<std::size_t>(l);
                m[ia][cc][ll] += t[cc] * t[ll];
            }
        }
    }
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        const std::size_t ib = static_cast<std::size_t>(ops.edge_b[ki]);
        const double target = -(flux[ki] / ops.shared_length_m[ki]);
        const auto& t = g.t_ba[ki];
        for (int c = 0; c < 3; ++c) {
            const std::size_t cc = static_cast<std::size_t>(c);
            rhs[ib][cc] += target * t[cc];
            for (int l = 0; l < 3; ++l) {
                const std::size_t ll = static_cast<std::size_t>(l);
                m[ib][cc][ll] += t[cc] * t[ll];
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const auto& x = g.x[ii];
        for (int c = 0; c < 3; ++c) {
            const std::size_t cc = static_cast<std::size_t>(c);
            for (int l = 0; l < 3; ++l) {
                const std::size_t ll = static_cast<std::size_t>(l);
                m[ii][cc][ll] += x[cc] * x[ll];
            }
        }
        std::array<double, 3> v = solve3x3(m[ii], rhs[ii]);
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) {
            throw std::invalid_argument("flux_to_velocity: result contains NaN/inf");
        }
        const double radial = dotVec3(v, x);
        out[ii] = {v[0] - radial * x[0], v[1] - radial * x[1], v[2] - radial * x[2]};
    }
    return out;
}

} // namespace solver_detail

inline std::vector<double> velocityToFlux(const CellGraph& graph, const Vec3Field& velocity) {
    const GraphOperators ops = meshGraph(graph);
    return solver_detail::velocityToFluxWithOps(graph, ops, velocity);
}

inline Vec3Field fluxToVelocity(const CellGraph& graph, const std::vector<double>& flux) {
    const GraphOperators ops = meshGraph(graph);
    return solver_detail::fluxToVelocityWithOps(graph, ops, flux);
}

inline ProjectVelocityResult projectVelocity(const CellGraph& graph,
                                             const Vec3Field& velocity,
                                             double tol = kSolverDefaultTol,
                                             int max_iter = kSolverDefaultMaxIter,
                                             const std::string& preconditioner = kSolverDefaultPreconditioner) {
    const GraphOperators ops = meshGraph(graph);
    solver_detail::validateVelocity(ops, velocity, "velocity");
    const std::vector<double> flux = solver_detail::velocityToFluxWithOps(graph, ops, velocity);
    const ProjectFluxResult res = projectFlux(ops, flux, tol, max_iter, preconditioner);
    ProjectVelocityResult out;
    out.velocity = solver_detail::fluxToVelocityWithOps(graph, ops, res.flux);
    out.flux = res.flux;
    out.phi = res.phi;
    out.iterations = res.iterations;
    out.converged = res.converged;
    out.rel_residual = res.rel_residual;
    out.rhs_mean = res.rhs_mean;
    out.method = res.method;
    out.tol = res.tol;
    out.max_iter = res.max_iter;
    return out;
}

} // namespace riftfall::sgm::climate
