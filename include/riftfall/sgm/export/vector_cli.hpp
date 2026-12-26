#pragma once

// export/vector_cli.hpp
// PORT of planetgen/vector_regions/vector_cli.py (VEC-V4b-3b additive).
// Header-only, std-only. Projects domain-native vector result to grid-shaped
// climate payload expected by legacy CLI/state/budget writers.
// No physics changes; NOT-COMPARABLE projection (nearest domain centroid).
//
// Namespace: riftfall::sgm::exporters (export is a C++ keyword).
//
// [G] Simplifications / decisions:
// - Python run_pipeline_vector_cli() is not ported (depends on full vector
//   pipeline). We port nearestDomainIndex + vectorResultToCliClimate contract.
// - Weather model is a deterministic minimal placeholder block with
//   seed/rng_algorithm/period_seconds/pressure_pa/radius_m/gravity_m_s2
//   (full WeatherModel build is out of scope for W30b; documented).
// - Regular field projection uses resize-like repeat/truncate semantics to
//   match Python np.resize when domain vector length != n_domains.
// - Sea-ice projection is STRICT (S1/V4c-s1): wrong annual length => no ice
//   block; wrong annual component length => component skipped (annual kept);
//   wrong monthly shape => component skipped; no silent resize/truncation.
// - Monthly inputs accept 12xN or Nx12 (only when unambiguous, N!=12) as in Python.
// - koppen/biomes are provided as map<int,int> (domain id -> value); missing -> 0.
// - Config/diagnostics are stored as structured fields (C++ typed), not a
//   generic Python dict; names/values mirror Python output.

#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

struct CliParams {
    int grid_w = 0;
    int grid_h = 0;
    double rotation_period_seconds = 86400.0;
    double p0_hpa = 1013.25;
    double gravity_m_s2 = 9.81;
    double planet_radius_km = 0.0; // 0 => derive from graph.radius_m/1000
    double rotation_axis_tilt_deg = 23.5;
    double orbit_eccentricity = 0.0;
    bool rotation_tidal_lock = false;
    bool rotation_retrograde = false;
};

struct SeaIceInput {
    std::vector<double> ice_fraction_annual;      // N
    std::vector<double> ice_thickness_annual;     // N
    std::vector<std::uint8_t> ice_bridge_mask_annual; // N
    std::vector<std::uint8_t> flow_mask_annual;   // N
    // Monthly: 12*N month-major (m*N + i). Empty = absent.
    std::vector<double> ice_fraction;             // 12*N
    std::vector<double> ice_thickness_m;          // 12*N
    std::vector<std::uint8_t> fast_ice_mask;      // 12*N
    std::vector<std::uint8_t> ice_bridge_mask;    // 12*N
    std::vector<std::uint8_t> flow_mask_month;    // 12*N
};

struct CliVectorInput {
    const vector_regions::DomainGraph* graph = nullptr;
    std::vector<double> temperature;
    std::vector<double> precip;
    std::vector<double> u_wind;
    std::vector<double> v_wind;
    std::vector<double> ocean_u;
    std::vector<double> ocean_v;
    std::vector<std::uint8_t> is_water; // domain mask (0/1)
    std::vector<double> height_m;
    std::map<int, int> koppen;
    std::map<int, int> biomes;
    int width = 0;
    int height = 0;
    std::optional<SeaIceInput> sea_ice;
    // Optional meta/provenance strings for diagnostics.vector block.
    std::string meta_pipeline = "vector-climate-pipeline";
    std::string meta_version = "v4b-3a";
    std::map<std::string, std::string> meta_extra;
    std::map<std::string, std::string> provenance;
};

struct IceBlock {
    std::vector<double> ice_fraction_annual;      // ny*nx
    std::vector<double> ice_thickness_annual;     // optional
    std::vector<std::uint8_t> ice_bridge_mask_annual; // optional
    std::vector<std::uint8_t> flow_mask_annual;   // optional
    std::vector<double> ice_fraction;             // 12*ny*nx optional
    std::vector<double> ice_thickness_m;          // 12*ny*nx optional
    std::vector<std::uint8_t> fast_ice_mask;      // 12*ny*nx optional
    std::vector<std::uint8_t> ice_bridge_mask;    // 12*ny*nx optional
    std::vector<std::uint8_t> flow_mask_month;    // 12*ny*nx optional
    bool has_ice_thickness_annual = false;
    bool has_ice_bridge_mask_annual = false;
    bool has_flow_mask_annual = false;
    bool has_ice_fraction = false;
    bool has_ice_thickness_m = false;
    bool has_fast_ice_mask = false;
    bool has_ice_bridge_mask = false;
    bool has_flow_mask_month = false;
};

