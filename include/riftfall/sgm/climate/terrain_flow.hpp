#pragma once

// Climate terrain-flow plugins (W-LF3/W-LF4 port).
// Source (read-only reference):
//   repos/Riftfall-SGM-clone/tools/planet-gen/planetgen/climate/terrain_flow.py
// [G] Porting notes / simplifications:
// - LandformClass is mirrored as integer constants (no dependency on landforms schema).
// - NumPy 2D grid path is represented as 1D cell arrays (CellGraph/mesh path); the
//   grid applyTerrainFlowPlugins() is provided for flat (row-major) grids.
// - Plugin "apply" mutates u/v in-place (like Python) and returns a summary map-like
//   struct (key fields exposed as TerrainPluginSummary; details as vector).
// - class_binding None/False preserves the height/slope-only baseline (bit-stable
//   with the no-class path) as in Python.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate::terrain {

struct LandformClass {
    static constexpr int NONE = 0;
    static constexpr int MOUNTAIN = 1;
    static constexpr int HILL = 2;
    static constexpr int PLATEAU = 3;
    static constexpr int BASIN = 4;
    static constexpr int RIDGE = 5;
    static constexpr int CANYON = 6;
    static constexpr int VOLCANO = 7;
    static constexpr int ABYSSAL_HILL = 8;
    static constexpr int IMPACT_CRATER = 9;
    static constexpr int DUNE_FIELD = 10;
    static constexpr int MID_OCEAN_RIDGE = 11;
    static constexpr int TRENCH = 12;
    static constexpr int RIFT = 13;
    static constexpr int SHELF = 14;
};

inline constexpr int kElevatedClasses[] = {
    LandformClass::MOUNTAIN, LandformClass::RIDGE, LandformClass::PLATEAU, LandformClass::VOLCANO};
inline constexpr int kHillClasses[] = {
    LandformClass::MOUNTAIN, LandformClass::RIDGE, LandformClass::PLATEAU, LandformClass::VOLCANO,
    LandformClass::HILL, LandformClass::DUNE_FIELD, LandformClass::IMPACT_CRATER};
inline constexpr int kLowClasses[] = {
    LandformClass::BASIN, LandformClass::CANYON, LandformClass::TRENCH, LandformClass::RIFT};

inline bool classAccepted(int code, const int* accepted, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (code == accepted[i]) return true;
    }
    return false;
}

// Gate mask (1.0/0.0). If landform_class is empty -> returns empty (means "no gate").
inline std::vector<double> landformClassGate(const std::vector<int>& landform_class,
                                             const int* accepted, std::size_t n) {
    if (landform_class.empty()) return {};
    std::vector<double> gate(landform_class.size(), 0.0);
    for (std::size_t i = 0; i < landform_class.size(); ++i) {
        gate[i] = classAccepted(landform_class[i], accepted, n) ? 1.0 : 0.0;
    }
    return gate;
}

inline std::vector<int> normalizeLandformClass(const std::vector<int>& landform_class,
                                               std::size_t n,
                                               bool present) {
    if (!present) return {};
    if (landform_class.size() != n) {
        throw std::invalid_argument("landform_class shape != wind shape");
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (landform_class[i] < 0) {
            throw std::invalid_argument("landform_class: negative codes are invalid");
        }
    }
    return landform_class;
}

struct TerrainFlowConfig {
    bool enabled = true;
    bool class_binding = true;
    double block_height_m = 3000.0;
    double drag_coeff = 0.35;
    double slope_coeff = 0.15;
    double channel_coeff = 0.10;
    double stability_n = 0.012;
    double gwd_coeff = 0.015;
    double blocking_coeff = 0.8;
    double max_drag_fraction = 0.6;

