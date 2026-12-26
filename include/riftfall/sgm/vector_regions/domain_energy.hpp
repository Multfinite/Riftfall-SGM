#pragma once

// vector_regions/domain_energy.hpp
// PORT of planetgen/vector_regions/domain_energy.py (VEC-V3b-5a) on top of
// vector_regions/transport.hpp and climate/ebalance.hpp.
// Header-only, std-only, namespace riftfall::sgm::vector_regions.
//
// Conservative energy/temperature transport on arbitrary vector domains:
// area-weighted temperature state per domain, conservative D-diffusion heat
// transport through shared BoundaryEdge flux, local CFL sub-stepping,
// area-weighted sources/sinks, physical temperature clamping, energy-balance
// diagnostics and annual/seasonal EBM wrappers reusing climate::ebalance.
//
// [G] simplifications vs Python:
//   - Python keyword arguments are grouped into typed option structs
//     (HeatFluxOptions, CflSubstepOptions, EnergyStepOptions,
//     TransportEnergyOptions, EnergyBalanceDomainsOptions,
//     SeasonalDomainsOptions). Python's scalar-or-array rate inputs map to
//     std::optional<climate::ScalarOrField> (scalar broadcasts to N cells);
//     is_water maps to std::optional<climate::ScalarOrMask> (None / bool /
//     per-cell vector; the Mapping and 2-D raster branches of Python
//     _water_flags are omitted, a wrong-length vector behaves like Python's
//     truthy list fallback).
//   - Python ValueError -> std::invalid_argument.
//   - `conductance` is overloaded: transport.hpp owns conductance(graph)
//     (S/L); this header owns conductance(graph, d_w_m2_k, transport_d)
//     (D*S/L). The first energy argument has no default so that the
//     one-argument call stays unambiguous; pass std::nullopt to request the
//     Python default D = D_H / radius^2.
//   - Python alias fields of the result dicts (t/temperature/w, mass_* vs
//     energy_*, sources_net_energy, source_mass, min_t/...) are folded onto
//     the canonical fields; EnergyStepResult / TransportEnergyResult expose
//     t(), temperature(), w() accessors returning T.
//   - Python cfl_substep_count accepts flux=None (default) and derives the
//     flux from T/D; C++ takes const std::vector<double>* (nullptr = None).
//   - `clamp_min`/`clamp_max` in energyBalanceDomains are std::optional:
//     nullopt means Python None (no lower/upper clamp on that side).
//   - np.bincount accumulation order is preserved (edge order, separate
//     sum_b / sum_a), so results are deterministic; tiny last-bit
//     differences vs numpy's pairwise np.sum are within test tolerance.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/ebalance.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/transport.hpp"

namespace riftfall::sgm::vector_regions {

// Constants (domain_energy.py).
inline constexpr double CFL_LIMIT = 0.8;
inline constexpr double TEMP_MIN_DEFAULT = -100.0;
inline constexpr double TEMP_MAX_DEFAULT = 100.0;
inline constexpr int MAX_SUBSTEPS_DEFAULT = 100000;
inline constexpr double MASS_TINY = 1.0e-12;
inline constexpr double NEG_TOL = 1.0e-9;

// Reused ebalance constants (read-only).
inline constexpr double A_CONSTANT = climate::A_CONSTANT;
inline constexpr double B_CONSTANT = climate::B_CONSTANT;
inline constexpr double C_OCEAN = climate::C_OCEAN;
inline constexpr double C_LAND = climate::C_LAND;
inline constexpr int DEFAULT_STEPS = climate::DEFAULT_STEPS;
inline constexpr double DEFAULT_DT_S = climate::DEFAULT_DT_S;
inline constexpr int DEFAULT_BELTS = climate::DEFAULT_BELTS;
inline constexpr double SEASONAL_T_MONTH_ABS_LIMIT_C = climate::SEASONAL_T_MONTH_ABS_LIMIT_C;

// ---------------------------------------------------------------------------
// Option / result structs.
// ---------------------------------------------------------------------------
struct HeatFluxOptions {
    std::optional<double> d_w_m2_k;
    std::optional<double> transport_d_w_m2_k;
    std::optional<std::vector<double>> external_flux;
};

struct CflSubstepOptions {
    double dt_seconds = 6.0 * 3600.0;
    double cfl_limit = CFL_LIMIT;
    std::optional<std::vector<double>> area;
    std::optional<std::vector<double>> T;
    std::optional<double> d_w_m2_k;
    std::optional<double> transport_d_w_m2_k;
    int max_substeps = MAX_SUBSTEPS_DEFAULT;

    CflSubstepOptions() = default;
    CflSubstepOptions(double dt_s, double limit)
        : dt_seconds(dt_s), cfl_limit(limit) {}
};

struct CflSubstepResult {
    int n_sub = 1;
    double max_rate = 0.0;
    double cfl_macro = 0.0;
    double cfl_max = 0.0;
    double dt_sub = 0.0;
};

struct EnergyStepOptions {
    double dt_seconds = 6.0 * 3600.0;
    double cfl_limit = CFL_LIMIT;
    std::optional<int> n_sub;
    std::optional<std::vector<double>> area;
    std::optional<climate::ScalarOrField> source_rate;
    std::optional<climate::ScalarOrField> forcing;
    std::optional<climate::ScalarOrField> forcing_wm2;
    std::optional<climate::ScalarOrField> shortwave;
    std::optional<climate::ScalarOrField> longwave;
    std::optional<climate::ScalarOrField> latent;
    std::optional<climate::ScalarOrField> sensible;
    std::optional<climate::ScalarOrField> greenhouse_forcing;
    std::optional<climate::ScalarOrField> ocean_flux;
    std::optional<climate::ScalarOrMask> is_water;
    std::optional<climate::ScalarOrField> heat_capacity;
    double c_ocean = C_OCEAN;
    double c_land = C_LAND;
    std::optional<double> d_w_m2_k;
    std::optional<double> transport_d_w_m2_k;
    std::optional<std::vector<double>> external_flux;
    double clip_min = TEMP_MIN_DEFAULT;
    double clip_max = TEMP_MAX_DEFAULT;
    bool clamp_temperature = true;
    int max_substeps = MAX_SUBSTEPS_DEFAULT;
    bool force_n_sub = false;
};

struct EnergyStepResult {
    std::vector<double> T;
    int n_sub = 1;
    double cfl_max = 0.0;
    double max_rate = 0.0;
    double cfl_macro = 0.0;
    double dt_sub = 0.0;
    double dt_seconds = 0.0;
    double cfl_limit = 0.0;
    double energy_before = 0.0;
    double energy_after = 0.0;
    double mass_before = 0.0;
    double mass_after = 0.0;
    double energy_residual = 0.0;
    double mass_residual = 0.0;
    double residual = 0.0;
    double energy_residual_rel = 0.0;
    double mass_residual_rel = 0.0;
    double energy_residual_abs = 0.0;
    double mass_residual_abs = 0.0;
    double transport_net = 0.0;
    double source_energy = 0.0;
    double source_mass = 0.0;
    double sources_net = 0.0;
    double sources_net_energy = 0.0;
    int clamp_count = 0;
    bool clamped = false;
    double min_T = 0.0;
    double max_T = 0.0;
    std::optional<std::string> cfl_warning;
    bool cfl_violated = false;
    int required_n_sub = 0;