struct ClimateConfig {
    double s0Wm2 = 1361.0;
    double s0Scale = 1.0;
    std::string s0Source = "vector-cli-adapter";
    double starLuminosityLSun = 1.0;
    double starDistanceAU = 1.0;
    double tiltDeg = 23.5;
    double periodSeconds = 86400.0;
    double eccentricity = 0.0;
    double greenhouseForcingWm2 = 0.0;
    double pressurePa = 101325.0;
    double gravityMs2 = 9.81;
    double salinityPpt = 35.0;
    double landAlbedo = 0.2;
    double oceanAlbedo = 0.06;
    double iceAlbedo = 0.6;
    double cloudinessDefault = 0.5;
    std::string moisturePrepassMode = "vector-adapter";
    std::string computeBackend = "cpu";
    double transportDWm2K = 0.0;
    double transportBWm2K = 4.0;
    double radiusKm = 0.0;
    bool tidalLock = false;
    bool retrograde = false;
};

struct WeatherModelPlaceholder {
    // [G] Minimal deterministic placeholder (full Python WeatherModel out of scope).
    unsigned int seed = 0;
    std::string rng_algorithm = "pcg32";
    double period_seconds = 86400.0;
    double pressure_pa = 101325.0;
    double radius_m = 6371000.0;
    double gravity_m_s2 = 9.81;
};

struct CliClimate {
    int version = 1;
    std::string climate_engine = "vector";
    int nx = 0;
    int ny = 0;
    std::vector<double> lat; // ny
    std::vector<double> lon; // nx
    std::vector<double> height_m; // ny*nx
    std::vector<std::uint8_t> is_water; // ny*nx
    std::vector<double> temperature_c; // ny*nx
    std::vector<double> wind_u; // ny*nx
    std::vector<double> wind_v; // ny*nx
    std::vector<double> u_month; // 12*ny*nx
    std::vector<double> v_month; // 12*ny*nx
    std::vector<double> ocean_u; // ny*nx
    std::vector<double> ocean_v; // ny*nx
    std::vector<double> t_ocean; // ny*nx (=temp)
    std::vector<double> t_anomaly; // ny*nx zeros
    std::vector<double> salinity_ppt; // ny*nx (35)
    std::vector<std::uint8_t> current_kind; // ny*nx zeros
    std::vector<int> koppen; // ny*nx
    std::vector<int> biome_id; // ny*nx
    std::vector<double> precip_mm_year; // ny*nx
    std::vector<double> precip_month; // 12*ny*nx
    std::optional<IceBlock> ice;
    std::string diagnostics_engine = "vector";
    std::string diagnostics_projection = "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)";
    // diagnostics.vector payload (minimal)
    std::string vector_meta_pipeline;
    std::string vector_meta_version;
    int vector_meta_n_domains = 0;
    int vector_meta_n_edges = 0;
    std::map<std::string, std::string> vector_provenance;
    int vector_config_width = 0;
    int vector_config_height = 0;
    ClimateConfig config;
    WeatherModelPlaceholder weather_model;
};