    void validate() const {
        auto chk = [](double v, const char* name) {
            if (!std::isfinite(v) || v < 0.0) {
                throw std::invalid_argument(std::string("TerrainFlowConfig.") + name + ": finite >= 0 required");
            }
        };
        chk(block_height_m, "block_height_m");
        chk(drag_coeff, "drag_coeff");
        chk(slope_coeff, "slope_coeff");
        chk(channel_coeff, "channel_coeff");
        chk(stability_n, "stability_n");
        chk(gwd_coeff, "gwd_coeff");
        chk(blocking_coeff, "blocking_coeff");
        chk(max_drag_fraction, "max_drag_fraction");
        if (!(block_height_m > 0.0)) throw std::invalid_argument("TerrainFlowConfig.block_height_m must be > 0");
        if (!(stability_n > 0.0)) throw std::invalid_argument("TerrainFlowConfig.stability_n must be > 0");
        if (max_drag_fraction > 1.0) throw std::invalid_argument("TerrainFlowConfig.max_drag_fraction must be in [0,1]");
    }
};

struct TerrainPluginSummary {
    std::string id;
    std::string name;
    double dragMean = 0.0;
    double dragMin = 1.0;
    double maxSlope = 0.0;
    double maxUphillFactor = 0.0;
    double maxTurn = 0.0;
    double blockedFraction = 0.0;
    double maxBlock = 0.0;
    double meanFr = 0.0;
    double meanDragFraction = 0.0;
    double maxDragFraction = 0.0;
    double classFraction = 0.0;
};

struct TerrainFlowSummary {
    bool applied = false;
    int pluginCount = 0;
    bool landformClassApplied = false;
    std::vector<TerrainPluginSummary> plugins;
    double maxHeightM = 0.0;
    double minHeightM = 0.0;
    double maxSlope = 0.0;
};

inline double meanOf(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double s = 0.0;
    for (double x : v) s += x;
    return s / static_cast<double>(v.size());
}
inline double minOf(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return *std::min_element(v.begin(), v.end());
}
inline double maxOf(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return *std::max_element(v.begin(), v.end());
}

struct MountainBarrierPlugin {
    std::string id = "terrain.mountain_barrier";
    std::string name = "MountainBarrier";
    double block_height_m = 3000.0;
    double drag_coeff = 0.35;
    const int* landform_classes = kElevatedClasses;
    std::size_t n_classes = std::size(kElevatedClasses);

    static MountainBarrierPlugin fromConfig(const TerrainFlowConfig& cfg) {
        MountainBarrierPlugin p;
        p.block_height_m = cfg.block_height_m;
        p.drag_coeff = cfg.drag_coeff;
        return p;
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& height_m,
                               const std::vector<double>& /*slope*/,
                               const std::vector<double>& /*dh_dx*/,
                               const std::vector<double>& /*dh_dy*/,
                               const std::vector<double>& /*lat_deg*/,
                               const std::vector<int>& landform_class = {}) const {
        const auto gate = landformClassGate(landform_class, landform_classes, n_classes);
        std::vector<double> drag(u.size(), 1.0);
        const double denom = std::max(1.0, block_height_m);
        for (std::size_t i = 0; i < u.size(); ++i) {
            const double elev = std::max(0.0, height_m[i]);
            double d = 1.0 / (1.0 + drag_coeff * (elev / denom));
            d = clampValue(d, 0.25, 1.0);
            if (!gate.empty() && gate[i] <= 0.0) d = 1.0;
            drag[i] = d;
            u[i] *= d;
            v[i] *= d;
        }
        TerrainPluginSummary s;
        s.id = id; s.name = name;
        s.dragMean = meanOf(drag);
        s.dragMin = minOf(drag);
        return s;
    }
};

struct HillSlopeDragPlugin {
    std::string id = "terrain.hill_slope_drag";
    std::string name = "HillSlopeDrag";
    double slope_coeff = 0.15;
    const int* landform_classes = kHillClasses;
    std::size_t n_classes = std::size(kHillClasses);

