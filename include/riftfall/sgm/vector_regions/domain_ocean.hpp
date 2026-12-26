#pragma once

// vector_regions/domain_ocean.hpp
// PORT of tools/planet-gen/planetgen/vector_regions/domain_ocean.py (VEC-V3b-5c/5d).
// Additive: surface-ocean transport on arbitrary vector DomainGraph domains.
//
// Scope (exec-w29e, W29e):
// - ocean mask from Domain kind (ocean/shelf) intersected with optional is_water override
//   (inland water / land can NEVER be promoted to ocean).
// - wind stress/forcing via climate::ocean::oceanCirculationMesh (CellGraph, FV solver):
//   divergence-free wind-driven flux (Helmholtz projection per water component),
//   thermohaline density-gradient flux (-k_th*gradient(rho)) on water-water edges,
//   explicit upwind advection + diffusion + relaxation for SST/salinity scalars.
// - hooks: thermohaline_flux (size N speed-add OR size E edge-flux; ONLY when
//   thermohaline=true; edge-flux REPLACES core thermohaline part, no double-count),
//   external_flux (size N or E; ALWAYS applied, including wind-only mode).
// - ice/flow barrier: ice_mask/flow_mask (and monthly) exclude blocked cells from the
//   effective water mask; does NOT modify relief is_water.
// - diagnostics: flux_residual, divergence_before/after, speed mean/max, sst/sal ranges,
//   n_water, n_ocean_domains, mass_conservation, wind_source, temp_source.
// - monthly path (t_month 12xN) -> per-month oceanCirculationMesh; requires ocean.hpp
//   monthly support (present in this repo's climate::ocean).
// - thermohalineFlux(graph, ...) returns edge flux (E) from density gradient.
// - seaIceFieldsDomains / flowMask / iceBridgeMaskDomains / iceFractionDomains wrap
//   climate::ice::seaIceFields (t_month 12xN or tiled from t_sfc/proxy; water mask).
// - divergence/antisymmetryCheck/fluxResidual via climate::solver (meshGraph(toCellGraph)).
//
// [G] Simplifications / notes:
// - No dependency on vector_regions/transport.hpp (parallel slot). Local toCellGraph()
//   builds a climate::CellGraph from DomainGraph (areas, centers, edges) and local
//   divergence/fluxResidual/antisymmetryCheck use climate::solver directly.
// - Python returns dicts; C++ returns typed structs (OceanDomainsResult / SeaIce wrappers
//   return climate::ice::SeaIceFields / masks). Field names mirror Python keys.
// - k_th passed as 1e-12 when thermohaline=false (matches Python) so core wind path is
//   numerically wind-dominated; hook semantics match Python exactly (edge hook replaces
//   thermohaline part: flux_total = wind_flux + th).
// - u_ocean/v_ocean are aliases of u/v (pipeline convenience) as in Python result.
// - fluxResidualSum uses sum(area_i * div_i) (closed-graph conservation) matching
//   transport.flux_residual_sum; mass_conservation is the same value.
// - speed limit is not hard-clamped here (matches Python which asserts <=100 in test but
//   does not clamp); the FV core produces finite speeds.
// - Deterministic: no RNG, no unordered containers affecting output order.

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/ice.hpp"
#include "riftfall/sgm/climate/ocean.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <numeric>

namespace riftfall::sgm::vector_regions {

inline constexpr double OCEAN_EARTH_RADIUS_M = EARTH_RADIUS_M;
inline constexpr int OCEAN_MESH_MONTHS = climate::ocean::MESH_MONTHS;
inline constexpr double OCEAN_MIXED_LAYER_DEFAULT_M = climate::ocean::MIXED_LAYER_M;
inline constexpr double OCEAN_K_TH_DEFAULT = climate::ocean::K_TH_DEFAULT;

struct OceanDiagnostics {
    double flux_residual = 0.0;
    double divergence_before_max = 0.0;
    double divergence_after_max = 0.0;
    double speed_mean = 0.0;
    double speed_max = 0.0;
    double sst_min = 0.0;
    double sst_max = 0.0;
    double salinity_min = 0.0;
    double salinity_max = 0.0;
    int n_water = 0;
    int n_ocean_domains = 0;
    double mass_conservation = 0.0;
    std::string wind_source;
    std::string temp_source;
};

struct OceanDomainsResult {
    // annual
    std::vector<double> u, v;          // total current (aliases u_ocean/v_ocean via accessors)
    std::vector<double> u_wind, v_wind;
    std::vector<double> u_th, v_th;
    std::vector<double> flux;          // wind-only edge flux (E)
    std::vector<double> flux_th;       // edge (E)
    std::vector<double> flux_total;    // edge (E)
    std::vector<double> phi;           // (N)
    std::vector<double> t_ocean;       // sst (N)
    std::vector<double> t_anomaly;     // (N)
    std::vector<std::uint8_t> current_kind; // (N)
    std::vector<double> salinity_ppt;  // (N)
    std::vector<double> e_minus_p_kgm2; // (N)
    double mixed_layer_m = OCEAN_MIXED_LAYER_DEFAULT_M;
    double heat_layer_m = climate::ocean::HEAT_LAYER_M;
    std::vector<int> component_labels; // (N), -1 for non-water
    std::vector<int> component_sizes;
    // masks
    std::vector<std::uint8_t> water_mask; // effective (ocean & flow)
    std::vector<std::uint8_t> ocean_mask; // base ocean kind mask
    std::vector<std::uint8_t> is_water;   // == water_mask (alias)
    std::vector<double> speed;            // (N)
    // solver/advection diagnostics
    int solver_iterations = 0;
    double solver_rel_residual = 0.0;
    bool solver_converged = true;
    double solver_rhs_mean = 0.0;
    double solver_div_before_max = 0.0;
    double solver_div_after_max = 0.0;
    int advection_substeps = 0;
    double advection_cfl = 0.0;

