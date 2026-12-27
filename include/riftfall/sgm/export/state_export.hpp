#pragma once
// [G] Climate-only t=0 state export (geology scaffold NOT ported).
// Adapts planetgen/state_export.py (build_t0_state / write_t0_state) to C++
// std-only, header-only, inline. Deterministic; no fabrication of unavailable data.

#include "riftfall/sgm/worldsim/json_lite.hpp"
#include "riftfall/sgm/climate/classify.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

struct IceSourceInput {
    std::vector<double> ice_fraction_annual;       // (ny*nx) or (ny,nx) flattened row-major
    std::vector<double> ice_thickness_annual;      // optional
    std::vector<std::uint8_t> ice_bridge_mask_annual; // optional, >0 => 1
    std::vector<std::uint8_t> flow_mask_annual;       // optional, >0 => 1
    // monthly fields accepted by struct for API completeness (not required by t0 builder)
    std::vector<double> ice_fraction_monthly;   // 12*ny*nx
    std::vector<double> ice_thickness_monthly;  // 12*ny*nx
    std::vector<std::uint8_t> ice_bridge_mask_monthly; // 12*ny*nx
    std::vector<std::uint8_t> flow_mask_monthly;       // 12*ny*nx
};

struct StateExportInput {
    int nx = 0;
    int ny = 0;
    // Node-grid elevation (ny+1) x (nx+1). Either nested rows (size ny+1, each nx+1)
    // or flat row-major size (ny+1)*(nx+1).
    std::vector<std::vector<double>> field_nested;
    std::vector<double> field_flat;

    // Climate grids (ny*nx) row-major. Empty = absent.
    std::vector<std::uint8_t> is_water;
    std::vector<double> t_annual;
    std::vector<double> cloud;
    std::vector<double> p_annual;
    std::vector<double> e_ann;
    std::vector<double> w_mm;
    std::vector<double> sst;
    std::vector<double> sal;
    std::vector<double> wind_u;
    std::vector<double> wind_v;
    std::vector<int> koppen;
    std::vector<int> biome_id;
    std::vector<double> albedo; // optional

    std::optional<IceSourceInput> ice_source;

    std::uint64_t seed = 0;
    std::string epoch;
    int version = 1;
};

namespace detail {

inline bool isFinite(double v) { return std::isfinite(v); }

inline void requireFinite(const std::vector<double>& v, const std::string& name) {
    for (double x : v) {
        if (!std::isfinite(x)) throw std::runtime_error("state_export: " + name + " contains NaN/inf");
    }
}

inline std::size_t gridSize(int ny, int nx) {
    if (ny < 0 || nx < 0) return 0;
    return static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx);
}

inline std::vector<double> asGrid2D(const std::vector<double>& v, int ny, int nx, const std::string& name) {
    const std::size_t n = gridSize(ny, nx);
    if (v.empty()) return {};
    if (v.size() == n) {
        requireFinite(v, name);
        return v;
    }
    throw std::runtime_error("state_export: " + name + " shape mismatch, expected (" + std::to_string(ny) + "," + std::to_string(nx) + ")");
}

inline std::vector<std::uint8_t> asMask2D(const std::vector<std::uint8_t>& v, int ny, int nx, const std::string& name) {
    const std::size_t n = gridSize(ny, nx);
    if (v.empty()) return {};
    if (v.size() == n) return v;
    throw std::runtime_error("state_export: " + name + " shape mismatch, expected (" + std::to_string(ny) + "," + std::to_string(nx) + ")");
}

inline std::vector<int> asIntGrid2D(const std::vector<int>& v, int ny, int nx, const std::string& name) {
    const std::size_t n = gridSize(ny, nx);
    if (v.empty()) return {};
    if (v.size() == n) return v;
    throw std::runtime_error("state_export: " + name + " shape mismatch, expected (" + std::to_string(ny) + "," + std::to_string(nx) + ")");
}

inline std::string hexSeed(std::uint64_t seed) {
    // Match Python hex(n) style like 0x5eed (lowercase, no fixed width).
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(seed));
    return std::string("0x") + buf;
}

