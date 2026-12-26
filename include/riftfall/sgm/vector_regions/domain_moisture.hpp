#pragma once

// vector_regions/domain_moisture.hpp
// PORT of planetgen/vector_regions/domain_moisture.py (VEC-V4b-1/2b).
// Header-only, std-only.
//
// Conservative moisture/precipitation budget on a DomainGraph:
//   - wind flux from (u,v) via climate::solver::velocityToFlux on toCellGraph
//   - conservative upwind advection (domain_transport) with CFL substeps
//   - local least-squares domain height gradient + orographic precip
//   - shadow/rainout relaxation (SHADOW_LAND/OCEAN_M)
//   - convergence term from upwind moisture-flux divergence (convergence_k)
//   - E-P bookkeeping, evaporation rescaling (balance report), runoff clamp
//   - monthly (12,N) driver + annual aggregation
//   - applied-term mass budget closure diagnostics
//
// Reuses (read-only): climate::moisture (Magnus/sat/cond/evap/rh/cloudiness,
// constants), climate::solver::velocityToFlux, domain_transport (CFL/upwind).
//
// [G] Simplifications:
//   - _monthly_driver accepts scalar, (n), (12*n flat row-major month-major),
//     (n*12 flat domain-major) is NOT ambiguous here; callers should pass the
//     explicit (12,n) layout as vector<vector<double>> or flat month-major.
//     C++ API takes vectors/matrices explicitly (no numpy shapes).
//   - orographic rate uses local least-squares gradient (same as Python) but
//     no grid bilinear shadow sampler.
//   - Aggregation field-mapping dict parsing (Python V3a style) is omitted;
//     pass explicit arrays.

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
#include "riftfall/sgm/climate/moisture.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/domain_transport.hpp"