    OceanDiagnostics diagnostics;

    // monthly (flat month-major: m*N + i, or m*E + e)
    bool has_monthly = false;
    std::vector<double> u_month, v_month, u_wind_month, v_wind_month, u_th_month, v_th_month;
    std::vector<double> t_ocean_month, sst_month, t_anomaly_month, salinity_ppt_month;
    std::vector<double> flux_month, flux_th_month, flux_total_month, phi_month;
    std::vector<std::uint8_t> current_kind_month;
    std::vector<int> solver_iterations_month;
    std::vector<std::uint8_t> solver_converged_month;
    std::vector<double> solver_rel_residual_month;
    std::vector<double> solver_div_before_max_month;
    std::vector<double> solver_div_after_max_month;

    // aliases
    const std::vector<double>& u_ocean() const { return u; }
    const std::vector<double>& v_ocean() const { return v; }
    const std::vector<double>& sst() const { return t_ocean; }
};

struct OceanDomainsOptions {
    // inputs (nullptr/empty = default as in Python)
    const std::vector<double>* u_wind = nullptr;
    const std::vector<double>* v_wind = nullptr;
    const std::vector<double>* t_sfc = nullptr;
    const std::vector<std::uint8_t>* is_water = nullptr; // override mask (intersected with ocean kind)
    const std::vector<double>* lat_deg = nullptr;
    const std::vector<double>* lon_deg = nullptr;
    const std::vector<double>* height_m = nullptr;
    double mixed_layer_m = OCEAN_MIXED_LAYER_DEFAULT_M;
    double salinity_ppt = climate::ocean::SALINITY_REF_PPT;
    double e_minus_p_kgm2 = 0.0; // scalar broadcast if e_minus_p_vec null
    const std::vector<double>* e_minus_p_vec = nullptr; // (N) overrides scalar
    int steps = climate::ocean::STEPS_DEFAULT;
    double dt_seconds = climate::ocean::DT_SECONDS;
    double relax_seconds = climate::ocean::RELAX_SECONDS;
    double diffusivity_m2s = climate::ocean::DIFFUSIVITY_M2S;
    double k_th = OCEAN_K_TH_DEFAULT;
    double friction_rate = climate::ocean::FRICTION_RATE_PER_S;
    double solver_tol = 1e-10;
    int solver_max_iter = 2000;
    std::string solver_preconditioner = "jacobi";
    const std::vector<std::uint8_t>* flow_mask = nullptr;
    const std::vector<std::uint8_t>* ice_mask = nullptr; // alias of flow_mask (takes precedence)
    bool thermohaline = false;
    const std::vector<double>* thermohaline_flux = nullptr; // size N or E
    const std::vector<double>* external_flux = nullptr;     // size N or E
    // monthly
    const std::vector<double>* t_month = nullptr; // 12*N
    const std::vector<double>* u_month = nullptr; // 12*N
    const std::vector<double>* v_month = nullptr; // 12*N
    const std::vector<double>* e_minus_p_month = nullptr; // 12*N
    const std::vector<std::uint8_t>* flow_mask_month = nullptr; // 12*N
    const std::vector<std::uint8_t>* ice_mask_month = nullptr;  // 12*N
};

namespace detail {

inline std::vector<std::uint8_t> coerceOceanWater(const DomainGraph& g, const std::vector<std::uint8_t>* isWaterOverride) {
    const std::size_t n = g.domains.size();
    std::vector<std::uint8_t> base(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::string& k = g.domains[i].kind;
        base[i] = (k == "ocean" || k == "shelf") ? 1 : 0;
    }
    if (isWaterOverride == nullptr) return base;
    if (isWaterOverride->size() == 1) {
        const std::uint8_t v = (*isWaterOverride)[0] ? 1 : 0;
        for (std::size_t i = 0; i < n; ++i) base[i] = (base[i] && v) ? 1 : 0;
        return base;
    }
    if (isWaterOverride->size() != n) throw std::invalid_argument("is_water shape mismatch");
    for (std::size_t i = 0; i < n; ++i) base[i] = (base[i] && (*isWaterOverride)[i]) ? 1 : 0;
    return base;
}

inline std::vector<double> deriveHeight(const DomainGraph& g, const std::vector<double>* heightM) {
    const std::size_t n = g.domains.size();
    if (heightM != nullptr) {
        if (heightM->size() == 1) return std::vector<double>(n, (*heightM)[0]);
        if (heightM->size() != n) throw std::invalid_argument("height_m shape mismatch");
        for (double v : *heightM) if (!climate::isFinite(v)) throw std::invalid_argument("height_m contains NaN/inf");
        return *heightM;
    }
    std::vector<double> vals(n, 0.0);
    bool has = false;
    for (std::size_t i = 0; i < n; ++i) {
        const Domain& d = g.domains[i];
        if (d.elevation_mean_m.has_value()) { vals[i] = *d.elevation_mean_m; has = true; }
        else if (d.elevation_min_m.has_value() && d.elevation_max_m.has_value()) {
            vals[i] = (*d.elevation_min_m + *d.elevation_max_m) * 0.5; has = true;
        } else {
            vals[i] = 0.0;
        }
    }
    if (!has) return std::vector<double>(); // signal "none"
    return vals;
}

inline std::vector<double> proxyTemperature(const std::vector<double>& latDeg, const std::vector<double>* heightM) {
    std::vector<double> t(latDeg.size(), 0.0);
    const bool hasH = (heightM != nullptr && !heightM->empty());
    for (std::size_t i = 0; i < latDeg.size(); ++i) {
        const double latRad = latDeg[i] * climate::kDegToRad;
        t[i] = 20.0 * std::cos(latRad);
        if (hasH) t[i] -= ((*heightM)[i] / 1000.0) * 6.5;
    }
    return t;
}

inline void proxyWind(const std::vector<double>& latDeg, std::vector<double>& u, std::vector<double>& v) {
    u.assign(latDeg.size(), 0.0);
    v.assign(latDeg.size(), 0.0);
    for (std::size_t i = 0; i < latDeg.size(); ++i) {
        u[i] = 5.0 * std::cos(latDeg[i] * climate::kDegToRad);
        v[i] = 0.0;
    }
}

inline std::vector<std::uint8_t> normalizeFlowMask(const std::vector<std::uint8_t>* flowMask, std::size_t n, const char* name) {
    if (flowMask == nullptr) return std::vector<std::uint8_t>();
    if (flowMask->size() == 1) return std::vector<std::uint8_t>(n, (*flowMask)[0] ? 1 : 0);
    if (flowMask->size() != n) throw std::invalid_argument(std::string(name) + " shape mismatch");
    std::vector<std::uint8_t> out(n, 0);
    for (std::size_t i = 0; i < n; ++i) out[i] = (*flowMask)[i] ? 1 : 0;
    return out;
}

inline std::vector<std::uint8_t> normalizeFlowMaskMonth(const std::vector<std::uint8_t>* flowMaskMonth, std::size_t n, const char* name) {
    if (flowMaskMonth == nullptr) return std::vector<std::uint8_t>();
    const std::size_t expected = static_cast<std::size_t>(OCEAN_MESH_MONTHS) * n;
    if (flowMaskMonth->size() != expected) throw std::invalid_argument(std::string(name) + ": expected (12,N)");
    std::vector<std::uint8_t> out(expected, 0);
    for (std::size_t i = 0; i < expected; ++i) out[i] = (*flowMaskMonth)[i] ? 1 : 0;
    return out;
}

inline std::vector<double> broadcastScalarOrVec(double scalar, const std::vector<double>* vec, std::size_t n, const char* name) {
    if (vec != nullptr) {
        if (vec->size() == 1) return std::vector<double>(n, (*vec)[0]);
        if (vec->size() != n) throw std::invalid_argument(std::string(name) + " shape mismatch");
        for (double v : *vec) if (!climate::isFinite(v)) throw std::invalid_argument(std::string(name) + " contains NaN/inf");
        return *vec;
    }
    if (!climate::isFinite(scalar)) throw std::invalid_argument(std::string(name) + " contains NaN/inf");
    return std::vector<double>(n, scalar);
}

} // namespace detail


// toCellGraph: use domain_graph.hpp toCellGraph (already defined)

// Divergence of edge flux on a DomainGraph (solver). Returns (N).
inline std::vector<double> oceanDivergence(const DomainGraph& g, const std::vector<double>& flux) {
    const auto cg = ::riftfall::sgm::vector_regions::toCellGraph(g);
    const auto ops = climate::meshGraph(cg);
    return climate::divergence(ops, flux);
}

inline bool oceanAntisymmetryCheck(const DomainGraph& g, const std::vector<double>& flux) {
    std::vector<double> neg(flux.size(), 0.0);
    for (std::size_t i = 0; i < flux.size(); ++i) neg[i] = -flux[i];
    const auto d1 = oceanDivergence(g, flux);
    const auto d2 = oceanDivergence(g, neg);
    if (d1.size() != d2.size()) return false;
    for (std::size_t i = 0; i < d1.size(); ++i) {
        if (std::abs(d1[i] + d2[i]) > 1e-9 * (1.0 + std::abs(d1[i]) + std::abs(d2[i]))) return false;
    }
    return true;
}

inline double oceanFluxResidualSum(const DomainGraph& g, const std::vector<double>& flux) {
    const auto div = oceanDivergence(g, flux);
    double s = 0.0;
    for (std::size_t i = 0; i < g.domains.size() && i < div.size(); ++i) s += g.domains[i].area_m2 * div[i];
    return s;
}

// Alias matching Python name style.
inline double fluxResidual(const DomainGraph& g, const std::vector<double>& flux) { return oceanFluxResidualSum(g, flux); }

inline std::vector<std::uint8_t> oceanWaterMask(const DomainGraph& g, const std::vector<std::uint8_t>* isWaterOverride = nullptr) {
    return detail::coerceOceanWater(g, isWaterOverride);
}

// Thermohaline edge flux from density gradient (SST + salinity). (E) edges.
// flux_th = -k_th * gradient(rho) on water-water edges, 0 elsewhere.
inline std::vector<double> thermohalineFlux(const DomainGraph& g,
                                            const std::vector<double>* tSfc = nullptr,
                                            const std::vector<double>* salinityPpt = nullptr,
                                            const std::vector<std::uint8_t>* isWaterOverride = nullptr,
                                            const std::vector<std::uint8_t>* waterMaskOverride = nullptr,
                                            double kTh = OCEAN_K_TH_DEFAULT,
                                            const std::vector<double>* latDeg = nullptr,
                                            const std::vector<std::uint8_t>* flowMask = nullptr) {
    const std::size_t n = g.domains.size();
    std::vector<double> lat(n, 0.0);
    if (latDeg != nullptr) {
        if (latDeg->size() != n) throw std::invalid_argument("lat_deg shape mismatch");
        for (double v : *latDeg) if (!climate::isFinite(v)) throw std::invalid_argument("lat_deg contains NaN/inf");
        lat = *latDeg;
    } else {
        for (std::size_t i = 0; i < n; ++i) lat[i] = g.domains[i].centroid_lat;
    }
    std::vector<std::uint8_t> water;
    if (waterMaskOverride != nullptr) {
        if (waterMaskOverride->size() == 1) water.assign(n, (*waterMaskOverride)[0] ? 1 : 0);
        else if (waterMaskOverride->size() == n) { water = *waterMaskOverride; for (auto& v: water) v = v?1:0; }
        else throw std::invalid_argument("water_mask shape mismatch");
    } else {
        water = detail::coerceOceanWater(g, isWaterOverride);
    }
    const auto fm = detail::normalizeFlowMask(flowMask, n, "flow_mask");
    if (!fm.empty()) for (std::size_t i = 0; i < n; ++i) water[i] = (water[i] && fm[i]) ? 1 : 0;

    // temperature
    std::vector<double> tArr(n, 0.0);
    if (tSfc == nullptr) {
        tArr = detail::proxyTemperature(lat, nullptr);
    } else {
        if (tSfc->size() == 1) tArr.assign(n, (*tSfc)[0]);
        else if (tSfc->size() == n) tArr = *tSfc;
        else throw std::invalid_argument("t_sfc shape mismatch");
        for (double v : tArr) if (!climate::isFinite(v)) throw std::invalid_argument("t_sfc contains NaN/inf");
    }
    // salinity
    std::vector<double> salArr(n, climate::ocean::SALINITY_REF_PPT);
    if (salinityPpt != nullptr) {
        if (salinityPpt->size() == 1) salArr.assign(n, (*salinityPpt)[0]);
        else if (salinityPpt->size() == n) salArr = *salinityPpt;
        else throw std::invalid_argument("salinity_ppt shape mismatch");
        for (double v : salArr) if (!climate::isFinite(v)) throw std::invalid_argument("salinity_ppt contains NaN/inf");
    }
    // density
    std::vector<double> rho(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) rho[i] = climate::ocean::densityWater(tArr[i], salArr[i]);

    const double kt = kTh;
    if (!(climate::isFinite(kt) && kt > 0.0)) throw std::invalid_argument("k_th must be finite and > 0");
    const auto cg = ::riftfall::sgm::vector_regions::toCellGraph(g);
    const auto grad = climate::gradient(cg, rho); // flux-form conductance*(b-a), size E
    std::vector<double> flux(grad.size(), 0.0);
    for (std::size_t e = 0; e < grad.size(); ++e) flux[e] = -kt * grad[e];
    // zero non-water-water edges
    for (std::size_t e = 0; e < flux.size(); ++e) {
        const std::size_t a = static_cast<std::size_t>(cg.edge_a[e]);
        const std::size_t b = static_cast<std::size_t>(cg.edge_b[e]);
        if (!(water[a] && water[b])) flux[e] = 0.0;
    }
    for (double v : flux) if (!climate::isFinite(v)) throw std::invalid_argument("thermohaline_flux contains NaN/inf");
    return flux;
}

inline std::vector<double> computeThermohalineFlux(const DomainGraph& g,
                                                   const std::vector<double>* tSfc = nullptr,
                                                   const std::vector<double>* salinityPpt = nullptr,
                                                   const std::vector<std::uint8_t>* isWaterOverride = nullptr,
                                                   double kTh = OCEAN_K_TH_DEFAULT) {
    return thermohalineFlux(g, tSfc, salinityPpt, isWaterOverride, nullptr, kTh, nullptr, nullptr);
}

inline OceanDomainsResult oceanCirculationDomains(const DomainGraph& g, const OceanDomainsOptions& opt = OceanDomainsOptions{}) {
    const std::size_t n = g.domains.size();
    // lat/lon
    std::vector<double> lat(n, 0.0), lon(n, 0.0);
    if (opt.lat_deg != nullptr) {
        if (opt.lat_deg->size() != n) throw std::invalid_argument("lat_deg shape mismatch");
        lat = *opt.lat_deg;
    } else {
        for (std::size_t i = 0; i < n; ++i) lat[i] = g.domains[i].centroid_lat;
    }
    if (opt.lon_deg != nullptr) {
        if (opt.lon_deg->size() != n) throw std::invalid_argument("lon_deg shape mismatch");
        lon = *opt.lon_deg;
    } else {
        for (std::size_t i = 0; i < n; ++i) lon[i] = g.domains[i].centroid_lon;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!climate::isFinite(lat[i]) || !climate::isFinite(lon[i])) throw std::invalid_argument("lat/lon non-finite");
    }

