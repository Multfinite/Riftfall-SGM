#pragma once

// Climate/albedo — surface + effective albedo with ice feedback
// (PORT of tools/planet-gen/planetgen/climate/albedo.py, Спека Г §7.2).
//
// Formulas / constants are taken verbatim from the Python reference:
//   alpha_ocean=0.06, alpha_ice=0.62, alpha_land default 0.16 (biome range
//   0.10..0.30); sea-ice threshold -2 C, land-ice threshold 0 C; sigmoid
//   width ICE_SIGMA_K=2.5 K; cloud albedo 0.50; first-iteration cloudiness
//   0.50. Ice weight w = 1/(1+exp((T-T_f)/sigma)); alpha = base +
//   (alpha_ice-base)*w; alpha_eff = alpha_sfc*(1-c) + 0.50*c.
//
// [G] Decisions / simplifications:
// - Vector-first flat arrays: fields are std::vector<double> (N,), water is
//   std::vector<uint8_t>. The Python scalar/array polymorphism for
//   land_albedo and cloudiness is expressed with overloads (scalar vs
//   const vector&) and, for the albedoCells orchestrator, an options struct
//   whose *Field pointer overrides the scalar when non-null. This keeps the
//   keyword-only Python options in one place without a variant type.
// - albedoCells takes neighbors as an explicit pointer (nullptr allowed when
//   smooth=false); the remaining Python keyword options live in
//   AlbedoCellsOptions. albedoMesh reads graph.neighbors from CellGraph.
// - albedoGrid is the regular-raster path (smooth3x3, longitude-wrapped,
//   latitude-edge-repeated). It takes scalar land/cloud; array land/cloud
//   fields compose via surfaceAlbedo + smooth3x3 + effectiveAlbedo (the
//   cells path already accepts fields). The raster ny/nx are passed explicitly.
// - smooth_cells closed neighbourhood = self + neighbors[i], equal weights;
//   neighbors must exclude self and contain no duplicates (invalid_argument),
//   matching Python. Deterministic: ordered std::set for duplicate detection;
//   summation follows the neighbor-vector order (gridAdjacency / graph order).
// - No RNG, no global state; pure functions.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::climate::albedo {

// --- Constants (Python climate/albedo.py) ---
inline constexpr double ALBEDO_OCEAN = 0.06;
inline constexpr double ALBEDO_ICE = 0.62;
inline constexpr double ALBEDO_LAND_DEFAULT = 0.16;
inline constexpr double ALBEDO_LAND_MIN = 0.10;
inline constexpr double ALBEDO_LAND_MAX = 0.30;
inline constexpr double ICE_SIGMA_K = 2.5;
inline constexpr double SEA_ICE_THRESHOLD_C = -2.0;
inline constexpr double LAND_ICE_THRESHOLD_C = 0.0;
inline constexpr double CLOUD_ALBEDO = 0.50;
inline constexpr double DEFAULT_CLOUDINESS = 0.5;

// --- Ice weight sigmoid ---
inline double iceWeightScalar(double temperatureC, bool isWater) {
    const double threshold =
        isWater ? SEA_ICE_THRESHOLD_C : LAND_ICE_THRESHOLD_C;
    return 1.0 / (1.0 + std::exp((temperatureC - threshold) / ICE_SIGMA_K));
}

inline std::vector<double> iceWeight(
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater) {
    const int n = static_cast<int>(temperatureC.size());
    if (static_cast<int>(isWater.size()) != n) {
        throw std::invalid_argument("iceWeight: temperature/water size mismatch");
    }
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        out[si] = iceWeightScalar(temperatureC[si], isWater[si] != 0);
    }
    return out;
}

