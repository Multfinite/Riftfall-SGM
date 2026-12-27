#pragma once

// [G] Порт planetgen/spin.py.
// Namespace: riftfall::sgm::gen. C++20.

#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace riftfall::sgm::gen {

constexpr const char* SPIN_SCHEMA = "planet.spin/1";

inline riftfall::sgm::worldsim::JsonValue spin_descriptor(const PlanetParams& params) {
    using namespace riftfall::sgm::worldsim;
    JsonValue o(JsonObject{});
    o.set("schema", JsonValue(SPIN_SCHEMA));
    o.set("periodSeconds", JsonValue(params.rotation_period_seconds));
    o.set("axisTiltDeg", JsonValue(params.rotation_axis_tilt_deg));
    o.set("axisAzimuthDeg", JsonValue(params.rotation_axis_azimuth_deg));
    o.set("retrograde", JsonValue(params.rotation_retrograde));
    o.set("tidalLock", JsonValue(params.rotation_tidal_lock));
    return o;
}

inline riftfall::sgm::worldsim::JsonValue write_spin_json(const std::filesystem::path& path, const PlanetParams& params) {
    auto data = spin_descriptor(params);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << riftfall::sgm::worldsim::dump(data, 2) << "\n";
    out.close();
    return data;
}

// overload taking string path
inline riftfall::sgm::worldsim::JsonValue write_spin_json(const std::string& path, const PlanetParams& params) {
    return write_spin_json(std::filesystem::path(path), params);
}

} // namespace
