#pragma once

// Climate/Ocean (PORT of tools/planet-gen/planetgen/climate/ocean.py).
// Scope (W28f, exec-w28f2): constants + scalar/cell helpers + mesh ocean
// circulation core for domain_ocean/ocean_circulation_mesh (CellGraph).
//
// [G] Simplifications / decisions (explicit):
// - Raster/FFT grid ocean_circulation (numpy/FFT, poisson_eigenvalues) is NOT
//   ported: vector-first target uses CellGraph + finite-volume solver (T06).
//   We provide oceanCirculationCells/Mesh (mesh path, main for W29e) and the
//   pure formulas (windStress, salinityFromForcing, densityWater,
//   classifyCurrentKind, thermohaline helpers).
// - Mesh core follows Python ocean_circulation_cells/_mesh_ocean_core:
//   wind forcing -> velocityToFlux -> projectFlux (divergence-free) per water
//   connected component; thermohaline flux = -k_th*gradient(rho) on water edges;
//   temperature advection uses explicit upwind on edge flux with diffusion and
//   relaxation to T_sfc (CFL-substepped), conservative for projected flux.
// - streamfunction/psi/zeta_tau are grid-only in Python; mesh result carries
//   phi (Helmholtz potential, Q-T06-01) and solver diagnostics, not psi.
// - Monthly mode supported (u_month/v_month/t_month/e_minus_p_month/flow_mask_month
//   as flat arrays [month*nCells]) with per-month effective flow mask.
// - [G] velocity reconstruction fallback (pinv) used only when fluxToVelocity
//   throws; normal path uses solver::fluxToVelocity.
// - Deterministic: no unordered containers, no RNG; iteration order follows
//   edge/cell indices.

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/climate/solver.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate::ocean {

// --- Constants (Python climate/ocean.py) ---
inline constexpr double RHO_AIR = 1.2;                 // kg/m^3
inline constexpr double DRAG_COEFF = 1.3e-3;          // C_D
inline constexpr double RHO_WATER = 1025.0;           // kg/m^3
inline constexpr double MIXED_LAYER_M = 100.0;        // H_mix, m
inline constexpr double FRICTION_RATE_PER_S = 1.0 / (30.0 * 86400.0); // r = 1/(30 d)
inline constexpr int JACOBI_ITERATIONS = 30;
inline constexpr double THERMAL_EXPANSION_K = 2.0e-4; // alpha_T, 1/K
inline constexpr double HALINE_CONTRACTION_PPT = 7.6e-4; // beta_S, 1/ppt
inline constexpr double SALINITY_REF_PPT = 35.0;      // S0
inline constexpr double TEMP_REF_C = 0.0;             // T0
inline constexpr double K_TH_DEFAULT = 2.0e4;         // m^4/(kg*s)
inline constexpr double DIFFUSIVITY_M2S = 1.0e3;      // kappa, m^2/s
inline constexpr double HEAT_LAYER_M = 75.0;          // m
inline constexpr double RELAX_SECONDS = 15.0 * 86400.0; // tau
inline constexpr double DT_SECONDS = 86400.0;         // step
inline constexpr int STEPS_DEFAULT = 300;
inline constexpr double WARM_THRESHOLD_K = 0.5;
inline constexpr double COLD_THRESHOLD_K = -0.5;
inline constexpr double SPEED_NONE_MS = 0.02;
inline constexpr std::uint8_t CURRENT_KIND_NONE = 0;
inline constexpr std::uint8_t CURRENT_KIND_WARM = 1;
inline constexpr std::uint8_t CURRENT_KIND_COLD = 2;
inline constexpr std::uint8_t CURRENT_KIND_MIXED = 3;
inline constexpr int MESH_MONTHS = 12;

struct Vec2 { double u = 0.0; double v = 0.0; };

// --- Pure helpers (match Python) ---
inline Vec2 windStress(double u, double v) {
    if (!isFinite(u) || !isFinite(v)) throw std::invalid_argument("windStress: u/v NaN/inf");
    const double speed = std::hypot(u, v);
    const double scale = RHO_AIR * DRAG_COEFF;
    return Vec2{scale * speed * u, scale * speed * v};
}

inline double salinityFromForcing(double salinityRefPpt, double eMinusPKgm2) {
    if (!(salinityRefPpt > 0.0) || !isFinite(salinityRefPpt)) {
        throw std::invalid_argument("salinityFromForcing: salinity_ref_ppt <= 0");
    }
    if (!isFinite(eMinusPKgm2)) throw std::invalid_argument("salinityFromForcing: E-P NaN/inf");
    return salinityRefPpt * (1.0 + eMinusPKgm2 / (RHO_WATER * MIXED_LAYER_M));
}

inline double densityWater(double tC, double salinityPpt) {
    if (!isFinite(tC) || !isFinite(salinityPpt)) {
        throw std::invalid_argument("densityWater: t/salinity NaN/inf");
    }
    return RHO_WATER * (1.0 - THERMAL_EXPANSION_K * (tC - TEMP_REF_C)
                        + HALINE_CONTRACTION_PPT * (salinityPpt - SALINITY_REF_PPT));
}

inline std::uint8_t classifyCurrentKind(double speedMs, double deltaTK, bool isWater) {
    if (!isFinite(speedMs) || !isFinite(deltaTK)) {
        throw std::invalid_argument("classifyCurrentKind: NaN/inf");
    }
    if (!isWater || speedMs < SPEED_NONE_MS) return CURRENT_KIND_NONE;
    if (deltaTK > WARM_THRESHOLD_K) return CURRENT_KIND_WARM;
    if (deltaTK < COLD_THRESHOLD_K) return CURRENT_KIND_COLD;
    return CURRENT_KIND_MIXED;
}

inline void validateFiniteArray(const std::vector<double>& a, const char* name) {
    for (double v : a) if (!isFinite(v)) throw std::invalid_argument(std::string(name) + ": NaN/inf");
}

inline void requireSize(const std::vector<double>& a, std::size_t n, const char* name) {
    if (a.size() != n) throw std::invalid_argument(std::string(name) + ": wrong size");
}

// --- Mesh result ---
struct OceanMeshResult {
    std::vector<double> u, v, u_wind, v_wind, u_th, v_th;
    std::vector<double> flux;        // edge (E)
    std::vector<double> flux_th;     // edge (E)
    std::vector<double> flux_total;  // edge (E)
    std::vector<double> phi;         // cell (N)
    std::vector<double> t_ocean;     // cell (N)
    std::vector<double> t_anomaly;   // cell (N)
    std::vector<std::uint8_t> current_kind; // cell (N)
    std::vector<double> salinity_ppt; // cell (N)
    std::vector<double> e_minus_p_kgm2; // cell (N)
    double mixed_layer_m = MIXED_LAYER_M;
    double heat_layer_m = HEAT_LAYER_M;
    std::vector<int> component_labels; // cell (N), -1 for non-water
    std::vector<int> component_sizes;
    // solver/advection diagnostics
    int solver_iterations = 0;
    double solver_rel_residual = 0.0;
    bool solver_converged = true;
    double solver_rhs_mean = 0.0;
    double solver_div_before_max = 0.0;
    double solver_div_after_max = 0.0;
    int advection_substeps = 0;
    double advection_cfl = 0.0;
};

struct OceanMeshMonthlyResult {
    OceanMeshResult annual;
    // monthly flat arrays: month * nCells + i (or month*nEdges + e)
    std::vector<double> u_month, v_month, u_wind_month, v_wind_month, u_th_month, v_th_month;
    std::vector<double> t_ocean_month, t_anomaly_month, salinity_ppt_month;
    std::vector<double> flux_month, flux_th_month, flux_total_month, phi_month;
    std::vector<std::uint8_t> current_kind_month;
    std::vector<int> solver_iterations_month;
    std::vector<std::uint8_t> solver_converged_month;
    std::vector<double> solver_rel_residual_month;
    std::vector<double> solver_div_before_max_month;
    std::vector<double> solver_div_after_max_month;
    bool hasMonthly = false;
};

struct MeshOceanParams {
    double radius = kEarthRadiusM;
    int steps = STEPS_DEFAULT;
    double dtSeconds = DT_SECONDS;
    double relaxSeconds = RELAX_SECONDS;
    double diffusivityM2s = DIFFUSIVITY_M2S;
    double kTh = K_TH_DEFAULT;
    double salinityPpt = SALINITY_REF_PPT;
    double frictionRate = FRICTION_RATE_PER_S;
    double mixedLayerM = MIXED_LAYER_M;
    double solverTol = 1e-10;
    int solverMaxIter = 2000;
    std::string solverPreconditioner = "jacobi";
};

inline void validateMeshOceanParams(const MeshOceanParams& p) {
    if (!(p.steps > 0)) throw std::invalid_argument("steps <= 0");
    if (!(isFinite(p.dtSeconds) && p.dtSeconds > 0.0)) throw std::invalid_argument("dtSeconds <= 0");
    if (!isFinite(p.relaxSeconds) || p.relaxSeconds <= 0.0) throw std::invalid_argument("relaxSeconds <= 0");
    if (!(isFinite(p.diffusivityM2s) && p.diffusivityM2s >= 0.0)) throw std::invalid_argument("diffusivityM2s < 0");
    if (!(isFinite(p.kTh) && p.kTh > 0.0)) throw std::invalid_argument("k_th <= 0");
    if (!(isFinite(p.salinityPpt) && p.salinityPpt > 0.0)) throw std::invalid_argument("salinity_ppt <= 0");
    if (!(isFinite(p.mixedLayerM) && p.mixedLayerM > 0.0)) throw std::invalid_argument("mixedLayerM <= 0");
    if (!(isFinite(p.frictionRate) && p.frictionRate > 0.0)) throw std::invalid_argument("frictionRate <= 0");
    if (!(isFinite(p.radius) && p.radius > 0.0)) throw std::invalid_argument("radius <= 0");
    if (!(isFinite(p.solverTol) && p.solverTol > 0.0)) throw std::invalid_argument("solverTol <= 0");
    if (p.solverMaxIter < 0) throw std::invalid_argument("solverMaxIter < 0");
}

inline std::vector<std::uint8_t> normalizeMaskOpt(const std::vector<std::uint8_t>* mask, std::size_t n, const char* name) {
    if (mask == nullptr) return std::vector<std::uint8_t>(n, std::uint8_t{1});
    if (mask->size() != n) throw std::invalid_argument(std::string(name) + ": wrong size");
    return *mask;
}

inline std::vector<int> waterComponents(const CellGraph& g, const std::vector<std::uint8_t>& isWater) {
    const std::size_t n = static_cast<std::size_t>(g.nCells());
    requireSize(std::vector<double>(isWater.size(), 0.0), n, "isWater(size)"); // size check only
    if (isWater.size() != n) throw std::invalid_argument("isWater: wrong size");
    // build adjacency only over water-water edges
    std::vector<std::vector<int>> adj(n);
    for (std::size_t e = 0; e < g.edge_a.size(); ++e) {
        const int a = g.edge_a[e];
        const int b = g.edge_b[e];
        if (a < 0 || b < 0 || static_cast<std::size_t>(a) >= n || static_cast<std::size_t>(b) >= n || a == b) {
            throw std::invalid_argument("mesh edge: invalid endpoints");
        }
        if (isWater[static_cast<std::size_t>(a)] && isWater[static_cast<std::size_t>(b)]) {
            adj[static_cast<std::size_t>(a)].push_back(b);
            adj[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    std::vector<int> labels(n, -1);
    std::vector<int> stack;
    int comp = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!isWater[i] || labels[i] >= 0) continue;
        labels[i] = comp;
        stack.clear();
        stack.push_back(static_cast<int>(i));
        while (!stack.empty()) {
            const int v = stack.back();
            stack.pop_back();
            for (int nb : adj[static_cast<std::size_t>(v)]) {
                if (labels[static_cast<std::size_t>(nb)] < 0) {
                    labels[static_cast<std::size_t>(nb)] = comp;
                    stack.push_back(nb);
                }
            }
        }
        ++comp;
    }
    return labels;
}

struct ComponentInfo {
    std::vector<int> labels; // n
    std::vector<int> sizes;
};

inline ComponentInfo waterComponentsInfo(const CellGraph& g, const std::vector<std::uint8_t>& isWater) {
    ComponentInfo out;
    out.labels = waterComponents(g, isWater);
    int maxId = -1;
    for (int v : out.labels) if (v > maxId) maxId = v;
    out.sizes.assign(static_cast<std::size_t>(maxId + 1), 0);
    for (int v : out.labels) if (v >= 0) out.sizes[static_cast<std::size_t>(v)] += 1;
    return out;
}

inline Vec3 tangentEast(double lonDeg, double latDeg) {
    const double lon = lonDeg * kDegToRad;
    (void)latDeg;
    return Vec3{-std::sin(lon), std::cos(lon), 0.0};
}
inline Vec3 tangentNorth(double lonDeg, double latDeg) {
    const double lon = lonDeg * kDegToRad;
    const double lat = latDeg * kDegToRad;
    return Vec3{-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat)};
}
inline double dot3(const Vec3& a, const Vec3& b) { return a.x*b.x + a.y*b.y + a.z*b.z; }

inline std::vector<Vec3> centersXyz(const CellGraph& g) {
    const std::size_t n = static_cast<std::size_t>(g.nCells());
    // Use meshCenterLatlon (sampling.hpp) as canonical center source when available.
    auto ll = meshCenterLatlon(g);
    const auto& lats = ll.first;
    const auto& lons = ll.second;
    std::vector<Vec3> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double lat = (lats.size() == n) ? lats[i] : g.center_lat_deg[i];
        const double lon = (lons.size() == n) ? lons[i] : g.center_lon_deg[i];
        out[i] = lonLatToXyz(lon, lat);
    }
    return out;
}