    const auto waterBase = detail::coerceOceanWater(g, opt.is_water);
    const auto heightArr = detail::deriveHeight(g, opt.height_m);

    // temperature
    std::vector<double> tArr(n, 0.0);
    std::string tempSource;
    if (opt.t_sfc == nullptr) {
        const std::vector<double>* hptr = heightArr.empty() ? nullptr : &heightArr;
        tArr = detail::proxyTemperature(lat, hptr);
        tempSource = "latitude-proxy";
    } else {
        if (opt.t_sfc->size() != n) throw std::invalid_argument("t_sfc shape mismatch");
        tArr = *opt.t_sfc;
        for (double v : tArr) if (!climate::isFinite(v)) throw std::invalid_argument("t_sfc contains NaN/inf");
        tempSource = "provided";
    }

    // wind
    std::vector<double> uw(n, 0.0), vw(n, 0.0);
    std::string windSource;
    if (opt.u_wind == nullptr && opt.v_wind == nullptr) {
        detail::proxyWind(lat, uw, vw);
        windSource = "latitude-proxy";
    } else if (opt.u_wind == nullptr || opt.v_wind == nullptr) {
        throw std::invalid_argument("u_wind and v_wind must both be provided or both None");
    } else {
        if (opt.u_wind->size() != n || opt.v_wind->size() != n) throw std::invalid_argument("u_wind/v_wind shape mismatch");
        uw = *opt.u_wind; vw = *opt.v_wind;
        for (std::size_t i = 0; i < n; ++i) if (!climate::isFinite(uw[i]) || !climate::isFinite(vw[i])) throw std::invalid_argument("u_wind/v_wind contains NaN/inf");
        windSource = "provided";
    }

