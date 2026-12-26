#pragma once

// vector_regions/domain_wind.hpp
// PORT of planetgen/vector_regions/domain_wind.py (VEC-V3b-5b).
// Header-only, std-only, C++20.
//
// [G] Simplifications:
//  - terrainInfluence is stored as climate::terrain::TerrainFlowSummary (typed)
//    instead of Python dict; dragMean/blockedFraction/maxDragFraction are also
//    exposed as separate fields of WindDomainsResult (Python stores them inside
//    the terrainInfluence dict).
//  - terrain_registry (Python) has no C++ equivalent in climate::wind; ignored.
//  - t_month is std::optional<std::vector<std::vector<double>>> (12 x N).
//  - is_water scalar coercion: pass a 1-element vector for broadcast.
//  - Height/landform derivation mirrors Python; non-finite inputs throw std::invalid_argument.
//  - Monthly temperature source for the annual run is "t_month_mean" when t_sfc is absent.

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/climate/terrain_flow.hpp"
#include "riftfall/sgm/climate/wind.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::vector_regions {

inline constexpr double MESH_MONTHS_DW = 12.0;
inline constexpr int MESH_MONTHS = 12;
inline constexpr double SPEED_LIMIT_MS = 25.0;

struct WindDomainsOptions {
    std::optional<std::vector<double>> t_sfc;
    std::optional<std::vector<bool>> is_water;
    std::optional<std::vector<double>> lat_deg;
    std::optional<std::vector<double>> lon_deg;
    std::optional<std::vector<double>> height_m;
    std::optional<std::vector<int>> landform_class;
    std::optional<std::vector<std::vector<double>>> t_month;
    double period_seconds = 86400.0;
    double gravity = climate::wind::kGravityDefault;
    std::string mode = climate::wind::kModeSphericalProxy;
    double u0 = climate::wind::kU0Default;
    double speed_limit = SPEED_LIMIT_MS;
    int zonal_bins = climate::wind::kZonalBins;
    double solver_tol = climate::kSolverDefaultTol;
    int solver_max_iter = climate::kSolverDefaultMaxIter;
    std::string solver_preconditioner = climate::kSolverDefaultPreconditioner;
    bool terrain_influence = true;
    std::optional<climate::terrain::TerrainFlowConfig> terrain_params;
};

struct WindDomainsResult {
    std::vector<double> u;
    std::vector<double> v;
    std::vector<double> u_wind;
    std::vector<double> v_wind;
    std::vector<double> phi;
    std::vector<double> flux;
    climate::Vec3Field velocity;
    std::vector<double> t_anomaly;
    std::vector<double> geopotential_m;
    std::vector<double> u_zonal;
    std::vector<std::uint8_t> wind_kind;
    int clipped_cells = 0;
    climate::terrain::TerrainFlowSummary terrainInfluence;
    int solver_iterations = 0;
    double solver_rel_residual = 0.0;
    bool solver_converged = false;
    double solver_rhs_mean = 0.0;
    std::string solver_method;
    double solver_tol = 0.0;
    int solver_max_iter = 0;
    double div_before_max = 0.0;
    double div_after_max = 0.0;
    double div_ratio = 0.0;
    double divergenceFinalMax = 0.0;
    double dragMean = 1.0;
    double blockedFraction = 0.0;
    double maxDragFraction = 0.0;
    std::string temperatureSource;
    std::string heightSource;
    std::vector<double> speed;
    // monthly
    std::vector<std::vector<double>> u_month;
    std::vector<std::vector<double>> v_month;
    std::vector<std::vector<double>> phi_month;
    std::vector<std::vector<double>> t_anomaly_month;
    std::vector<std::vector<std::uint8_t>> wind_kind_month;
    std::vector<int> clipped_cells_month;
    std::vector<int> solver_iterations_month;
    std::vector<bool> solver_converged_month;
    std::vector<double> solver_rel_residual_month;
    std::vector<std::vector<double>> flux_month;
    std::vector<double> terrainDragMean_month;
    std::vector<double> terrainBlockedFraction_month;
    std::vector<double> terrainMaxDragFraction_month;
};