namespace detail {

inline void checkSameN(const std::vector<double>& a, std::size_t n,
                       const char* name) {
    if (a.size() != n) {
        throw std::invalid_argument(std::string(name) + ": wrong size");
    }
}

inline void requireFiniteVec(const std::vector<double>& v, const char* name) {
    for (double x : v) {
        if (!isFinite(x)) {
            throw std::invalid_argument(std::string(name) + " contains NaN/inf");
        }
    }
}

// Shared surface-albedo core. landScalar / landField: exactly one is used
// (landField != nullptr -> array land, else scalar). iceFraction optional.
inline std::vector<double> surfaceAlbedoImpl(
    const std::vector<double>& temps,
    const std::vector<std::uint8_t>& water,
    double landScalar,
    const std::vector<double>* landField,
    double oceanAlbedo,
    double iceAlbedo,
    const std::vector<double>* iceFraction) {
    const int n = static_cast<int>(temps.size());
    if (static_cast<int>(water.size()) != n) {
        throw std::invalid_argument(
            "surfaceAlbedo: temperature/is_water size mismatch");
    }

    const bool arrayLand = (landField != nullptr);
    if (arrayLand) {
        if (static_cast<int>(landField->size()) != n) {
            throw std::invalid_argument(
                "surfaceAlbedo: land_albedo field shape does not match temperature");
        }
    } else {
        if (!(landScalar >= 0.0 && landScalar <= 1.0)) {
            throw std::invalid_argument("surfaceAlbedo: land_albedo outside [0, 1]");
        }
    }

    const bool haveIce = (iceFraction != nullptr);
    if (haveIce) {
        if (static_cast<int>(iceFraction->size()) != n) {
            throw std::invalid_argument(
                "surfaceAlbedo: ice_fraction shape does not match temperature");
        }
        requireFiniteVec(*iceFraction, "ice_fraction");
    }

    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const bool isWater = water[si] != 0;
        const double land = arrayLand ? (*landField)[si] : landScalar;
        const double base = isWater ? oceanAlbedo : land;
        double w = iceWeightScalar(temps[si], isWater);
        if (haveIce && isWater) {
            // ice_fraction overrides the temperature sigmoid on water only;
            // clipped to [0,1] (P4 decision). Land keeps the T sigmoid.
            double ice = (*iceFraction)[si];
            ice = clampValue(ice, 0.0, 1.0);
            w = ice;
        }
        out[si] = base + (iceAlbedo - base) * w;
    }
    return out;
}

} // namespace detail

// Surface albedo, scalar land_albedo (default 0.16).
inline std::vector<double> surfaceAlbedo(
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater,
    double landAlbedo = ALBEDO_LAND_DEFAULT,
    double oceanAlbedo = ALBEDO_OCEAN,
    double iceAlbedo = ALBEDO_ICE,
    const std::vector<double>* iceFraction = nullptr) {
    return detail::surfaceAlbedoImpl(
        temperatureC, isWater, landAlbedo, nullptr, oceanAlbedo, iceAlbedo,
        iceFraction);
}

// Surface albedo, array land_albedo field (same length as temperature).
inline std::vector<double> surfaceAlbedo(
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater,
    const std::vector<double>& landAlbedo,
    double oceanAlbedo = ALBEDO_OCEAN,
    double iceAlbedo = ALBEDO_ICE,
    const std::vector<double>* iceFraction = nullptr) {
    return detail::surfaceAlbedoImpl(
        temperatureC, isWater, 0.0, &landAlbedo, oceanAlbedo, iceAlbedo,
        iceFraction);
}

// Effective albedo: alpha*(1-c) + 0.50*c, scalar cloudiness.
inline std::vector<double> effectiveAlbedo(
    const std::vector<double>& alphaSurface,
    double cloudiness = DEFAULT_CLOUDINESS) {
    const int n = static_cast<int>(alphaSurface.size());
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const double a = alphaSurface[si];
        out[si] = a * (1.0 - cloudiness) + CLOUD_ALBEDO * cloudiness;
    }
    return out;
}

// Effective albedo, cloudiness field (same length as alpha).
inline std::vector<double> effectiveAlbedo(
    const std::vector<double>& alphaSurface,
    const std::vector<double>& cloudiness) {
    const int n = static_cast<int>(alphaSurface.size());
    if (static_cast<int>(cloudiness.size()) != n) {
        throw std::invalid_argument(
            "effectiveAlbedo: cloudiness field size mismatch");
    }
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const double c = cloudiness[si];
        out[si] = alphaSurface[si] * (1.0 - c) + CLOUD_ALBEDO * c;
    }
    return out;
}