    // effective flow mask (ice hook precedence)
    const std::vector<std::uint8_t>* fmSrc = (opt.ice_mask != nullptr) ? opt.ice_mask : opt.flow_mask;
    const auto flow = detail::normalizeFlowMask(fmSrc, n, "flow_mask");
    std::vector<std::uint8_t> waterEff(n, 0);
    if (!flow.empty()) {
        for (std::size_t i = 0; i < n; ++i) waterEff[i] = (waterBase[i] && flow[i]) ? 1 : 0;
    } else {
        waterEff = waterBase;
    }

    // mixed layer clamp
    double ml = opt.mixed_layer_m;
    if (!climate::isFinite(ml)) throw std::invalid_argument("mixed_layer_m must be finite");
    ml = std::clamp(ml, 1.0, 1.0e4);

    const double sal = opt.salinity_ppt;
    if (!(climate::isFinite(sal) && sal > 0.0)) throw std::invalid_argument("salinity_ppt must be finite and > 0");

    const int stepsV = opt.steps;
    const double dtV = opt.dt_seconds;
    const double relaxV = opt.relax_seconds;
    const double diffV = opt.diffusivity_m2s;
    const double fricV = opt.friction_rate;
    const double kthV = opt.thermohaline ? opt.k_th : 1.0e-12;