namespace riftfall::sgm::vector_regions {

inline constexpr int    MOISTURE_MESH_MONTHS = 12;
inline constexpr double MOISTURE_MASS_TINY = 1.0e-12;
inline constexpr double MOISTURE_NEG_TOL = 1.0e-9;

struct MoistureBudgetDiagnostics {
    double mass_before = 0.0;
    double mass_after = 0.0;
    double mass_lhs = 0.0;
    double mass_rhs = 0.0;
    double mass_residual = 0.0;
    double mass_residual_abs = 0.0;
    double mass_residual_rel = 0.0;
    double transport_net = 0.0;
    double min_moisture = 0.0;
    double max_moisture = 0.0;
    double min_precipitation_mm_year = 0.0;
    double max_precipitation_mm_year = 0.0;
    double min_w_sat = 0.0;
    double max_w_sat = 0.0;
    double cfl_max = 0.0;
    double cfl_macro = 0.0;
    int n_sub = 1;
    int substeps = 1;
    double dt_sub = 0.0;
    double dt_seconds = 0.0;
    int steps = 1;
    int months = 1;
    double orographic_fraction = 0.0;
    double neg_clip_mass = 0.0;
    std::string temperature_source;
    std::string wind_flux_source;
    double evap_scale = 1.0;
    double balance_ratio = 0.0;
    bool shadow_rainout = true;
    double convergence_k = climate::CONVERGENCE_K;
    double source_applied_mass = 0.0;
    double evap_applied_mass = 0.0;
    double precip_applied_mass = 0.0;
    double runoff_applied_mass = 0.0;
    double shadow_applied_mass = 0.0;
    double adv_renorm_mass = 0.0;
    double wmax_clip_mass = 0.0;
    double source_nominal_mass = 0.0;
    double mass_applied_delta = 0.0;
    double mass_ref = 0.0;
    std::string budget_basis = "applied_terms_v4b2b_f1";
};

struct MoistureBudgetResult {
    std::vector<double> moisture; // w
    std::vector<double> w;
    std::vector<double> precipitation_mm_year;
    std::vector<double> precipitation_mm_interval;
    std::vector<double> evaporation_mm_year;
    std::vector<double> evaporation_mm_interval; // scaled
    std::vector<double> runoff_mm_year;
    std::vector<double> runoff_mm_interval;
    std::vector<double> source_mm_year;
    std::vector<double> source_mm_interval;
    std::vector<double> p_ls_mm_year;
    std::vector<double> p_conv_mm_year;
    std::vector<double> p_oro_mm_year;
    std::vector<double> w_sat;
    std::vector<double> q_sat;
    std::vector<double> rh;
    std::vector<double> cloudiness;
    MoistureBudgetDiagnostics diagnostics;
    double mass_residual = 0.0;
    double mass_residual_abs = 0.0;
    double mass_residual_rel = 0.0;
    int n_sub = 1;
    double cfl_max = 0.0;
    double cfl_macro = 0.0;
    double orographic_fraction = 0.0;
    double evap_scale = 1.0;
    double balance_ratio = 0.0;
    // monthly (month-major: m*nd + i)
    bool has_monthly = false;
    int months = 1;
    std::vector<double> w_month;          // 12*n
    std::vector<double> precip_month;     // mm/year-equiv slices
    std::vector<double> evap_month;
    std::vector<double> runoff_month;
    std::vector<double> p_ls_month;
    std::vector<double> p_conv_month;
    std::vector<double> p_oro_month;
    std::vector<double> precip_month_mm_interval;
    std::vector<double> t_month;          // 12*n
};

namespace moisture_domain_detail {

inline void requireFinite(double v, const char* name) {
    if (!std::isfinite(v)) throw std::invalid_argument(std::string(name) + ": not finite");
}
inline void requireFiniteVec(const std::vector<double>& v, const char* name) {
    for (double x : v) if (!std::isfinite(x)) throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
}
inline std::vector<double> arr(const char* name, const std::vector<double>* value, std::size_t n,
                               const std::vector<double>* default_single = nullptr) {
    std::vector<double> out;
    if (!value) {
        if (!default_single) throw std::invalid_argument(std::string(name) + ": value is required");
        if (default_single->size() == 1) out.assign(n, (*default_single)[0]);
        else if (default_single->size() == n) out = *default_single;
        else throw std::invalid_argument(std::string(name) + ": bad default size");
    } else {
        if (value->size() == 1) out.assign(n, (*value)[0]);
        else if (value->size() == n) out = *value;
        else throw std::invalid_argument(std::string(name) + ": bad size");
    }
    requireFiniteVec(out, name);
    return out;
}

inline std::vector<std::uint8_t> waterFlags(const DomainGraph& g, const std::vector<std::uint8_t>* is_water) {
    const std::size_t n = g.domains.size();
    std::vector<std::uint8_t> out(n, 0);
    if (!is_water) {
        for (std::size_t i = 0; i < n; ++i) {
            const Domain& d = g.domains[i];
            if (d.is_water.has_value()) { out[i] = (*d.is_water) ? 1 : 0; continue; }
            std::string k = d.kind;
            for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            out[i] = (k == "ocean" || k == "shelf" || k == "lake" || k == "water" || k == "sea") ? 1 : 0;
        }
        return out;
    }
    if (is_water->size() == 1) { out.assign(n, (*is_water)[0] ? 1 : 0); return out; }
    if (is_water->size() != n) throw std::invalid_argument("is_water: bad size");
    for (std::size_t i = 0; i < n; ++i) out[i] = (*is_water)[i] ? 1 : 0;
    return out;
}

inline climate::Vec3Field uvToXyz(const std::vector<double>& u, const std::vector<double>& v,
                                  const std::vector<double>& lat_deg, const std::vector<double>& lon_deg) {
    const std::size_t n = u.size();
    climate::Vec3Field out(n, {0.0, 0.0, 0.0});
    const double pi = 3.14159265358979323846;
    for (std::size_t i = 0; i < n; ++i) {
        const double lat = lat_deg[i] * pi / 180.0;
        const double lon = lon_deg[i] * pi / 180.0;
        const double east_x = -std::sin(lon);
        const double east_y =  std::cos(lon);
        const double east_z =  0.0;
        const double north_x = -std::sin(lat) * std::cos(lon);
        const double north_y = -std::sin(lat) * std::sin(lon);
        const double north_z =  std::cos(lat);
        out[i][0] = u[i] * east_x + v[i] * north_x;
        out[i][1] = u[i] * east_y + v[i] * north_y;
        out[i][2] = u[i] * east_z + v[i] * north_z;
    }
    return out;
}

inline std::vector<double> coerceWindFlux(const DomainGraph& g,
                                          const std::vector<double>* wind_flux,
                                          const std::vector<double>* u,
                                          const std::vector<double>* v,
                                          const std::vector<double>* lat_deg,
                                          const std::vector<double>* lon_deg) {
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (wind_flux) {
        if (wind_flux->size() != ne) throw std::invalid_argument("wind_flux: bad size");
        requireFiniteVec(*wind_flux, "wind_flux");
        return *wind_flux;
    }
    if (!u || !v) return std::vector<double>(ne, 0.0);
    std::vector<double> uu = arr("u", u, n, nullptr);
    std::vector<double> vv = arr("v", v, n, nullptr);
    std::vector<double> lat(n, 0.0), lon(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) { lat[i] = g.domains[i].centroid_lat; lon[i] = g.domains[i].centroid_lon; }
    if (lat_deg) lat = arr("lat_deg", lat_deg, n, nullptr);
    if (lon_deg) lon = arr("lon_deg", lon_deg, n, nullptr);
    const climate::Vec3Field vel = uvToXyz(uu, vv, lat, lon);
    const climate::CellGraph cg = toCellGraph(g);
    std::vector<double> flux = climate::velocityToFlux(cg, vel);
    if (flux.size() != ne) throw std::invalid_argument("derived wind_flux: bad size");
    return flux;
}

inline std::vector<double> domainLocalGradient(const DomainGraph& g, const std::vector<double>& field) {
    const std::size_t n = g.domains.size();
    const double pi = 3.14159265358979323846;
    std::vector<double> lat(n, 0.0), lon(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) { lat[i] = g.domains[i].centroid_lat * pi / 180.0; lon[i] = g.domains[i].centroid_lon * pi / 180.0; }
    const double r = (g.radius_m > 0.0) ? g.radius_m : EARTH_RADIUS_M;
    std::vector<double> grad(2 * n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& nbrs = g.domains[i].neighbors;
        if (nbrs.empty()) continue;
        // least squares A*g = b where rows [de,dn], b=dh
        double ata00=0, ata01=0, ata11=0, atb0=0, atb1=0;
        bool any=false;
        for (int jraw : nbrs) {
            if (jraw < 0) continue;
            const std::size_t j = static_cast<std::size_t>(jraw);
            if (j >= n || j == i) continue;
            double dlon = lon[j] - lon[i];
            if (dlon > pi) dlon -= 2.0*pi;
            if (dlon < -pi) dlon += 2.0*pi;
            const double de = r * std::cos(lat[i]) * dlon;
            const double dn = r * (lat[j] - lat[i]);
            if (std::abs(de) < 1e-9 && std::abs(dn) < 1e-9) continue;
            const double dh = field[j] - field[i];
            ata00 += de*de; ata01 += de*dn; ata11 += dn*dn;
            atb0 += de*dh; atb1 += dn*dh;
            any=true;
        }
        if (!any) continue;
        const double det = ata00*ata11 - ata01*ata01;
        double ge = 0.0, gn = 0.0;
        if (std::abs(det) >= 1e-18) {
            ge = ( ata11*atb0 - ata01*atb1) / det;
            gn = (-ata01*atb0 + ata00*atb1) / det;
        } else {
            // Rank-deficient (e.g. all neighbors along one axis): lstsq minimum-norm.
            // Solve using SVD-like 2x2 fallback: use the row direction.
            // For degenerate case, pick minimum-norm solution via normal equations
            // on the non-zero eigen direction.
            const double trace = ata00 + ata11;
            if (trace > 1e-18) {
                // One eigenvalue is ~trace, other ~0. Eigenvector of trace is (ata00, ata01) normalized.
                // Minimum-norm solution: g = (A^T b) * ( (A^T A) / trace ) / trace? Simpler: project.
                // Since A^T A is rank 1: A^T A = trace * v*v^T, v = (ata00,ata01)/sqrt(ata00^2+ata01^2)
                // but easier: ge = ata00*atb0+ata01*atb1 scaled... use direct formula:
                // min-norm sol of (A^T A) g = A^T b when rank1: g = (A^T b) / trace in eigenbasis.
                // Actually: let v be unit eigenvector for eigenvalue trace. Then g = v*(v.(A^T b))/trace.
                const double s2 = ata00*ata00 + ata01*ata01; // squared norm of first row of ATA
                if (s2 > 1e-30) {
                    // v = (ata00, ata01) / sqrt(s2) is eigenvector with eigenvalue trace
                    const double v0 = ata00; const double v1 = ata01;
                    const double vdot = v0*atb0 + v1*atb1;
                    ge = v0 * vdot / (s2 * trace / (ata00*ata00 + ata01*ata01));
                    // simplify: s2 = ata00^2+ata01^2, but also trace = ata00+ata11 and for rank1 ata11 = ata01^2/ata00
                    // easier direct: g = (ata00, ata01) * (ata00*atb0 + ata01*atb1) / (trace * (ata00^2+ata01^2)? )
                    // Wait - better use: (A^T A) = [[a,b],[b,c]] rank1 => c=b*b/a, trace=a+c.
                    // eigenvector [a,b], eigenvalue a+c. min-norm: g = [a,b]*(a*atb0+b*atb1)/( (a+c)*(a^2+b^2) ? ) Let's compute properly.
                    ge = 0.0; gn = 0.0; // will set below
                }
                // Robust rank-1 minimum-norm solution:
                // A^T A = u u^T scaled. Find any nonzero row/col.
                double r0 = ata00, r1 = ata01;
                double rnorm2 = r0*r0 + r1*r1;
                if (rnorm2 <= 1e-30) { r0 = ata01; r1 = ata11; rnorm2 = r0*r0 + r1*r1; }
                if (rnorm2 > 1e-30) {
                    // g = r * (r . atb) / (rnorm2 * trace)  (since ATA*r = trace*r)
                    // but need to be careful: ATA = r*r^T / (r0) if r0!=0 etc.
                    // Better: use (ATA + 0)^+ via eigen: lambda=trace, v=r/|r|
                    // g = v*(v.atb)/lambda = r*(r.atb)/(rnorm2*trace)
                    const double rdot = r0*atb0 + r1*atb1;
                    ge = r0 * rdot / (rnorm2 * trace);
                    gn = r1 * rdot / (rnorm2 * trace);
                }
            }
        }
        if (std::isfinite(ge) && std::isfinite(gn)) { grad[2*i+0]=ge; grad[2*i+1]=gn; }
    }
    return grad;
}

inline std::vector<double> orographicRateDomains(const DomainGraph& g,
                                                 const std::vector<double>& u,
                                                 const std::vector<double>& v,
                                                 const std::vector<double>& height_m,
                                                 const std::vector<double>& q_sat) {
    const std::size_t n = g.domains.size();
    std::vector<double> uu = arr("u", &u, n, nullptr);
    std::vector<double> vv = arr("v", &v, n, nullptr);
    const std::vector<double> def0(1, 0.0);
    std::vector<double> h = arr("height_m", &height_m, n, &def0);
    std::vector<double> q = arr("q_sat", &q_sat, n, nullptr);
    const std::vector<double> grad_h = domainLocalGradient(g, h);
    std::vector<double> out(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double upslope = std::max(0.0, uu[i] * grad_h[2*i+0] + vv[i] * grad_h[2*i+1]);
        out[i] = climate::RHO_AIR * q[i] * climate::ORO_COLUMN_M * upslope;
    }
    return out;
}

struct MonthlyDriver {
    std::vector<double> data; // month-major: m*n + i
    int months = 1;
};

inline MonthlyDriver monthlyDriver(const std::vector<double>* value, std::size_t n, const char* name,
                                   const std::vector<std::vector<double>>* monthly = nullptr) {
    MonthlyDriver md;
    if (monthly) {
        md.months = static_cast<int>(monthly->size());
        if (md.months <= 0) throw std::invalid_argument(std::string(name) + ": empty monthly");
        md.data.assign(static_cast<std::size_t>(md.months) * n, 0.0);
        for (int m = 0; m < md.months; ++m) {
            const auto& row = (*monthly)[static_cast<std::size_t>(m)];
            if (row.size() == 1) { for (std::size_t i=0;i<n;++i) md.data[static_cast<std::size_t>(m)*n+i] = row[0]; }
            else if (row.size() == n) { for (std::size_t i=0;i<n;++i) md.data[static_cast<std::size_t>(m)*n+i] = row[i]; }
            else throw std::invalid_argument(std::string(name) + ": bad monthly row size");
        }
        requireFiniteVec(md.data, name);
        return md;
    }
    if (!value) return md; // months=1, empty
    if (value->size() == 1) {
        md.months = 1; md.data.assign(n, (*value)[0]);
    } else if (value->size() == n) {
        md.months = 1; md.data = *value;
    } else if (value->size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS) * n) {
        md.months = MOISTURE_MESH_MONTHS; md.data = *value; // assume month-major
    } else {
        throw std::invalid_argument(std::string(name) + ": bad size for monthly driver");
    }
    requireFiniteVec(md.data, name);
    return md;
}

inline std::vector<double> monthRow(const MonthlyDriver& md, int m, std::size_t n) {
    if (md.data.empty()) return std::vector<double>(n, 0.0);
    const int mm = std::clamp(m, 0, md.months - 1);
    std::vector<double> out(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) out[i] = md.data[static_cast<std::size_t>(mm) * n + i];
    return out;
}

} // namespace moisture_domain_detail