    // Python dict aliases: t / temperature / w (and min_t / max_t ...).
    const std::vector<double>& t() const noexcept { return T; }
    const std::vector<double>& temperature() const noexcept { return T; }
    const std::vector<double>& w() const noexcept { return T; }
};

struct TransportEnergyOptions {
    int steps = 1;
    EnergyStepOptions step;
};

struct TransportEnergyResult {
    std::vector<double> T;
    int steps = 0;
    double max_energy_residual = 0.0;
    double max_mass_residual = 0.0;
    double energy_residual = 0.0;
    double mass_residual = 0.0;
    double residual = 0.0;
    int n_sub = 1;
    double min_T = 0.0;
    double max_T = 0.0;
    std::vector<EnergyStepResult> history;
    double dt_seconds = 0.0;
    double cfl_limit = 0.0;

    const std::vector<double>& t() const noexcept { return T; }
    const std::vector<double>& temperature() const noexcept { return T; }
    const std::vector<double>& w() const noexcept { return T; }
};

struct EnergyBalanceDomainsOptions {
    std::optional<double> radius;
    climate::ScalarOrField greenhouse_forcing = climate::ScalarOrField(0.0);
    climate::ScalarOrField ocean_flux = climate::ScalarOrField(0.0);
    int steps = DEFAULT_STEPS;
    double dt_s = DEFAULT_DT_S;
    climate::ScalarOrField initial_c = climate::ScalarOrField(0.0);
    int belts = DEFAULT_BELTS;
    std::optional<std::vector<double>> areas;
    std::optional<double> transport_b_w_m2_k;
    std::optional<double> transport_d_w_m2_k;
    std::optional<double> clamp_min = TEMP_MIN_DEFAULT;
    std::optional<double> clamp_max = TEMP_MAX_DEFAULT;
};

struct SeasonalDomainsOptions {
    double c_ocean = C_OCEAN;
    double c_land = C_LAND;
    std::optional<double> transport_b_w_m2_k;
    std::optional<double> transport_d_w_m2_k;
    double month_days = 365.25 / 12.0;
    int cycles = 2;
    int belts = DEFAULT_BELTS;
    std::optional<std::vector<double>> areas;
    std::optional<double> radius;
};

struct SeasonalDomainsResult {
    std::vector<double> t_month;          // 12*N, month-major
    std::vector<double> t_anomaly_month;  // 12*N, month-major
    std::vector<double> a_season;         // N
};

struct MassBalanceResult {
    double mass_before = 0.0;
    double mass_after = 0.0;
    double energy_before = 0.0;
    double energy_after = 0.0;
    double mass_residual = 0.0;
    double energy_residual = 0.0;
    double mass_residual_abs = 0.0;
    double energy_residual_abs = 0.0;
    double rel_residual = 0.0;
    double min_before = 0.0;
    double max_before = 0.0;
    double min_after = 0.0;
    double max_after = 0.0;
};

// ---------------------------------------------------------------------------
// Internal helpers.
// ---------------------------------------------------------------------------
namespace domain_energy_detail {

inline bool isWaterKind(const std::string& kind) {
    std::string k = kind;
    for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return k == "ocean" || k == "shelf" || k == "lake" || k == "water" || k == "sea";
}

// Python _to_rate_array: scalar broadcasts; size 1 broadcasts; finite check.
inline std::vector<double> toRateArray(const climate::ScalarOrField& x, int n) {
    std::vector<double> arr;
    if (x.is_scalar) {
        arr.assign(1, x.scalar);
    } else {
        arr = x.values;
    }
    if (arr.size() == 1 && n != 1) {
        arr.assign(static_cast<std::size_t>(n), arr[0]);
    }
    if (static_cast<int>(arr.size()) != n) {
        throw std::invalid_argument("rate array: shape mismatch, expected (n,) or scalar");
    }
    for (double v : arr) {
        if (!std::isfinite(v)) throw std::invalid_argument("rate array: contains NaN/inf");
    }
    return arr;
}

// Python _water_flags (None / scalar / per-cell vector; Mapping and 2-D
// raster branches omitted, see [G] header note).
inline std::vector<std::uint8_t> waterFlags(
    const DomainGraph& graph, const std::optional<climate::ScalarOrMask>& is_water) {
    const std::size_t n = graph.domains.size();
    std::vector<std::uint8_t> flags(n, 0);
    if (!is_water.has_value()) {
        for (std::size_t i = 0; i < n; ++i) {
            const Domain& d = graph.domains[i];
            const bool kw = isWaterKind(d.kind);
            const bool base = d.is_water.has_value() ? *d.is_water : kw;
            flags[i] = static_cast<std::uint8_t>((base || kw) ? 1 : 0);
        }
        return flags;
    }
    const climate::ScalarOrMask& m = *is_water;
    if (m.is_scalar) {
        for (std::size_t i = 0; i < n; ++i) {
            const bool kw = isWaterKind(graph.domains[i].kind);
            flags[i] = static_cast<std::uint8_t>((m.scalar || kw) ? 1 : 0);
        }
        return flags;
    }
    const std::size_t sz = m.values.size();
    if (sz == n) {
        for (std::size_t i = 0; i < n; ++i) {
            const bool kw = isWaterKind(graph.domains[i].kind);
            flags[i] = static_cast<std::uint8_t>(((m.values[i] != 0) || kw) ? 1 : 0);
        }
        return flags;
    }
    // Python: len == 1 broadcasts; any other length falls back to bool(list)
    // (True for a non-empty list).
    const bool scalar = sz == 1 ? (m.values[0] != 0) : !m.values.empty();
    for (std::size_t i = 0; i < n; ++i) {
        const bool kw = isWaterKind(graph.domains[i].kind);
        flags[i] = static_cast<std::uint8_t>((scalar || kw) ? 1 : 0);
    }
    return flags;
}

// Python _D: transport_d_w_m2_k takes precedence when finite and >= 0.
inline double resolveD(const DomainGraph& graph, std::optional<double> d_w_m2_k,
                       std::optional<double> transport_d_w_m2_k) {
    if (transport_d_w_m2_k.has_value()) {
        const double v = *transport_d_w_m2_k;
        if (std::isfinite(v) && v >= 0.0) return v;
    }
    if (d_w_m2_k.has_value()) {
        const double v = *d_w_m2_k;
        if (std::isfinite(v) && v >= 0.0) return v;
    }
    return climate::D_H / (graph.radius_m * graph.radius_m);
}

// cond_e = (D * shared_length_m) / length_m (numpy left-to-right).
inline std::vector<double> heatConductance(const DomainGraph& graph, double D) {
    const std::size_t ne = graph.edges.size();
    std::vector<double> cond(ne);
    for (std::size_t e = 0; e < ne; ++e) {
        cond[e] = (D * graph.edges[e].shared_length_m) / graph.edges[e].length_m;
    }
    return cond;
}

inline std::vector<double> domainAreas(const DomainGraph& graph) {
    std::vector<double> out(graph.domains.size());
    for (std::size_t i = 0; i < graph.domains.size(); ++i) out[i] = graph.domains[i].area_m2;
    return out;
}

inline double minValue(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double best = v[0];
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (v[i] < best) best = v[i];
    }
    return best;
}

inline double maxValue(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double best = v[0];
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (v[i] > best) best = v[i];
    }
    return best;
}