    const auto emp = detail::broadcastScalarOrVec(opt.e_minus_p_kgm2, opt.e_minus_p_vec, n, "e_minus_p_kgm2");

    // monthly
    const bool monthly = (opt.t_month != nullptr);
    std::vector<double> tMonth;
    std::vector<double> uMonth;
    std::vector<double> vMonth;
    std::vector<double> empMonth;
    std::vector<std::uint8_t> flowMonth;
    const std::vector<double>* tMonthPtr = nullptr;
    const std::vector<double>* uMonthPtr = nullptr;
    const std::vector<double>* vMonthPtr = nullptr;
    const std::vector<double>* empMonthPtr = nullptr;
    const std::vector<std::uint8_t>* flowMonthPtr = nullptr;

    if (monthly) {
        const std::size_t expected = static_cast<std::size_t>(OCEAN_MESH_MONTHS) * n;
        if (opt.t_month->size() != expected) throw std::invalid_argument("t_month shape mismatch");
        tMonth = *opt.t_month;
        for (double v : tMonth) if (!climate::isFinite(v)) throw std::invalid_argument("t_month contains NaN/inf");
        tMonthPtr = &tMonth;
        if (opt.u_month == nullptr && opt.v_month == nullptr) {
            uMonth.assign(expected, 0.0);
            vMonth.assign(expected, 0.0);
        } else {
            if (opt.u_month == nullptr || opt.v_month == nullptr) throw std::invalid_argument("u_month and v_month must both be provided");
            if (opt.u_month->size() != expected || opt.v_month->size() != expected) throw std::invalid_argument("u_month/v_month shape mismatch");
            uMonth = *opt.u_month; vMonth = *opt.v_month;
            for (std::size_t i = 0; i < expected; ++i) if (!climate::isFinite(uMonth[i]) || !climate::isFinite(vMonth[i])) throw std::invalid_argument("u_month/v_month contains NaN/inf");
        }
        uMonthPtr = &uMonth; vMonthPtr = &vMonth;
        if (opt.e_minus_p_month != nullptr) {
            if (opt.e_minus_p_month->size() != expected) throw std::invalid_argument("e_minus_p_month shape mismatch");
            empMonth = *opt.e_minus_p_month;
            for (double v : empMonth) if (!climate::isFinite(v)) throw std::invalid_argument("e_minus_p_month contains NaN/inf");
            empMonthPtr = &empMonth;
        }
        const std::vector<std::uint8_t>* fmMonthSrc = (opt.ice_mask_month != nullptr) ? opt.ice_mask_month : opt.flow_mask_month;
        flowMonth = detail::normalizeFlowMaskMonth(fmMonthSrc, n, "flow_mask_month");
        if (!flowMonth.empty()) flowMonthPtr = &flowMonth;
    }

    climate::ocean::MeshOceanParams mp;
    mp.radius = g.radius_m;
    mp.steps = stepsV;
    mp.dtSeconds = dtV;
    mp.relaxSeconds = relaxV;
    mp.diffusivityM2s = diffV;
    mp.kTh = kthV;
    mp.salinityPpt = sal;
    mp.frictionRate = fricV;
    mp.mixedLayerM = ml;
    mp.solverTol = opt.solver_tol;
    mp.solverMaxIter = opt.solver_max_iter;
    mp.solverPreconditioner = opt.solver_preconditioner;

    const auto cg = ::riftfall::sgm::vector_regions::toCellGraph(g);
    const std::vector<std::uint8_t>* flowPtr = flow.empty() ? nullptr : &flow;
    const std::vector<std::uint8_t>* flowMonthPtrFinal = flowMonthPtr;

    climate::ocean::OceanMeshMonthlyResult mr =
        climate::ocean::oceanCirculationMesh(cg, uw, vw, tArr, waterEff, &emp, flowPtr,
                                              uMonthPtr, vMonthPtr, tMonthPtr, empMonthPtr, flowMonthPtrFinal, mp);


    auto& base = mr.annual;
    const std::size_t eCount = static_cast<std::size_t>(cg.nEdges());

    // hooks (annual) - match Python domain_ocean semantics
    std::vector<double> uTotal = base.u;
    std::vector<double> vTotal = base.v;
    std::vector<double> fluxTotal = base.flux_total.empty() ? base.flux : base.flux_total;