    static HillSlopeDragPlugin fromConfig(const TerrainFlowConfig& cfg) {
        HillSlopeDragPlugin p; p.slope_coeff = cfg.slope_coeff; return p;
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& /*height_m*/,
                               const std::vector<double>& slope,
                               const std::vector<double>& /*dh_dx*/,
                               const std::vector<double>& /*dh_dy*/,
                               const std::vector<double>& /*lat_deg*/,
                               const std::vector<int>& landform_class = {}) const {
        const auto gate = landformClassGate(landform_class, landform_classes, n_classes);
        std::vector<double> drag(u.size(), 1.0);
        for (std::size_t i = 0; i < u.size(); ++i) {
            double d = 1.0 / (1.0 + slope_coeff * slope[i] * 1000.0);
            d = clampValue(d, 0.35, 1.0);
            if (!gate.empty() && gate[i] <= 0.0) d = 1.0;
            drag[i] = d;
            u[i] *= d; v[i] *= d;
        }
        TerrainPluginSummary s; s.id=id; s.name=name;
        s.dragMean = meanOf(drag);
        s.maxSlope = maxOf(slope);
        return s;
    }
};

struct DepressionBasinChannelPlugin {
    std::string id = "terrain.depression_channeling";
    std::string name = "DepressionBasinChanneling";
    double channel_coeff = 0.10;
    const int* landform_classes = kLowClasses;
    std::size_t n_classes = std::size(kLowClasses);

    static DepressionBasinChannelPlugin fromConfig(const TerrainFlowConfig& cfg) {
        DepressionBasinChannelPlugin p; p.channel_coeff = cfg.channel_coeff; return p;
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& /*height_m*/,
                               const std::vector<double>& slope,
                               const std::vector<double>& dh_dx,
                               const std::vector<double>& dh_dy,
                               const std::vector<double>& lat_deg,
                               const std::vector<int>& landform_class = {}) const {
        const auto gate = landformClassGate(landform_class, landform_classes, n_classes);
        double maxUphill = 0.0;
        double maxTurn = 0.0;
        for (std::size_t i = 0; i < u.size(); ++i) {
            const double grad_norm = std::hypot(dh_dx[i], dh_dy[i]);
            double gx = 0.0, gy = 0.0;
            if (grad_norm > 1e-9) { gx = dh_dx[i] / grad_norm; gy = dh_dy[i] / grad_norm; }
            const double into = u[i] * gx + v[i] * gy;
            double uphill_factor = clampValue(channel_coeff * slope[i] * 2000.0, 0.0, 0.35);
            double sgn = lat_deg[i] >= 0.0 ? 1.0 : -1.0;
            if (lat_deg[i] == 0.0) sgn = 1.0; // sign(0)=0 in numpy but code does where(sign==0,1,sign)
            // Python: sign = sign(lat); sign = where(sign==0,1,sign)
            {
                const double raw = (lat_deg[i] > 0.0) ? 1.0 : ((lat_deg[i] < 0.0) ? -1.0 : 0.0);
                sgn = (raw == 0.0) ? 1.0 : raw;
            }
            double turn = clampValue(channel_coeff * 0.5 * slope[i] * 1000.0, 0.0, 0.15);
            if (!gate.empty()) { uphill_factor *= gate[i]; turn *= gate[i]; }
            u[i] -= uphill_factor * into * gx;
            v[i] -= uphill_factor * into * gy;
            u[i] += turn * (-sgn * gy) * std::abs(into);
            v[i] += turn * ( sgn * gx) * std::abs(into);
            if (uphill_factor > maxUphill) maxUphill = uphill_factor;
            if (turn > maxTurn) maxTurn = turn;
        }
        TerrainPluginSummary s; s.id=id; s.name=name;
        s.maxUphillFactor = maxUphill; s.maxTurn = maxTurn;
        return s;
    }
};