// Deterministic double -> string for cfl_warning (std::to_string, 6 decimals).
inline std::string fmt(double v) { return std::to_string(v); }

} // namespace domain_energy_detail

// ---------------------------------------------------------------------------
// Conductance / heat flux.
// ---------------------------------------------------------------------------

// Edge conductance D * shared_length_m / length_m (heat, W/(m*K) basis).
// d_w_m2_k has no default (transport.hpp owns conductance(graph) = S/L);
// pass std::nullopt for the Python default D = D_H / radius^2.
inline std::vector<double> conductance(const DomainGraph& graph,
                                       std::optional<double> d_w_m2_k,
                                       std::optional<double> transport_d_w_m2_k = std::nullopt) {
    const double D = domain_energy_detail::resolveD(graph, d_w_m2_k, transport_d_w_m2_k);
    return domain_energy_detail::heatConductance(graph, D);
}

// Edge heat flux a->b: conductance * (T_a - T_b) (+ optional external flux).
inline std::vector<double> heatFlux(const DomainGraph& graph, const std::vector<double>& T,
                                    const HeatFluxOptions& opts = {}) {
    const int n = graph.n_domains();
    const std::size_t ne = graph.edges.size();
    if (static_cast<int>(T.size()) != n) {
        throw std::invalid_argument("T: wrong shape, expected (n_domains,)");
    }
    const double D = domain_energy_detail::resolveD(graph, opts.d_w_m2_k,
                                                   opts.transport_d_w_m2_k);
    const std::vector<double> cond = domain_energy_detail::heatConductance(graph, D);
    std::vector<double> q(ne, 0.0);
    for (std::size_t e = 0; e < ne; ++e) {
        const BoundaryEdge& ed = graph.edges[e];
        q[e] = cond[e] * (T[static_cast<std::size_t>(ed.a)] -
                          T[static_cast<std::size_t>(ed.b)]);
    }
    if (opts.external_flux.has_value()) {
        const std::vector<double>& ext = *opts.external_flux;
        if (ext.size() == 1) {
            for (std::size_t e = 0; e < ne; ++e) q[e] += ext[0];
        } else if (ext.size() == ne) {
            for (std::size_t e = 0; e < ne; ++e) q[e] += ext[e];
        } else {
            throw std::invalid_argument("external_flux: wrong shape, expected (n_edges,)");
        }
    }
    return q;
}

// ---------------------------------------------------------------------------
// CFL sub-step count.
// ---------------------------------------------------------------------------
inline CflSubstepResult cflSubstepCount(const DomainGraph& graph,
                                        const std::vector<double>* flux = nullptr,
                                        const CflSubstepOptions& opts = {}) {
    const int n = graph.n_domains();
    const std::size_t ne = graph.edges.size();
    for (const BoundaryEdge& e : graph.edges) {
        if (!(std::isfinite(e.length_m) && e.length_m > 0.0)) {
            throw std::invalid_argument("edge length_m must be finite and > 0");
        }
        if (!(std::isfinite(e.shared_length_m) && e.shared_length_m > 0.0)) {
            throw std::invalid_argument("edge shared_length_m must be finite and > 0");
        }
    }
    std::vector<double> flux_arr;
    if (flux == nullptr) {
        if (opts.T.has_value()) {
            HeatFluxOptions hopt;
            hopt.d_w_m2_k = opts.d_w_m2_k;
            hopt.transport_d_w_m2_k = opts.transport_d_w_m2_k;
            flux_arr = heatFlux(graph, *opts.T, hopt);
        } else {
            flux_arr = conductance(graph, opts.d_w_m2_k, opts.transport_d_w_m2_k);
        }
    } else {
        flux_arr = *flux;
    }
    if (flux_arr.size() != ne) {
        throw std::invalid_argument("flux: wrong shape, expected (n_edges,)");
    }
    for (double v : flux_arr) {
        if (!std::isfinite(v)) throw std::invalid_argument("flux: contains NaN/inf");
    }
    std::vector<double> area_arr;
    if (!opts.area.has_value()) {
        area_arr = domain_energy_detail::domainAreas(graph);
    } else {
        area_arr = *opts.area;
    }
    if (static_cast<int>(area_arr.size()) != n) {
        throw std::invalid_argument("area: wrong shape, expected (n_domains,)");
    }
    for (double a : area_arr) {
        if (!std::isfinite(a)) throw std::invalid_argument("area: contains NaN/inf");
    }
    for (double a : area_arr) {
        if (a <= 0.0) throw std::invalid_argument("area: must be finite and > 0");
    }
    const double dt_seconds = opts.dt_seconds;
    const double cfl_limit = opts.cfl_limit;
    const int max_substeps = opts.max_substeps;
    if (dt_seconds <= 0.0) {
        throw std::invalid_argument("dt_seconds " + domain_energy_detail::fmt(dt_seconds) +
                                    " <= 0");
    }
    if (cfl_limit <= 0.0) {
        throw std::invalid_argument("cfl_limit " + domain_energy_detail::fmt(cfl_limit) +
                                    " <= 0");
    }

    // Conservative CFL: both in- and outflow count at |flux|/area.
    std::vector<double> sum_a(static_cast<std::size_t>(n), 0.0);
    std::vector<double> sum_b(static_cast<std::size_t>(n), 0.0);
    for (std::size_t e = 0; e < ne; ++e) {
        const double mag = std::fabs(flux_arr[e]);
        sum_a[static_cast<std::size_t>(graph.edges[e].a)] += mag;
        sum_b[static_cast<std::size_t>(graph.edges[e].b)] += mag;
    }
    double max_rate = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double outflow = sum_a[ii] + sum_b[ii];
        const double denom = area_arr[ii] > MASS_TINY ? area_arr[ii] : MASS_TINY;
        const double rate = outflow / denom;
        if (i == 0 || rate > max_rate) max_rate = rate;
    }
    const double cfl_macro = max_rate * dt_seconds;
    int n_sub = 1;
    if (cfl_macro > 0.0) {
        const double raw = std::ceil(cfl_macro / cfl_limit - 1e-12);
        if (raw > static_cast<double>(max_substeps)) {
            throw std::invalid_argument("n_sub > " + std::to_string(max_substeps) +
                                        " exceeds max_substeps");
        }
        n_sub = raw > 1.0 ? static_cast<int>(raw) : 1;
    }
    if (n_sub > max_substeps) {
        throw std::invalid_argument("n_sub " + std::to_string(n_sub) +
                                    " exceeds max_substeps " + std::to_string(max_substeps));
    }
    CflSubstepResult out;
    out.n_sub = n_sub;
    out.max_rate = max_rate;
    out.cfl_macro = cfl_macro;
    out.dt_sub = dt_seconds / static_cast<double>(n_sub);
    out.cfl_max = max_rate * out.dt_sub;
    return out;
}