// Thin wrapper exposing poissonSolve (solver.hpp) for callers/tests.
inline auto poissonSolveOcean(const CellGraph& g, const std::vector<double>& rhs,
                              double tol = 1e-10, int maxIter = 2000,
                              const std::string& preconditioner = "jacobi") {
    return poissonSolve(g, rhs, tol, maxIter, preconditioner);
}

// Build a subgraph for one connected water component.
struct Subgraph {
    std::vector<int> cells;        // global indices
    std::vector<int> edgeGlobal;   // global edge indices
    CellGraph graph;               // local graph
    std::vector<int> localOfGlobal; // n global -> local or -1
};

inline Subgraph makeSubgraph(const CellGraph& g, const std::vector<int>& compCells) {
    Subgraph s;
    s.cells = compCells;
    const std::size_t nG = static_cast<std::size_t>(g.nCells());
    s.localOfGlobal.assign(nG, -1);
    for (std::size_t i = 0; i < compCells.size(); ++i) {
        s.localOfGlobal[static_cast<std::size_t>(compCells[i])] = static_cast<int>(i);
    }
    s.graph.radius_m = g.radius_m;
    s.graph.area_m2.resize(compCells.size());
    s.graph.center_lon_deg.resize(compCells.size());
    s.graph.center_lat_deg.resize(compCells.size());
    for (std::size_t i = 0; i < compCells.size(); ++i) {
        const std::size_t gi = static_cast<std::size_t>(compCells[i]);
        s.graph.area_m2[i] = g.area_m2[gi];
        s.graph.center_lon_deg[i] = g.center_lon_deg[gi];
        s.graph.center_lat_deg[i] = g.center_lat_deg[gi];
    }
    for (std::size_t e = 0; e < g.edge_a.size(); ++e) {
        const int a = g.edge_a[e];
        const int b = g.edge_b[e];
        const int la = s.localOfGlobal[static_cast<std::size_t>(a)];
        const int lb = s.localOfGlobal[static_cast<std::size_t>(b)];
        if (la < 0 || lb < 0) continue;
        s.edgeGlobal.push_back(static_cast<int>(e));
        s.graph.edge_a.push_back(la);
        s.graph.edge_b.push_back(lb);
        s.graph.edge_length_m.push_back(g.edge_length_m[e]);
        s.graph.edge_shared_m.push_back(g.edge_shared_m[e]);
    }
    return s;
}