struct LowLevelBlockingPlugin {
    std::string id = "terrain.low_level_blocking";
    std::string name = "LowLevelBlocking";
    double stability_n = 0.012;
    double min_height_m = 200.0;
    double coeff = 0.8;
    const int* landform_classes = kElevatedClasses;
    std::size_t n_classes = std::size(kElevatedClasses);

    static LowLevelBlockingPlugin fromConfig(const TerrainFlowConfig& cfg) {
        LowLevelBlockingPlugin p; p.stability_n = cfg.stability_n; p.coeff = cfg.blocking_coeff; return p;
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& height_m,
                               const std::vector<double>& /*slope*/,
                               const std::vector<double>& dh_dx,
                               const std::vector<double>& dh_dy,
                               const std::vector<double>& /*lat_deg*/,
                               const std::vector<int>& landform_class = {}) const {
        const auto gate = landformClassGate(landform_class, landform_classes, n_classes);
        double sumBlock = 0.0;
        double maxBlock = 0.0;
        double sumFr = 0.0;
        for (std::size_t i = 0; i < u.size(); ++i) {
            const double h = std::max(0.0, height_m[i]);
            const double speed = std::hypot(u[i], v[i]);
            const double fr = speed / std::max(1e-3, stability_n * std::max(h, 1.0));
            const double block = (h >= min_height_m) ? clampValue(1.0 - fr, 0.0, 1.0) : 0.0;
            const double grad_norm = std::hypot(dh_dx[i], dh_dy[i]);
            double gx = 0.0, gy = 0.0;
            if (grad_norm > 1e-9) { gx = dh_dx[i] / grad_norm; gy = dh_dy[i] / grad_norm; }
            const double into = u[i] * gx + v[i] * gy;
            const double uphill = std::max(0.0, into);
            double factor = clampValue(coeff * block, 0.0, 0.9);
            if (!gate.empty()) factor *= gate[i];
            u[i] -= factor * uphill * gx;
            v[i] -= factor * uphill * gy;
            sumBlock += block;
            sumFr += fr;
            if (block > maxBlock) maxBlock = block;
        }
        TerrainPluginSummary s; s.id=id; s.name=name;
        const double n = u.empty() ? 1.0 : static_cast<double>(u.size());
        s.blockedFraction = sumBlock / n;
        s.maxBlock = maxBlock;
        s.meanFr = sumFr / n;
        return s;
    }
};

struct OrographicGravityWaveDragPlugin {
    std::string id = "terrain.orographic_gwd";
    std::string name = "OrographicGravityWaveDrag";
    double stability_n = 0.012;
    double min_height_m = 300.0;
    double coeff = 0.015;
    double max_drag_fraction = 0.6;
    const int* landform_classes = kElevatedClasses;
    std::size_t n_classes = std::size(kElevatedClasses);

    static OrographicGravityWaveDragPlugin fromConfig(const TerrainFlowConfig& cfg) {
        OrographicGravityWaveDragPlugin p;
        p.stability_n = cfg.stability_n; p.coeff = cfg.gwd_coeff; p.max_drag_fraction = cfg.max_drag_fraction; return p;
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& height_m,
                               const std::vector<double>& slope,
                               const std::vector<double>& /*dh_dx*/,
                               const std::vector<double>& /*dh_dy*/,
                               const std::vector<double>& /*lat_deg*/,
                               const std::vector<int>& landform_class = {}) const {
        const auto gate = landformClassGate(landform_class, landform_classes, n_classes);
        double sumDrag = 0.0;
        double maxDrag = 0.0;
        for (std::size_t i = 0; i < u.size(); ++i) {
            const double h = std::max(0.0, height_m[i]);
            double drag_frac = coeff * (h / 1000.0) * (slope[i] * 1000.0) * (stability_n / 0.012);
            drag_frac = (h >= min_height_m) ? clampValue(drag_frac, 0.0, max_drag_fraction) : 0.0;
            if (!gate.empty()) drag_frac *= gate[i];
            const double scale = 1.0 - drag_frac;
            u[i] *= scale; v[i] *= scale;
            sumDrag += drag_frac;
            if (drag_frac > maxDrag) maxDrag = drag_frac;
        }
        TerrainPluginSummary s; s.id=id; s.name=name;
        const double n = u.empty() ? 1.0 : static_cast<double>(u.size());
        s.meanDragFraction = sumDrag / n;
        s.maxDragFraction = maxDrag;
        return s;
    }
};

