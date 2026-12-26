#pragma once

// vector_regions/domain_transport.hpp
// PORT of planetgen/vector_regions/domain_transport.py (VEC-V3b-3).
// Header-only, std-only, no spherely.
//
// Conservative upwind finite-volume water/moisture transport on a DomainGraph:
//   - cflSubstepCount / cfl_substep_count
//   - upwindMassFlux / upwind_mass_flux (edge mass flux, orientation a->b)
//   - waterTransportStep / step_water / ... (one macro step, CFL substeps, E-P)
//   - transportWater / run_water_transport / ... (N macro steps)
//   - massBalance / divergence / antisymmetryCheck / upwindDonorFluxValue
//
// Reuses climate::solver::meshGraph + velocityToFlux/divergence on the
// CellGraph view (toCellGraph) where a velocity->flux conversion is needed by
// callers; the transport operator itself is the local upwind FVM (same as
// Python, which uses numpy bincount on domain areas).
//
// [G] Simplifications:
//   - E-P extraction from V3a-style aggregation mappings is limited to the
//     common cases used by tests (ep/precip/evap arrays, source/sink rates,
//     explicit precipitation/evaporation pairs). Arbitrary nested aggregation
//     dicts are not fully mirrored; pass explicit arrays for those cases.
//   - massBalance takes (graph,w_before,w_after,area*) (flux/dt optional in
//     Python but unused for the residual); C++ overload keeps the core form.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"