inline worldsim::JsonValue f32GridData(const std::vector<double>& v, int ny, int nx) {
    worldsim::JsonArray rows;
    rows.reserve(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        worldsim::JsonArray row;
        row.reserve(static_cast<std::size_t>(nx));
        for (int i = 0; i < nx; ++i) {
            const double x = v[static_cast<std::size_t>(j) * nx + i];
            if (!std::isfinite(x)) throw std::runtime_error("state_export: grid contains NaN/inf");
            row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(x))));
        }
        rows.push_back(worldsim::JsonValue(std::move(row)));
    }
    return worldsim::JsonValue(std::move(rows));
}

inline worldsim::JsonValue u8GridData(const std::vector<std::uint8_t>& v, int ny, int nx) {
    worldsim::JsonArray rows;
    rows.reserve(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        worldsim::JsonArray row;
        row.reserve(static_cast<std::size_t>(nx));
        for (int i = 0; i < nx; ++i) {
            row.push_back(worldsim::JsonValue(static_cast<int>(v[static_cast<std::size_t>(j) * nx + i])));
        }
        rows.push_back(worldsim::JsonValue(std::move(row)));
    }
    return worldsim::JsonValue(std::move(rows));
}

inline worldsim::JsonValue intGridData(const std::vector<int>& v, int ny, int nx) {
    worldsim::JsonArray rows;
    rows.reserve(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        worldsim::JsonArray row;
        row.reserve(static_cast<std::size_t>(nx));
        for (int i = 0; i < nx; ++i) {
            row.push_back(worldsim::JsonValue(v[static_cast<std::size_t>(j) * nx + i]));
        }
        rows.push_back(worldsim::JsonValue(std::move(row)));
    }
    return worldsim::JsonValue(std::move(rows));
}

inline worldsim::JsonValue elevationNodeGrid(const StateExportInput& in) {
    const int ny1 = in.ny + 1;
    const int nx1 = in.nx + 1;
    if (!in.field_nested.empty()) {
        if (static_cast<int>(in.field_nested.size()) != ny1) {
            throw std::runtime_error("state_export: field_nested row count mismatch");
        }
        worldsim::JsonArray rows;
        rows.reserve(static_cast<std::size_t>(ny1));
        for (int j = 0; j < ny1; ++j) {
            if (static_cast<int>(in.field_nested[static_cast<std::size_t>(j)].size()) != nx1) {
                throw std::runtime_error("state_export: field_nested col count mismatch");
            }
            worldsim::JsonArray row;
            row.reserve(static_cast<std::size_t>(nx1));
            for (int i = 0; i < nx1; ++i) {
                const double x = in.field_nested[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                if (!std::isfinite(x)) throw std::runtime_error("state_export: elevation contains NaN/inf");
                row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(x))));
            }
            rows.push_back(worldsim::JsonValue(std::move(row)));
        }
        return worldsim::JsonValue(std::move(rows));
    }
    const std::size_t n = static_cast<std::size_t>(ny1) * static_cast<std::size_t>(nx1);
    if (in.field_flat.size() != n) {
        throw std::runtime_error("state_export: field_flat size mismatch");
    }
    worldsim::JsonArray rows;
    rows.reserve(static_cast<std::size_t>(ny1));
    for (int j = 0; j < ny1; ++j) {
        worldsim::JsonArray row;
        row.reserve(static_cast<std::size_t>(nx1));
        for (int i = 0; i < nx1; ++i) {
            const double x = in.field_flat[static_cast<std::size_t>(j) * nx1 + i];
            if (!std::isfinite(x)) throw std::runtime_error("state_export: elevation contains NaN/inf");
            row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(x))));
        }
        rows.push_back(worldsim::JsonValue(std::move(row)));
    }
    return worldsim::JsonValue(std::move(rows));
}

inline std::vector<double> iceGrid(const std::vector<double>& v, int ny, int nx, const std::string& name) {
    const std::size_t n = gridSize(ny, nx);
    if (v.empty()) return {};
    if (v.size() == n) {
        for (double x : v) if (!std::isfinite(x)) throw std::runtime_error("state_export: " + name + " contains NaN/inf");
        return v; // 1D or 2D flattened both accepted when matching ny*nx
    }
    // 1D size != ny*nx or other shape: Python accepted 1D non-matching as 1D (kept flat) but only when ndim==1.
    // Our API receives flat vectors; treat any other size as shape error.
    throw std::runtime_error("state_export: " + name + " shape mismatch, expected (" + std::to_string(ny) + "," + std::to_string(nx) + ") or (" + std::to_string(n) + ",)");
}