// Plugin variant holder (simple, no virtuals).
struct TerrainPlugin {
    enum class Kind { MountainBarrier, HillSlopeDrag, DepressionBasinChannel, LowLevelBlocking, OrographicGWD };
    Kind kind = Kind::MountainBarrier;
    MountainBarrierPlugin mountain;
    HillSlopeDragPlugin hill;
    DepressionBasinChannelPlugin depression;
    LowLevelBlockingPlugin blocking;
    OrographicGravityWaveDragPlugin gwd;

    static TerrainPlugin makeMountain(const TerrainFlowConfig& c) { TerrainPlugin p; p.kind=Kind::MountainBarrier; p.mountain=MountainBarrierPlugin::fromConfig(c); return p; }
    static TerrainPlugin makeHill(const TerrainFlowConfig& c) { TerrainPlugin p; p.kind=Kind::HillSlopeDrag; p.hill=HillSlopeDragPlugin::fromConfig(c); return p; }
    static TerrainPlugin makeDepression(const TerrainFlowConfig& c) { TerrainPlugin p; p.kind=Kind::DepressionBasinChannel; p.depression=DepressionBasinChannelPlugin::fromConfig(c); return p; }
    static TerrainPlugin makeBlocking(const TerrainFlowConfig& c) { TerrainPlugin p; p.kind=Kind::LowLevelBlocking; p.blocking=LowLevelBlockingPlugin::fromConfig(c); return p; }
    static TerrainPlugin makeGwd(const TerrainFlowConfig& c) { TerrainPlugin p; p.kind=Kind::OrographicGWD; p.gwd=OrographicGravityWaveDragPlugin::fromConfig(c); return p; }

    std::string id() const {
        switch (kind) {
            case Kind::MountainBarrier: return mountain.id;
            case Kind::HillSlopeDrag: return hill.id;
            case Kind::DepressionBasinChannel: return depression.id;
            case Kind::LowLevelBlocking: return blocking.id;
            case Kind::OrographicGWD: return gwd.id;
        }
        return {};
    }

    TerrainPluginSummary apply(std::vector<double>& u, std::vector<double>& v,
                               const std::vector<double>& height_m,
                               const std::vector<double>& slope,
                               const std::vector<double>& dh_dx,
                               const std::vector<double>& dh_dy,
                               const std::vector<double>& lat_deg,
                               const std::vector<int>& landform_class = {}) const {
        switch (kind) {
            case Kind::MountainBarrier: return mountain.apply(u,v,height_m,slope,dh_dx,dh_dy,lat_deg,landform_class);
            case Kind::HillSlopeDrag: return hill.apply(u,v,height_m,slope,dh_dx,dh_dy,lat_deg,landform_class);
            case Kind::DepressionBasinChannel: return depression.apply(u,v,height_m,slope,dh_dx,dh_dy,lat_deg,landform_class);
            case Kind::LowLevelBlocking: return blocking.apply(u,v,height_m,slope,dh_dx,dh_dy,lat_deg,landform_class);
            case Kind::OrographicGWD: return gwd.apply(u,v,height_m,slope,dh_dx,dh_dy,lat_deg,landform_class);
        }
        return {};
    }

