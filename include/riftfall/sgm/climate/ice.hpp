#pragma once

// Climate/ice — sea-ice model (PORT of tools/planet-gen/planetgen/climate/ice.py,
// sea-ice/1 contract). Header-only / std-only / inline / vector-first.
//
// Flat array convention (vector-first):
//   * Spatial fields are flat `std::vector<T>` of length N (row-major; for a
//     2D grid ny*nx, index = j*nx + i).
//   * Monthly fields are month-major flat arrays of length 12*N, index
//     m*N + cell. The Python (12, ny, nx) and (12, N) shapes both flatten to
//     12*N; the Python ndim/shape-tuple checks therefore collapse to a single
//     total-size check (see [G] below).
//   * Boolean / mask fields use std::uint8_t (0/1), matching the Python uint8
//     masks and the rest of the climate C++ stack; is_water is uint8_t too.
//
// [G] Simplifications / decisions (explicit, parity-preserving for the tested
//     behaviour):
// - SeaIceConfig is an aggregate with default member initializers and a
//   const validate() that throws std::invalid_argument. Python's
//   __post_init__ auto-validation is not a C++ language feature; every entry
//   point (iceBridgeMask / seaIceFields) calls validate() on entry, and the
//   test also calls validate() directly for bad configs. from_params() (the
//   params/SimpleNamespace adapter) is not ported: there is no params/Any
//   layer in the header-only std-only target; construct SeaIceConfig directly.
// - grid_adjacency's three calling forms (shape tuple (ny,nx), two-int
//   (nx,ny), single-int 1-D) collapse to one gridAdjacency(nx, ny) returning
//   ny*nx neighbours in row-major order (left, right, up, down). The tuple
//   form (ny,nx) and the two-int form (nx,ny) describe the same grid: nx
//   columns (fast index), ny rows. The single-int no-neighbour form is just
//   an empty adjacency and is not needed by the mesh path.
// - adjacency is passed as `const std::vector<std::vector<int>>*` (nullptr =
//   per-cell mask, no connectivity). The Python 'grid4' string / shape
//   resolution is not ported: callers build gridAdjacency(nx,ny) or pass
//   CellGraph::neighbors. The pointer, when non-null, must have length N
//   (checked); individual neighbour indices are range-guarded during BFS and
//   land counting, and gridAdjacency/CellGraph produce valid, self-free,
//   duplicate-free rows.
// - Determinism: no unordered containers affect output order. The land-cell
//   set in the connectivity step is std::set (ordered); BFS/DFS uses an
//   explicit stack and visits cells in adjacency-vector order. No RNG.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::climate::ice {

// --- Constants (Python climate/ice.py) ---
inline constexpr double SEA_ICE_DEFAULT_FREEZE_C = -1.9;
inline constexpr double SEA_ICE_DEFAULT_GROWTH_M_PER_DAY_K = 0.003;
inline constexpr double SEA_ICE_DEFAULT_MELT_M_PER_DAY_K = 0.010;
inline constexpr double SEA_ICE_DEFAULT_MAX_THICKNESS_M = 3.0;
inline constexpr double SEA_ICE_DEFAULT_FULL_FRACTION_THICKNESS_M = 0.5;
inline constexpr double SEA_ICE_DEFAULT_BRIDGE_FRACTION_THRESHOLD = 0.9;
inline constexpr double SEA_ICE_DEFAULT_BRIDGE_THICKNESS_THRESHOLD_M = 0.5;
inline constexpr double SEA_ICE_MONTH_DAYS_DEFAULT = 365.25 / 12.0;

inline constexpr int ICE_MONTHS = 12;

// Sea-ice configuration. Defaults only; validate() checks the contract and
// throws std::invalid_argument on any violation (mirrors Python ValueError).
struct SeaIceConfig {
    bool enabled = true;
    double freeze_temp_c = SEA_ICE_DEFAULT_FREEZE_C;
    double growth_m_per_day_k = SEA_ICE_DEFAULT_GROWTH_M_PER_DAY_K;
    double melt_m_per_day_k = SEA_ICE_DEFAULT_MELT_M_PER_DAY_K;
    double max_thickness_m = SEA_ICE_DEFAULT_MAX_THICKNESS_M;
    double full_fraction_thickness_m = SEA_ICE_DEFAULT_FULL_FRACTION_THICKNESS_M;
    bool bridge_enabled = true;
    double bridge_fraction_threshold = SEA_ICE_DEFAULT_BRIDGE_FRACTION_THRESHOLD;
    double bridge_thickness_threshold_m = SEA_ICE_DEFAULT_BRIDGE_THICKNESS_THRESHOLD_M;