namespace detail_dw {

inline std::vector<bool> coerceWater(const DomainGraph& g, const std::optional<std::vector<bool>>& is_water) {
    int n = g.n_domains();
    if (!is_water.has_value()) {
        std::vector<bool> out(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = g.domains[static_cast<std::size_t>(i)].is_water.value_or(false);
        return out;
    }
    std::vector<bool> arr = *is_water;
    if (arr.size() == 1) return std::vector<bool>(static_cast<std::size_t>(n), arr[0]);
    if (static_cast<int>(arr.size()) != n) throw std::invalid_argument("is_water shape mismatch");
    return arr;
}

struct DerivedHeight { std::optional<std::vector<double>> arr; std::string source; };

inline DerivedHeight deriveHeight(const DomainGraph& g, const std::optional<std::vector<double>>& height_m) {
    int n = g.n_domains();
    if (height_m.has_value()) {
        std::vector<double> arr = *height_m;
        if (arr.size() == 1) arr.assign(static_cast<std::size_t>(n), arr[0]);
        if (static_cast<int>(arr.size()) != n) throw std::invalid_argument("height_m shape mismatch");
        for (double x : arr) if (!std::isfinite(x)) throw std::invalid_argument("height_m contains NaN/inf");
        return {arr, "provided"};
    }
    std::vector<double> vals(static_cast<std::size_t>(n), 0.0);
    bool has = false;
    for (int i = 0; i < n; ++i) {
        const Domain& d = g.domains[static_cast<std::size_t>(i)];
        double hm = 0.0; bool got = false;
        if (d.elevation_mean_m.has_value()) { hm = *d.elevation_mean_m; got = true; }
        else if (d.elevation_min_m.has_value() && d.elevation_max_m.has_value()) {
            hm = (*d.elevation_min_m + *d.elevation_max_m) / 2.0; got = true;
        }
        if (got) { has = true; vals[static_cast<std::size_t>(i)] = hm; }
        else vals[static_cast<std::size_t>(i)] = 0.0;
    }
    if (!has) return {std::nullopt, "none"};
    return {vals, "domain-elevation"};
}

inline std::optional<std::vector<int>> deriveLandform(const DomainGraph& g, const std::optional<std::vector<int>>& landform_class) {
    int n = g.n_domains();
    if (landform_class.has_value()) {
        std::vector<int> arr = *landform_class;
        if (arr.size() == 1) arr.assign(static_cast<std::size_t>(n), arr[0]);
        if (static_cast<int>(arr.size()) != n) throw std::invalid_argument("landform_class shape mismatch");
        return arr;
    }
    std::vector<int> vals(static_cast<std::size_t>(n), 0);
    bool allNone = true;
    for (int i = 0; i < n; ++i) {
        if (g.domains[static_cast<std::size_t>(i)].landform_class.has_value()) {
            allNone = false;
            vals[static_cast<std::size_t>(i)] = *g.domains[static_cast<std::size_t>(i)].landform_class;
        } else vals[static_cast<std::size_t>(i)] = 0;
    }
    if (allNone) return std::nullopt;
    return vals;
}

inline std::pair<std::vector<double>, std::string> proxyTemperature(const std::vector<double>& lat, const std::optional<std::vector<double>>& height) {
    int n = static_cast<int>(lat.size());
    std::vector<double> t(static_cast<std::size_t>(n), 0.0);
    if (!height.has_value()) {
        for (int i = 0; i < n; ++i) t[static_cast<std::size_t>(i)] = 20.0 * std::cos(lat[static_cast<std::size_t>(i)] * climate::kDegToRad);
        return {t, "latitude-proxy"};
    }
    const auto& h = *height;
    for (int i = 0; i < n; ++i) t[static_cast<std::size_t>(i)] = 20.0 * std::cos(lat[static_cast<std::size_t>(i)] * climate::kDegToRad) - (h[static_cast<std::size_t>(i)] / 1000.0) * 6.5;
    return {t, "height-latitude-proxy"};
}

} // namespace detail_dw

inline WindDomainsResult runWindOne(const DomainGraph& g, const WindDomainsOptions& opts,
                                    const std::optional<std::vector<double>>& t_override = std::nullopt,
                                    const std::optional<std::string>& temp_override = std::nullopt) {
    WindDomainsOptions o = opts;
    if (t_override.has_value()) o.t_sfc = t_override;

    int n = g.n_domains();
    // lat/lon
    std::vector<double> lat, lon;
    if (o.lat_deg.has_value()) {
        lat = *o.lat_deg;
        if (lat.size() == 1) lat.assign(static_cast<std::size_t>(n), lat[0]);
        if (static_cast<int>(lat.size()) != n) throw std::invalid_argument("lat_deg shape mismatch");
    } else {
        lat.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) lat[static_cast<std::size_t>(i)] = g.domains[static_cast<std::size_t>(i)].centroid_lat;
    }
    if (o.lon_deg.has_value()) {
        lon = *o.lon_deg;
        if (lon.size() == 1) lon.assign(static_cast<std::size_t>(n), lon[0]);
        if (static_cast<int>(lon.size()) != n) throw std::invalid_argument("lon_deg shape mismatch");
    } else {
        lon.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) lon[static_cast<std::size_t>(i)] = g.domains[static_cast<std::size_t>(i)].centroid_lon;
    }
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(lat[static_cast<std::size_t>(i)]) || !std::isfinite(lon[static_cast<std::size_t>(i)]))
            throw std::invalid_argument("lat/lon non-finite");
    }

    auto water = detail_dw::coerceWater(g, o.is_water);
    auto heightRes = detail_dw::deriveHeight(g, o.height_m);
    auto lf = detail_dw::deriveLandform(g, o.landform_class);

    std::string temp_src = temp_override.value_or("");
    std::optional<std::vector<double>> t_arr;
    if (!o.t_sfc.has_value()) {
        auto pt = detail_dw::proxyTemperature(lat, heightRes.arr);
        t_arr = pt.first;
        if (temp_src.empty()) temp_src = pt.second;
    } else {
        std::vector<double> arr = *o.t_sfc;
        if (static_cast<int>(arr.size()) != n) throw std::invalid_argument("t_sfc shape mismatch");
        for (double x : arr) if (!std::isfinite(x)) throw std::invalid_argument("t_sfc non-finite");
        t_arr = arr;
        if (temp_src.empty()) temp_src = "provided";
    }
    if (temp_src.empty()) temp_src = "provided";

    bool do_terrain = o.terrain_influence && heightRes.arr.has_value();

    climate::CellGraph cg = toCellGraph(g);

    climate::wind::ThermalWindCellsResult base = climate::wind::thermalWindCells(
        cg, *t_arr, water, lat, lon,
        o.period_seconds, o.gravity, o.mode, o.u0, o.speed_limit,
        o.zonal_bins, o.solver_tol, o.solver_max_iter, o.solver_preconditioner,
        heightRes.arr.has_value() ? &(*heightRes.arr) : nullptr,
        false,
        lf.has_value() ? *lf : std::vector<int>{},
        o.terrain_params.has_value() ? &(*o.terrain_params) : nullptr);

    std::vector<double> u = base.u;
    std::vector<double> v = base.v;
    climate::terrain::TerrainFlowSummary terrainDiag = base.terrainInfluence;
    int clipped = base.clipped_cells;
    climate::Vec3Field vel = base.velocity;
    std::vector<double> flux = base.flux;
    double dragMean = 1.0;
    double blockedFraction = 0.0;
    double maxDragFraction = 0.0;

    if (do_terrain) {
        climate::terrain::TerrainFlowConfig cfg = o.terrain_params.has_value() ? *o.terrain_params : climate::terrain::TerrainFlowConfig();
        cfg.validate();
        std::vector<climate::terrain::TerrainPlugin> plugins = climate::terrain::defaultTerrainFlowPlugins(cfg);
        std::vector<double> h = *heightRes.arr;
        if (h.size() == 1) h.assign(static_cast<std::size_t>(n), h[0]);
        auto sg = climate::wind::meshSurfaceGradient(cg, h);
        std::vector<double> uu = u;
        std::vector<double> vv = v;
        std::vector<int> class_codes;
        if (lf.has_value() && cfg.class_binding) {
            class_codes = climate::terrain::normalizeLandformClass(*lf, static_cast<std::size_t>(n), true);
        }
        auto summary = climate::terrain::applyPluginLoop(uu, vv, h, sg.slope, sg.dh_dx, sg.dh_dy, lat, plugins, class_codes);
        int clipped_local = 0;
        std::vector<double> drag(static_cast<std::size_t>(n), 1.0);
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            double sb = std::hypot(u[ii], v[ii]);
            double sa = std::hypot(uu[ii], vv[ii]);
            if (sa > o.speed_limit) { double lim = o.speed_limit / std::max(sa, 1e-12); uu[ii] *= lim; vv[ii] *= lim; sa = std::hypot(uu[ii], vv[ii]); ++clipped_local; }
            drag[ii] = (sb > 1e-12) ? (sa / std::max(sb, 1e-12)) : 1.0;
        }
        clipped += clipped_local;
        u = std::move(uu);
        v = std::move(vv);
        terrainDiag = std::move(summary);
        terrainDiag.maxSlope = sg.slope.empty() ? 0.0 : *std::max_element(sg.slope.begin(), sg.slope.end());
        dragMean = 0.0;
        for (double d : drag) dragMean += d;
        dragMean = drag.empty() ? 1.0 : dragMean / static_cast<double>(drag.size());
        blockedFraction = 0.0;
        maxDragFraction = 0.0;
        for (const auto& ps : terrainDiag.plugins) {
            if (ps.blockedFraction > blockedFraction) blockedFraction = ps.blockedFraction;
            if (ps.maxDragFraction > maxDragFraction) maxDragFraction = ps.maxDragFraction;
        }
        vel = climate::wind::cellsVelocity(lon, lat, u, v);
        flux = climate::velocityToFlux(cg, vel);
    }

    std::vector<double> speed(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) speed[static_cast<std::size_t>(i)] = std::hypot(u[static_cast<std::size_t>(i)], v[static_cast<std::size_t>(i)]);

    auto div = climate::divergence(cg, flux);
    double dfm = 0.0;
    for (double d : div) dfm = std::max(dfm, std::fabs(d));

    WindDomainsResult res;
    res.u = u;
    res.v = v;
    res.u_wind = u;
    res.v_wind = v;
    res.phi = base.phi;
    res.flux = flux;
    res.velocity = vel;
    res.t_anomaly = base.t_anomaly;
    res.geopotential_m = base.geopotential_m;
    res.u_zonal = base.u_zonal;
    res.wind_kind = base.wind_kind;
    res.clipped_cells = clipped;
    res.terrainInfluence = terrainDiag;
    res.solver_iterations = base.solver_iterations;
    res.solver_rel_residual = base.solver_rel_residual;
    res.solver_converged = base.solver_converged;
    res.solver_rhs_mean = base.solver_rhs_mean;
    res.solver_method = base.solver_method;
    res.solver_tol = base.solver_tol;
    res.solver_max_iter = base.solver_max_iter;
    res.div_before_max = base.div_before_max;
    res.div_after_max = base.div_after_max;
    res.div_ratio = base.div_ratio;
    res.divergenceFinalMax = dfm;
    res.dragMean = dragMean;
    res.blockedFraction = blockedFraction;
    res.maxDragFraction = maxDragFraction;
    res.temperatureSource = temp_src;
    res.heightSource = heightRes.source;
    res.speed = speed;
    return res;
}