struct MoistureBudgetOptions {
    std::vector<double> moisture0; // if empty, zeros
    std::vector<double> wind_flux; // edge flux (n_edges). if empty, derived from u/v or zero
    std::vector<double> u;         // domain velocity east (m/s)
    std::vector<double> v;         // domain velocity north (m/s)
    std::vector<double> height_m;
    std::vector<double> source_rate; // mm/s
    std::vector<double> evap_rate;   // mm/s (adds)
    std::vector<double> precipitation_rate; // mm/s (subtracts)
    std::vector<double> temperature; // C
    std::vector<double> is_water;    // >0.5 => water (optional; if empty use domain flags)
    // monthly drivers (month-major, 12*n). If provided, months=12.
    std::vector<double> t_month;
    std::vector<double> u_month;
    std::vector<double> v_month;
    std::vector<double> wind_flux_month; // month-major 12*n_edges
    double pressure_pa = climate::PRESSURE_DEFAULT;
    double gravity = climate::GRAVITY_DEFAULT;
    double dt_seconds = climate::DT_DEFAULT_S;
    int steps = 1;
    double cfl_limit = TRANSPORT_CFL_LIMIT;
    double w_max_mm = climate::W_MAX_MM;
    double convergence_k = climate::CONVERGENCE_K;
    bool clip_negative = true;
};