namespace riftfall::sgm::vector_regions {

inline constexpr double DT_CFL_LIMIT = 0.8; // alias name guard; canonical is CFL_LIMIT below
inline constexpr double TRANSPORT_CFL_LIMIT = 0.8;
inline constexpr double TRANSPORT_CFL_TINY = 1.0e-12;
inline constexpr double TRANSPORT_MASS_TINY = 1.0e-12;
inline constexpr double TRANSPORT_NEG_TOL = 1.0e-9;
inline constexpr int    TRANSPORT_MAX_SUBSTEPS_DEFAULT = 100000;

struct CflSubstepInfo {
    int n_sub = 1;
    double max_rate = 0.0;   // 1/s
    double cfl_macro = 0.0;
    double cfl_max = 0.0;
    double dt_sub = 0.0;
};

struct WaterTransportStepResult {
    std::vector<double> w;
    int n_sub = 1;
    double cfl_max = 0.0;
    double max_rate = 0.0;
    double cfl_macro = 0.0;
    double dt_sub = 0.0;
    double dt_seconds = 0.0;
    double cfl_limit = TRANSPORT_CFL_LIMIT;
    double mass_before = 0.0;
    double mass_after = 0.0;
    double mass_residual = 0.0;
    double mass_residual_rel = 0.0;
    double mass_residual_abs = 0.0;
    double transport_net = 0.0;
    double source_mass = 0.0;
    double sink_mass = 0.0;
    double sink_unmet_mass = 0.0;
    double sources_net = 0.0;
    double ep_mass = 0.0;
    bool cfl_warning = false;
    std::string cfl_warning_message;
    bool cfl_violated = false;
    int required_n_sub = 1;
    double min_w = 0.0;
    double max_w = 0.0;
};

struct TransportWaterResult {
    std::vector<double> w;
    int steps = 0;
    double max_mass_residual = 0.0;
    double mass_residual = 0.0;
    int n_sub = 1;
    double min_w = 0.0;
    double max_w = 0.0;
    std::vector<WaterTransportStepResult> history;
    double dt_seconds = 0.0;
    double cfl_limit = TRANSPORT_CFL_LIMIT;
};

struct WaterMassBalanceResult {
    double mass_before = 0.0;
    double mass_after = 0.0;
    double mass_residual = 0.0;
    double mass_residual_abs = 0.0;
    double min_before = 0.0;
    double max_before = 0.0;
    double min_after = 0.0;
    double max_after = 0.0;
    double rel_residual = 0.0;
};

namespace transport_detail {

inline void requireFinite(double v, const char* name) {
    if (!std::isfinite(v)) throw std::invalid_argument(std::string(name) + ": not finite");
}

inline void requireFiniteVec(const std::vector<double>& v, const char* name) {
    for (double x : v) { if (!std::isfinite(x)) throw std::invalid_argument(std::string(name) + ": contains NaN/inf"); }
}

inline std::vector<double> toRateArray(const std::vector<double>& in, std::size_t n, const char* name) {
    std::vector<double> out;
    if (in.size() == 1) {
        out.assign(n, in[0]);
    } else if (in.size() == n) {
        out = in;
    } else {
        throw std::invalid_argument(std::string(name) + ": bad size");
    }
    requireFiniteVec(out, name);
    return out;
}

inline std::vector<double> graphAreas(const DomainGraph& g) {
    std::vector<double> a;
    a.resize(g.domains.size());
    for (std::size_t i = 0; i < g.domains.size(); ++i) a[i] = g.domains[i].area_m2;
    return a;
}

} // namespace transport_detail

inline CflSubstepInfo cflSubstepCount(const DomainGraph& g,
                                      const std::vector<double>& flux,
                                      double dt_seconds = 6.0 * 3600.0,
                                      double cfl_limit = TRANSPORT_CFL_LIMIT,
                                      const std::vector<double>* area = nullptr,
                                      int max_substeps = TRANSPORT_MAX_SUBSTEPS_DEFAULT) {
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (flux.size() != ne) throw std::invalid_argument("flux: wrong size");
    for (const auto& e : g.edges) {
        if (!(std::isfinite(e.length_m) && e.length_m > 0.0)) throw std::invalid_argument("edge length_m must be finite and > 0");
        if (!(std::isfinite(e.shared_length_m) && e.shared_length_m > 0.0)) throw std::invalid_argument("edge shared_length_m must be finite and > 0");
        if (e.normal_azimuth_deg_a_to_b.has_value() && !std::isfinite(*e.normal_azimuth_deg_a_to_b))
            throw std::invalid_argument("edge normal_azimuth_deg_a_to_b must be finite");
    }
    transport_detail::requireFiniteVec(flux, "flux");
    std::vector<double> area_arr = area ? *area : transport_detail::graphAreas(g);
    if (area_arr.size() != n) throw std::invalid_argument("area: wrong size");
    transport_detail::requireFiniteVec(area_arr, "area");
    for (double a : area_arr) if (!(a > 0.0)) throw std::invalid_argument("area: must be finite and > 0");
    if (!(dt_seconds > 0.0)) throw std::invalid_argument("dt_seconds <= 0");
    if (!(cfl_limit > 0.0)) throw std::invalid_argument("cfl_limit <= 0");

    std::vector<double> outflow(n, 0.0);
    for (std::size_t ei = 0; ei < ne; ++ei) {
        const double mag = std::abs(flux[ei]);
        const int a = g.edges[ei].a;
        const int b = g.edges[ei].b;
        if (a >= 0 && static_cast<std::size_t>(a) < n) outflow[static_cast<std::size_t>(a)] += mag;
        if (b >= 0 && static_cast<std::size_t>(b) < n) outflow[static_cast<std::size_t>(b)] += mag;
    }
    double max_rate = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double rate = outflow[i] / std::max(area_arr[i], TRANSPORT_MASS_TINY);
        if (rate > max_rate) max_rate = rate;
    }
    const double cfl_macro = max_rate * dt_seconds;
    int n_sub = 1;
    if (cfl_macro > 0.0) {
        n_sub = std::max(1, static_cast<int>(std::ceil(cfl_macro / cfl_limit - TRANSPORT_CFL_TINY)));
    }
    if (n_sub > max_substeps) throw std::invalid_argument("n_sub exceeds max_substeps");
    const double dt_sub = dt_seconds / static_cast<double>(n_sub);
    const double cfl_max = max_rate * dt_sub;
    return CflSubstepInfo{n_sub, max_rate, cfl_macro, cfl_max, dt_sub};
}