    if (opt.thermohaline && opt.thermohaline_flux != nullptr) {
        const auto& th = *opt.thermohaline_flux;
        if (th.size() == 1) {
            const double tv = th[0];
            for (std::size_t i = 0; i < n; ++i) { uTotal[i] = waterEff[i] ? (uTotal[i] + tv) : 0.0; }
        } else if (th.size() == n) {
            for (std::size_t i = 0; i < n; ++i) {
                if (!climate::isFinite(th[i])) throw std::invalid_argument("thermohaline_flux contains NaN/inf");
            }
            for (std::size_t i = 0; i < n; ++i) { uTotal[i] = waterEff[i] ? (uTotal[i] + th[i]) : 0.0; }
        } else if (th.size() == eCount) {
            for (double v : th) if (!climate::isFinite(v)) throw std::invalid_argument("thermohaline_flux contains NaN/inf");
            // Replace thermohaline part (no double-count): wind flux + th
            fluxTotal = base.flux;
            for (std::size_t e = 0; e < eCount; ++e) fluxTotal[e] += th[e];
        } else {
            throw std::invalid_argument("thermohaline_flux shape mismatch");
        }
    }

    if (opt.external_flux != nullptr) {
        const auto& ef = *opt.external_flux;
        if (ef.size() == 1) {
            const double ev = ef[0];
            for (std::size_t i = 0; i < n; ++i) { uTotal[i] = waterEff[i] ? (uTotal[i] + ev) : 0.0; }
        } else if (ef.size() == n) {
            for (double v : ef) if (!climate::isFinite(v)) throw std::invalid_argument("external_flux contains NaN/inf");
            for (std::size_t i = 0; i < n; ++i) { uTotal[i] = waterEff[i] ? (uTotal[i] + ef[i]) : 0.0; }
        } else if (ef.size() == eCount) {
            for (double v : ef) if (!climate::isFinite(v)) throw std::invalid_argument("external_flux contains NaN/inf");
            if (fluxTotal.size() != eCount) fluxTotal.assign(eCount, 0.0);
            for (std::size_t e = 0; e < eCount; ++e) fluxTotal[e] += ef[e];
        } else {
            throw std::invalid_argument("external_flux shape mismatch");
        }
    }

    // wind-only zeroing: zero non-water cells, never wipe hook additions
    for (std::size_t i = 0; i < n; ++i) {
        if (!waterEff[i]) { uTotal[i] = 0.0; vTotal[i] = 0.0; }
    }

    OceanDomainsResult out;
    out.u = uTotal;
    out.v = vTotal;
    out.u_wind = base.u_wind;
    out.v_wind = base.v_wind;
    out.u_th = base.u_th;
    out.v_th = base.v_th;
    out.flux = base.flux;
    out.flux_th = base.flux_th;
    out.flux_total = fluxTotal;
    out.phi = base.phi;
    out.t_ocean = base.t_ocean;
    out.t_anomaly = base.t_anomaly;
    out.current_kind = base.current_kind;
    out.salinity_ppt = base.salinity_ppt;
    out.e_minus_p_kgm2 = base.e_minus_p_kgm2;
    out.mixed_layer_m = ml; // clamped (Python returns clamped)
    out.heat_layer_m = base.heat_layer_m;
    out.component_labels = base.component_labels;
    out.component_sizes = base.component_sizes;
    out.water_mask = waterEff;
    out.ocean_mask = waterBase;
    out.is_water = waterEff;
    out.solver_iterations = base.solver_iterations;
    out.solver_rel_residual = base.solver_rel_residual;
    out.solver_converged = base.solver_converged;
    out.solver_rhs_mean = base.solver_rhs_mean;
    out.solver_div_before_max = base.solver_div_before_max;
    out.solver_div_after_max = base.solver_div_after_max;
    out.advection_substeps = base.advection_substeps;
    out.advection_cfl = base.advection_cfl;

    // speed
    out.speed.assign(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) out.speed[i] = std::hypot(out.u[i], out.v[i]);