// ---------------------------------------------------------------------------
// Energy source rates (sources minus sinks) per cell, K/s.
// ---------------------------------------------------------------------------
namespace domain_energy_detail {

inline std::vector<double> sourceRateArray(const DomainGraph& graph,
                                           const EnergyStepOptions& opts) {
    const int n = graph.n_domains();
    const std::size_t un = static_cast<std::size_t>(n);
    const std::vector<std::uint8_t> water = waterFlags(graph, opts.is_water);
    std::vector<double> c_arr(un, 0.0);
    if (!opts.heat_capacity.has_value()) {
        for (int i = 0; i < n; ++i) {
            c_arr[static_cast<std::size_t>(i)] =
                water[static_cast<std::size_t>(i)] != 0 ? opts.c_ocean : opts.c_land;
        }
    } else {
        c_arr = toRateArray(*opts.heat_capacity, n);
    }
    std::vector<double> net(un, 0.0);
    auto addTerm = [&](const std::optional<climate::ScalarOrField>& f, double sign) {
        if (!f.has_value()) return;
        const std::vector<double> v = toRateArray(*f, n);
        for (std::size_t i = 0; i < un; ++i) net[i] += sign * v[i];
    };
    addTerm(opts.forcing, 1.0);
    addTerm(opts.forcing_wm2, 1.0);
    addTerm(opts.shortwave, 1.0);
    addTerm(opts.longwave, -1.0);   // net -= longwave
    addTerm(opts.latent, -1.0);     // positive latent removes energy
    addTerm(opts.sensible, 1.0);
    addTerm(opts.greenhouse_forcing, 1.0);
    addTerm(opts.ocean_flux, 1.0);
    std::vector<double> sr(un, 0.0);
    for (std::size_t i = 0; i < un; ++i) {
        const double c = c_arr[i] > MASS_TINY ? c_arr[i] : MASS_TINY;
        sr[i] = net[i] / c;
    }
    if (opts.source_rate.has_value()) {
        const std::vector<double> v = toRateArray(*opts.source_rate, n);
        for (std::size_t i = 0; i < un; ++i) sr[i] += v[i];
    }
    return sr;
}

} // namespace domain_energy_detail