inline std::vector<double> upwindMassFlux(const DomainGraph& g,
                                          const std::vector<double>& w,
                                          const std::vector<double>& flux) {
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (w.size() != n) throw std::invalid_argument("w: wrong size");
    if (flux.size() != ne) throw std::invalid_argument("flux: wrong size");
    transport_detail::requireFiniteVec(w, "w");
    transport_detail::requireFiniteVec(flux, "flux");
    std::vector<double> out(ne, 0.0);
    for (std::size_t ei = 0; ei < ne; ++ei) {
        const int a = g.edges[ei].a;
        const int b = g.edges[ei].b;
        const double wa = (a >= 0 && static_cast<std::size_t>(a) < n) ? w[static_cast<std::size_t>(a)] : 0.0;
        const double wb = (b >= 0 && static_cast<std::size_t>(b) < n) ? w[static_cast<std::size_t>(b)] : 0.0;
        const double w_up = (flux[ei] > 0.0) ? wa : wb;
        out[ei] = flux[ei] * w_up;
    }
    return out;
}


inline std::vector<double> transportDivergence(const DomainGraph& g, const std::vector<double>& flux) {
    // Local FVM divergence (inflow-positive), matching Python:
    // div_i = (bincount(b,flux) - bincount(a,flux)) / area_i.
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (flux.size() != ne) throw std::invalid_argument("flux: wrong size");
    transport_detail::requireFiniteVec(flux, "flux");
    std::vector<double> net(n, 0.0);
    for (std::size_t ei = 0; ei < ne; ++ei) {
        const int a = g.edges[ei].a;
        const int b = g.edges[ei].b;
        if (b >= 0 && static_cast<std::size_t>(b) < n) net[static_cast<std::size_t>(b)] += flux[ei];
        if (a >= 0 && static_cast<std::size_t>(a) < n) net[static_cast<std::size_t>(a)] -= flux[ei];
    }
    std::vector<double> out(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double area = g.domains[i].area_m2;
        if (!(std::isfinite(area) && area > 0.0)) throw std::invalid_argument("area must be finite and > 0");
        out[i] = net[i] / area;
    }
    return out;
}

inline bool transportAntisymmetryCheck(const DomainGraph& g, const std::vector<double>& flux) {
    std::vector<double> neg(flux.size(), 0.0);
    for (std::size_t i = 0; i < flux.size(); ++i) neg[i] = -flux[i];
    const std::vector<double> d1 = transportDivergence(g, flux);
    const std::vector<double> d2 = transportDivergence(g, neg);
    if (d1.size() != d2.size()) return false;
    for (std::size_t i = 0; i < d1.size(); ++i) {
        if (std::abs(d1[i] + d2[i]) > 1e-9 * (1.0 + std::abs(d1[i]) + std::abs(d2[i]))) return false;
    }
    return true;
}

#ifndef RFT_VECTOR_DIVERGENCE_DEFINED
#define RFT_VECTOR_DIVERGENCE_DEFINED
inline std::vector<double> divergence(const DomainGraph& g, const std::vector<double>& flux) { return transportDivergence(g, flux); }
#endif
#ifndef RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
#define RFT_VECTOR_ANTISYMMETRYCHECK_DEFINED
inline bool antisymmetryCheck(const DomainGraph& g, const std::vector<double>& flux) { return transportAntisymmetryCheck(g, flux); }
#endif
#ifndef RFT_VECTOR_ANTISYMMETRY_CHECK_SNAKE_DEFINED
#define RFT_VECTOR_ANTISYMMETRY_CHECK_SNAKE_DEFINED
inline bool antisymmetry_check(const DomainGraph& g, const std::vector<double>& flux) { return transportAntisymmetryCheck(g, flux); }
#endif


inline std::vector<double> upwindDonorFluxValue(const DomainGraph& g,
                                                const std::vector<double>& w,
                                                const std::vector<double>& flux) {
    return upwindMassFlux(g, w, flux);
}