    std::vector<int> acceptedClasses() const {
        switch (kind) {
            case Kind::MountainBarrier: return {mountain.landform_classes, mountain.landform_classes + mountain.n_classes};
            case Kind::HillSlopeDrag: return {hill.landform_classes, hill.landform_classes + hill.n_classes};
            case Kind::DepressionBasinChannel: return {depression.landform_classes, depression.landform_classes + depression.n_classes};
            case Kind::LowLevelBlocking: return {blocking.landform_classes, blocking.landform_classes + blocking.n_classes};
            case Kind::OrographicGWD: return {gwd.landform_classes, gwd.landform_classes + gwd.n_classes};
        }
        return {};
    }
};

inline std::vector<TerrainPlugin> defaultTerrainFlowPlugins(const TerrainFlowConfig& config = TerrainFlowConfig()) {
    config.validate();
    if (!config.enabled) return {};
    std::vector<TerrainPlugin> out;
    out.push_back(TerrainPlugin::makeMountain(config));
    out.push_back(TerrainPlugin::makeHill(config));
    out.push_back(TerrainPlugin::makeDepression(config));
    out.push_back(TerrainPlugin::makeBlocking(config));
    out.push_back(TerrainPlugin::makeGwd(config));
    return out;
}

inline TerrainFlowSummary applyPluginLoop(std::vector<double>& uu,
                                          std::vector<double>& vv,
                                          const std::vector<double>& h,
                                          const std::vector<double>& slope,
                                          const std::vector<double>& dh_dx,
                                          const std::vector<double>& dh_dy,
                                          const std::vector<double>& lat,
                                          const std::vector<TerrainPlugin>& plugins,
                                          const std::vector<int>& class_codes) {
    TerrainFlowSummary summary;
    summary.applied = !plugins.empty();
    summary.pluginCount = static_cast<int>(plugins.size());
    summary.landformClassApplied = !class_codes.empty();
    summary.plugins.clear();
    summary.plugins.reserve(plugins.size());
    for (const auto& plugin : plugins) {
        TerrainPluginSummary info = plugin.apply(uu, vv, h, slope, dh_dx, dh_dy, lat, class_codes);
        if (!class_codes.empty()) {
            const auto accepted = plugin.acceptedClasses();
            std::size_t count = 0;
            for (int code : class_codes) {
                bool ok = false;
                for (int a : accepted) { if (a == code) { ok = true; break; } }
                if (ok) ++count;
            }
            info.classFraction = class_codes.empty() ? 0.0 : (static_cast<double>(count) / static_cast<double>(class_codes.size()));
        }
        summary.plugins.push_back(std::move(info));
    }
    summary.maxHeightM = maxOf(h);
    summary.minHeightM = minOf(h);
    summary.maxSlope = maxOf(slope);
    return summary;
}

// 1D cells (mesh, W-LF4). All inputs are (N) arrays.
inline std::pair<TerrainFlowSummary, bool> applyTerrainFlowCells(
        std::vector<double>& u,
        std::vector<double>& v,
        const std::vector<double>& height_m,
        const std::vector<double>& slope,
        const std::vector<double>& dh_dx,
        const std::vector<double>& dh_dy,
        const std::vector<double>& lat_deg,
        const std::vector<TerrainPlugin>& plugins,
        const std::vector<int>& landform_class = {},
        bool class_binding = true) {
    const std::size_t n = u.size();
    if (v.size() != n) throw std::invalid_argument("u/v shape mismatch");
    if (height_m.size() != n || slope.size() != n || dh_dx.size() != n || dh_dy.size() != n || lat_deg.size() != n) {
        throw std::invalid_argument("terrain flow cell field shape mismatch");
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(u[i]) || !std::isfinite(v[i])) throw std::invalid_argument("u/v: NaN/inf");
        if (!std::isfinite(height_m[i]) || !std::isfinite(slope[i]) || !std::isfinite(dh_dx[i]) || !std::isfinite(dh_dy[i]) || !std::isfinite(lat_deg[i])) {
            throw std::invalid_argument("terrain flow field: NaN/inf");
        }
    }
    std::vector<int> class_codes;
    if (!landform_class.empty() && class_binding) {
        class_codes = normalizeLandformClass(landform_class, n, true);
    }
    TerrainFlowSummary summary = applyPluginLoop(u, v, height_m, slope, dh_dx, dh_dy, lat_deg, plugins, class_codes);
    return {summary, true};
}