// ---------------------------------------------------------------------------
// One macro step of conservative D-diffusion energy/temperature transport.
// ---------------------------------------------------------------------------
inline EnergyStepResult energyTransportStep(const DomainGraph& graph,
                                            const std::vector<double>& T,
                                            const std::vector<double>* flux = nullptr,
                                            const EnergyStepOptions& opts = {}) {
    const int n = graph.n_domains();
    const std::size_t un = static_cast<std::size_t>(n);
    const std::size_t ne = graph.edges.size();

    const std::vector<double> T_in = T;
    if (static_cast<int>(T_in.size()) != n) {
        throw std::invalid_argument("T: wrong shape, expected (n_domains,)");
    }
    for (double v : T_in) {
        if (!std::isfinite(v)) throw std::invalid_argument("T: contains NaN/inf");
    }
    for (double v : T_in) {
        if (v < -1e3 || v > 1e3) throw std::invalid_argument("T: out of plausible range");
    }

    std::optional<std::vector<double>> flux_arr;
    if (flux != nullptr) {
        flux_arr = *flux;
        if (flux_arr->size() != ne) {
            throw std::invalid_argument("flux: wrong shape, expected (n_edges,)");
        }
        for (double v : *flux_arr) {
            if (!std::isfinite(v)) throw std::invalid_argument("flux: contains NaN/inf");
        }
    }

    std::vector<double> area_arr;
    if (!opts.area.has_value()) {
        area_arr = domain_energy_detail::domainAreas(graph);
    } else {
        area_arr = *opts.area;
    }
    if (static_cast<int>(area_arr.size()) != n) {
        throw std::invalid_argument("area: wrong shape, expected (n_domains,)");
    }
    for (double a : area_arr) {
        if (!std::isfinite(a)) throw std::invalid_argument("area: must be finite and > 0");
    }
    for (double a : area_arr) {
        if (a <= 0.0) throw std::invalid_argument("area: must be finite and > 0");
    }

    const std::vector<double> sr = domain_energy_detail::sourceRateArray(graph, opts);
    const double D = domain_energy_detail::resolveD(graph, opts.d_w_m2_k,
                                                    opts.transport_d_w_m2_k);
    const std::vector<double> cond = domain_energy_detail::heatConductance(graph, D);

    const double dt = opts.dt_seconds;
    const double cfl_limit = opts.cfl_limit;
    const int max_substeps = opts.max_substeps;

    int n_sub = 1;
    if (!opts.n_sub.has_value()) {
        double max_rate = 0.0;
        if (ne > 0) {
            std::vector<double> sum_a(un, 0.0);
            std::vector<double> sum_b(un, 0.0);
            for (std::size_t e = 0; e < ne; ++e) {
                sum_a[static_cast<std::size_t>(graph.edges[e].a)] += cond[e];
                sum_b[static_cast<std::size_t>(graph.edges[e].b)] += cond[e];
            }
            for (std::size_t i = 0; i < un; ++i) {
                const double outflow = sum_a[i] + sum_b[i];
                const double denom = area_arr[i] > MASS_TINY ? area_arr[i] : MASS_TINY;
                const double rate = outflow / denom;
                if (i == 0 || rate > max_rate) max_rate = rate;
            }
        }
        const double cfl_macro_calc = max_rate * dt;
        if (cfl_macro_calc > 0.0) {
            const double raw = std::ceil(cfl_macro_calc / cfl_limit - 1e-12);
            if (raw > static_cast<double>(max_substeps)) {
                throw std::invalid_argument("n_sub > " + std::to_string(max_substeps) +
                                            " exceeds max_substeps");
            }
            n_sub = raw > 1.0 ? static_cast<int>(raw) : 1;
        }
    } else {
        n_sub = *opts.n_sub;
        if (n_sub < 1) {
            throw std::invalid_argument("n_sub " + std::to_string(n_sub) + " < 1");
        }
        if (n_sub > max_substeps) {
            throw std::invalid_argument("n_sub " + std::to_string(n_sub) +
                                        " exceeds max_substeps " + std::to_string(max_substeps));
        }
    }

    // CFL info from the provided flux (or derived conductance flux).
    CflSubstepOptions copt;
    copt.dt_seconds = dt;
    copt.cfl_limit = cfl_limit;
    copt.area = area_arr;
    copt.max_substeps = max_substeps;
    const CflSubstepResult cfl_info = cflSubstepCount(
        graph, flux_arr.has_value() ? &(*flux_arr) : &cond, copt);
    const int required_n_sub = cfl_info.n_sub;
    std::optional<std::string> cfl_warning;
    if (n_sub < required_n_sub) {
        if (!opts.force_n_sub) {
            n_sub = required_n_sub;
            cfl_warning = "n_sub below CFL requirement; clamped to required n_sub=" +
                          std::to_string(required_n_sub);
        } else {
            cfl_warning = "n_sub violates CFL requirement (provided " +
                          std::to_string(n_sub) + " < required " +
                          std::to_string(required_n_sub) + ")";
        }
    }
    if (n_sub > max_substeps) {
        throw std::invalid_argument("n_sub " + std::to_string(n_sub) +
                                    " exceeds max_substeps " + std::to_string(max_substeps));
    }
    if (dt <= 0.0) {
        throw std::invalid_argument("dt_seconds " + domain_energy_detail::fmt(dt) + " <= 0");
    }
    const double dt_sub = dt / static_cast<double>(n_sub);
    const double cfl_max = cfl_info.max_rate * dt_sub;
    const bool cfl_violated = cfl_max > cfl_limit + 1e-12;
    if (cfl_violated && !cfl_warning.has_value()) {
        cfl_warning = "cfl_max exceeds cfl_limit: " + domain_energy_detail::fmt(cfl_max) +
                      " > " + domain_energy_detail::fmt(cfl_limit);
    }

    double energy_before = 0.0;
    for (std::size_t i = 0; i < un; ++i) energy_before += area_arr[i] * T_in[i];

    std::vector<double> Tcur = T_in;
    double transport_net = 0.0;
    for (int sub = 0; sub < n_sub; ++sub) {
        const std::vector<double> T_before_sub = Tcur;
        // diffusion flux recomputed each substep
        std::vector<double> q = cond;
        for (std::size_t e = 0; e < ne; ++e) {
            const std::size_t ea = static_cast<std::size_t>(graph.edges[e].a);
            const std::size_t eb = static_cast<std::size_t>(graph.edges[e].b);
            q[e] = cond[e] * (Tcur[ea] - Tcur[eb]);
            if (flux_arr.has_value()) q[e] += (*flux_arr)[e];
        }
        std::vector<double> sum_a(un, 0.0);
        std::vector<double> sum_b(un, 0.0);
        for (std::size_t e = 0; e < ne; ++e) {
            sum_b[static_cast<std::size_t>(graph.edges[e].b)] += q[e];
            sum_a[static_cast<std::size_t>(graph.edges[e].a)] += q[e];
        }
        std::vector<double> T_new(un, 0.0);
        for (std::size_t i = 0; i < un; ++i) {
            const double div_in = sum_b[i] - sum_a[i];
            T_new[i] = Tcur[i] + (dt_sub / area_arr[i]) * div_in;
        }
        double sub_net = 0.0;
        for (std::size_t i = 0; i < un; ++i) {
            sub_net += area_arr[i] * (T_new[i] - T_before_sub[i]);
        }
        transport_net += sub_net;
        Tcur = std::move(T_new);
    }

    // Sources per macro step.
    double source_energy = 0.0;
    for (std::size_t i = 0; i < un; ++i) source_energy += area_arr[i] * sr[i] * dt;
    for (std::size_t i = 0; i < un; ++i) Tcur[i] = Tcur[i] + dt * sr[i];

    // Clamp temperature.
    int clamp_count = 0;
    if (opts.clamp_temperature) {
        int below = 0;
        int above = 0;
        for (std::size_t i = 0; i < un; ++i) {
            if (Tcur[i] < opts.clip_min) ++below;
            if (Tcur[i] > opts.clip_max) ++above;
        }
        clamp_count = below + above;
        for (std::size_t i = 0; i < un; ++i) {
            if (Tcur[i] < opts.clip_min) Tcur[i] = opts.clip_min;
            if (Tcur[i] > opts.clip_max) Tcur[i] = opts.clip_max;
        }
    }

    double energy_after = 0.0;
    for (std::size_t i = 0; i < un; ++i) energy_after += area_arr[i] * Tcur[i];
    double sources_net = 0.0;
    for (std::size_t i = 0; i < un; ++i) sources_net += area_arr[i] * sr[i] * dt;
    const double energy_residual = energy_after - energy_before - sources_net;
    const double denom = std::fabs(energy_before) > MASS_TINY ? std::fabs(energy_before)
                                                              : MASS_TINY;
    const double energy_residual_rel = std::fabs(energy_residual) / denom;

    EnergyStepResult out;
    out.T = std::move(Tcur);
    out.n_sub = n_sub;
    out.cfl_max = cfl_max;
    out.max_rate = cfl_info.max_rate;
    out.cfl_macro = cfl_info.cfl_macro;
    out.dt_sub = dt_sub;
    out.dt_seconds = dt;
    out.cfl_limit = cfl_limit;
    out.energy_before = energy_before;
    out.energy_after = energy_after;
    out.mass_before = energy_before;
    out.mass_after = energy_after;
    out.energy_residual = energy_residual;
    out.mass_residual = energy_residual;
    out.residual = energy_residual;
    out.energy_residual_rel = energy_residual_rel;
    out.mass_residual_rel = energy_residual_rel;
    out.energy_residual_abs = std::fabs(energy_residual);
    out.mass_residual_abs = std::fabs(energy_residual);
    out.transport_net = transport_net;
    out.source_energy = source_energy;
    out.source_mass = source_energy;
    out.sources_net = sources_net;
    out.sources_net_energy = sources_net;
    out.clamp_count = clamp_count;
    out.clamped = clamp_count > 0;
    out.min_T = domain_energy_detail::minValue(out.T);
    out.max_T = domain_energy_detail::maxValue(out.T);
    out.cfl_warning = std::move(cfl_warning);
    out.cfl_violated = cfl_violated;
    out.required_n_sub = required_n_sub;
    return out;
}