inline WaterTransportStepResult waterTransportStep(
        const DomainGraph& g,
        const std::vector<double>& w_in,
        const std::vector<double>& flux_in,
        double dt_seconds = 6.0 * 3600.0,
        double cfl_limit = TRANSPORT_CFL_LIMIT,
        int n_sub_override = -1,
        const std::vector<double>* area_override = nullptr,
        const std::vector<double>* source_rate = nullptr,
        const std::vector<double>* sink_rate = nullptr,
        bool clip_negative = true,
        int max_substeps = TRANSPORT_MAX_SUBSTEPS_DEFAULT,
        const std::vector<double>* ep = nullptr,
        const std::vector<double>* precipitation = nullptr,
        const std::vector<double>* evaporation = nullptr,
        bool force_n_sub = false) {
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (w_in.size() != n) throw std::invalid_argument("w: wrong size");
    if (flux_in.size() != ne) throw std::invalid_argument("flux: wrong size");
    transport_detail::requireFiniteVec(w_in, "w");
    transport_detail::requireFiniteVec(flux_in, "flux");
    for (double wi : w_in) if (wi < -TRANSPORT_NEG_TOL) throw std::invalid_argument("w: contains significantly negative values");
    std::vector<double> w = w_in;
    for (double& wi : w) if (wi < 0.0) wi = 0.0;
    const std::vector<double> flux = flux_in;
    std::vector<double> area_arr = area_override ? *area_override : transport_detail::graphAreas(g);
    if (area_arr.size() != n) throw std::invalid_argument("area: wrong size");
    transport_detail::requireFiniteVec(area_arr, "area");
    for (double a : area_arr) if (!(a > 0.0)) throw std::invalid_argument("area: must be finite and > 0");

    std::vector<double> source_arr(n, 0.0);
    std::vector<double> sink_arr(n, 0.0);
    if (source_rate) source_arr = transport_detail::toRateArray(*source_rate, n, "source_rate");
    if (sink_rate) sink_arr = transport_detail::toRateArray(*sink_rate, n, "sink_rate");

    bool has_ep = (ep != nullptr) || (precipitation != nullptr) || (evaporation != nullptr);
    if (has_ep) {
        std::vector<double> ep_net(n, 0.0);
        if (ep) {
            const std::vector<double> epa = transport_detail::toRateArray(*ep, n, "ep");
            for (std::size_t i = 0; i < n; ++i) ep_net[i] += epa[i];
        }
        if (precipitation) {
            const std::vector<double> pa = transport_detail::toRateArray(*precipitation, n, "precipitation");
            for (std::size_t i = 0; i < n; ++i) ep_net[i] += pa[i];
        }
        if (evaporation) {
            const std::vector<double> ea = transport_detail::toRateArray(*evaporation, n, "evaporation");
            for (std::size_t i = 0; i < n; ++i) ep_net[i] -= ea[i];
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (ep_net[i] > 0.0) source_arr[i] += ep_net[i];
            else if (ep_net[i] < 0.0) sink_arr[i] += -ep_net[i];
        }
    }

    const double dt = dt_seconds;
    if (!(dt > 0.0)) throw std::invalid_argument("dt_seconds <= 0");
    CflSubstepInfo cfl = cflSubstepCount(g, flux, dt, cfl_limit, &area_arr, max_substeps);
    std::string cfl_warning;
    bool cfl_warn = false;
    const int required_n_sub = cfl.n_sub;
    int n_sub = cfl.n_sub;
    if (n_sub_override >= 1) {
        n_sub = n_sub_override;
        if (n_sub > max_substeps) throw std::invalid_argument("n_sub exceeds max_substeps");
        if (n_sub < required_n_sub) {
            if (!force_n_sub) {
                n_sub = required_n_sub;
                cfl_warning = "n_sub override below CFL requirement; clamped to required n_sub=" + std::to_string(required_n_sub);
                cfl_warn = true;
            } else {
                cfl_warning = "n_sub override violates CFL requirement (provided " + std::to_string(n_sub_override) + " < required " + std::to_string(required_n_sub) + "); running forced, cfl_max may exceed cfl_limit";
                cfl_warn = true;
            }
        }
        cfl.n_sub = n_sub;
        cfl.dt_sub = dt / static_cast<double>(n_sub);
    }
    cfl.cfl_max = cfl.max_rate * cfl.dt_sub;
    const bool cfl_violated = cfl.cfl_max > cfl_limit + 1e-12;
    if (cfl_violated && !cfl_warn) {
        cfl_warning = "cfl_max exceeds cfl_limit";
        cfl_warn = true;
    }

    const double mass_before = [&]() {
        double s = 0.0; for (std::size_t i = 0; i < n; ++i) s += area_arr[i] * w[i]; return s; }();

    double transport_net = 0.0;
    for (int sub = 0; sub < n_sub; ++sub) {
        const std::vector<double> w_before_sub = w;
        double mass_before_sub = 0.0; for (std::size_t i = 0; i < n; ++i) mass_before_sub += area_arr[i] * w_before_sub[i];
        const std::vector<double> fm = upwindMassFlux(g, w, flux);
        std::vector<double> div_in(n, 0.0);
        for (std::size_t ei = 0; ei < ne; ++ei) {
            const int a = g.edges[ei].a;
            const int b = g.edges[ei].b;
            const double v = fm[ei];
            if (b >= 0 && static_cast<std::size_t>(b) < n) div_in[static_cast<std::size_t>(b)] += v;
            if (a >= 0 && static_cast<std::size_t>(a) < n) div_in[static_cast<std::size_t>(a)] -= v;
        }
        for (std::size_t i = 0; i < n; ++i) {
            w[i] = w[i] + (cfl.dt_sub / area_arr[i]) * div_in[i];
        }
        double mass_after_sub = 0.0; for (std::size_t i = 0; i < n; ++i) mass_after_sub += area_arr[i] * w[i];
        transport_net += (mass_after_sub - mass_before_sub);
    }

    // Apply sources/sinks per macro step.
    std::vector<double> available_state(n, 0.0);
    std::vector<double> sink_actual(n, 0.0);
    std::vector<double> sink_unmet(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        available_state[i] = w[i] + dt * source_arr[i];
        const double max_sink_rate = (available_state[i] > 0.0) ? (available_state[i] / dt) : 0.0;
        sink_actual[i] = std::min(sink_arr[i], max_sink_rate);
        sink_unmet[i] = sink_arr[i] - sink_actual[i];
    }
    double source_mass = 0.0, sink_mass = 0.0, sink_unmet_mass = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        source_mass += area_arr[i] * source_arr[i] * dt;
        sink_mass += area_arr[i] * sink_actual[i] * dt;
        sink_unmet_mass += area_arr[i] * sink_unmet[i] * dt;
        w[i] = w[i] + dt * source_arr[i] - dt * sink_actual[i];
    }

    const bool had_sources = [&]() {
        for (std::size_t i = 0; i < n; ++i) if (source_arr[i] != 0.0 || sink_arr[i] != 0.0) return true;
        return false; }();
    if (clip_negative) {
        bool any_neg = false;
        double minw = 0.0;
        for (double wi : w) { if (wi < 0.0) { any_neg = true; if (wi < minw) minw = wi; } }
        if (any_neg) {
            if (minw >= -TRANSPORT_NEG_TOL) {
                double mass_before_clip = 0.0; for (std::size_t i = 0; i < n; ++i) mass_before_clip += area_arr[i] * w[i];
                for (double& wi : w) if (wi < 0.0) wi = 0.0;
                double mass_after_clip = 0.0; for (std::size_t i = 0; i < n; ++i) mass_after_clip += area_arr[i] * w[i];
                if ((!had_sources) && mass_after_clip > 0.0 && mass_before > 0.0) {
                    const double scale = mass_before / mass_after_clip;
                    for (double& wi : w) wi *= scale;
                }
            }
        }
    }
    for (double& wi : w) if (wi < 0.0) wi = 0.0;

    double mass_after = 0.0; for (std::size_t i = 0; i < n; ++i) mass_after += area_arr[i] * w[i];
    const double mass_residual = mass_after - mass_before - source_mass + sink_mass;
    const double mass_residual_rel = std::abs(mass_residual) / std::max(std::abs(mass_before), TRANSPORT_MASS_TINY);
    const double sources_net = source_mass - sink_mass;
    double ep_mass = 0.0;
    if (has_ep) { for (std::size_t i = 0; i < n; ++i) ep_mass += area_arr[i] * (source_arr[i] - sink_arr[i]) * dt; }

    double min_w = w.empty() ? 0.0 : w[0];
    double max_w = w.empty() ? 0.0 : w[0];
    for (double wi : w) { if (wi < min_w) min_w = wi; if (wi > max_w) max_w = wi; }

    WaterTransportStepResult out;
    out.w = std::move(w);
    out.n_sub = n_sub;
    out.cfl_max = cfl.cfl_max;
    out.max_rate = cfl.max_rate;
    out.cfl_macro = cfl.cfl_macro;
    out.dt_sub = cfl.dt_sub;
    out.dt_seconds = dt;
    out.cfl_limit = cfl_limit;
    out.mass_before = mass_before;
    out.mass_after = mass_after;
    out.mass_residual = mass_residual;
    out.mass_residual_rel = mass_residual_rel;
    out.mass_residual_abs = std::abs(mass_residual);
    out.transport_net = transport_net;
    out.source_mass = source_mass;
    out.sink_mass = sink_mass;
    out.sink_unmet_mass = sink_unmet_mass;
    out.sources_net = sources_net;
    out.ep_mass = ep_mass;
    out.cfl_warning = cfl_warn;
    out.cfl_warning_message = cfl_warning;
    out.cfl_violated = cfl_violated;
    out.required_n_sub = required_n_sub;
    out.min_w = min_w;
    out.max_w = max_w;
    return out;
}