    // diagnostics
    const auto divAfter = oceanDivergence(g, out.flux); // wind flux divergence (matches Python: divergence(g, flux))
    double divAfterMax = 0.0;
    for (std::size_t i = 0; i < divAfter.size(); ++i) {
        if (waterEff[i]) divAfterMax = std::max(divAfterMax, std::abs(divAfter[i]));
        else if (!waterBase.empty()) { /* ignore non-water */ }
    }
    // if no water cells, max over all
    if (std::none_of(waterEff.begin(), waterEff.end(), [](std::uint8_t v){return v!=0;})) {
        for (double v : divAfter) divAfterMax = std::max(divAfterMax, std::abs(v));
    }
    double speedSum = 0.0; double speedMax = 0.0; int speedN = 0;
    double sstMin = 0.0, sstMax = 0.0; bool sstInit = false;
    double salMin = sal, salMax = sal; bool salInit = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (waterEff[i]) {
            speedSum += out.speed[i]; speedMax = std::max(speedMax, out.speed[i]); speedN++;
            const double sst = out.t_ocean[i];
            if (!sstInit) { sstMin = sstMax = sst; sstInit = true; } else { sstMin = std::min(sstMin, sst); sstMax = std::max(sstMax, sst); }
            const double sv = out.salinity_ppt[i];
            if (!salInit) { salMin = salMax = sv; salInit = true; } else { salMin = std::min(salMin, sv); salMax = std::max(salMax, sv); }
        }
    }
    if (speedN == 0) { for (double v : out.speed) { speedSum += v; speedMax = std::max(speedMax, v); speedN++; } }
    if (!sstInit) { for (double v : out.t_ocean) { if(!sstInit){sstMin=sstMax=v; sstInit=true;} else {sstMin=std::min(sstMin,v); sstMax=std::max(sstMax,v);} } }
    if (!salInit) { for (double v : out.salinity_ppt) { if(!salInit){salMin=salMax=v; salInit=true;} else {salMin=std::min(salMin,v); salMax=std::max(salMax,v);} } }

    out.diagnostics.flux_residual = oceanFluxResidualSum(g, out.flux);
    out.diagnostics.divergence_before_max = base.solver_div_before_max;
    out.diagnostics.divergence_after_max = (base.solver_div_after_max > 0.0 ? base.solver_div_after_max : divAfterMax);
    out.diagnostics.speed_mean = (speedN > 0) ? (speedSum / static_cast<double>(speedN)) : 0.0;
    out.diagnostics.speed_max = speedMax;
    out.diagnostics.sst_min = sstInit ? sstMin : 0.0;
    out.diagnostics.sst_max = sstInit ? sstMax : 0.0;
    out.diagnostics.salinity_min = salInit ? salMin : sal;
    out.diagnostics.salinity_max = salInit ? salMax : sal;
    out.diagnostics.n_water = static_cast<int>(std::count(waterEff.begin(), waterEff.end(), (std::uint8_t)1));
    out.diagnostics.n_ocean_domains = static_cast<int>(std::count(waterBase.begin(), waterBase.end(), (std::uint8_t)1));
    out.diagnostics.mass_conservation = out.diagnostics.flux_residual;
    out.diagnostics.wind_source = windSource;
    out.diagnostics.temp_source = tempSource;

    // monthly pass-through
    if (mr.hasMonthly) {
        out.has_monthly = true;
        out.u_month = mr.u_month; out.v_month = mr.v_month;
        out.u_wind_month = mr.u_wind_month; out.v_wind_month = mr.v_wind_month;
        out.u_th_month = mr.u_th_month; out.v_th_month = mr.v_th_month;
        out.t_ocean_month = mr.t_ocean_month; out.sst_month = mr.t_ocean_month;
        out.t_anomaly_month = mr.t_anomaly_month;
        out.salinity_ppt_month = mr.salinity_ppt_month;
        out.flux_month = mr.flux_month; out.flux_th_month = mr.flux_th_month; out.flux_total_month = mr.flux_total_month;
        out.phi_month = mr.phi_month;
        out.current_kind_month = mr.current_kind_month;
        out.solver_iterations_month = mr.solver_iterations_month;
        out.solver_converged_month = mr.solver_converged_month;
        out.solver_rel_residual_month = mr.solver_rel_residual_month;
        out.solver_div_before_max_month = mr.solver_div_before_max_month;
        out.solver_div_after_max_month = mr.solver_div_after_max_month;
    }

    return out;
}

// --- Sea ice wrappers on DomainGraph (climate::ice) ---

struct SeaIceDomainsOptions {
    const std::vector<double>* t_month = nullptr; // 12*N
    const std::vector<double>* t_sfc = nullptr;   // N (tiled to 12 months)
    const std::vector<std::uint8_t>* is_water = nullptr;
    const climate::ice::SeaIceConfig* cfg = nullptr;
    double month_days = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT;
    const std::vector<std::vector<int>>* adjacency = nullptr;
    bool annual = true;
    int month = -1; // if >=0, select specific month
};

inline std::vector<std::uint8_t> oceanMaskForIce(const DomainGraph& g, const std::vector<std::uint8_t>* isWaterOverride) {
    return detail::coerceOceanWater(g, isWaterOverride);
}

inline std::vector<double> tMonthFromInputs(const DomainGraph& g,
                                            const std::vector<double>* tMonth,
                                            const std::vector<double>* tSfc) {
    const std::size_t n = g.domains.size();
    const std::size_t expected = static_cast<std::size_t>(OCEAN_MESH_MONTHS) * n;
    if (tMonth != nullptr) {
        if (tMonth->size() != expected) throw std::invalid_argument("t_month shape mismatch");
        for (double v : *tMonth) if (!climate::isFinite(v)) throw std::invalid_argument("t_month contains NaN/inf");
        return *tMonth;
    }
    std::vector<double> tArr(n, 0.0);
    if (tSfc == nullptr) {
        std::vector<double> lat(n, 0.0);
        for (std::size_t i = 0; i < n; ++i) lat[i] = g.domains[i].centroid_lat;
        tArr = detail::proxyTemperature(lat, nullptr);
    } else {
        if (tSfc->size() == 1) tArr.assign(n, (*tSfc)[0]);
        else if (tSfc->size() == n) tArr = *tSfc;
        else throw std::invalid_argument("t_sfc shape mismatch");
        for (double v : tArr) if (!climate::isFinite(v)) throw std::invalid_argument("t_sfc contains NaN/inf");
    }
    std::vector<double> tm(expected, 0.0);
    for (int m = 0; m < OCEAN_MESH_MONTHS; ++m) {
        for (std::size_t i = 0; i < n; ++i) tm[static_cast<std::size_t>(m) * n + i] = tArr[i];
    }
    return tm;
}

inline climate::ice::SeaIceFields seaIceFieldsDomains(const DomainGraph& g,
                                                      const std::vector<double>* tMonth = nullptr,
                                                      const std::vector<double>* tSfc = nullptr,
                                                      const std::vector<std::uint8_t>* isWater = nullptr,
                                                      const climate::ice::SeaIceConfig* cfg = nullptr,
                                                      double monthDays = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT,
                                                      const std::vector<std::vector<int>>* adjacency = nullptr) {
    const auto tm = tMonthFromInputs(g, tMonth, tSfc);
    const auto water = oceanMaskForIce(g, isWater);
    climate::ice::SeaIceConfig c;
    if (cfg != nullptr) c = *cfg;
    return climate::ice::seaIceFields(tm, water, c, monthDays, adjacency);
}