// Convenience overload: flux by reference.
inline EnergyStepResult energyTransportStep(const DomainGraph& graph,
                                            const std::vector<double>& T,
                                            const std::vector<double>& flux,
                                            const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, &flux, opts);
}

// Convenience overload: no flux (diffusion flux recomputed each substep).
inline EnergyStepResult energyTransportStep(const DomainGraph& graph,
                                            const std::vector<double>& T,
                                            const EnergyStepOptions& opts) {
    return energyTransportStep(graph, T, nullptr, opts);
}

// ---------------------------------------------------------------------------
// Multi-step driver (Python transport_energy / run_energy_transport).
// ---------------------------------------------------------------------------
inline TransportEnergyResult transportEnergy(const DomainGraph& graph,
                                             const std::vector<double>& T0,
                                             const std::vector<double>* flux = nullptr,
                                             const TransportEnergyOptions& opts = {}) {
    const int n = graph.n_domains();
    std::vector<double> T = T0;
    if (static_cast<int>(T.size()) != n) {
        throw std::invalid_argument("T0: wrong shape, expected (n_domains,)");
    }
    if (opts.steps < 1) {
        throw std::invalid_argument("steps " + std::to_string(opts.steps) + " < 1");
    }
    std::vector<EnergyStepResult> history;
    history.reserve(static_cast<std::size_t>(opts.steps));
    double max_residual = 0.0;
    int n_sub_last = 1;
    double min_T = domain_energy_detail::minValue(T);
    double max_T = domain_energy_detail::maxValue(T);
    for (int s = 0; s < opts.steps; ++s) {
        EnergyStepResult info = energyTransportStep(graph, T, flux, opts.step);
        T = info.T;
        max_residual = std::max(max_residual, std::fabs(info.energy_residual));
        n_sub_last = info.n_sub;
        min_T = std::min(min_T, info.min_T);
        max_T = std::max(max_T, info.max_T);
        history.push_back(std::move(info));
    }
    TransportEnergyResult out;
    out.T = std::move(T);
    out.steps = opts.steps;
    out.max_energy_residual = max_residual;
    out.max_mass_residual = max_residual;
    out.energy_residual = max_residual;
    out.mass_residual = max_residual;
    out.residual = max_residual;
    out.n_sub = n_sub_last;
    out.min_T = min_T;
    out.max_T = max_T;
    out.history = std::move(history);
    out.dt_seconds = opts.step.dt_seconds;
    out.cfl_limit = opts.step.cfl_limit;
    return out;
}

// Convenience overload: flux by reference.
inline TransportEnergyResult transportEnergy(const DomainGraph& graph,
                                             const std::vector<double>& T0,
                                             const std::vector<double>& flux,
                                             const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, &flux, opts);
}

// Convenience overload: no flux.
inline TransportEnergyResult transportEnergy(const DomainGraph& graph,
                                             const std::vector<double>& T0,
                                             const TransportEnergyOptions& opts) {
    return transportEnergy(graph, T0, nullptr, opts);
}

// ---------------------------------------------------------------------------
// Annual EBM on domains (climate::energyBalanceCells wrapper).
// ---------------------------------------------------------------------------
inline std::vector<double> energyBalanceDomains(
    const DomainGraph& graph, const climate::ScalarOrField& annual_flux,
    const climate::ScalarOrField& alpha,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const EnergyBalanceDomainsOptions& opts = {}) {
    const std::size_t n = graph.domains.size();
    std::vector<double> lat(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) lat[i] = graph.domains[i].centroid_lat;
    std::vector<double> areas_arr;
    if (!opts.areas.has_value()) {
        areas_arr.resize(n);
        for (std::size_t i = 0; i < n; ++i) areas_arr[i] = graph.domains[i].area_m2;
    } else {
        areas_arr = *opts.areas;
    }
    const std::vector<std::uint8_t> water =
        domain_energy_detail::waterFlags(graph, is_water);
    const double r = opts.radius.has_value() ? *opts.radius : graph.radius_m;

    // Auto-reduce belts to a feasible value for sparse domain sets.
    const int b_req = opts.belts;
    std::vector<int> candidates;
    candidates.push_back(b_req);
    for (int c : {DEFAULT_BELTS, 24, 18, 12, 6, 4, 3, 2}) {
        if (c >= 2 && c < b_req) candidates.push_back(c);
    }
    int belts_use = b_req;
    for (int b : candidates) {
        if (b < 2) continue;
        try {
            const std::vector<int> idx = climate::beltIndex(lat, b);
            std::vector<int> counts(static_cast<std::size_t>(b), 0);
            for (int id : idx) counts[static_cast<std::size_t>(id)] += 1;
            bool all = true;
            for (int count : counts) {
                if (count == 0) {
                    all = false;
                    break;
                }
            }
            if (all) {
                belts_use = b;
                break;
            }
        } catch (...) {
            continue;
        }
    }
    if (belts_use < 2) belts_use = 2;

    const climate::ScalarOrMask mask(water);
    std::vector<double> t = climate::energyBalanceCells(
        annual_flux, alpha, mask, lat, r, opts.greenhouse_forcing, opts.ocean_flux,
        opts.steps, opts.dt_s, opts.initial_c, belts_use, &areas_arr,
        opts.transport_b_w_m2_k, opts.transport_d_w_m2_k);

    if (opts.clamp_min.has_value() || opts.clamp_max.has_value()) {
        const double lo = opts.clamp_min.has_value()
                              ? *opts.clamp_min
                              : -std::numeric_limits<double>::infinity();
        const double hi = opts.clamp_max.has_value()
                              ? *opts.clamp_max
                              : std::numeric_limits<double>::infinity();
        for (double& v : t) {
            if (v < lo) v = lo;
            if (v > hi) v = hi;
        }
    }
    return t;
}