inline TransportWaterResult transportWater(const DomainGraph& g,
                                           const std::vector<double>& w0,
                                           const std::vector<double>& flux,
                                           double dt_seconds = 6.0 * 3600.0,
                                           int steps = 1,
                                           double cfl_limit = TRANSPORT_CFL_LIMIT,
                                           const std::vector<double>* area = nullptr,
                                           const std::vector<double>* source_rate = nullptr,
                                           const std::vector<double>* sink_rate = nullptr,
                                           bool clip_negative = true,
                                           int max_substeps = TRANSPORT_MAX_SUBSTEPS_DEFAULT,
                                           const std::vector<double>* ep = nullptr,
                                           const std::vector<double>* precipitation = nullptr,
                                           const std::vector<double>* evaporation = nullptr,
                                           bool force_n_sub = false) {
    const std::size_t n = g.domains.size();
    if (w0.size() != n) throw std::invalid_argument("w0: wrong size");
    if (steps < 1) throw std::invalid_argument("steps < 1");
    std::vector<double> w = w0;
    TransportWaterResult out;
    out.w = w;
    out.steps = steps;
    out.dt_seconds = dt_seconds;
    out.cfl_limit = cfl_limit;
    out.min_w = w.empty() ? 0.0 : *std::min_element(w.begin(), w.end());
    out.max_w = w.empty() ? 0.0 : *std::max_element(w.begin(), w.end());
    double max_residual = 0.0;
    int n_sub_last = 1;
    for (int i = 0; i < steps; ++i) {
        WaterTransportStepResult info = waterTransportStep(g, w, flux, dt_seconds, cfl_limit,
            -1, area, source_rate, sink_rate, clip_negative, max_substeps, ep, precipitation, evaporation, force_n_sub);
        w = info.w;
        max_residual = std::max(max_residual, std::abs(info.mass_residual));
        n_sub_last = info.n_sub;
        if (info.min_w < out.min_w) out.min_w = info.min_w;
        if (info.max_w > out.max_w) out.max_w = info.max_w;
        out.history.push_back(std::move(info));
    }
    out.w = std::move(w);
    out.max_mass_residual = max_residual;
    out.mass_residual = max_residual;
    out.n_sub = n_sub_last;
    return out;
}