inline MoistureBudgetResult moistureBudgetDomains(const DomainGraph& g, const MoistureBudgetOptions& opt) {
    namespace md = moisture_domain_detail;
    const std::size_t n = g.domains.size();
    const std::size_t ne = g.edges.size();
    if (n == 0) throw std::invalid_argument("graph has no domains");
    if (opt.steps < 1) throw std::invalid_argument("steps < 1");
    if (!(opt.dt_seconds > 0.0)) throw std::invalid_argument("dt_seconds <= 0");
    if (!(opt.w_max_mm > 0.0)) throw std::invalid_argument("w_max_mm <= 0");
    if (!(opt.pressure_pa > 0.0) || !(opt.gravity > 0.0)) throw std::invalid_argument("pressure_pa/gravity must be > 0");

    std::vector<double> w_state(n, 0.0);
    if (!opt.moisture0.empty()) {
        if (opt.moisture0.size() == 1) std::fill(w_state.begin(), w_state.end(), opt.moisture0[0]);
        else if (opt.moisture0.size() == n) w_state = opt.moisture0;
        else throw std::invalid_argument("moisture0: bad size");
    }
    md::requireFiniteVec(w_state, "moisture0");
    for (double wi : w_state) if (wi < -MOISTURE_NEG_TOL) throw std::invalid_argument("moisture0: contains significantly negative values");
    for (double& wi : w_state) wi = std::clamp(wi, 0.0, opt.w_max_mm);

    const std::vector<double> area = transport_detail::graphAreas(g);
    std::vector<std::uint8_t> waterMask;
    if (!opt.is_water.empty()) {
        std::vector<std::uint8_t> tmp(opt.is_water.size(), 0);
        for (std::size_t i=0;i<opt.is_water.size();++i) tmp[i] = opt.is_water[i] > 0.5 ? 1 : 0;
        waterMask = md::waterFlags(g, &tmp);
    } else {
        waterMask = md::waterFlags(g, nullptr);
    }
    std::vector<bool> water(n, false); for (std::size_t i=0;i<n;++i) water[i] = waterMask[i] != 0;

    const std::vector<double> zero1(1, 0.0);
    std::vector<double> h = opt.height_m.empty() ? std::vector<double>(n, 0.0) : md::arr("height_m", &opt.height_m, n, &zero1);
    std::vector<double> lat(n,0.0), lon(n,0.0);
    for (std::size_t i=0;i<n;++i){ lat[i]=g.domains[i].centroid_lat; lon[i]=g.domains[i].centroid_lon; }

    std::vector<double> ext_source_rate(n, 0.0);
    if (!opt.source_rate.empty()) { auto a=md::arr("source_rate",&opt.source_rate,n,nullptr); for(std::size_t i=0;i<n;++i) ext_source_rate[i]+=a[i]; }
    if (!opt.evap_rate.empty()) { auto a=md::arr("evap_rate",&opt.evap_rate,n,nullptr); for(std::size_t i=0;i<n;++i) ext_source_rate[i]+=a[i]; }
    if (!opt.precipitation_rate.empty()) { auto a=md::arr("precipitation_rate",&opt.precipitation_rate,n,nullptr); for(std::size_t i=0;i<n;++i) ext_source_rate[i]-=a[i]; }

    const bool monthly = (!opt.t_month.empty() || !opt.u_month.empty() || !opt.v_month.empty() || !opt.wind_flux_month.empty());
    md::MonthlyDriver t_md = md::monthlyDriver(opt.temperature.empty()?nullptr:&opt.temperature, n, "temperature", nullptr);
    if (!opt.t_month.empty()) t_md = md::monthlyDriver(nullptr, n, "t_month", nullptr); // handle below
    // manual monthly handling
    std::vector<double> t_month_data; int months_n = 1;
    if (!opt.t_month.empty()) {
        if (opt.t_month.size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS) * n) { t_month_data = opt.t_month; months_n = MOISTURE_MESH_MONTHS; }
        else if (opt.t_month.size() == n) { t_month_data = opt.t_month; months_n = 1; }
        else throw std::invalid_argument("t_month: bad size");
    } else {
        // from temperature or default 15C
        std::vector<double> tbase = opt.temperature.empty() ? std::vector<double>(n, 15.0) : md::arr("temperature", &opt.temperature, n, nullptr);
        t_month_data = tbase; months_n = 1;
    }
    auto getMonthRow = [&](const std::vector<double>& data, int monthsCount, int m, std::size_t width, double fill)->std::vector<double>{
        std::vector<double> out(width, fill);
        if (data.empty()) return out;
        if (monthsCount == 1) {
            if (data.size() == width) return data;
            if (data.size() == 1) { std::fill(out.begin(), out.end(), data[0]); return out; }
        }
        if (monthsCount == MOISTURE_MESH_MONTHS && data.size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS)*width) {
            const std::size_t off = static_cast<std::size_t>(m) * width;
            for (std::size_t i=0;i<width;++i) out[i] = data[off+i];
            return out;
        }
        // fallback
        if (data.size() == width) return data;
        return out;
    };

    std::vector<double> u_month_data; int u_months = 1; (void)u_months;
    if (!opt.u_month.empty()) {
        if (opt.u_month.size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS)*n) { u_month_data=opt.u_month; u_months=MOISTURE_MESH_MONTHS; }
        else if (opt.u_month.size()==n) { u_month_data=opt.u_month; u_months=1; }
        else throw std::invalid_argument("u_month: bad size");
    } else if (!opt.u.empty()) { u_month_data = md::arr("u",&opt.u,n,nullptr); u_months=1; }
    std::vector<double> v_month_data; int v_months = 1; (void)v_months;
    if (!opt.v_month.empty()) {
        if (opt.v_month.size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS)*n) { v_month_data=opt.v_month; v_months=MOISTURE_MESH_MONTHS; }
        else if (opt.v_month.size()==n) { v_month_data=opt.v_month; v_months=1; }
        else throw std::invalid_argument("v_month: bad size");
    } else if (!opt.v.empty()) { v_month_data = md::arr("v",&opt.v,n,nullptr); v_months=1; }

    std::vector<double> flux_month_data; int flux_months = 0;
    if (!opt.wind_flux_month.empty()) {
        if (opt.wind_flux_month.size() == static_cast<std::size_t>(MOISTURE_MESH_MONTHS)*ne) { flux_month_data=opt.wind_flux_month; flux_months=MOISTURE_MESH_MONTHS; }
        else if (opt.wind_flux_month.size() == ne) { flux_month_data=opt.wind_flux_month; flux_months=1; }
        else throw std::invalid_argument("wind_flux_month: bad size");
    }

    if (monthly) {
        months_n = MOISTURE_MESH_MONTHS;
        if (t_month_data.size() == n) { // broadcast
            std::vector<double> b(static_cast<std::size_t>(MOISTURE_MESH_MONTHS)*n, 0.0);
            for(int m=0;m<MOISTURE_MESH_MONTHS;++m) for(std::size_t i=0;i<n;++i) b[static_cast<std::size_t>(m)*n+i]=t_month_data[i];
            t_month_data=b;
        }
        if (u_month_data.empty()) u_month_data.assign(static_cast<std::size_t>(months_n)*n, 0.0);
        if (u_month_data.size()==n) { std::vector<double> b(static_cast<std::size_t>(months_n)*n,0.0); for(int m=0;m<months_n;++m) for(std::size_t i=0;i<n;++i) b[static_cast<std::size_t>(m)*n+i]=u_month_data[i]; u_month_data=b; }
        if (v_month_data.empty()) v_month_data.assign(static_cast<std::size_t>(months_n)*n, 0.0);
        if (v_month_data.size()==n) { std::vector<double> b(static_cast<std::size_t>(months_n)*n,0.0); for(int m=0;m<months_n;++m) for(std::size_t i=0;i<n;++i) b[static_cast<std::size_t>(m)*n+i]=v_month_data[i]; v_month_data=b; }
        if (flux_months==1 && flux_month_data.size()==ne) { std::vector<double> b(static_cast<std::size_t>(months_n)*ne,0.0); for(int m=0;m<months_n;++m) for(std::size_t i=0;i<ne;++i) b[static_cast<std::size_t>(m)*ne+i]=flux_month_data[i]; flux_month_data=b; flux_months=months_n; }
        u_months = months_n; v_months = months_n;
    } else {
        months_n = 1;
        if (u_month_data.empty()) u_month_data = std::vector<double>(n, 0.0);
        if (v_month_data.empty()) v_month_data = std::vector<double>(n, 0.0);
    }
    const std::string t_src = monthly ? "monthly" : (opt.temperature.empty() ? "default_15c" : "provided");

    std::vector<double> precip_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> evap_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> runoff_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> w_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> p_ls_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> p_conv_month(static_cast<std::size_t>(months_n)*n,0.0);
    std::vector<double> p_oro_month(static_cast<std::size_t>(months_n)*n,0.0);

    double transport_net = 0.0;
    double neg_clip_mass = 0.0;
    double shadow_mass_total = 0.0;
    double source_applied_total = 0.0;
    double evap_applied_total = 0.0;
    double precip_applied_total = 0.0;
    double runoff_applied_total = 0.0;
    double adv_renorm_mass_total = 0.0;
    double wmax_clip_mass_total = 0.0;
    double mass_before = 0.0; for (std::size_t i=0;i<n;++i) mass_before += area[i]*w_state[i];
    int n_sub_last = 1;
    CflSubstepInfo cfl_last; cfl_last.n_sub=1; cfl_last.dt_sub=opt.dt_seconds;

    for (int mi=0; mi<months_n; ++mi) {
        std::vector<double> t = getMonthRow(t_month_data, (t_month_data.size()==static_cast<std::size_t>(months_n)*n)?months_n:1, mi, n, 15.0);
        std::vector<double> u_arr = getMonthRow(u_month_data, (u_month_data.size()==static_cast<std::size_t>(months_n)*n)?months_n:1, mi, n, 0.0);
        std::vector<double> v_arr = getMonthRow(v_month_data, (v_month_data.size()==static_cast<std::size_t>(months_n)*n)?months_n:1, mi, n, 0.0);
        std::vector<double> flux;
        if (flux_months == months_n && flux_month_data.size() == static_cast<std::size_t>(months_n)*ne) {
            flux.assign(ne, 0.0);
            for (std::size_t ei=0; ei<ne; ++ei) flux[ei] = flux_month_data[static_cast<std::size_t>(mi)*ne + ei];
        } else if (!opt.wind_flux.empty()) {
            flux = md::arr("wind_flux", &opt.wind_flux, ne, nullptr);
        } else {
            const std::vector<double>* up = u_arr.empty()?nullptr:&u_arr;
            const std::vector<double>* vp = v_arr.empty()?nullptr:&v_arr;
            flux = md::coerceWindFlux(g, nullptr, up, vp, &lat, &lon);
        }
        // if wind_flux was provided explicitly (and no monthly) use it
        if (!monthly && !opt.wind_flux.empty()) {
            flux = md::arr("wind_flux", &opt.wind_flux, ne, nullptr);
        } else if (monthly && opt.wind_flux_month.empty() && !opt.wind_flux.empty()) {
            // explicit wind_flux constant over months
            flux = md::arr("wind_flux", &opt.wind_flux, ne, nullptr);
        } else if (monthly && opt.wind_flux_month.empty()) {
            flux = md::coerceWindFlux(g, nullptr, &u_arr, &v_arr, &lat, &lon);
        }

        CflSubstepInfo cfl = cflSubstepCount(g, flux, opt.dt_seconds, opt.cfl_limit, &area, TRANSPORT_MAX_SUBSTEPS_DEFAULT);
        const int n_sub = cfl.n_sub; const double dt_sub = cfl.dt_sub;
        n_sub_last = n_sub; cfl_last = cfl;

        // thermo
        std::vector<double> e_s(n,0.0), q_sat(n,0.0), w_sat(n,0.0);
        for (std::size_t i=0;i<n;++i) {
            e_s[i] = climate::saturationVaporPressure(t[i]);
            q_sat[i] = climate::saturationMixingRatio(e_s[i], opt.pressure_pa);
            w_sat[i] = climate::saturationWaterMm(t[i], opt.pressure_pa, opt.gravity);
        }
        std::vector<double> oro_rate = md::orographicRateDomains(g, u_arr, v_arr, h, q_sat);
        std::vector<double> speed(n,0.0); for(std::size_t i=0;i<n;++i) speed[i]=std::hypot(u_arr[i], v_arr[i]);
        std::vector<double> land_f(n,0.0), ocean_f(n,0.0);
        for(std::size_t i=0;i<n;++i){ land_f[i]=std::exp(-speed[i]*opt.dt_seconds / climate::SHADOW_LAND_M); ocean_f[i]=std::exp(-speed[i]*opt.dt_seconds / climate::SHADOW_OCEAN_M); }

        std::vector<double> p_m(n,0.0), e_m(n,0.0), r_m(n,0.0), pls_m(n,0.0), pco_m(n,0.0), por_m(n,0.0);
        for (int step=0; step<opt.steps; ++step) {
            const std::vector<double> w_before_adv = w_state;
            for (int sub=0; sub<n_sub; ++sub) {
                const std::vector<double> fm = upwindMassFlux(g, w_state, flux);
                std::vector<double> div_in(n,0.0);
                for (std::size_t ei=0; ei<ne; ++ei) {
                    const int a=g.edges[ei].a; const int b=g.edges[ei].b; const double fv=fm[ei];
                    if (b>=0 && static_cast<std::size_t>(b)<n) div_in[static_cast<std::size_t>(b)] += fv;
                    if (a>=0 && static_cast<std::size_t>(a)<n) div_in[static_cast<std::size_t>(a)] -= fv;
                }
                for (std::size_t i=0;i<n;++i) w_state[i] = w_state[i] + (dt_sub / std::max(area[i], MOISTURE_MASS_TINY)) * div_in[i];
                if (opt.clip_negative) {
                    bool any_neg=false; double minw=0.0; for(double wi:w_state){ if(wi<0.0){any_neg=true; if(wi<minw) minw=wi;} }
                    if (any_neg) {
                        if (minw >= -MOISTURE_NEG_TOL) {
                            double mb=0.0; for(std::size_t i=0;i<n;++i) mb+=area[i]*w_state[i];
                            for(double& wi:w_state) if(wi<0.0) wi=0.0;
                            double ma=0.0; for(std::size_t i=0;i<n;++i) ma+=area[i]*w_state[i];
                            neg_clip_mass += std::max(0.0, ma-mb);
                        } else {
                            throw std::runtime_error("transport produced significantly negative moisture");
                        }
                    }
                }
            }
            double mass_adv_before=0.0, mass_adv_after=0.0;
            for(std::size_t i=0;i<n;++i){ mass_adv_before += area[i]*w_before_adv[i]; mass_adv_after += area[i]*w_state[i]; }
            if (mass_adv_after > MOISTURE_MASS_TINY && std::abs(mass_adv_after - mass_adv_before) / std::max(std::abs(mass_adv_before), MOISTURE_MASS_TINY) > 1e-12) {
                const double scale = mass_adv_before / mass_adv_after;
                for (std::size_t i=0;i<n;++i) {
                    const double nw = w_state[i] * scale;
                    adv_renorm_mass_total += area[i] * (nw - w_state[i]);
                    w_state[i] = nw;
                }
                mass_adv_after = 0.0; for(std::size_t i=0;i<n;++i) mass_adv_after += area[i]*w_state[i];
            }
            transport_net += (mass_adv_after - mass_adv_before);

            // Shadow/rainout relaxation
            std::vector<double> w_sh(n,0.0);
            for(std::size_t i=0;i<n;++i){
                const double target = water[i] ? (w_sat[i] + (w_state[i]-w_sat[i]) * ocean_f[i]) : (w_state[i] * land_f[i]);
                w_sh[i] = std::clamp(target, 0.0, opt.w_max_mm);
                shadow_mass_total += area[i] * (w_sh[i] - w_state[i]);
            }

            auto rates = climate::condensationRates(w_sh, w_sat);
            const std::vector<double>& p_ls = rates.first;
            const std::vector<double>& p_conv_th = rates.second;
            const std::vector<double> fm_conv = upwindMassFlux(g, w_sh, flux);
            std::vector<double> div_in_conv(n,0.0);
            for (std::size_t ei=0; ei<ne; ++ei) {
                const int a=g.edges[ei].a; const int b=g.edges[ei].b; const double fv=fm_conv[ei];
                if (b>=0 && static_cast<std::size_t>(b)<n) div_in_conv[static_cast<std::size_t>(b)] += fv;
                if (a>=0 && static_cast<std::size_t>(a)<n) div_in_conv[static_cast<std::size_t>(a)] -= fv;
            }
            std::vector<double> div_w(n,0.0);
            for(std::size_t i=0;i<n;++i) div_w[i] = div_in_conv[i] / std::max(area[i], MOISTURE_MASS_TINY);
            std::vector<double> p_conv(n,0.0);
            for(std::size_t i=0;i<n;++i) p_conv[i] = p_conv_th[i] + opt.convergence_k * std::max(0.0, -div_w[i]);

            // evaporationRate vector takes (w,w_sat, mask)
            std::vector<double> e_rate = climate::evaporationRate(w_sh, w_sat, waterMask);
            std::vector<double> src_rate = ext_source_rate;

            std::vector<double> p_oro(n,0.0); for(std::size_t i=0;i<n;++i) p_oro[i] = std::max(0.0, oro_rate[i]);
            std::vector<double> p_ls2 = p_ls; for(double& x:p_ls2) x = std::max(0.0,x);
            for(double& x:p_conv) x = std::max(0.0,x);
            for(double& x:e_rate) x = std::max(0.0,x);

            std::vector<double> avail(n,0.0), p_total_rate(n,0.0), scaleP(n,1.0);
            for(std::size_t i=0;i<n;++i){
                avail[i] = std::max(0.0, w_sh[i] + opt.dt_seconds * (e_rate[i] + std::max(src_rate[i], 0.0)));
                p_total_rate[i] = p_ls2[i] + p_conv[i] + p_oro[i];
                if (p_total_rate[i] * opt.dt_seconds > avail[i] + 1e-12) {
                    scaleP[i] = avail[i] / std::max(p_total_rate[i] * opt.dt_seconds, MOISTURE_MASS_TINY);
                }
            }
            for(std::size_t i=0;i<n;++i){ p_ls2[i]*=scaleP[i]; p_conv[i]*=scaleP[i]; p_oro[i]*=scaleP[i]; p_total_rate[i]=p_ls2[i]+p_conv[i]+p_oro[i]; }

            std::vector<double> w_next(n,0.0);
            for(std::size_t i=0;i<n;++i) w_next[i] = w_sh[i] + opt.dt_seconds * (e_rate[i] + src_rate[i] - p_total_rate[i]);
            std::vector<double> runoff(n,0.0);
            for(std::size_t i=0;i<n;++i){ runoff[i] = std::max(0.0, w_next[i] - opt.w_max_mm); w_next[i] = w_next[i] - runoff[i]; }
            for(std::size_t i=0;i<n;++i){
                if (w_next[i] < 0.0) {
                    double deficit = -w_next[i];
                    const double take_e = std::min(deficit, e_rate[i] * opt.dt_seconds);
                    e_rate[i] = e_rate[i] - take_e / opt.dt_seconds;
                    deficit -= take_e;
                    const double take_s = std::min(deficit, std::max(src_rate[i], 0.0) * opt.dt_seconds);
                    src_rate[i] = src_rate[i] - take_s / opt.dt_seconds;
                    deficit -= take_s;
                    w_next[i] = 0.0;
                    neg_clip_mass += area[i] * deficit;
                }
            }
            for(std::size_t i=0;i<n;++i){
                const double clipped = std::clamp(w_next[i], 0.0, opt.w_max_mm);
                wmax_clip_mass_total += area[i] * (clipped - w_next[i]);
                w_next[i] = clipped;
            }

            for(std::size_t i=0;i<n;++i){
                evap_applied_total += area[i] * (opt.dt_seconds * e_rate[i]);
                source_applied_total += area[i] * (opt.dt_seconds * src_rate[i]);
                precip_applied_total += area[i] * (opt.dt_seconds * p_total_rate[i]);
                runoff_applied_total += area[i] * (opt.dt_seconds * runoff[i]);
                p_m[i] += opt.dt_seconds * p_total_rate[i];
                e_m[i] += opt.dt_seconds * e_rate[i];
                r_m[i] += opt.dt_seconds * runoff[i];
                pls_m[i] += opt.dt_seconds * p_ls2[i];
                pco_m[i] += opt.dt_seconds * p_conv[i];
                por_m[i] += opt.dt_seconds * p_oro[i];
            }
            w_state = w_next;
        }

        for(std::size_t i=0;i<n;++i){
            const std::size_t idx = static_cast<std::size_t>(mi)*n + i;
            precip_month[idx]=p_m[i]; evap_month[idx]=e_m[i]; runoff_month[idx]=r_m[i];
            p_ls_month[idx]=pls_m[i]; p_conv_month[idx]=pco_m[i]; p_oro_month[idx]=por_m[i];
            w_month[idx]=w_state[i];
        }
    }
    // Aggregate
    std::vector<double> precip_total(n,0.0), evap_total(n,0.0), runoff_total(n,0.0), p_ls_total(n,0.0), p_conv_total(n,0.0), p_oro_total(n,0.0);
    for(int mi=0; mi<months_n; ++mi){
        for(std::size_t i=0;i<n;++i){ const std::size_t idx=static_cast<std::size_t>(mi)*n+i;
            precip_total[i]+=precip_month[idx]; evap_total[i]+=evap_month[idx]; runoff_total[i]+=runoff_month[idx];
            p_ls_total[i]+=p_ls_month[idx]; p_conv_total[i]+=p_conv_month[idx]; p_oro_total[i]+=p_oro_month[idx]; }
    }
    std::vector<double> source_total(n,0.0);
    for(std::size_t i=0;i<n;++i) source_total[i] = ext_source_rate[i] * opt.dt_seconds * static_cast<double>(opt.steps) * static_cast<double>(months_n);
    const std::vector<double> source_total_nominal = source_total;

    double mass_after=0.0; for(std::size_t i=0;i<n;++i) mass_after += area[i]*w_state[i];
    double sum_p=0.0, sum_e=0.0; for(std::size_t i=0;i<n;++i){ sum_p += area[i]*precip_total[i]; sum_e += area[i]*evap_total[i]; }
    const double evap_scale = (sum_e > MOISTURE_MASS_TINY) ? (sum_p / sum_e) : 1.0;
    std::vector<double> evap_total_scaled(n,0.0), evap_month_scaled = evap_month;
    for(std::size_t i=0;i<n;++i) evap_total_scaled[i] = evap_total[i]*evap_scale;
    for(std::size_t k=0;k<evap_month_scaled.size();++k) evap_month_scaled[k] *= evap_scale;
    double sum_e_scaled=0.0; for(std::size_t i=0;i<n;++i) sum_e_scaled += area[i]*evap_total_scaled[i];
    const double balance_ratio = (sum_e_scaled > MOISTURE_MASS_TINY) ? (std::abs(sum_p - sum_e_scaled) / sum_e_scaled) : 0.0;

    const double evap_applied_mass = evap_applied_total;
    const double source_applied_mass = source_applied_total;
    const double precip_applied_mass = precip_applied_total;
    const double runoff_applied_mass = runoff_applied_total;
    const double shadow_applied_mass = shadow_mass_total;
    const double applied_delta = (transport_net + shadow_applied_mass + evap_applied_mass + source_applied_mass
                                   - precip_applied_mass - runoff_applied_mass
                                   + neg_clip_mass + wmax_clip_mass_total);
    const double mass_residual = (mass_after - mass_before) - applied_delta;
    const double mass_residual_abs = std::abs(mass_residual);
    const double mass_ref = std::max(std::abs(mass_before) + std::abs(evap_applied_mass) + std::abs(source_applied_mass) + std::abs(shadow_applied_mass)
                                      + std::abs(precip_applied_mass) + std::abs(runoff_applied_mass) + std::abs(transport_net), MOISTURE_MASS_TINY);
    const double mass_residual_rel = mass_residual_abs / mass_ref;
    const double lhs = mass_after + precip_applied_mass + runoff_applied_mass;
    const double rhs = mass_before + evap_applied_mass + source_applied_mass + shadow_applied_mass + transport_net + neg_clip_mass + wmax_clip_mass_total;

    const double total_time_s = static_cast<double>(opt.steps) * opt.dt_seconds * static_cast<double>(months_n);
    const double to_year = (365.25 * 86400.0) / std::max(total_time_s, MOISTURE_MASS_TINY);
    auto mul = [&](const std::vector<double>& v, double s){ std::vector<double> o(v.size(),0.0); for(std::size_t i=0;i<v.size();++i) o[i]=v[i]*s; return o; };

    std::vector<double> precip_mm_year = mul(precip_total, to_year);
    std::vector<double> evap_mm_year = mul(evap_total_scaled, to_year);
    std::vector<double> runoff_mm_year = mul(runoff_total, to_year);
    std::vector<double> source_mm_year = mul(source_total, to_year);

    // last month thermo for w_sat/q_sat/rh/cloudiness
    std::vector<double> t_last = getMonthRow(t_month_data, (t_month_data.size()==static_cast<std::size_t>(months_n)*n)?months_n:1, months_n-1, n, 15.0);
    std::vector<double> e_s_last(n,0.0), q_sat_last(n,0.0), w_sat_last(n,0.0);
    for(std::size_t i=0;i<n;++i){ e_s_last[i]=climate::saturationVaporPressure(t_last[i]); q_sat_last[i]=climate::saturationMixingRatio(e_s_last[i], opt.pressure_pa); w_sat_last[i]=climate::saturationWaterMm(t_last[i], opt.pressure_pa, opt.gravity); }
    std::vector<double> w_sat_clip = w_sat_last; for(double& x:w_sat_clip) x=std::max(x, MOISTURE_MASS_TINY);
    std::vector<double> rh = climate::relativeHumidity(w_state, w_sat_clip);
    std::vector<double> clouds = climate::cloudiness(rh);
    double precip_sum=0.0, p_oro_sum=0.0; for(std::size_t i=0;i<n;++i){ precip_sum += area[i]*precip_total[i]; p_oro_sum += area[i]*p_oro_total[i]; }
    const double oro_frac = p_oro_sum / std::max(precip_sum, MOISTURE_MASS_TINY);

    MoistureBudgetResult out;
    out.moisture = w_state; out.w = w_state;
    out.precipitation_mm_year = precip_mm_year; out.precipitation_mm_interval = precip_total;
    out.evaporation_mm_year = evap_mm_year; out.evaporation_mm_interval = evap_total_scaled;
    out.runoff_mm_year = runoff_mm_year; out.runoff_mm_interval = runoff_total;
    out.source_mm_year = source_mm_year; out.source_mm_interval = source_total;
    out.p_ls_mm_year = mul(p_ls_total, to_year);
    out.p_conv_mm_year = mul(p_conv_total, to_year);
    out.p_oro_mm_year = mul(p_oro_total, to_year);
    out.w_sat = w_sat_last; out.q_sat = q_sat_last; out.rh = rh; out.cloudiness = clouds;
    out.mass_residual = mass_residual; out.mass_residual_abs = mass_residual_abs; out.mass_residual_rel = mass_residual_rel;
    out.n_sub = n_sub_last; out.cfl_max = cfl_last.cfl_max; out.cfl_macro = cfl_last.cfl_macro;
    out.orographic_fraction = oro_frac; out.evap_scale = evap_scale; out.balance_ratio = balance_ratio;

    auto& d = out.diagnostics;
    d.mass_before=mass_before; d.mass_after=mass_after; d.mass_lhs=lhs; d.mass_rhs=rhs;
    d.mass_residual=mass_residual; d.mass_residual_abs=mass_residual_abs; d.mass_residual_rel=mass_residual_rel;
    d.transport_net=transport_net;
    d.min_moisture = *std::min_element(w_state.begin(), w_state.end());
    d.max_moisture = *std::max_element(w_state.begin(), w_state.end());
    d.min_precipitation_mm_year = *std::min_element(precip_mm_year.begin(), precip_mm_year.end());
    d.max_precipitation_mm_year = *std::max_element(precip_mm_year.begin(), precip_mm_year.end());
    d.min_w_sat = *std::min_element(w_sat_last.begin(), w_sat_last.end());
    d.max_w_sat = *std::max_element(w_sat_last.begin(), w_sat_last.end());
    d.cfl_max=cfl_last.cfl_max; d.cfl_macro=cfl_last.cfl_macro; d.n_sub=n_sub_last; d.substeps=n_sub_last; d.dt_sub=cfl_last.dt_sub;
    d.dt_seconds=opt.dt_seconds; d.steps=opt.steps; d.months=months_n;
    d.orographic_fraction=oro_frac; d.neg_clip_mass=neg_clip_mass;
    d.temperature_source=t_src;
    d.wind_flux_source = !opt.wind_flux.empty() ? "provided" : ((!opt.u.empty() && !opt.v.empty()) ? "uv" : "zero");
    d.evap_scale=evap_scale; d.balance_ratio=balance_ratio; d.shadow_rainout=true; d.convergence_k=opt.convergence_k;
    d.source_applied_mass=source_applied_mass; d.evap_applied_mass=evap_applied_mass; d.precip_applied_mass=precip_applied_mass;
    d.runoff_applied_mass=runoff_applied_mass; d.shadow_applied_mass=shadow_applied_mass; d.adv_renorm_mass=adv_renorm_mass_total;
    d.wmax_clip_mass=wmax_clip_mass_total;
    double src_nom=0.0; for(std::size_t i=0;i<n;++i) src_nom += area[i]*source_total_nominal[i];
    d.source_nominal_mass=src_nom; d.mass_applied_delta=applied_delta; d.mass_ref=mass_ref; d.budget_basis="applied_terms_v4b2b_f1";

    if (monthly || months_n == 12) {
        const double to_year_month = to_year * static_cast<double>(months_n);
        out.has_monthly = true; out.months = months_n;
        out.w_month = w_month;
        out.precip_month = mul(precip_month, to_year_month);
        out.evap_month = mul(evap_month_scaled, to_year_month);
        out.runoff_month = mul(runoff_month, to_year_month);
        out.p_ls_month = mul(p_ls_month, to_year_month);
        out.p_conv_month = mul(p_conv_month, to_year_month);
        out.p_oro_month = mul(p_oro_month, to_year_month);
        out.precip_month_mm_interval = precip_month;
        out.t_month = t_month_data;
    }
    return out;
}

} // namespace riftfall::sgm::vector_regions