inline std::vector<Subgraph> waterSubgraphs(const CellGraph& g, const std::vector<std::uint8_t>& isWater, const std::vector<int>& labels) {
    int maxId = -1;
    for (int v : labels) if (v > maxId) maxId = v;
    std::vector<std::vector<int>> cellsByComp(static_cast<std::size_t>(maxId + 1));
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (labels[i] >= 0 && isWater[i]) cellsByComp[static_cast<std::size_t>(labels[i])].push_back(static_cast<int>(i));
    }
    std::vector<Subgraph> out;
    out.reserve(cellsByComp.size());
    for (auto& cc : cellsByComp) out.push_back(makeSubgraph(g, cc));
    return out;
}

inline double safeAbsMax(const std::vector<double>& a) {
    double m = 0.0;
    for (double v : a) { const double av = std::abs(v); if (av > m) m = av; }
    return m;
}

inline OceanMeshResult oceanCirculationCells(
    const CellGraph& g,
    const std::vector<double>& uWind,
    const std::vector<double>& vWind,
    const std::vector<double>& tSfc,
    const std::vector<std::uint8_t>& isWaterMask,
    const std::vector<double>* eMinusP = nullptr,
    const std::vector<std::uint8_t>* flowMask = nullptr,
    const MeshOceanParams& paramsIn = MeshOceanParams{}) {

    const std::size_t n = static_cast<std::size_t>(g.nCells());
    const std::size_t eCount = static_cast<std::size_t>(g.nEdges());
    if (g.area_m2.size() != n || g.center_lon_deg.size() != n || g.center_lat_deg.size() != n) {
        throw std::invalid_argument("CellGraph: inconsistent cell arrays");
    }
    if (g.edge_a.size() != eCount || g.edge_b.size() != eCount || g.edge_length_m.size() != eCount || g.edge_shared_m.size() != eCount) {
        throw std::invalid_argument("CellGraph: inconsistent edge arrays");
    }
    requireSize(uWind, n, "uWind"); requireSize(vWind, n, "vWind"); requireSize(tSfc, n, "tSfc");
    if (isWaterMask.size() != n) throw std::invalid_argument("isWater: wrong size");
    validateFiniteArray(uWind, "uWind"); validateFiniteArray(vWind, "vWind"); validateFiniteArray(tSfc, "tSfc");
    for (double a : g.area_m2) { if (!(isFinite(a) && a > 0.0)) throw std::invalid_argument("CellGraph: bad area"); }
    for (std::size_t i = 0; i < n; ++i) {
        if (!isFinite(g.center_lon_deg[i]) || !isFinite(g.center_lat_deg[i])) throw std::invalid_argument("CellGraph: bad center");
        if (g.center_lat_deg[i] < -90.0 || g.center_lat_deg[i] > 90.0) throw std::invalid_argument("CellGraph: lat out of range");
    }
    MeshOceanParams p = paramsIn;
    if (!(p.radius > 0.0)) p.radius = g.radius_m;
    validateMeshOceanParams(p);

    std::vector<double> emp(n, 0.0);
    if (eMinusP != nullptr) { requireSize(*eMinusP, n, "e_minus_p_kgm2"); validateFiniteArray(*eMinusP, "e_minus_p_kgm2"); emp = *eMinusP; }
    std::vector<std::uint8_t> flow = normalizeMaskOpt(flowMask, n, "flow_mask");
    std::vector<std::uint8_t> water(n, 0);
    for (std::size_t i = 0; i < n; ++i) water[i] = (isWaterMask[i] && flow[i]) ? 1 : 0;

    OceanMeshResult out;
    out.u.assign(n, 0.0); out.v.assign(n, 0.0); out.u_wind.assign(n, 0.0); out.v_wind.assign(n, 0.0);
    out.u_th.assign(n, 0.0); out.v_th.assign(n, 0.0);
    out.flux.assign(eCount, 0.0); out.flux_th.assign(eCount, 0.0); out.flux_total.assign(eCount, 0.0);
    out.phi.assign(n, 0.0);
    out.t_ocean = tSfc;
    out.t_anomaly.assign(n, 0.0);
    out.current_kind.assign(n, CURRENT_KIND_NONE);
    out.salinity_ppt.assign(n, p.salinityPpt);
    out.e_minus_p_kgm2 = emp;
    out.mixed_layer_m = p.mixedLayerM;
    out.heat_layer_m = HEAT_LAYER_M;

    // components
    auto compInfo = waterComponentsInfo(g, water);
    out.component_labels = compInfo.labels;
    out.component_sizes = compInfo.sizes;
    auto subs = waterSubgraphs(g, water, compInfo.labels);

    // precompute tangent basis
    std::vector<Vec3> east(n), north(n);
    for (std::size_t i = 0; i < n; ++i) { east[i] = tangentEast(g.center_lon_deg[i], g.center_lat_deg[i]); north[i] = tangentNorth(g.center_lon_deg[i], g.center_lat_deg[i]); }

    // salinity per cell
    for (std::size_t i = 0; i < n; ++i) out.salinity_ppt[i] = salinityFromForcing(p.salinityPpt, emp[i]);

    // wind forcing flux pre (per component)
    std::vector<double> fluxWind(eCount, 0.0);
    std::vector<double> fluxPre(eCount, 0.0);
    for (const auto& sub : subs) {
        if (sub.graph.nEdges() == 0) continue;
        // build velocity vectors at component cells
        Vec3Field velW(sub.cells.size(), {0.0,0.0,0.0});
        const double coef = 1.0 / (RHO_WATER * p.mixedLayerM * p.frictionRate);
        for (std::size_t li = 0; li < sub.cells.size(); ++li) {
            const std::size_t gi = static_cast<std::size_t>(sub.cells[li]);
            const double speed = std::hypot(uWind[gi], vWind[gi]);
            const double scale = RHO_AIR * DRAG_COEFF * speed;
            const double we = scale * uWind[gi] * coef;
            const double wn = scale * vWind[gi] * coef;
            velW[li] = { east[gi].x*we + north[gi].x*wn,
                         east[gi].y*we + north[gi].y*wn,
                         east[gi].z*we + north[gi].z*wn };
        }
        auto fluxPreLocal = velocityToFlux(sub.graph, velW);
        for (std::size_t k = 0; k < sub.edgeGlobal.size(); ++k) fluxPre[static_cast<std::size_t>(sub.edgeGlobal[k])] = fluxPreLocal[k];
        auto proj = projectFlux(sub.graph, fluxPreLocal, p.solverTol, p.solverMaxIter, p.solverPreconditioner);
        auto fluxProjLocal = proj.flux;
        Vec3Field velRec(sub.cells.size(), {0.0,0.0,0.0});
        try {
            velRec = fluxToVelocity(sub.graph, fluxProjLocal);
        } catch (...) {
            // [G] degenerate small component: keep zero velocity, flux/phi remain valid.
            velRec.assign(sub.cells.size(), {0.0,0.0,0.0});
        }
        for (std::size_t k = 0; k < sub.edgeGlobal.size(); ++k) fluxWind[static_cast<std::size_t>(sub.edgeGlobal[k])] = fluxProjLocal[k];
        for (std::size_t li = 0; li < sub.cells.size(); ++li) {
            const std::size_t gi = static_cast<std::size_t>(sub.cells[li]);
            const auto& vv = velRec[li];
            const Vec3 vv3{vv[0], vv[1], vv[2]};
            out.u_wind[gi] = dot3(vv3, east[gi]);
            out.v_wind[gi] = dot3(vv3, north[gi]);
            // phi: proj.phi local
            out.phi[gi] = proj.phi[li];
        }
        out.solver_iterations += static_cast<int>(proj.iterations);
        out.solver_rel_residual = std::max(out.solver_rel_residual, static_cast<double>(proj.rel_residual));
        out.solver_converged = out.solver_converged && static_cast<bool>(proj.converged);
        out.solver_rhs_mean = std::max(out.solver_rhs_mean, std::abs(static_cast<double>(proj.rhs_mean)));
    }

    // thermohaline: density gradient -> flux_th and u_th/v_th
    std::vector<double> rho(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) rho[i] = densityWater(tSfc[i], out.salinity_ppt[i]);
    auto gradFlux = gradient(g, rho); // edge flux-like (K * edge_difference)
    // reconstruct gradient velocity for u_th/v_th
    Vec3Field gradVel(n, {0.0,0.0,0.0});
    try {
        gradVel = fluxToVelocity(g, gradFlux);
    } catch (...) {
        // fallback: zero (rare degenerate); keep deterministic
        gradVel.assign(n, {0.0,0.0,0.0});
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!water[i]) continue;
        const Vec3 gv{gradVel[i][0], gradVel[i][1], gradVel[i][2]};
        const double drhoDx = dot3(gv, east[i]);
        const double drhoDy = dot3(gv, north[i]);
        out.u_th[i] = -p.kTh * drhoDx;
        out.v_th[i] = -p.kTh * drhoDy;
    }
    for (std::size_t e = 0; e < eCount; ++e) {
        const std::size_t a = static_cast<std::size_t>(g.edge_a[e]);
        const std::size_t b = static_cast<std::size_t>(g.edge_b[e]);
        if (water[a] && water[b]) out.flux_th[e] = -p.kTh * gradFlux[e];
    }
    if (!std::all_of(out.flux_th.begin(), out.flux_th.end(), [](double v){ return std::isfinite(v); })) {
        throw std::runtime_error("thermohaline flux: NaN/inf");
    }

    // total velocity and flux
    for (std::size_t i = 0; i < n; ++i) {
        if (water[i]) { out.u[i] = out.u_wind[i] + out.u_th[i]; out.v[i] = out.v_wind[i] + out.v_th[i]; }
        else { out.u[i]=out.v[i]=out.u_wind[i]=out.v_wind[i]=out.u_th[i]=out.v_th[i]=0.0; }
    }
    for (std::size_t e = 0; e < eCount; ++e) out.flux_total[e] = out.flux[e] + out.flux_th[e];
    out.flux = fluxWind; // keep wind-only flux in flux (matches Python naming)

    // advection (upwind on water-water edges) + relaxation
    // build compact water indexing
    std::vector<int> compact(n, -1);
    std::vector<int> waterIdx;
    waterIdx.reserve(n);
    for (std::size_t i = 0; i < n; ++i) if (water[i]) { compact[i] = static_cast<int>(waterIdx.size()); waterIdx.push_back(static_cast<int>(i)); }
    const std::size_t nw = waterIdx.size();
    std::vector<double> tempWater(nw, 0.0);
    std::vector<double> tRef(nw, 0.0);
    std::vector<double> areaW(nw, 0.0);
    for (std::size_t k = 0; k < nw; ++k) { const auto gi = static_cast<std::size_t>(waterIdx[k]); tempWater[k]=tSfc[gi]; tRef[k]=tSfc[gi]; areaW[k]=g.area_m2[gi]; }
    // edge lists for water-water edges
    std::vector<int> wa; std::vector<int> wb; std::vector<double> wFlux; std::vector<double> wK;
    for (std::size_t e = 0; e < eCount; ++e) {
        const int ca = compact[static_cast<std::size_t>(g.edge_a[e])];
        const int cb = compact[static_cast<std::size_t>(g.edge_b[e])];
        if (ca < 0 || cb < 0) continue;
        wa.push_back(ca); wb.push_back(cb);
        wFlux.push_back(out.flux_total[e]);
        const double len = g.edge_length_m[e];
        const double sh = g.edge_shared_m[e];
        wK.push_back((len > 0.0) ? (sh / len) : 0.0);
    }
    // CFL
    std::vector<double> incoming(nw, 0.0);
    std::vector<double> diagK(nw, 0.0);
    for (std::size_t k = 0; k < wa.size(); ++k) {
        const double f = wFlux[k];
        const double fInB = (f > 0.0) ? f : 0.0;
        const double fInA = (f > 0.0) ? 0.0 : -f;
        incoming[static_cast<std::size_t>(wb[k])] += fInB;
        incoming[static_cast<std::size_t>(wa[k])] += fInA;
        diagK[static_cast<std::size_t>(wa[k])] += wK[k];
        diagK[static_cast<std::size_t>(wb[k])] += wK[k];
    }
    double rate = 0.0;
    for (std::size_t i = 0; i < nw; ++i) {
        const double r = (incoming[i] + p.diffusivityM2s * diagK[i]) / areaW[i];
        if (r > rate) rate = r;
    }
    int nSub = 1;
    if (rate > 0.0) nSub = std::max(1, static_cast<int>(std::ceil(p.dtSeconds * rate / 0.9)));
    const double dtSub = p.dtSeconds / static_cast<double>(nSub);
    double relaxW = 0.0;
    if (std::isfinite(p.relaxSeconds)) relaxW = p.dtSeconds / p.relaxSeconds;
    if (std::isinf(p.relaxSeconds)) relaxW = 0.0;
    out.advection_substeps = nSub;
    out.advection_cfl = dtSub * rate;

    for (int step = 0; step < p.steps; ++step) {
        for (int s = 0; s < nSub; ++s) {
            std::vector<double> adv(nw, 0.0);
            for (std::size_t k = 0; k < wa.size(); ++k) {
                const double f = wFlux[k];
                if (f > 0.0) {
                    // a -> b
                    const double mass = f * tempWater[static_cast<std::size_t>(wa[k])];
                    adv[static_cast<std::size_t>(wb[k])] += mass;
                    adv[static_cast<std::size_t>(wa[k])] -= mass;
                } else if (f < 0.0) {
                    const double ff = -f;
                    const double mass = ff * tempWater[static_cast<std::size_t>(wb[k])];
                    adv[static_cast<std::size_t>(wa[k])] += mass;
                    adv[static_cast<std::size_t>(wb[k])] -= mass;
                }
                if (p.diffusivityM2s > 0.0) {
                    const double df = p.diffusivityM2s * wK[k] * (tempWater[static_cast<std::size_t>(wa[k])] - tempWater[static_cast<std::size_t>(wb[k])]);
                    // +df to b, -df to a (diffusion)
                    adv[static_cast<std::size_t>(wb[k])] += df;
                    adv[static_cast<std::size_t>(wa[k])] -= df;
                }
            }
            for (std::size_t i = 0; i < nw; ++i) tempWater[i] += (dtSub / areaW[i]) * adv[i];
        }
        if (relaxW > 0.0) {
            for (std::size_t i = 0; i < nw; ++i) tempWater[i] = (tempWater[i] + relaxW * tRef[i]) / (1.0 + relaxW);
        }
    }
    for (std::size_t k = 0; k < nw; ++k) out.t_ocean[static_cast<std::size_t>(waterIdx[k])] = tempWater[k];
    for (std::size_t i = 0; i < n; ++i) {
        if (!water[i]) out.t_ocean[i] = tSfc[i];
        out.t_anomaly[i] = out.t_ocean[i] - tSfc[i];
        const double speed = std::hypot(out.u[i], out.v[i]);
        out.current_kind[i] = classifyCurrentKind(speed, out.t_anomaly[i], water[i] != 0);
    }

    // diagnostics / finite checks
    for (std::size_t i = 0; i < n; ++i) {
        if (!isFinite(out.u[i]) || !isFinite(out.v[i]) || !isFinite(out.u_wind[i]) || !isFinite(out.v_wind[i]) ||
            !isFinite(out.u_th[i]) || !isFinite(out.v_th[i]) || !isFinite(out.t_ocean[i]) || !isFinite(out.t_anomaly[i]) || !isFinite(out.salinity_ppt[i]) || !isFinite(out.phi[i])) {
            throw std::runtime_error("oceanCirculationCells: NaN/inf result");
        }
    }
    for (double v : out.flux) if (!isFinite(v)) throw std::runtime_error("flux NaN/inf");
    for (double v : out.flux_th) if (!isFinite(v)) throw std::runtime_error("flux_th NaN/inf");
    for (double v : out.flux_total) if (!isFinite(v)) throw std::runtime_error("flux_total NaN/inf");

    // divergence diagnostics (global)
    auto divBefore = divergence(g, fluxPre);
    auto divAfter = divergence(g, out.flux);
    double divBeforeMax = 0.0, divAfterMax = 0.0;
    for (std::size_t i = 0; i < n; ++i) { if (water[i]) { divBeforeMax = std::max(divBeforeMax, std::abs(divBefore[i])); divAfterMax = std::max(divAfterMax, std::abs(divAfter[i])); } }
    out.solver_div_before_max = divBeforeMax;
    out.solver_div_after_max = divAfterMax;

    return out;
}