namespace detail {

inline double wrapPi(double x) {
    // Wrap to [-pi, pi] like Python: (x + pi) % (2*pi) - pi
    const double two_pi = 2.0 * std::numbers::pi;
    x = std::fmod(x + std::numbers::pi, two_pi);
    if (x < 0.0) x += two_pi;
    return x - std::numbers::pi;
}

inline std::vector<double> resizeLikeNumpy(const std::vector<double>& src, std::size_t n) {
    std::vector<double> out(n, 0.0);
    if (n == 0) return out;
    if (src.empty()) return out;
    for (std::size_t i = 0; i < n; ++i) out[i] = src[i % src.size()];
    return out;
}

inline std::vector<std::uint8_t> resizeLikeNumpyU8(const std::vector<std::uint8_t>& src, std::size_t n) {
    std::vector<std::uint8_t> out(n, 0);
    if (n == 0) return out;
    if (src.empty()) return out;
    for (std::size_t i = 0; i < n; ++i) out[i] = src[i % src.size()];
    return out;
}

inline bool sameSizeDouble(const std::vector<double>& a, std::size_t n) { return a.size() == n; }
inline bool sameSizeU8(const std::vector<std::uint8_t>& a, std::size_t n) { return a.size() == n; }

} // namespace detail

// Nearest domain index for each query point (flat lat/lon arrays, same length).
// Deterministic tie-break: smallest domain index (scan order).
inline std::vector<int> nearestDomainIndex(const vector_regions::DomainGraph& graph,
                                           const std::vector<double>& lat_deg_flat,
                                           const std::vector<double>& lon_deg_flat) {
    if (lat_deg_flat.size() != lon_deg_flat.size()) {
        throw std::invalid_argument("nearestDomainIndex: lat/lon size mismatch");
    }
    const std::size_t npts = lat_deg_flat.size();
    const std::size_t nd = graph.domains.size();
    std::vector<int> out(npts, 0);
    if (nd == 0) return out;

    std::vector<double> domLatRad(nd, 0.0);
    std::vector<double> domLonRad(nd, 0.0);
    for (std::size_t j = 0; j < nd; ++j) {
        domLatRad[j] = graph.domains[j].centroid_lat * std::numbers::pi / 180.0;
        domLonRad[j] = graph.domains[j].centroid_lon * std::numbers::pi / 180.0;
    }

    for (std::size_t i = 0; i < npts; ++i) {
        const double latRad = lat_deg_flat[i] * std::numbers::pi / 180.0;
        const double lonRad = lon_deg_flat[i] * std::numbers::pi / 180.0;
        const double cosLat = std::cos(latRad);
        int best = 0;
        double bestDist2 = std::numeric_limits<double>::infinity();
        for (std::size_t j = 0; j < nd; ++j) {
            const double dlat = latRad - domLatRad[j];
            double dlon = lonRad - domLonRad[j];
            dlon = detail::wrapPi(dlon);
            const double x = cosLat * dlon;
            const double dist2 = dlat * dlat + x * x;
            if (dist2 < bestDist2) {
                bestDist2 = dist2;
                best = static_cast<int>(j);
            }
            // tie: keep smallest index (do nothing on equality)
        }
        out[i] = best;
    }
    return out;
}