// 3x3 box smooth on a flat ny*nx raster. Longitude (columns) wraps around
// (torus in x); latitude edge rows are repeated (no cells beyond the pole).
// Pure: does not modify the input.
inline std::vector<double> smooth3x3(
    const std::vector<double>& field, int ny, int nx) {
    if (ny <= 0 || nx <= 0) {
        throw std::invalid_argument("smooth3x3: ny/nx must be > 0");
    }
    const int n = ny * nx;
    if (static_cast<int>(field.size()) != n) {
        throw std::invalid_argument("smooth3x3: field size != ny*nx");
    }
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            double sum = 0.0;
            for (int dj = -1; dj <= 1; ++dj) {
                int jj = j + dj;
                if (jj < 0) jj = 0;          // repeat top row
                if (jj >= ny) jj = ny - 1;  // repeat bottom row
                for (int di = -1; di <= 1; ++di) {
                    int ii = i + di;
                    // wrap longitude (columns)
                    ii = ((ii % nx) + nx) % nx;
                    sum += field[static_cast<std::size_t>(jj * nx + ii)];
                }
            }
            out[static_cast<std::size_t>(j * nx + i)] = sum / 9.0;
        }
    }
    return out;
}

// Graph closed-neighbourhood smooth: mean of self + neighbors[i], equal
// weights. neighbors length N; each row excludes self and has no duplicates.
inline std::vector<double> smoothCells(
    const std::vector<double>& field,
    const std::vector<std::vector<int>>& neighbors) {
    const int n = static_cast<int>(field.size());
    if (n == 0) {
        throw std::invalid_argument("smoothCells: empty cell field");
    }
    detail::requireFiniteVec(field, "field");
    if (static_cast<int>(neighbors.size()) != n) {
        throw std::invalid_argument(
            "smoothCells: neighbors length != number of cells");
    }

    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        double total = field[si];
        int count = 1;
        std::set<int> seen;
        const std::vector<int>& row = neighbors[si];
        for (int j : row) {
            if (j < 0 || j >= n) {
                throw std::invalid_argument(
                    "smoothCells: neighbor index out of range [0, N-1]");
            }
            if (j == i) {
                throw std::invalid_argument(
                    "smoothCells: neighbors row contains its own id");
            }
            if (seen.find(j) != seen.end()) {
                throw std::invalid_argument(
                    "smoothCells: duplicate neighbor in row");
            }
            seen.insert(j);
            total += field[static_cast<std::size_t>(j)];
            ++count;
        }
        out[si] = total / static_cast<double>(count);
    }
    return out;
}

// Options for the albedoCells / albedoMesh orchestration. Scalar land/cloud
// are used unless the matching *Field pointer is non-null (array override).
struct AlbedoCellsOptions {
    double landAlbedo = ALBEDO_LAND_DEFAULT;
    const std::vector<double>* landAlbedoField = nullptr;
    double cloudiness = DEFAULT_CLOUDINESS;
    const std::vector<double>* cloudinessField = nullptr;
    bool smooth = true;
    double oceanAlbedo = ALBEDO_OCEAN;
    double iceAlbedo = ALBEDO_ICE;
    const std::vector<double>* iceFraction = nullptr;
};