// Aliases (discoverability / parity with Python names).
inline TransportWaterResult runWaterTransport(const DomainGraph& g,
                                              const std::vector<double>& w0,
                                              const std::vector<double>& flux,
                                              double dt_seconds = 6.0 * 3600.0,
                                              int steps = 1,
                                              double cfl_limit = TRANSPORT_CFL_LIMIT,
                                              const std::vector<double>* area = nullptr,
                                              const std::vector<double>* source_rate = nullptr,
                                              const std::vector<double>* sink_rate = nullptr,
                                              bool clip_negative = true,
                                              int max_substeps = TRANSPORT_MAX_SUBSTEPS_DEFAULT,
                                              const std::vector<double>* ep = nullptr,
                                              const std::vector<double>* precipitation = nullptr,
                                              const std::vector<double>* evaporation = nullptr,
                                              bool force_n_sub = false) {
    return transportWater(g, w0, flux, dt_seconds, steps, cfl_limit, area, source_rate, sink_rate,
                          clip_negative, max_substeps, ep, precipitation, evaporation, force_n_sub);
}
inline TransportWaterResult water_transport(const DomainGraph& g, const std::vector<double>& w0, const std::vector<double>& flux,
                                            double dt_seconds = 6.0 * 3600.0, int steps = 1) {
    return transportWater(g, w0, flux, dt_seconds, steps);
}
inline TransportWaterResult moisture_transport(const DomainGraph& g, const std::vector<double>& w0, const std::vector<double>& flux,
                                               double dt_seconds = 6.0 * 3600.0, int steps = 1) {
    return transportWater(g, w0, flux, dt_seconds, steps);
}