namespace detail {

inline std::vector<double> projectScalar(const std::vector<double>& src,
                                         const std::vector<int>& idx,
                                         std::size_t n_domains,
                                         std::size_t npts) {
    std::vector<double> a = src;
    if (a.size() != n_domains) a = resizeLikeNumpy(a, n_domains);
    std::vector<double> out(npts, 0.0);
    for (std::size_t i = 0; i < npts; ++i) {
        const int di = idx[i];
        if (di >= 0 && static_cast<std::size_t>(di) < a.size()) out[i] = a[static_cast<std::size_t>(di)];
    }
    return out;
}

inline std::vector<std::uint8_t> projectMaskU8(const std::vector<std::uint8_t>& src,
                                               const std::vector<int>& idx,
                                               std::size_t n_domains,
                                               std::size_t npts) {
    std::vector<std::uint8_t> a = src;
    if (a.size() != n_domains) a = resizeLikeNumpyU8(a, n_domains);
    std::vector<std::uint8_t> out(npts, 0);
    for (std::size_t i = 0; i < npts; ++i) {
        const int di = idx[i];
        if (di >= 0 && static_cast<std::size_t>(di) < a.size()) out[i] = a[static_cast<std::size_t>(di)] ? 1 : 0;
    }
    return out;
}

inline std::vector<int> projectKoppenLike(const std::map<int, int>& m,
                                          const vector_regions::DomainGraph& graph,
                                          const std::vector<int>& idx,
                                          std::size_t npts) {
    std::vector<int> byDomain(graph.domains.size(), 0);
    for (std::size_t i = 0; i < graph.domains.size(); ++i) {
        auto it = m.find(graph.domains[i].id);
        if (it != m.end()) byDomain[i] = it->second;
    }
    std::vector<int> out(npts, 0);
    for (std::size_t i = 0; i < npts; ++i) {
        const int di = idx[i];
        if (di >= 0 && static_cast<std::size_t>(di) < byDomain.size()) out[i] = byDomain[static_cast<std::size_t>(di)];
    }
    return out;
}

inline std::vector<double> repeat12(const std::vector<double>& src) {
    std::vector<double> out;
    out.reserve(src.size() * 12);
    for (int m = 0; m < 12; ++m) out.insert(out.end(), src.begin(), src.end());
    return out;
}

// Strict projection for sea-ice annual component: wrong length -> empty (skip).
inline std::vector<double> projSeaIceAnnual(const std::vector<double>& src,
                                            const std::vector<int>& idx,
                                            std::size_t n_domains,
                                            std::size_t npts,
                                            bool& ok) {
    ok = false;
    if (src.size() != n_domains) return {};
    ok = true;
    std::vector<double> out(npts, 0.0);
    for (std::size_t i = 0; i < npts; ++i) {
        const int di = idx[i];
        if (di >= 0 && static_cast<std::size_t>(di) < src.size()) out[i] = src[static_cast<std::size_t>(di)];
    }
    return out;
}

inline std::vector<std::uint8_t> projSeaIceAnnualU8(const std::vector<std::uint8_t>& src,
                                                    const std::vector<int>& idx,
                                                    std::size_t n_domains,
                                                    std::size_t npts,
                                                    bool& ok) {
    ok = false;
    if (src.size() != n_domains) return {};
    ok = true;
    std::vector<std::uint8_t> out(npts, 0);
    for (std::size_t i = 0; i < npts; ++i) {
        const int di = idx[i];
        if (di >= 0 && static_cast<std::size_t>(di) < src.size()) out[i] = src[static_cast<std::size_t>(di)] ? 1 : 0;
    }
    return out;
}

// Strict projection for sea-ice monthly component.
// Accepts 12*N (month-major) or N*12 only when unambiguous (N!=12).
// Returns 12*npts month-major. ok=false => skip.
inline std::vector<double> projSeaIceMonthly(const std::vector<double>& src,
                                             const std::vector<int>& idx,
                                             std::size_t n_domains,
                                             std::size_t npts,
                                             bool& ok) {
    ok = false;
    const std::size_t n = n_domains;
    const bool shape12N = (src.size() == 12 * n);
    const bool shapeN12 = (src.size() == n * 12 && n != 12);
    if (!shape12N && !shapeN12) return {};

    std::vector<double> out(12 * npts, 0.0);
    for (std::size_t m = 0; m < 12; ++m) {
        for (std::size_t i = 0; i < npts; ++i) {
            const int di = idx[i];
            if (di < 0 || static_cast<std::size_t>(di) >= n) continue;
            const std::size_t srcIndex = shape12N ? (m * n + static_cast<std::size_t>(di))
                                                  : (static_cast<std::size_t>(di) * 12 + m);
            out[m * npts + i] = src[srcIndex];
        }
    }
    ok = true;
    return out;
}

inline std::vector<std::uint8_t> projSeaIceMonthlyU8(const std::vector<std::uint8_t>& src,
                                                     const std::vector<int>& idx,
                                                     std::size_t n_domains,
                                                     std::size_t npts,
                                                     bool& ok) {
    ok = false;
    const std::size_t n = n_domains;
    const bool shape12N = (src.size() == 12 * n);
    const bool shapeN12 = (src.size() == n * 12 && n != 12);
    if (!shape12N && !shapeN12) return {};

    std::vector<std::uint8_t> out(12 * npts, 0);
    for (std::size_t m = 0; m < 12; ++m) {
        for (std::size_t i = 0; i < npts; ++i) {
            const int di = idx[i];
            if (di < 0 || static_cast<std::size_t>(di) >= n) continue;
            const std::size_t srcIndex = shape12N ? (m * n + static_cast<std::size_t>(di))
                                                  : (static_cast<std::size_t>(di) * 12 + m);
            out[m * npts + i] = src[srcIndex] ? 1 : 0;
        }
    }
    ok = true;
    return out;
}

} // namespace detail