inline climate::ice::SeaIceFields seaIceFieldsDomains(const DomainGraph& g, const SeaIceDomainsOptions& opt) {
    return seaIceFieldsDomains(g, opt.t_month, opt.t_sfc, opt.is_water, opt.cfg, opt.month_days, opt.adjacency);
}

inline std::vector<std::uint8_t> flowMask(const DomainGraph& g,
                                          const std::vector<double>* tMonth = nullptr,
                                          const std::vector<double>* tSfc = nullptr,
                                          const std::vector<std::uint8_t>* isWater = nullptr,
                                          const climate::ice::SeaIceConfig* cfg = nullptr,
                                          double monthDays = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT,
                                          const std::vector<std::vector<int>>* adjacency = nullptr,
                                          bool annual = true,
                                          int month = -1) {
    const auto res = seaIceFieldsDomains(g, tMonth, tSfc, isWater, cfg, monthDays, adjacency);
    if (annual) return res.flow_mask_annual;
    if (month < 0) return res.flow_mask_month;
    const std::size_t n = g.domains.size();
    if (month >= OCEAN_MESH_MONTHS) throw std::invalid_argument("month out of range");
    std::vector<std::uint8_t> out(n, 0);
    for (std::size_t i = 0; i < n; ++i) out[i] = res.flow_mask_month[static_cast<std::size_t>(month) * n + i];
    return out;
}

inline std::vector<std::uint8_t> flowMask(const DomainGraph& g, const SeaIceDomainsOptions& opt) {
    return flowMask(g, opt.t_month, opt.t_sfc, opt.is_water, opt.cfg, opt.month_days, opt.adjacency, opt.annual, opt.month);
}

inline std::vector<std::uint8_t> iceMask(const DomainGraph& g,
                                         const std::vector<double>* tMonth = nullptr,
                                         const std::vector<double>* tSfc = nullptr,
                                         const std::vector<std::uint8_t>* isWater = nullptr,
                                         const climate::ice::SeaIceConfig* cfg = nullptr,
                                         double monthDays = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT,
                                         const std::vector<std::vector<int>>* adjacency = nullptr,
                                         bool annual = true,
                                         int month = -1) {
    return flowMask(g, tMonth, tSfc, isWater, cfg, monthDays, adjacency, annual, month);
}

inline std::vector<std::uint8_t> iceBridgeMaskDomains(const DomainGraph& g,
                                                      const std::vector<double>* tMonth = nullptr,
                                                      const std::vector<double>* tSfc = nullptr,
                                                      const std::vector<std::uint8_t>* isWater = nullptr,
                                                      const climate::ice::SeaIceConfig* cfg = nullptr,
                                                      double monthDays = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT,
                                                      const std::vector<std::vector<int>>* adjacency = nullptr,
                                                      bool annual = true,
                                                      int month = -1) {
    const auto res = seaIceFieldsDomains(g, tMonth, tSfc, isWater, cfg, monthDays, adjacency);
    if (annual) return res.ice_bridge_mask_annual;
    const std::size_t n = g.domains.size();
    if (month < 0) return res.ice_bridge_mask; // 12*N
    if (month >= OCEAN_MESH_MONTHS) throw std::invalid_argument("month out of range");
    std::vector<std::uint8_t> out(n, 0);
    for (std::size_t i = 0; i < n; ++i) out[i] = res.ice_bridge_mask[static_cast<std::size_t>(month) * n + i];
    return out;
}

inline std::vector<double> iceFractionDomains(const DomainGraph& g,
                                              const std::vector<double>* tMonth = nullptr,
                                              const std::vector<double>* tSfc = nullptr,
                                              const std::vector<std::uint8_t>* isWater = nullptr,
                                              const climate::ice::SeaIceConfig* cfg = nullptr,
                                              double monthDays = climate::ice::SEA_ICE_MONTH_DAYS_DEFAULT,
                                              const std::vector<std::vector<int>>* adjacency = nullptr,
                                              bool annual = true,
                                              int month = -1) {
    const auto res = seaIceFieldsDomains(g, tMonth, tSfc, isWater, cfg, monthDays, adjacency);
    if (annual) return res.ice_fraction_annual;
    const std::size_t n = g.domains.size();
    if (month < 0) return res.ice_fraction; // 12*N
    if (month >= OCEAN_MESH_MONTHS) throw std::invalid_argument("month out of range");
    std::vector<double> out(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) out[i] = res.ice_fraction[static_cast<std::size_t>(month) * n + i];
    return out;
}

// Aliases (Python names)
inline std::vector<double> densityGradientFlux(const DomainGraph& g,
                                               const std::vector<double>* tSfc = nullptr,
                                               const std::vector<double>* salinityPpt = nullptr,
                                               const std::vector<std::uint8_t>* isWaterOverride = nullptr,
                                               double kTh = OCEAN_K_TH_DEFAULT) {
    return thermohalineFlux(g, tSfc, salinityPpt, isWaterOverride, nullptr, kTh, nullptr, nullptr);
}

// Convenience aliases
using OceanResult = OceanDomainsResult;

#ifndef RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
#define RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
inline bool antisymmetryCheck(const DomainGraph& g, const std::vector<double>& flux) { return oceanAntisymmetryCheck(g, flux); }
#endif
#ifndef RFT_VECTOR_FLUX_RESIDUAL_SUM_DEFINED
#define RFT_VECTOR_FLUX_RESIDUAL_SUM_DEFINED
inline double fluxResidualSum(const DomainGraph& g, const std::vector<double>& flux) { return oceanFluxResidualSum(g, flux); }
#endif
} // namespace riftfall::sgm::vector_regions


