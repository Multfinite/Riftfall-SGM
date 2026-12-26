#pragma once
// [G] Writes via std::filesystem; compact JSON separators (",",":") + newline;
// world.json indent=2. Returns ExportMeta struct.

#include "riftfall/sgm/worldsim/json_lite.hpp"
#include "riftfall/sgm/worldsim/map_import.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace riftfall::sgm::worldsim {

struct ExportMeta {
    std::string schema = "planet.map-plans/1";
    std::string worldId;
    int widthChunks = 0;
    int heightChunks = 0;
    int sourceDataVersion = 1;
    int projectionVersion = 1;
    int epoch = 0;
    int deltaWatermark = 0;
    int planCount = 0;
    std::string filePattern = "c<cx>_<cz>.json";
};

inline ExportMeta export_plans(const JsonValue& state, const std::string& out_dir,
                              const std::string& world_id = "earth-0",
                              int source_data_version = 1, int projection_version = 1,
                              int epoch = 0, int delta_watermark = 0) {
    namespace fs = std::filesystem;
    fs::path out(out_dir);
    fs::create_directories(out);

    auto imported = import_state_to_l1(state, world_id, "Imported Planet", source_data_version, 0);
    const JsonValue& l1 = imported.l1;

    const JsonValue* elev_g = get_data(state, "static", "elevation_m");
    int ny = 0, nx = 0;
    auto sh = cell_grid_shape(state, elev_g);
    ny = sh.first; nx = sh.second;
    if (ny == 0 || nx == 0) {
        if (elev_g && is_grid(elev_g)) {
            auto s = shape(elev_g);
            ny = static_cast<int>(s.first);
            nx = static_cast<int>(s.second);
        }
    }

    int written = 0;
    for (int cz = 0; cz < ny; ++cz) {
        for (int cx = 0; cx < nx; ++cx) {
            auto plan = build_chunk_plan(state, l1, world_id, cx, cz,
                                        source_data_version, projection_version,
                                        epoch, delta_watermark, nullptr, 1);
            if (!plan) continue;
            fs::path p = out / ("c" + std::to_string(cx) + "_" + std::to_string(cz) + ".json");
            std::ofstream f(p, std::ios::binary);
            f << dump(*plan, -1) << "\n";
            f.close();
            ++written;
        }
    }

    ExportMeta meta;
    meta.worldId = world_id;
    meta.widthChunks = nx;
    meta.heightChunks = ny;
    meta.sourceDataVersion = source_data_version;
    meta.projectionVersion = projection_version;
    meta.epoch = epoch;
    meta.deltaWatermark = delta_watermark;
    meta.planCount = written;

    JsonValue m = JsonValue(JsonObject{});
    m.set("schema", meta.schema);
    m.set("worldId", meta.worldId);
    m.set("widthChunks", meta.widthChunks);
    m.set("heightChunks", meta.heightChunks);
    m.set("sourceDataVersion", meta.sourceDataVersion);
    m.set("projectionVersion", meta.projectionVersion);
    m.set("epoch", meta.epoch);
    m.set("deltaWatermark", meta.deltaWatermark);
    m.set("planCount", meta.planCount);
    m.set("filePattern", meta.filePattern);

    fs::path wp = out / "world.json";
    std::ofstream wf(wp, std::ios::binary);
    wf << dump(m, 2) << "\n";
    wf.close();

    return meta;
}

} // namespace worldsim