inline WindDomainsResult thermalWindDomains(const DomainGraph& graph, const WindDomainsOptions& opts = WindDomainsOptions{}) {
    WindDomainsResult res;
    int n = graph.n_domains();
    if (opts.t_month.has_value()) {
        const auto& months = *opts.t_month;
        if (months.size() != static_cast<std::size_t>(MESH_MONTHS)) throw std::invalid_argument("t_month shape mismatch");
        for (const auto& row : months) {
            if (static_cast<int>(row.size()) != n) throw std::invalid_argument("t_month shape mismatch");
            for (double x : row) if (!std::isfinite(x)) throw std::invalid_argument("t_month non-finite");
        }
    }
    if (opts.t_month.has_value() && !opts.t_sfc.has_value()) {
        const auto& months = *opts.t_month;
        std::vector<double> annual(static_cast<std::size_t>(n), 0.0);
        for (const auto& row : months) for (int i = 0; i < n; ++i) annual[static_cast<std::size_t>(i)] += row[static_cast<std::size_t>(i)];
        for (int i = 0; i < n; ++i) annual[static_cast<std::size_t>(i)] /= static_cast<double>(months.size());
        res = runWindOne(graph, opts, annual, "t_month_mean");
    } else {
        res = runWindOne(graph, opts);
    }

    if (opts.t_month.has_value()) {
        const auto& months = *opts.t_month;
        res.u_month.assign(MESH_MONTHS, std::vector<double>(static_cast<std::size_t>(n)));
        res.v_month.assign(MESH_MONTHS, std::vector<double>(static_cast<std::size_t>(n)));
        res.phi_month.assign(MESH_MONTHS, std::vector<double>(static_cast<std::size_t>(n)));
        res.t_anomaly_month.assign(MESH_MONTHS, std::vector<double>(static_cast<std::size_t>(n)));
        res.wind_kind_month.assign(MESH_MONTHS, std::vector<std::uint8_t>(static_cast<std::size_t>(n)));
        res.clipped_cells_month.assign(MESH_MONTHS, 0);
        res.solver_iterations_month.assign(MESH_MONTHS, 0);
        res.solver_converged_month.assign(MESH_MONTHS, false);
        res.solver_rel_residual_month.assign(MESH_MONTHS, 0.0);
        res.flux_month.assign(MESH_MONTHS, std::vector<double>());
        res.terrainDragMean_month.assign(MESH_MONTHS, 0.0);
        res.terrainBlockedFraction_month.assign(MESH_MONTHS, 0.0);
        res.terrainMaxDragFraction_month.assign(MESH_MONTHS, 0.0);
        for (int m = 0; m < MESH_MONTHS; ++m) {
            WindDomainsResult rm = runWindOne(graph, opts, months[static_cast<std::size_t>(m)]);
            res.u_month[static_cast<std::size_t>(m)] = rm.u;
            res.v_month[static_cast<std::size_t>(m)] = rm.v;
            res.phi_month[static_cast<std::size_t>(m)] = rm.phi;
            res.t_anomaly_month[static_cast<std::size_t>(m)] = rm.t_anomaly;
            res.wind_kind_month[static_cast<std::size_t>(m)] = rm.wind_kind;
            res.clipped_cells_month[static_cast<std::size_t>(m)] = rm.clipped_cells;
            res.solver_iterations_month[static_cast<std::size_t>(m)] = rm.solver_iterations;
            res.solver_converged_month[static_cast<std::size_t>(m)] = rm.solver_converged;
            res.solver_rel_residual_month[static_cast<std::size_t>(m)] = rm.solver_rel_residual;
            res.flux_month[static_cast<std::size_t>(m)] = rm.flux;
            res.terrainDragMean_month[static_cast<std::size_t>(m)] = rm.dragMean;
            res.terrainBlockedFraction_month[static_cast<std::size_t>(m)] = rm.blockedFraction;
            res.terrainMaxDragFraction_month[static_cast<std::size_t>(m)] = rm.maxDragFraction;
        }
    }
    return res;
}