inline OceanMeshResult oceanCirculation(
    const CellGraph& g,
    const std::vector<double>& uWind,
    const std::vector<double>& vWind,
    const std::vector<double>& tSfc,
    const std::vector<std::uint8_t>& isWaterMask,
    const std::vector<double>* eMinusP = nullptr,
    const std::vector<std::uint8_t>* flowMask = nullptr,
    const MeshOceanParams& params = MeshOceanParams{}) {
    return oceanCirculationCells(g, uWind, vWind, tSfc, isWaterMask, eMinusP, flowMask, params);
}

inline OceanMeshMonthlyResult oceanCirculationMesh(
    const CellGraph& g,
    const std::vector<double>& uWind,
    const std::vector<double>& vWind,
    const std::vector<double>& tSfc,
    const std::vector<std::uint8_t>& isWaterMask,
    const std::vector<double>* eMinusP = nullptr,
    const std::vector<std::uint8_t>* flowMask = nullptr,
    const std::vector<double>* uMonth = nullptr,
    const std::vector<double>* vMonth = nullptr,
    const std::vector<double>* tMonth = nullptr,
    const std::vector<double>* eMinusPMonth = nullptr,
    const std::vector<std::uint8_t>* flowMaskMonth = nullptr,
    const MeshOceanParams& params = MeshOceanParams{}) {

    const std::size_t n = static_cast<std::size_t>(g.nCells());
    const std::size_t eCount = static_cast<std::size_t>(g.nEdges());
    OceanMeshMonthlyResult out;
    out.annual = oceanCirculationCells(g, uWind, vWind, tSfc, isWaterMask, eMinusP, flowMask, params);

    const bool anyMonth = (uMonth || vMonth || tMonth || eMinusPMonth || flowMaskMonth);
    if (!anyMonth) return out;
    if (!uMonth || !vMonth || !tMonth) throw std::invalid_argument("monthly ocean: require uMonth,vMonth,tMonth together");
    if (uMonth->size() != static_cast<std::size_t>(MESH_MONTHS) * n || vMonth->size() != static_cast<std::size_t>(MESH_MONTHS) * n || tMonth->size() != static_cast<std::size_t>(MESH_MONTHS) * n) {
        throw std::invalid_argument("monthly ocean: wrong month array size");
    }
    if (eMinusPMonth && eMinusPMonth->size() != static_cast<std::size_t>(MESH_MONTHS) * n) throw std::invalid_argument("monthly ocean: eMinusPMonth wrong size");
    if (flowMaskMonth && flowMaskMonth->size() != static_cast<std::size_t>(MESH_MONTHS) * n) throw std::invalid_argument("monthly ocean: flowMaskMonth wrong size");

    out.hasMonthly = true;
    auto& r = out;
    r.u_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.v_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.u_wind_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.v_wind_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.u_th_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.v_th_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.t_ocean_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.t_anomaly_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.salinity_ppt_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.current_kind_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0);
    r.flux_month.assign(static_cast<std::size_t>(MESH_MONTHS)*eCount, 0.0);
    r.flux_th_month.assign(static_cast<std::size_t>(MESH_MONTHS)*eCount, 0.0);
    r.flux_total_month.assign(static_cast<std::size_t>(MESH_MONTHS)*eCount, 0.0);
    r.phi_month.assign(static_cast<std::size_t>(MESH_MONTHS)*n, 0.0);
    r.solver_iterations_month.assign(MESH_MONTHS, 0);
    r.solver_converged_month.assign(MESH_MONTHS, 0);
    r.solver_rel_residual_month.assign(MESH_MONTHS, 0.0);
    r.solver_div_before_max_month.assign(MESH_MONTHS, 0.0);
    r.solver_div_after_max_month.assign(MESH_MONTHS, 0.0);

    for (int m = 0; m < MESH_MONTHS; ++m) {
        const std::size_t offN = static_cast<std::size_t>(m) * n;
        const std::size_t offE = static_cast<std::size_t>(m) * eCount;
        std::vector<double> um(uMonth->begin() + static_cast<std::ptrdiff_t>(offN), uMonth->begin() + static_cast<std::ptrdiff_t>(offN + n));
        std::vector<double> vm(vMonth->begin() + static_cast<std::ptrdiff_t>(offN), vMonth->begin() + static_cast<std::ptrdiff_t>(offN + n));
        std::vector<double> tm(tMonth->begin() + static_cast<std::ptrdiff_t>(offN), tMonth->begin() + static_cast<std::ptrdiff_t>(offN + n));
        std::vector<double> empM;
        const std::vector<double>* empPtr = eMinusP;
        if (eMinusPMonth) { empM.assign(eMinusPMonth->begin() + static_cast<std::ptrdiff_t>(offN), eMinusPMonth->begin() + static_cast<std::ptrdiff_t>(offN + n)); empPtr = &empM; }
        std::vector<std::uint8_t> fm;
        const std::vector<std::uint8_t>* fmPtr = flowMask;
        if (flowMaskMonth) { fm.assign(flowMaskMonth->begin() + static_cast<std::ptrdiff_t>(offN), flowMaskMonth->begin() + static_cast<std::ptrdiff_t>(offN + n)); fmPtr = &fm; }
        auto mr = oceanCirculationCells(g, um, vm, tm, isWaterMask, empPtr, fmPtr, params);
        for (std::size_t i = 0; i < n; ++i) {
            r.u_month[offN+i]=mr.u[i]; r.v_month[offN+i]=mr.v[i]; r.u_wind_month[offN+i]=mr.u_wind[i]; r.v_wind_month[offN+i]=mr.v_wind[i];
            r.u_th_month[offN+i]=mr.u_th[i]; r.v_th_month[offN+i]=mr.v_th[i]; r.t_ocean_month[offN+i]=mr.t_ocean[i]; r.t_anomaly_month[offN+i]=mr.t_anomaly[i];
            r.salinity_ppt_month[offN+i]=mr.salinity_ppt[i]; r.current_kind_month[offN+i]=mr.current_kind[i]; r.phi_month[offN+i]=mr.phi[i];
        }
        for (std::size_t e = 0; e < eCount; ++e) { r.flux_month[offE+e]=mr.flux[e]; r.flux_th_month[offE+e]=mr.flux_th[e]; r.flux_total_month[offE+e]=mr.flux_total[e]; }
        r.solver_iterations_month[m]=mr.solver_iterations; r.solver_converged_month[m]=mr.solver_converged?1:0; r.solver_rel_residual_month[m]=mr.solver_rel_residual;
        r.solver_div_before_max_month[m]=mr.solver_div_before_max; r.solver_div_after_max_month[m]=mr.solver_div_after_max;
    }
    return out;
}

} // namespace riftfall::sgm::climate::ocean