// ---------------------------------------------------------------------------
// Seasonal EBM on domains (climate::seasonalEnergyBalanceCells wrapper).
// flux_month / t_month / t_anomaly_month are 12*N, month-major.
// ---------------------------------------------------------------------------
inline SeasonalDomainsResult seasonalEnergyBalanceDomains(
    const DomainGraph& graph, const climate::ScalarOrField& t_annual,
    const std::vector<double>& flux_month, const climate::ScalarOrField& alpha_month,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const SeasonalDomainsOptions& opts = {}) {
    const std::size_t n = graph.domains.size();
    std::vector<double> lat(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) lat[i] = graph.domains[i].centroid_lat;
    std::vector<double> areas_arr;
    if (!opts.areas.has_value()) {
        areas_arr.resize(n);
        for (std::size_t i = 0; i < n; ++i) areas_arr[i] = graph.domains[i].area_m2;
    } else {
        areas_arr = *opts.areas;
    }
    const std::vector<std::uint8_t> water =
        domain_energy_detail::waterFlags(graph, is_water);
    const double r = opts.radius.has_value() ? *opts.radius : graph.radius_m;

    int belts_use = opts.belts;
    std::vector<int> candidates;
    candidates.push_back(opts.belts);
    for (int c : {24, 18, 12, 6, 4, 3, 2}) {
        if (c < opts.belts) candidates.push_back(c);
    }
    for (int b : candidates) {
        try {
            (void)climate::ebalance_detail::effectiveSeasonalBelts(lat, b);
            belts_use = b;
            break;
        } catch (...) {
            continue;
        }
    }
    if (belts_use < 2) belts_use = 2;

    const double transport_b = opts.transport_b_w_m2_k.has_value()
                                   ? *opts.transport_b_w_m2_k
                                   : B_CONSTANT;
    const climate::ScalarOrMask mask(water);
    const climate::SeasonalEnergyBalanceResult res = climate::seasonalEnergyBalanceCells(
        t_annual, flux_month, alpha_month, mask, lat, opts.c_ocean, opts.c_land,
        transport_b, opts.transport_d_w_m2_k, opts.month_days, opts.cycles, belts_use,
        &areas_arr, r);
    SeasonalDomainsResult out;
    out.t_month = res.t_month;
    out.t_anomaly_month = res.t_anomaly_month;
    out.a_season = res.a_season;
    return out;
}

// ---------------------------------------------------------------------------
// Diagnostics.
// ---------------------------------------------------------------------------
#ifndef RFT_VECTOR_NONNEGATIVE_DEFINED
#define RFT_VECTOR_NONNEGATIVE_DEFINED
inline bool nonNegative(const std::vector<double>& T, double tol = 0.0) {
    const double lim = -tol;
    for (double v : T) {
        if (!(v >= lim)) return false;
    }
    return true;
}
#endif
inline bool energyNonNegative(const std::vector<double>& T, double tol = 0.0) { return nonNegative(T, tol); }

inline MassBalanceResult massBalance(const DomainGraph& graph,
                                     const std::vector<double>& T_before,
                                     const std::vector<double>& T_after,
                                     const std::vector<double>* /*flux*/ = nullptr,
                                     std::optional<double> /*dt_seconds*/ = std::nullopt,
                                     const std::vector<double>* area = nullptr) {
    const std::size_t n = graph.domains.size();
    const std::vector<double> ab = area != nullptr
                                       ? *area
                                       : domain_energy_detail::domainAreas(graph);
    const std::vector<double>& tb = T_before;
    const std::vector<double>& ta = T_after;
    if (ab.size() != n || tb.size() != n || ta.size() != n) {
        throw std::invalid_argument("mass_balance: shape mismatch, expected (n_domains,)");
    }
    double mb = 0.0;
    double ma = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        mb += ab[i] * tb[i];
        ma += ab[i] * ta[i];
    }
    MassBalanceResult out;
    out.mass_before = mb;
    out.mass_after = ma;
    out.energy_before = mb;
    out.energy_after = ma;
    out.mass_residual = ma - mb;
    out.energy_residual = ma - mb;
    out.mass_residual_abs = std::fabs(ma - mb);
    out.energy_residual_abs = std::fabs(ma - mb);
    const double denom = std::fabs(mb) > MASS_TINY ? std::fabs(mb) : MASS_TINY;
    out.rel_residual = std::fabs(ma - mb) / denom;
    out.min_before = domain_energy_detail::minValue(tb);
    out.max_before = domain_energy_detail::maxValue(tb);
    out.min_after = domain_energy_detail::minValue(ta);
    out.max_after = domain_energy_detail::maxValue(ta);
    return out;
}

inline std::vector<double> clampTemperature(const std::vector<double>& T,
                                            double lo = TEMP_MIN_DEFAULT,
                                            double hi = TEMP_MAX_DEFAULT) {
    std::vector<double> out = T;
    for (double& v : out) {
        if (v < lo) v = lo;
        if (v > hi) v = hi;
    }
    return out;
}