    void validate() const {
        const double finite_fields[7] = {
            freeze_temp_c, growth_m_per_day_k, melt_m_per_day_k,
            max_thickness_m, full_fraction_thickness_m,
            bridge_fraction_threshold, bridge_thickness_threshold_m};
        const char* finite_names[7] = {
            "freeze_temp_c", "growth_m_per_day_k", "melt_m_per_day_k",
            "max_thickness_m", "full_fraction_thickness_m",
            "bridge_fraction_threshold", "bridge_thickness_threshold_m"};
        for (int k = 0; k < 7; ++k) {
            if (!isFinite(finite_fields[k])) {
                throw std::invalid_argument(
                    std::string(finite_names[k]) + " must be finite");
            }
        }
        // enabled / bridge_enabled are statically bool in C++; the Python
        // isinstance(bool) check has no C++ equivalent.
        if (freeze_temp_c >= 0.0) {
            throw std::invalid_argument("freeze_temp_c must be < 0");
        }
        if (growth_m_per_day_k <= 0.0) {
            throw std::invalid_argument("growth_m_per_day_k must be > 0");
        }
        if (melt_m_per_day_k < 0.0) {
            throw std::invalid_argument("melt_m_per_day_k must be >= 0");
        }
        if (max_thickness_m <= 0.0) {
            throw std::invalid_argument("max_thickness_m must be > 0");
        }
        if (full_fraction_thickness_m <= 0.0) {
            throw std::invalid_argument("full_fraction_thickness_m must be > 0");
        }
        if (!(bridge_fraction_threshold >= 0.0 &&
              bridge_fraction_threshold <= 1.0)) {
            throw std::invalid_argument(
                "bridge_fraction_threshold must be in [0, 1]");
        }
        if (bridge_thickness_threshold_m <= 0.0) {
            throw std::invalid_argument(
                "bridge_thickness_threshold_m must be > 0");
        }
    }
};

// Monthly + annual sea-ice fields. Monthly arrays are 12*N (month-major);
// annual arrays are N. Masks are uint8_t 0/1.
struct SeaIceFields {
    std::vector<double> ice_fraction;          // 12*N
    std::vector<double> ice_thickness_m;       // 12*N
    std::vector<std::uint8_t> fast_ice_mask;   // 12*N
    std::vector<std::uint8_t> ice_bridge_mask; // 12*N
    std::vector<std::uint8_t> flow_mask_month; // 12*N
    std::vector<double> ice_fraction_annual;   // N
    std::vector<double> ice_thickness_annual;  // N
    std::vector<std::uint8_t> ice_bridge_mask_annual; // N
    std::vector<std::uint8_t> flow_mask_annual;       // N
};

// 4-neighbour adjacency for a regular 2D grid. nx = columns (fast index),
// ny = rows; returns ny*nx rows, index = j*nx + i, neighbours ordered
// left, right, up, down as in Python grid_adjacency(nx, ny).
inline std::vector<std::vector<int>> gridAdjacency(int nx, int ny) {
    if (nx <= 0 || ny <= 0) {
        throw std::invalid_argument("grid dimensions must be > 0");
    }
    const int n = ny * nx;
    std::vector<std::vector<int>> adj(static_cast<std::size_t>(n));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const int idx = j * nx + i;
            std::vector<int>& row = adj[static_cast<std::size_t>(idx)];
            if (i > 0) row.push_back(idx - 1);
            if (i < nx - 1) row.push_back(idx + 1);
            if (j > 0) row.push_back(idx - nx);
            if (j < ny - 1) row.push_back(idx + nx);
        }
    }
    return adj;
}