inline std::vector<std::uint8_t> iceMaskGrid(const std::vector<std::uint8_t>& v, int ny, int nx, const std::string& name) {
    const std::size_t n = gridSize(ny, nx);
    if (v.empty()) return {};
    if (v.size() == n) return v;
    throw std::runtime_error("state_export: " + name + " shape mismatch, expected (" + std::to_string(ny) + "," + std::to_string(nx) + ") or (" + std::to_string(n) + ",)");
}

} // namespace detail

inline worldsim::JsonValue buildT0State(const StateExportInput& in) {
    if (in.nx <= 0 || in.ny <= 0) throw std::runtime_error("state_export: nx/ny must be positive");
    const int nx = in.nx;
    const int ny = in.ny;
    const std::size_t n = detail::gridSize(ny, nx);

    const auto water = detail::asMask2D(in.is_water, ny, nx, "is_water");
    const auto tAnnual = detail::asGrid2D(in.t_annual, ny, nx, "t_annual");
    const auto cloud = detail::asGrid2D(in.cloud, ny, nx, "cloud");
    const auto pAnn = detail::asGrid2D(in.p_annual, ny, nx, "p_annual");
    const auto eAnn = detail::asGrid2D(in.e_ann, ny, nx, "e_ann");
    const auto wMm = detail::asGrid2D(in.w_mm, ny, nx, "w_mm");
    const auto sst = detail::asGrid2D(in.sst, ny, nx, "sst");
    const auto sal = detail::asGrid2D(in.sal, ny, nx, "sal");
    const auto windU = detail::asGrid2D(in.wind_u, ny, nx, "wind_u");
    const auto windV = detail::asGrid2D(in.wind_v, ny, nx, "wind_v");
    const auto koppen = detail::asIntGrid2D(in.koppen, ny, nx, "koppen");
    const auto biome = detail::asIntGrid2D(in.biome_id, ny, nx, "biome_id");
    const auto albedoIn = detail::asGrid2D(in.albedo, ny, nx, "albedo");

    // Albedo: use provided if non-empty, else proxy from water/temp when available.
    std::vector<double> albedo = albedoIn;
    bool albedoProxy = false;
    if (albedo.empty() && !water.empty() && !tAnnual.empty()) {
        albedo.assign(n, 0.2);
        for (std::size_t k = 0; k < n; ++k) {
            if (water[k] > 0) {
                albedo[k] = (tAnnual[k] <= -2.0) ? 0.6 : 0.06;
            } else {
                albedo[k] = 0.2;
            }
        }
        albedoProxy = true;
    }

    // Ice semantics (exact): real if ice_source present and ice_fraction_annual non-empty.
    std::vector<double> seaIce;
    bool seaIceProxy = true;
    std::vector<std::uint8_t> iceBridge;
    std::vector<std::uint8_t> flowMask;
    bool hasRealIce = false;
    if (in.ice_source.has_value() && !in.ice_source->ice_fraction_annual.empty()) {
        auto frac = detail::iceGrid(in.ice_source->ice_fraction_annual, ny, nx, "ice.ice_fraction_annual");
        seaIce.assign(n, 0.0);
        for (std::size_t k = 0; k < n; ++k) {
            double x = frac[k];
            if (!std::isfinite(x)) throw std::runtime_error("state_export: ice.ice_fraction_annual contains NaN/inf");
            if (x < 0.0) x = 0.0;
            if (x > 1.0) x = 1.0;
            seaIce[k] = static_cast<double>(static_cast<float>(x));
        }
        seaIceProxy = false;
        hasRealIce = true;
        if (!in.ice_source->ice_bridge_mask_annual.empty()) {
            auto m = detail::iceMaskGrid(in.ice_source->ice_bridge_mask_annual, ny, nx, "ice.ice_bridge_mask_annual");
            iceBridge.assign(n, 0);
            for (std::size_t k = 0; k < n; ++k) iceBridge[k] = (m[k] > 0) ? 1 : 0;
        }
        if (!in.ice_source->flow_mask_annual.empty()) {
            auto m = detail::iceMaskGrid(in.ice_source->flow_mask_annual, ny, nx, "ice.flow_mask_annual");
            flowMask.assign(n, 0);
            for (std::size_t k = 0; k < n; ++k) flowMask[k] = (m[k] > 0) ? 1 : 0;
        }
    }

    std::vector<double> snowSwe;
    if (!tAnnual.empty()) {
        if (!hasRealIce) {
            seaIce.assign(n, 0.0);
            for (std::size_t k = 0; k < n; ++k) {
                const bool isW = (!water.empty() && water[k] > 0);
                if (isW) {
                    double v = (-2.0 - tAnnual[k]) / 10.0;
                    if (v < 0.0) v = 0.0;
                    if (v > 1.0) v = 1.0;
                    seaIce[k] = static_cast<double>(static_cast<float>(v));
                } else {
                    seaIce[k] = 0.0;
                }
            }
            seaIceProxy = true;
        }
        snowSwe.assign(n, 0.0);
        for (std::size_t k = 0; k < n; ++k) {
            const bool isW = (!water.empty() && water[k] > 0);
            if (isW) {
                snowSwe[k] = 0.0;
            } else {
                double v = (-tAnnual[k]) / 20.0;
                if (v < 0.0) v = 0.0;
                if (v > 1.0) v = 1.0;
                snowSwe[k] = static_cast<double>(static_cast<float>(v * 0.05));
            }
        }
    }

    std::vector<double> soil;
    if (!pAnn.empty() && !eAnn.empty()) {
        soil.assign(n, 0.0);
        for (std::size_t k = 0; k < n; ++k) {
            double v = (pAnn[k] - eAnn[k]) / 2000.0 + 0.25;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            // Parity with state_export.py (NEP 50): np.clip(...).astype(np.float32) * 0.2
            // multiplies in float32, then _f32_grid casts (again) to float32.
            soil[k] = static_cast<double>(
                static_cast<float>(v) * static_cast<float>(0.2));
        }
    }

    worldsim::JsonObject grid;
    grid.push_back({"nx", worldsim::JsonValue(nx)});
    grid.push_back({"ny", worldsim::JsonValue(ny)});
    grid.push_back({"originLon", worldsim::JsonValue(-180.0)});
    grid.push_back({"originLat", worldsim::JsonValue(90.0)});
    grid.push_back({"cellLonDeg", worldsim::JsonValue(360.0 / std::max(1, nx))});
    grid.push_back({"cellLatDeg", worldsim::JsonValue(180.0 / std::max(1, ny))});

    // static layer
    worldsim::JsonObject staticLayer;
    {
        worldsim::JsonObject elev;
        elev.push_back({"kind", worldsim::JsonValue("scalar")});
        elev.push_back({"units", worldsim::JsonValue("m")});
        elev.push_back({"grid", worldsim::JsonValue(worldsim::JsonArray{worldsim::JsonValue(nx + 1), worldsim::JsonValue(ny + 1)})});
        elev.push_back({"nodeGrid", worldsim::JsonValue(true)});
        elev.push_back({"data", detail::elevationNodeGrid(in)});
        staticLayer.push_back({"elevation_m", worldsim::JsonValue(std::move(elev))});
    }
    {
        worldsim::JsonObject lm;
        lm.push_back({"kind", worldsim::JsonValue("mask")});
        lm.push_back({"units", worldsim::JsonValue("1")});
        if (!water.empty()) {
            std::vector<std::uint8_t> land(n, 0);
            for (std::size_t k = 0; k < n; ++k) land[k] = (water[k] == 0) ? 1 : 0;
            lm.push_back({"data", detail::u8GridData(land, ny, nx)});
        } else {
            lm.push_back({"data", worldsim::JsonValue(worldsim::JsonArray{})});
        }
        staticLayer.push_back({"land_mask", worldsim::JsonValue(std::move(lm))});
    }
    {
        worldsim::JsonObject om;
        om.push_back({"kind", worldsim::JsonValue("mask")});
        om.push_back({"units", worldsim::JsonValue("1")});
        om.push_back({"data", !water.empty() ? detail::u8GridData(water, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        staticLayer.push_back({"ocean_mask", worldsim::JsonValue(std::move(om))});
    }

    auto scalarField = [&](const std::string& kind, const std::string& units, const std::vector<double>& v, bool proxy, bool includeProxy) {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue(kind)});
        o.push_back({"units", worldsim::JsonValue(units)});
        o.push_back({"data", !v.empty() ? detail::f32GridData(v, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        if (includeProxy) o.push_back({"proxy", worldsim::JsonValue(proxy)});
        return worldsim::JsonValue(std::move(o));
    };
    auto maskField = [&](const std::string& units, const std::vector<std::uint8_t>& v, bool proxy, bool includeProxy, bool includeSource=false) {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("mask")});
        o.push_back({"units", worldsim::JsonValue(units)});
        o.push_back({"data", !v.empty() ? detail::u8GridData(v, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        if (includeProxy) o.push_back({"proxy", worldsim::JsonValue(proxy)});
        if (includeSource) o.push_back({"source", worldsim::JsonValue("generated")});
        return worldsim::JsonValue(std::move(o));
    };

    worldsim::JsonObject initial;
    initial.push_back({"atmosphere.surface_temp_c", scalarField("scalar", "C", tAnnual, false, false)});
    initial.push_back({"atmosphere.cloud_fraction", scalarField("scalar", "1", cloud, false, false)});
    initial.push_back({"atmosphere.precipitable_water_mm", scalarField("scalar", "mm", wMm, false, false)});
    initial.push_back({"atmosphere.wind_u_ms", scalarField("scalar", "m/s", windU, false, true)}); // proxy false
    initial.push_back({"atmosphere.wind_v_ms", scalarField("scalar", "m/s", windV, false, true)});
    initial.push_back({"ocean.sst_c", scalarField("scalar", "C", sst, false, false)});
    initial.push_back({"ocean.salinity_psu", scalarField("scalar", "psu", sal, false, false)});
    // sea ice
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("scalar")});
        o.push_back({"units", worldsim::JsonValue("1")});
        o.push_back({"data", !seaIce.empty() ? detail::f32GridData(seaIce, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        o.push_back({"proxy", worldsim::JsonValue(seaIceProxy)});
        initial.push_back({"cryosphere.sea_ice_fraction", worldsim::JsonValue(std::move(o))});
    }
    if (hasRealIce && !iceBridge.empty()) {
        initial.push_back({"cryosphere.ice_bridge_mask", maskField("1", iceBridge, false, true, true)});
    }
    if (hasRealIce && !flowMask.empty()) {
        initial.push_back({"cryosphere.flow_mask", maskField("1", flowMask, false, true, true)});
    }
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("scalar")});
        o.push_back({"units", worldsim::JsonValue("m")});
        o.push_back({"data", !snowSwe.empty() ? detail::f32GridData(snowSwe, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        o.push_back({"proxy", worldsim::JsonValue(true)});
        initial.push_back({"cryosphere.snow_swe_m", worldsim::JsonValue(std::move(o))});
    }
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("scalar")});
        o.push_back({"units", worldsim::JsonValue("m")});
        o.push_back({"data", !soil.empty() ? detail::f32GridData(soil, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        o.push_back({"proxy", worldsim::JsonValue(true)});
        initial.push_back({"hydrology.soil_moisture_m", worldsim::JsonValue(std::move(o))});
    }

    worldsim::JsonObject diagnostic;
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("mask")});
        o.push_back({"units", worldsim::JsonValue("code")});
        o.push_back({"source", worldsim::JsonValue("generated")});
        o.push_back({"data", !koppen.empty() ? detail::intGridData(koppen, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        worldsim::JsonObject legend;
        if (!koppen.empty()) {
            std::set<int> codes(koppen.begin(), koppen.end());
            for (int code : codes) {
                legend.push_back({std::to_string(code), worldsim::JsonValue(::riftfall::sgm::climate::koppen_str(code))});
            }
        }
        o.push_back({"legend", worldsim::JsonValue(std::move(legend))});
        o.push_back({"proxy", worldsim::JsonValue(false)});
        diagnostic.push_back({"climate.koppen", worldsim::JsonValue(std::move(o))});
    }
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("mask")});
        o.push_back({"units", worldsim::JsonValue("code")});
        o.push_back({"source", worldsim::JsonValue("generated")});
        o.push_back({"data", !biome.empty() ? detail::intGridData(biome, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        o.push_back({"proxy", worldsim::JsonValue(false)});
        diagnostic.push_back({"climate.biome_id", worldsim::JsonValue(std::move(o))});
    }
    {
        worldsim::JsonObject o;
        o.push_back({"kind", worldsim::JsonValue("scalar")});
        o.push_back({"units", worldsim::JsonValue("1")});
        o.push_back({"data", !albedo.empty() ? detail::f32GridData(albedo, ny, nx) : worldsim::JsonValue(worldsim::JsonArray{})});
        o.push_back({"proxy", worldsim::JsonValue(albedoProxy)});
        diagnostic.push_back({"surface.albedo", worldsim::JsonValue(std::move(o))});
    }
    diagnostic.push_back({"atmosphere.precipitation_mm_year", scalarField("scalar", "mm/year", pAnn, false, false)});
    diagnostic.push_back({"atmosphere.evaporation_mm_year", scalarField("scalar", "mm/year", eAnn, false, false)});

    worldsim::JsonObject layers;
    layers.push_back({"static", worldsim::JsonValue(std::move(staticLayer))});
    layers.push_back({"initial", worldsim::JsonValue(std::move(initial))});
    layers.push_back({"diagnostic", worldsim::JsonValue(std::move(diagnostic))});

    worldsim::JsonObject meta;
    meta.push_back({"seed", worldsim::JsonValue(detail::hexSeed(in.seed))});
    meta.push_back({"epoch", worldsim::JsonValue(in.epoch)});
    meta.push_back({"t", worldsim::JsonValue(0)});
    meta.push_back({"dtSeconds", worldsim::JsonValue(86400)});
    meta.push_back({"timeUnit", worldsim::JsonValue("day")});
    meta.push_back({"producer", worldsim::JsonValue("planetgen")});
    meta.push_back({"pipelineVersion", worldsim::JsonValue(std::to_string(in.version))});

    worldsim::JsonObject provenance;
    provenance.push_back({"generator", worldsim::JsonValue("planetgen")});
    provenance.push_back({"epoch", worldsim::JsonValue(in.epoch)});
    provenance.push_back({"paramsSchema", worldsim::JsonValue("planet.params/3")});
    provenance.push_back({"source", worldsim::JsonValue("t0-state-export")});
    provenance.push_back({"plugins", worldsim::JsonValue(worldsim::JsonArray{})});
    provenance.push_back({"budgets", worldsim::JsonValue(worldsim::JsonObject{})});
    {
        worldsim::JsonObject px;
        px.push_back({"soilMoisture", worldsim::JsonValue("initialized-from-precip-minus-evap-proxy")});
        px.push_back({"seaIce", worldsim::JsonValue("initialized-from-sst-threshold")});
        px.push_back({"oceanMixedLayer", worldsim::JsonValue("fixed-depth-proxy")});
        px.push_back({"wind", worldsim::JsonValue("geostrophic-from-pressure-proxy")});
        px.push_back({"albedo", worldsim::JsonValue(albedoProxy ? "derived-water-ice-temp-proxy" : "from-climate")});
        provenance.push_back({"proxy", worldsim::JsonValue(std::move(px))});
    }
    {
        worldsim::JsonObject u;
        u.push_back({"temperature", worldsim::JsonValue("C")});
        u.push_back({"precipitation", worldsim::JsonValue("mm/year")});
        u.push_back({"evaporation", worldsim::JsonValue("mm/year")});
        u.push_back({"wind", worldsim::JsonValue("m/s")});
        u.push_back({"salinity", worldsim::JsonValue("psu")});
        u.push_back({"elevation", worldsim::JsonValue("m")});
        provenance.push_back({"units", worldsim::JsonValue(std::move(u))});
    }

    worldsim::JsonObject root;
    root.push_back({"schema", worldsim::JsonValue("planet.state/1")});
    root.push_back({"meta", worldsim::JsonValue(std::move(meta))});
    root.push_back({"grid", worldsim::JsonValue(std::move(grid))});
    root.push_back({"layers", worldsim::JsonValue(std::move(layers))});
    root.push_back({"provenance", worldsim::JsonValue(std::move(provenance))});
    return worldsim::JsonValue(std::move(root));
}

inline void writeT0State(const std::filesystem::path& path, const worldsim::JsonValue& state) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("state_export: cannot open " + path.string());
    out << worldsim::dump(state, -1) << "\n";
    if (!out) throw std::runtime_error("state_export: write failed " + path.string());
}

// ── Budget report (port of planetgen/state_export.py build_budget_report) ───

struct BudgetClimateInput {
    std::optional<std::vector<double>> t_annual;
    std::optional<std::vector<double>> precip_annual;
    std::optional<std::vector<double>> evap_annual;
    std::optional<std::vector<double>> albedo;
    // diagnostics.waterBalance.balanceRatio (relative imbalance, target 0.0)
    std::optional<double> water_balance_ratio;
    // diagnostics.moisture.balanceRatio (legacy ratio, target 1.0)
    std::optional<double> legacy_moisture_balance_ratio;
    int t = 0;
    int dt_seconds = 86400;
};

inline worldsim::JsonValue buildBudgetReport(const BudgetClimateInput& in) {
    using worldsim::JsonArray;
    using worldsim::JsonObject;
    using worldsim::JsonValue;
    JsonArray checks;

    auto finiteCheck = [&](const char* name, const std::optional<std::vector<double>>& arr) {
        std::size_t total = 0;
        std::size_t good = 0;
        if (arr.has_value()) {
            total = arr->size();
            for (double x : *arr) if (std::isfinite(x)) ++good;
        }
        const bool ok = (good == total);
        JsonObject c;
        c.push_back({"id", JsonValue(std::string("numeric.finite.") + name)});
        c.push_back({"status", JsonValue(ok ? "ok" : "fail")});
        c.push_back({"value", JsonValue(static_cast<double>(good))});
        c.push_back({"limit", JsonValue(static_cast<double>(total))});
        checks.push_back(JsonValue(std::move(c)));
    };

    auto firstPresent = [](const std::optional<std::vector<double>>& a) -> const std::optional<std::vector<double>>& {
        if (a.has_value() && !a->empty()) return a;
        static const std::optional<std::vector<double>> empty;
        return empty;
    };
    finiteCheck("t_annual", firstPresent(in.t_annual));
    finiteCheck("precip", firstPresent(in.precip_annual));
    finiteCheck("evap", firstPresent(in.evap_annual));

    if (in.albedo.has_value() && !in.albedo->empty()) {
        const auto& a = *in.albedo;
        bool ok = true;
        double mn = a[0];
        double mx = a[0];
        for (double x : a) {
            if (!(x >= 0.0 && x <= 1.0)) ok = false;
            if (x < mn) mn = x;
            if (x > mx) mx = x;
        }
        JsonObject c;
        c.push_back({"id", JsonValue("range.albedo")});
        c.push_back({"status", JsonValue(ok ? "ok" : "fail")});
        c.push_back({"min", JsonValue(mn)});
        c.push_back({"max", JsonValue(mx)});
        checks.push_back(JsonValue(std::move(c)));
    }

    std::optional<double> bal;
    double target = 1.0;
    if (in.water_balance_ratio.has_value()) {
        bal = in.water_balance_ratio;
        target = 0.0;
    } else if (in.legacy_moisture_balance_ratio.has_value()) {
        bal = in.legacy_moisture_balance_ratio;
        target = 1.0;
    }
    if (bal.has_value()) {
        const double b = *bal;
        const double diff = b - target;
        const bool ok = std::fabs(diff) <= 0.05;
        JsonObject c;
        c.push_back({"id", JsonValue("water.global.balance_ratio")});
        c.push_back({"status", JsonValue(ok ? "ok" : "warn")});
        c.push_back({"value", JsonValue(b)});
        c.push_back({"target", JsonValue(target)});
        c.push_back({"limitAbs", JsonValue(0.05)});
        checks.push_back(JsonValue(std::move(c)));
    }

    std::string status = "ok";
    for (const auto& c : checks) {
        const std::string s = c.get("status").as_string();
        if (s == "fail") { status = "fail"; break; }
        if (s == "warn") status = "warn";
    }

    JsonObject root;
    root.push_back({"schema", JsonValue("planet.budget-report/1")});
    root.push_back({"t", JsonValue(in.t)});
    root.push_back({"dtSeconds", JsonValue(in.dt_seconds)});
    root.push_back({"status", JsonValue(status)});
    root.push_back({"checks", JsonValue(std::move(checks))});
    return JsonValue(std::move(root));
}

} // namespace riftfall::sgm::exporters