// Aliases
inline WindDomainsResult thermalWindDomainGraph(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult thermalWindOnDomains(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult windOnDomains(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult windTransport(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult transportWind(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult runWind(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult runWindTransport(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult domainWindTransport(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult windTransportDomains(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult thermalWindCells(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }
inline WindDomainsResult windTransportStep(const DomainGraph& g, const WindDomainsOptions& o = WindDomainsOptions{}) { return thermalWindDomains(g, o); }

inline std::vector<double> windDivergence(const DomainGraph& graph, const std::vector<double>& flux) {
    climate::CellGraph cg = toCellGraph(graph);
    return climate::divergence(cg, flux);
}

#ifndef RFT_VECTOR_DIVERGENCE_DEFINED
#define RFT_VECTOR_DIVERGENCE_DEFINED
inline std::vector<double> divergence(const DomainGraph& graph, const std::vector<double>& flux) { return windDivergence(graph, flux); }
#endif

inline bool windAntisymmetryCheck(const DomainGraph& graph, const std::vector<double>& flux) {
    auto d1 = windDivergence(graph, flux);
    std::vector<double> neg(flux.size());
    for (std::size_t i = 0; i < flux.size(); ++i) neg[i] = -flux[i];
    auto d2 = windDivergence(graph, neg);
    for (std::size_t i = 0; i < d1.size(); ++i) {
        double tol = 1e-8 + 1e-5 * std::fabs(d1[i]);
        if (std::fabs(d1[i] + d2[i]) > tol) return false;
    }
    return true;
}
inline bool wind_antisymmetry_check(const DomainGraph& graph, const std::vector<double>& flux) { return windAntisymmetryCheck(graph, flux); }

} // namespace riftfall::sgm::vector_regions