namespace detail {

// Keep only fast-ice connected components that touch >= 2 distinct land
// cells. `mask` is the per-cell fast-ice base mask (uint8, mutated); water is
// the flat water mask; adjacency has length N. Mirrors
// _apply_bridge_connectivity.
inline std::vector<std::uint8_t> applyBridgeConnectivity(
    const std::vector<std::uint8_t>& baseMask,
    const std::vector<std::uint8_t>& water,
    const std::vector<std::vector<int>>& adjacency) {
    const int n = static_cast<int>(baseMask.size());
    std::vector<std::uint8_t> mask = baseMask; // mutable copy
    std::vector<std::uint8_t> visited(static_cast<std::size_t>(n), 0);

    for (int start = 0; start < n; ++start) {
        if (!mask[static_cast<std::size_t>(start)] ||
            visited[static_cast<std::size_t>(start)]) {
            continue;
        }
        std::vector<int> comp;
        std::vector<int> stack;
        stack.push_back(start);
        visited[static_cast<std::size_t>(start)] = 1;
        while (!stack.empty()) {
            const int u = stack.back();
            stack.pop_back();
            comp.push_back(u);
            const std::vector<int>& nbrs =
                adjacency[static_cast<std::size_t>(u)];
            for (int v : nbrs) {
                if (v < 0 || v >= n) continue;
                if (mask[static_cast<std::size_t>(v)] &&
                    !visited[static_cast<std::size_t>(v)]) {
                    visited[static_cast<std::size_t>(v)] = 1;
                    stack.push_back(v);
                }
            }
        }
        // Distinct adjacent land (non-water) cells.
        std::set<int> landCells;
        for (int u : comp) {
            const std::vector<int>& nbrs =
                adjacency[static_cast<std::size_t>(u)];
            for (int v : nbrs) {
                if (v < 0 || v >= n) continue;
                if (!water[static_cast<std::size_t>(v)]) {
                    landCells.insert(v);
                }
            }
        }
        if (landCells.size() < 2) {
            for (int u : comp) {
                mask[static_cast<std::size_t>(u)] = 0;
            }
        }
    }
    return mask;
}

inline void requireSameSize(const std::vector<double>& a,
                            const std::vector<double>& b,
                            const std::vector<std::uint8_t>& w) {
    const std::size_t n = w.size();
    if (a.size() != n || b.size() != n) {
        throw std::invalid_argument(
            "ice_fraction/thickness_m/is_water sizes must match");
    }
}

inline void requireFinite(const std::vector<double>& v, const char* name) {
    for (double x : v) {
        if (!isFinite(x)) {
            throw std::invalid_argument(std::string(name) + " contains NaN/inf");
        }
    }
}

} // namespace detail

// Fast-ice / ice-bridge mask. Without adjacency (nullptr) this is the
// per-cell threshold mask; with adjacency, only connected fast-ice components
// touching >= 2 distinct land cells survive. adjacency may be a gridAdjacency
// result or CellGraph::neighbors.
inline std::vector<std::uint8_t> iceBridgeMask(
    const std::vector<double>& iceFraction,
    const std::vector<double>& thicknessM,
    const std::vector<std::uint8_t>& isWater,
    const SeaIceConfig& cfg,
    const std::vector<std::vector<int>>* adjacency = nullptr) {
    cfg.validate();
    const int n = static_cast<int>(isWater.size());
    detail::requireSameSize(iceFraction, thicknessM, isWater);
    detail::requireFinite(iceFraction, "ice_fraction");
    detail::requireFinite(thicknessM, "thickness_m");

    if (!cfg.enabled) {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(n), 0);
    }

    std::vector<std::uint8_t> base(static_cast<std::size_t>(n), 0);
    const bool bridgeOn = cfg.bridge_enabled;
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const bool m = isWater[si] != 0 &&
                       iceFraction[si] >= cfg.bridge_fraction_threshold &&
                       thicknessM[si] >= cfg.bridge_thickness_threshold_m &&
                       bridgeOn;
        base[si] = m ? 1 : 0;
    }

    if (adjacency == nullptr) {
        return base;
    }
    if (adjacency->size() != static_cast<std::size_t>(n)) {
        throw std::invalid_argument(
            "adjacency length does not match spatial size");
    }
    if (!cfg.bridge_enabled) {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(n), 0);
    }
    return detail::applyBridgeConnectivity(base, isWater, *adjacency);
}