inline WaterMassBalanceResult massBalance(const DomainGraph& g,
                                     const std::vector<double>& w_before,
                                     const std::vector<double>& w_after,
                                     const std::vector<double>* area = nullptr) {
    const std::size_t n = g.domains.size();
    std::vector<double> ab = area ? *area : transport_detail::graphAreas(g);
    if (w_before.size() != n || w_after.size() != n || ab.size() != n) throw std::invalid_argument("massBalance: bad size");
    double mb = 0.0, ma = 0.0;
    double minb = w_before.empty() ? 0.0 : w_before[0];
    double maxb = minb, mina = w_after.empty() ? 0.0 : w_after[0], maxa = mina;
    for (std::size_t i = 0; i < n; ++i) {
        mb += ab[i] * w_before[i];
        ma += ab[i] * w_after[i];
        minb = std::min(minb, w_before[i]); maxb = std::max(maxb, w_before[i]);
        mina = std::min(mina, w_after[i]); maxa = std::max(maxa, w_after[i]);
    }
    WaterMassBalanceResult out;
    out.mass_before = mb; out.mass_after = ma;
    out.mass_residual = ma - mb; out.mass_residual_abs = std::abs(ma - mb);
    out.min_before = minb; out.max_before = maxb; out.min_after = mina; out.max_after = maxa;
    out.rel_residual = std::abs(ma - mb) / std::max(std::abs(mb), TRANSPORT_MASS_TINY);
    return out;
}

#ifndef RFT_VECTOR_NONNEGATIVE_DEFINED
#define RFT_VECTOR_NONNEGATIVE_DEFINED
inline bool nonNegative(const std::vector<double>& w, double tol = 0.0) {
    for (double v : w) if (v < -tol) return false;
    return true;
}
#endif
inline bool transportNonNegative(const std::vector<double>& w, double tol = 0.0) { return nonNegative(w, tol); }

// snake_case aliases
inline CflSubstepInfo cfl_substep_count(const DomainGraph& g, const std::vector<double>& flux,
                                        double dt_seconds = 6.0 * 3600.0, double cfl_limit = TRANSPORT_CFL_LIMIT,
                                        const std::vector<double>* area = nullptr,
                                        int max_substeps = TRANSPORT_MAX_SUBSTEPS_DEFAULT) {
    return cflSubstepCount(g, flux, dt_seconds, cfl_limit, area, max_substeps);
}
inline std::vector<double> upwind_mass_flux(const DomainGraph& g, const std::vector<double>& w, const std::vector<double>& flux) { return upwindMassFlux(g, w, flux); }
inline std::vector<double> upwind_donor_flux_value(const DomainGraph& g, const std::vector<double>& w, const std::vector<double>& flux) { return upwindDonorFluxValue(g, w, flux); }
inline bool transport_antisymmetry_check(const DomainGraph& g, const std::vector<double>& flux) { return transportAntisymmetryCheck(g, flux); }

} // namespace riftfall::sgm::vector_regions