inline CliClimate vectorResultToCliClimate(const CliVectorInput& input,
                                           const CliParams& params,
                                           unsigned int seed = 0,
                                           const std::string& rng_algorithm = "pcg32") {
    if (input.graph == nullptr) throw std::invalid_argument("vectorResultToCliClimate: graph is null");
    const auto& graph = *input.graph;
    const std::size_t nd = graph.domains.size();

    int nx = params.grid_w > 0 ? params.grid_w : input.width;
    int ny = params.grid_h > 0 ? params.grid_h : input.height;
    if (nx <= 0 || ny <= 0) throw std::invalid_argument("vectorResultToCliClimate: grid size must be > 0");

    CliClimate out;
    out.nx = nx;
    out.ny = ny;
    out.lat.assign(static_cast<std::size_t>(ny), 0.0);
    out.lon.assign(static_cast<std::size_t>(nx), 0.0);
    for (int j = 0; j < ny; ++j) out.lat[static_cast<std::size_t>(j)] = 90.0 - (static_cast<double>(j) + 0.5) * 180.0 / static_cast<double>(ny);
    for (int i = 0; i < nx; ++i) out.lon[static_cast<std::size_t>(i)] = -180.0 + (static_cast<double>(i) + 0.5) * 360.0 / static_cast<double>(nx);

    const std::size_t npts = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    std::vector<double> latFlat(npts, 0.0);
    std::vector<double> lonFlat(npts, 0.0);
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t k = static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i);
            latFlat[k] = out.lat[static_cast<std::size_t>(j)];
            lonFlat[k] = out.lon[static_cast<std::size_t>(i)];
        }
    }
    const std::vector<int> idx = nearestDomainIndex(graph, latFlat, lonFlat);

    out.height_m = detail::projectScalar(input.height_m, idx, nd, npts);
    out.is_water = detail::projectMaskU8(input.is_water, idx, nd, npts);
    out.temperature_c = detail::projectScalar(input.temperature, idx, nd, npts);
    out.precip_mm_year = detail::projectScalar(input.precip, idx, nd, npts);
    for (double& v : out.precip_mm_year) if (v < 0.0) v = 0.0;
    out.wind_u = detail::projectScalar(input.u_wind, idx, nd, npts);
    out.wind_v = detail::projectScalar(input.v_wind, idx, nd, npts);
    out.ocean_u = detail::projectScalar(input.ocean_u, idx, nd, npts);
    out.ocean_v = detail::projectScalar(input.ocean_v, idx, nd, npts);
    out.t_ocean = out.temperature_c;
    out.t_anomaly.assign(npts, 0.0);
    out.salinity_ppt.assign(npts, 35.0);
    out.current_kind.assign(npts, 0);
    out.koppen = detail::projectKoppenLike(input.koppen, graph, idx, npts);
    out.biome_id = detail::projectKoppenLike(input.biomes, graph, idx, npts);

    out.u_month = detail::repeat12(out.wind_u);
    out.v_month = detail::repeat12(out.wind_v);
    out.precip_month = detail::repeat12(out.precip_mm_year);

    // Sea-ice strict projection (S1/V4c-s1).
    if (input.sea_ice.has_value()) {
        const SeaIceInput& si = *input.sea_ice;
        bool annualOk = false;
        std::vector<double> annual = detail::projSeaIceAnnual(si.ice_fraction_annual, idx, nd, npts, annualOk);
        if (annualOk) {
            IceBlock ib;
            ib.ice_fraction_annual = std::move(annual);

            bool ok = false;
            auto thA = detail::projSeaIceAnnual(si.ice_thickness_annual, idx, nd, npts, ok);
            if (ok) { ib.ice_thickness_annual = std::move(thA); ib.has_ice_thickness_annual = true; }
            ok = false;
            auto brA = detail::projSeaIceAnnualU8(si.ice_bridge_mask_annual, idx, nd, npts, ok);
            if (ok) { ib.ice_bridge_mask_annual = std::move(brA); ib.has_ice_bridge_mask_annual = true; }
            ok = false;
            auto flA = detail::projSeaIceAnnualU8(si.flow_mask_annual, idx, nd, npts, ok);
            if (ok) { ib.flow_mask_annual = std::move(flA); ib.has_flow_mask_annual = true; }

            // Monthly components: only project if source is non-empty and valid shape.
            if (!si.ice_fraction.empty()) {
                ok = false; auto m = detail::projSeaIceMonthly(si.ice_fraction, idx, nd, npts, ok);
                if (ok) { ib.ice_fraction = std::move(m); ib.has_ice_fraction = true; }
            }
            if (!si.ice_thickness_m.empty()) {
                ok = false; auto m = detail::projSeaIceMonthly(si.ice_thickness_m, idx, nd, npts, ok);
                if (ok) { ib.ice_thickness_m = std::move(m); ib.has_ice_thickness_m = true; }
            }
            if (!si.fast_ice_mask.empty()) {
                ok = false; auto m = detail::projSeaIceMonthlyU8(si.fast_ice_mask, idx, nd, npts, ok);
                if (ok) { ib.fast_ice_mask = std::move(m); ib.has_fast_ice_mask = true; }
            }
            if (!si.ice_bridge_mask.empty()) {
                ok = false; auto m = detail::projSeaIceMonthlyU8(si.ice_bridge_mask, idx, nd, npts, ok);
                if (ok) { ib.ice_bridge_mask = std::move(m); ib.has_ice_bridge_mask = true; }
            }
            if (!si.flow_mask_month.empty()) {
                ok = false; auto m = detail::projSeaIceMonthlyU8(si.flow_mask_month, idx, nd, npts, ok);
                if (ok) { ib.flow_mask_month = std::move(m); ib.has_flow_mask_month = true; }
            }
            out.ice = std::move(ib);
        }
        // invalid annual => no ice block
    }

    out.diagnostics_engine = "vector";
    out.diagnostics_projection = "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)";
    out.vector_meta_pipeline = input.meta_pipeline;
    out.vector_meta_version = input.meta_version;
    out.vector_meta_n_domains = static_cast<int>(nd);
    out.vector_meta_n_edges = graph.n_edges();
    out.vector_provenance = input.provenance;
    out.vector_config_width = nx;
    out.vector_config_height = ny;

    out.config.s0Wm2 = 1361.0;
    out.config.s0Scale = 1.0;
    out.config.s0Source = "vector-cli-adapter";
    out.config.starLuminosityLSun = 1.0;
    out.config.starDistanceAU = 1.0;
    out.config.tiltDeg = params.rotation_axis_tilt_deg;
    out.config.periodSeconds = params.rotation_period_seconds;
    out.config.eccentricity = params.orbit_eccentricity;
    out.config.greenhouseForcingWm2 = 0.0;
    out.config.pressurePa = params.p0_hpa * 100.0;
    out.config.gravityMs2 = params.gravity_m_s2;
    out.config.salinityPpt = 35.0;
    out.config.landAlbedo = 0.2;
    out.config.oceanAlbedo = 0.06;
    out.config.iceAlbedo = 0.6;
    out.config.cloudinessDefault = 0.5;
    out.config.moisturePrepassMode = "vector-adapter";
    out.config.computeBackend = "cpu";
    out.config.transportDWm2K = 0.0;
    out.config.transportBWm2K = 4.0;
    out.config.radiusKm = (params.planet_radius_km > 0.0) ? params.planet_radius_km : (graph.radius_m / 1000.0);
    out.config.tidalLock = params.rotation_tidal_lock;
    out.config.retrograde = params.rotation_retrograde;

    out.weather_model.seed = seed;
    out.weather_model.rng_algorithm = rng_algorithm;
    out.weather_model.period_seconds = params.rotation_period_seconds;
    out.weather_model.pressure_pa = params.p0_hpa * 100.0;
    out.weather_model.radius_m = graph.radius_m;
    out.weather_model.gravity_m_s2 = params.gravity_m_s2;

    return out;
}

} // namespace riftfall::sgm::exporters