// Monthly + annual sea-ice fields from 12-month temperatures.
//   tMonth    : 12*N flat, month-major (index m*N + cell), degrees C.
//   isWater   : N uint8 mask.
//   monthDays : length of each month in days (default 365.25/12).
//   adjacency : optional neighbour list for bridge connectivity (nullptr =
//               per-cell bridge mask).
inline SeaIceFields seaIceFields(
    const std::vector<double>& tMonth,
    const std::vector<std::uint8_t>& isWater,
    const SeaIceConfig& cfg,
    double monthDays = SEA_ICE_MONTH_DAYS_DEFAULT,
    const std::vector<std::vector<int>>* adjacency = nullptr) {
    cfg.validate();
    if (!isFinite(monthDays) || monthDays <= 0.0) {
        throw std::invalid_argument("month_days must be finite and > 0");
    }

    const int n = static_cast<int>(isWater.size());
    if (tMonth.size() != static_cast<std::size_t>(ICE_MONTHS)*
                           static_cast<std::size_t>(n)) {
        throw std::invalid_argument(
            "t_month must have 12*N entries matching is_water (shape (12,N))");
    }
    detail::requireFinite(tMonth, "t_month");

    const std::size_t total =
        static_cast<std::size_t>(ICE_MONTHS) * static_cast<std::size_t>(n);
    SeaIceFields out;
    out.ice_fraction.assign(total, 0.0);
    out.ice_thickness_m.assign(total, 0.0);
    out.fast_ice_mask.assign(total, 0);
    out.ice_bridge_mask.assign(total, 0);
    out.flow_mask_month.assign(total, 0);
    out.ice_fraction_annual.assign(static_cast<std::size_t>(n), 0.0);
    out.ice_thickness_annual.assign(static_cast<std::size_t>(n), 0.0);
    out.ice_bridge_mask_annual.assign(static_cast<std::size_t>(n), 0);
    out.flow_mask_annual.assign(static_cast<std::size_t>(n), 0);

    // Disabled master switch: no ice; flow is open water every month/year.
    if (!cfg.enabled) {
        for (int m = 0; m < ICE_MONTHS; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t idx =
                    static_cast<std::size_t>(m) * static_cast<std::size_t>(n) +
                    static_cast<std::size_t>(i);
                out.flow_mask_month[idx] = isWater[static_cast<std::size_t>(i)];
            }
        }
        for (int i = 0; i < n; ++i) {
            out.flow_mask_annual[static_cast<std::size_t>(i)] =
                isWater[static_cast<std::size_t>(i)];
        }
        return out;
    }

    const double freeze = cfg.freeze_temp_c;
    const double growth = cfg.growth_m_per_day_k;
    const double melt = cfg.melt_m_per_day_k;
    const double maxH = cfg.max_thickness_m;
    const double fullH = cfg.full_fraction_thickness_m;
    const double dt = monthDays;

    std::vector<double> h(static_cast<std::size_t>(n), 0.0);
    std::vector<double> fracRow(static_cast<std::size_t>(n), 0.0);
    std::vector<double> thickRow(static_cast<std::size_t>(n), 0.0);

    for (int m = 0; m < ICE_MONTHS; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            const std::size_t idx =
                static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + si;
            if (isWater[si]) {
                const double dT = tMonth[idx] - freeze;
                // Growth when below freeze (dT<0), melt when above (dT>0).
                const double delta =
                    growth * std::max(0.0, -dT) - melt * std::max(0.0, dT);
                double nh = h[si] + delta * dt;
                nh = clampValue(nh, 0.0, maxH);
                h[si] = nh;
                fracRow[si] = clampValue(h[si] / fullH, 0.0, 1.0);
            } else {
                h[si] = 0.0;
                fracRow[si] = 0.0;
            }
            thickRow[si] = h[si];
            out.ice_thickness_m[idx] = h[si];
            out.ice_fraction[idx] = fracRow[si];
        }

        // Monthly fast-ice / bridge / flow. active == isWater.
        const std::vector<std::uint8_t> bridgeRow =
            iceBridgeMask(fracRow, thickRow, isWater, cfg, adjacency);
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            const std::size_t idx =
                static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + si;
            const std::uint8_t b = bridgeRow[si];
            out.ice_bridge_mask[idx] = b;
            out.fast_ice_mask[idx] = b; // fast_ice == bridge in this model
            const bool flow = (isWater[si] != 0) && (b == 0);
            out.flow_mask_month[idx] = flow ? 1 : 0;
        }
    }

    // Annual means (mean over the 12 months, float64).
    for (int m = 0; m < ICE_MONTHS; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            const std::size_t idx =
                static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + si;
            out.ice_fraction_annual[si] += out.ice_fraction[idx];
            out.ice_thickness_annual[si] += out.ice_thickness_m[idx];
        }
    }
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        out.ice_fraction_annual[si] /= static_cast<double>(ICE_MONTHS);
        out.ice_thickness_annual[si] /= static_cast<double>(ICE_MONTHS);
    }

    // Annual bridge is recomputed from annual-mean fields (not a mean of the
    // monthly bridge masks), matching Python sea_ice_fields.
    const std::vector<std::uint8_t> annualBridge = iceBridgeMask(
        out.ice_fraction_annual, out.ice_thickness_annual, isWater, cfg,
        adjacency);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        out.ice_bridge_mask_annual[si] = annualBridge[si];
        const bool flow = (isWater[si] != 0) && (annualBridge[si] == 0);
        out.flow_mask_annual[si] = flow ? 1 : 0;
    }

    return out;
}

} // namespace riftfall::sgm::climate::ice