// Grid (ny,nx) flat row-major. lat_deg is (ny) or (ny*nx).
inline std::pair<TerrainFlowSummary, bool> applyTerrainFlowPlugins(
        std::vector<double>& u,
        std::vector<double>& v,
        const std::vector<double>& height_m,
        const std::vector<double>& lat_deg,
        double radius,
        int ny,
        int nx,
        const std::vector<TerrainPlugin>& plugins,
        const std::vector<int>& landform_class = {},
        bool class_binding = true) {
    const std::size_t n = static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx);
    if (u.size() != n || v.size() != n) throw std::invalid_argument("u/v shape mismatch");
    std::vector<double> h = height_m;
    if (h.size() == 1) h.assign(n, h[0]);
    if (h.size() != n) throw std::invalid_argument("height_m shape != wind shape");
    std::vector<int> class_codes;
    if (!landform_class.empty() && class_binding) {
        class_codes = normalizeLandformClass(landform_class, n, true);
    }
    const double dx_m = 2.0 * kPi * radius / static_cast<double>(std::max(1, nx));
    const double dy_m = kPi * radius / static_cast<double>(std::max(1, ny));
    std::vector<double> dh_dx(n, 0.0);
    std::vector<double> dh_dy(n, 0.0);
    std::vector<double> slope(n, 0.0);
    auto idx = [nx](int j, int i) -> std::size_t { return static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i); };
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const int ip = (i + 1) % nx;
            const int im = (i - 1 + nx) % nx;
            const int jp = (j + 1) % ny;
            const int jm = (j - 1 + ny) % ny;
            const double ddx = (h[idx(j, ip)] - h[idx(j, im)]) / (2.0 * dx_m);
            const double ddy = -((h[idx(jp, i)] - h[idx(jm, i)]) / (2.0 * dy_m)); // northward
            dh_dx[idx(j, i)] = ddx;
            dh_dy[idx(j, i)] = ddy;
            slope[idx(j, i)] = std::hypot(ddx, ddy);
        }
    }
    std::vector<double> lat(n, 0.0);
    if (lat_deg.size() == static_cast<std::size_t>(ny)) {
        for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) lat[idx(j,i)] = lat_deg[static_cast<std::size_t>(j)];
    } else if (lat_deg.size() == n) {
        lat = lat_deg;
    } else {
        throw std::invalid_argument("lat_deg shape mismatch");
    }
    TerrainFlowSummary summary = applyPluginLoop(u, v, h, slope, dh_dx, dh_dy, lat, plugins, class_codes);
    return {summary, true};
}

struct ApplyTerrainFlowResult {
    std::vector<double> u;
    std::vector<double> v;
    TerrainFlowSummary summary;
};

// Convenience wrapper mirroring Python apply_terrain_flow.
inline ApplyTerrainFlowResult applyTerrainFlow(const std::vector<double>& u,
                                               const std::vector<double>& v,
                                               const std::vector<double>* height_m,
                                               const std::vector<double>& lat_deg,
                                               double radius,
                                               int ny,
                                               int nx,
                                               const TerrainFlowConfig& config = TerrainFlowConfig(),
                                               const std::vector<int>& landform_class = {}) {
    ApplyTerrainFlowResult out;
    out.u = u;
    out.v = v;
    out.summary.applied = false;
    if (height_m == nullptr) return out;
    config.validate();
    auto plugins = defaultTerrainFlowPlugins(config);
    auto [summary, _ok] = applyTerrainFlowPlugins(out.u, out.v, *height_m, lat_deg, radius, ny, nx, plugins, landform_class, config.class_binding);
    out.summary = std::move(summary);
    return out;
}

} // namespace riftfall::sgm::climate::terrain