// ALBEDO stage on cell fields (N,): surface albedo -> optional graph smooth
// -> effective albedo with cloudiness. neighbors is required when
// options.smooth is true (may be nullptr when smooth=false).
inline std::vector<double> albedoCells(
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater,
    const std::vector<std::vector<int>>* neighbors,
    const AlbedoCellsOptions& options = {}) {
    const int n = static_cast<int>(temperatureC.size());
    if (n == 0) {
        throw std::invalid_argument("albedoCells: empty temperature field");
    }
    detail::requireFiniteVec(temperatureC, "temperature_c");
    if (static_cast<int>(isWater.size()) != n) {
        throw std::invalid_argument("albedoCells: is_water size mismatch");
    }

    // Cloudiness validation (scalar or field).
    const bool cloudField = (options.cloudinessField != nullptr);
    double cloudScalar = options.cloudiness;
    if (cloudField) {
        const std::vector<double>& cf = *options.cloudinessField;
        detail::checkSameN(cf, static_cast<std::size_t>(n), "cloudiness");
        detail::requireFiniteVec(cf, "cloudiness");
        for (double c : cf) {
            if (c < 0.0 || c > 1.0) {
                throw std::invalid_argument("albedoCells: cloudiness outside [0, 1]");
            }
        }
    } else {
        if (!isFinite(cloudScalar) || cloudScalar < 0.0 || cloudScalar > 1.0) {
            throw std::invalid_argument("albedoCells: cloudiness outside [0, 1]");
        }
    }

    // Surface albedo (scalar or array land).
    std::vector<double> alpha;
    if (options.landAlbedoField != nullptr) {
        alpha = surfaceAlbedo(
            temperatureC, isWater, *options.landAlbedoField,
            options.oceanAlbedo, options.iceAlbedo, options.iceFraction);
    } else {
        alpha = surfaceAlbedo(
            temperatureC, isWater, options.landAlbedo,
            options.oceanAlbedo, options.iceAlbedo, options.iceFraction);
    }

    if (options.smooth) {
        if (neighbors == nullptr) {
            throw std::invalid_argument(
                "albedoCells: smooth=true requires neighbors (or use albedoMesh)");
        }
        alpha = smoothCells(alpha, *neighbors);
    }

    std::vector<double> out;
    if (cloudField) {
        out = effectiveAlbedo(alpha, *options.cloudinessField);
    } else {
        out = effectiveAlbedo(alpha, cloudScalar);
    }

    detail::requireFiniteVec(out, "albedoCells result");
    return out;
}

// Mesh mode: read cell centers' graph neighbors from CellGraph and run the
// same ALBEDO stage. The graph geometry is not modified.
inline std::vector<double> albedoMesh(
    const CellGraph& graph,
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater,
    const AlbedoCellsOptions& options = {}) {
    const int n = graph.nCells();
    if (static_cast<int>(temperatureC.size()) != n) {
        throw std::invalid_argument("albedoMesh: temperature size != nCells");
    }
    if (static_cast<int>(isWater.size()) != n) {
        throw std::invalid_argument("albedoMesh: is_water size != nCells");
    }
    const std::vector<std::vector<int>>* nbr = nullptr;
    if (options.smooth) {
        if (static_cast<int>(graph.neighbors.size()) != n) {
            throw std::invalid_argument(
                "albedoMesh: graph.neighbors must be populated (n rows) for smooth");
        }
        nbr = &graph.neighbors;
    }
    return albedoCells(temperatureC, isWater, nbr, options);
}

// Full raster ALBEDO stage on a flat ny*nx grid: surface albedo -> 3x3 smooth
// -> effective albedo. Scalar land/cloud; iceFraction optional (ny*nx).
inline std::vector<double> albedoGrid(
    const std::vector<double>& temperatureC,
    const std::vector<std::uint8_t>& isWater,
    int ny, int nx,
    double landAlbedo = ALBEDO_LAND_DEFAULT,
    double cloudiness = DEFAULT_CLOUDINESS,
    bool smooth = true,
    double oceanAlbedo = ALBEDO_OCEAN,
    double iceAlbedo = ALBEDO_ICE,
    const std::vector<double>* iceFraction = nullptr) {
    const int n = ny * nx;
    if (ny <= 0 || nx <= 0) {
        throw std::invalid_argument("albedoGrid: ny/nx must be > 0");
    }
    if (static_cast<int>(temperatureC.size()) != n ||
        static_cast<int>(isWater.size()) != n) {
        throw std::invalid_argument("albedoGrid: field size != ny*nx");
    }
    std::vector<double> alpha = surfaceAlbedo(
        temperatureC, isWater, landAlbedo, oceanAlbedo, iceAlbedo, iceFraction);
    if (smooth) {
        alpha = smooth3x3(alpha, ny, nx);
    }
    return effectiveAlbedo(alpha, cloudiness);
}

} // namespace riftfall::sgm::climate::albedo