// ---------------------------------------------------------------------------
// snake_case aliases (Python module names).
// ---------------------------------------------------------------------------
inline std::vector<double> heat_flux(const DomainGraph& graph, const std::vector<double>& T,
                                     const HeatFluxOptions& opts = {}) {
    return heatFlux(graph, T, opts);
}
inline std::vector<double> diffusion_flux(const DomainGraph& graph,
                                          const std::vector<double>& T,
                                          const HeatFluxOptions& opts = {}) {
    return heatFlux(graph, T, opts);
}
inline std::vector<double> edge_heat_flux(const DomainGraph& graph,
                                          const std::vector<double>& T,
                                          const HeatFluxOptions& opts = {}) {
    return heatFlux(graph, T, opts);
}
inline CflSubstepResult cfl_substep_count(const DomainGraph& graph,
                                          const std::vector<double>* flux = nullptr,
                                          const CflSubstepOptions& opts = {}) {
    return cflSubstepCount(graph, flux, opts);
}
inline EnergyStepResult energy_transport_step(const DomainGraph& graph,
                                              const std::vector<double>& T,
                                              const std::vector<double>* flux = nullptr,
                                              const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult energy_step(const DomainGraph& graph, const std::vector<double>& T,
                                    const std::vector<double>* flux = nullptr,
                                    const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult step_energy(const DomainGraph& graph, const std::vector<double>& T,
                                    const std::vector<double>* flux = nullptr,
                                    const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult heat_step(const DomainGraph& graph, const std::vector<double>& T,
                                  const std::vector<double>* flux = nullptr,
                                  const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult transport_energy_step(const DomainGraph& graph,
                                              const std::vector<double>& T,
                                              const std::vector<double>* flux = nullptr,
                                              const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult diffusion_step(const DomainGraph& graph,
                                       const std::vector<double>& T,
                                       const std::vector<double>* flux = nullptr,
                                       const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline EnergyStepResult energy_diffusion_step(const DomainGraph& graph,
                                              const std::vector<double>& T,
                                              const std::vector<double>* flux = nullptr,
                                              const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline TransportEnergyResult transport_energy(const DomainGraph& graph,
                                              const std::vector<double>& T0,
                                              const std::vector<double>* flux = nullptr,
                                              const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, flux, opts);
}
inline TransportEnergyResult run_energy_transport(const DomainGraph& graph,
                                                  const std::vector<double>& T0,
                                                  const std::vector<double>* flux = nullptr,
                                                  const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, flux, opts);
}
inline TransportEnergyResult energy_transport(const DomainGraph& graph,
                                              const std::vector<double>& T0,
                                              const std::vector<double>* flux = nullptr,
                                              const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, flux, opts);
}
inline std::vector<double> energy_balance_domains(
    const DomainGraph& graph, const climate::ScalarOrField& annual_flux,
    const climate::ScalarOrField& alpha,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const EnergyBalanceDomainsOptions& opts = {}) {
    return energyBalanceDomains(graph, annual_flux, alpha, is_water, opts);
}
inline SeasonalDomainsResult seasonal_energy_balance_domains(
    const DomainGraph& graph, const climate::ScalarOrField& t_annual,
    const std::vector<double>& flux_month, const climate::ScalarOrField& alpha_month,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const SeasonalDomainsOptions& opts = {}) {
    return seasonalEnergyBalanceDomains(graph, t_annual, flux_month, alpha_month,
                                        is_water, opts);
}
inline bool non_negative(const std::vector<double>& T, double tol = 0.0) {
    return energyNonNegative(T, tol);
}
inline MassBalanceResult mass_balance(const DomainGraph& graph,
                                      const std::vector<double>& T_before,
                                      const std::vector<double>& T_after,
                                      const std::vector<double>* flux = nullptr,
                                      std::optional<double> dt_seconds = std::nullopt,
                                      const std::vector<double>* area = nullptr) {
    return massBalance(graph, T_before, T_after, flux, dt_seconds, area);
}
inline std::vector<double> clamp_temperature(const std::vector<double>& T,
                                             double lo = TEMP_MIN_DEFAULT,
                                             double hi = TEMP_MAX_DEFAULT) {
    return clampTemperature(T, lo, hi);
}
inline TransportEnergyResult heat_transport(const DomainGraph& graph,
                                            const std::vector<double>& T0,
                                            const std::vector<double>* flux = nullptr,
                                            const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, flux, opts);
}
inline EnergyStepResult step_energy_transport(const DomainGraph& graph,
                                              const std::vector<double>& T,
                                              const std::vector<double>* flux = nullptr,
                                              const EnergyStepOptions& opts = {}) {
    return energyTransportStep(graph, T, flux, opts);
}
inline TransportEnergyResult energy_balance_transport(
    const DomainGraph& graph, const std::vector<double>& T0,
    const std::vector<double>* flux = nullptr,
    const TransportEnergyOptions& opts = {}) {
    return transportEnergy(graph, T0, flux, opts);
}
inline std::vector<double> energy_balance(
    const DomainGraph& graph, const climate::ScalarOrField& annual_flux,
    const climate::ScalarOrField& alpha,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const EnergyBalanceDomainsOptions& opts = {}) {
    return energyBalanceDomains(graph, annual_flux, alpha, is_water, opts);
}
inline std::vector<double> domain_energy_balance(
    const DomainGraph& graph, const climate::ScalarOrField& annual_flux,
    const climate::ScalarOrField& alpha,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const EnergyBalanceDomainsOptions& opts = {}) {
    return energyBalanceDomains(graph, annual_flux, alpha, is_water, opts);
}
inline std::vector<double> domains_energy_balance(
    const DomainGraph& graph, const climate::ScalarOrField& annual_flux,
    const climate::ScalarOrField& alpha,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const EnergyBalanceDomainsOptions& opts = {}) {
    return energyBalanceDomains(graph, annual_flux, alpha, is_water, opts);
}
inline SeasonalDomainsResult seasonal_energy_balance(
    const DomainGraph& graph, const climate::ScalarOrField& t_annual,
    const std::vector<double>& flux_month, const climate::ScalarOrField& alpha_month,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const SeasonalDomainsOptions& opts = {}) {
    return seasonalEnergyBalanceDomains(graph, t_annual, flux_month, alpha_month,
                                        is_water, opts);
}
inline SeasonalDomainsResult domain_seasonal_energy_balance(
    const DomainGraph& graph, const climate::ScalarOrField& t_annual,
    const std::vector<double>& flux_month, const climate::ScalarOrField& alpha_month,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const SeasonalDomainsOptions& opts = {}) {
    return seasonalEnergyBalanceDomains(graph, t_annual, flux_month, alpha_month,
                                        is_water, opts);
}
inline SeasonalDomainsResult seasonal_energy(
    const DomainGraph& graph, const climate::ScalarOrField& t_annual,
    const std::vector<double>& flux_month, const climate::ScalarOrField& alpha_month,
    const std::optional<climate::ScalarOrMask>& is_water = std::nullopt,
    const SeasonalDomainsOptions& opts = {}) {
    return seasonalEnergyBalanceDomains(graph, t_annual, flux_month, alpha_month,
                                        is_water, opts);
}
inline MassBalanceResult energy_mass_balance(
    const DomainGraph& graph, const std::vector<double>& T_before,
    const std::vector<double>& T_after, const std::vector<double>* flux = nullptr,
    std::optional<double> dt_seconds = std::nullopt,
    const std::vector<double>* area = nullptr) {
    return massBalance(graph, T_before, T_after, flux, dt_seconds, area);
}
inline MassBalanceResult energy_balance_residual(
    const DomainGraph& graph, const std::vector<double>& T_before,
    const std::vector<double>& T_after, const std::vector<double>* flux = nullptr,
    std::optional<double> dt_seconds = std::nullopt,
    const std::vector<double>* area = nullptr) {
    return massBalance(graph, T_before, T_after, flux, dt_seconds, area);
}

} // namespace riftfall::sgm::vector_regions
