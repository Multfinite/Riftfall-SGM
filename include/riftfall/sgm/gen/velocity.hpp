#pragma once

// Velocity field for planet rotation (port of planetgen/velocity.py).
// [G] std-only C++ port of [Щ] (Python reference). Schema planet.velocity/1.
// spin: JsonValue object {axisTiltDeg, axisAzimuthDeg, periodSeconds, retrograde}.
// Missing/zero periodSeconds => 86400. Missing/zero tilt/azimuth => 0. Missing retrograde => false.

#include "riftfall/sgm/gen/geojson.hpp"
#include "riftfall/sgm/gen/palette.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <numbers>
#include <stdexcept>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

inline constexpr const char* kVelocitySchema = "planet.velocity/1";
inline constexpr double kVelocityLonMin = -180.0;
inline constexpr double kVelocityLonStep = 5.0;
inline constexpr int kVelocityLonCount = 72;
inline constexpr double kVelocityLatMin = -90.0;
inline constexpr double kVelocityLatStep = 5.0;
inline constexpr int kVelocityLatCount = 37;
inline constexpr const char* kVelocityArrowsFile = "velocity-arrows.geojson";
inline constexpr const char* kVelocityFieldFile = "velocity-field.json";
inline constexpr double kVelocityArrowLonStep = 10.0;
inline constexpr double kVelocityArrowLatStep = 10.0;
inline constexpr double kVelocityArrowMaxLenDeg = 4.0;
inline constexpr double kVelocityArrowLatLimit = 85.0;

inline const std::vector<double>& velocity_polar_lats() {
  static const std::vector<double> k = {
      -89.5, -89.0, -88.5, -88.0, -87.5, -87.0, -86.5, -86.0, -85.5,
      85.5, 86.0, 86.5, 87.0, 87.5, 88.0, 88.5, 89.0, 89.5};
  return k;
}
inline const std::vector<double>& velocityPolarLats() { return velocity_polar_lats(); }

// ---- Spin helpers ----
struct SpinData {
  double axis_tilt_deg = 0.0;
  double axis_azimuth_deg = 0.0;
  double period_seconds = 86400.0;
  bool retrograde = false;
};

inline double _spin_num(const worldsim::JsonValue& spin, const char* key, double fallback) {
  if (!spin.is_object()) return fallback;
  const worldsim::JsonValue* v = spin.find(key);
  if (v == nullptr) return fallback;
  if (v->is_null()) return fallback;
  if (v->is_number()) {
    const double d = v->as_number();
    if (d == 0.0) return fallback; // Python `or fallback` semantics
    return d;
  }
  if (v->is_bool()) {
    return v->as_bool() ? 1.0 : fallback;
  }
  return fallback;
}

inline bool _spin_bool(const worldsim::JsonValue& spin, const char* key, bool fallback) {
  if (!spin.is_object()) return fallback;
  const worldsim::JsonValue* v = spin.find(key);
  if (v == nullptr) return fallback;
  if (v->is_null()) return fallback;
  if (v->is_bool()) return v->as_bool();
  if (v->is_number()) return v->as_number() != 0.0;
  return fallback;
}

inline SpinData spin_data_from_json(const worldsim::JsonValue& spin) {
  SpinData out;
  // axisTiltDeg/axisAzimuthDeg: missing/0 => 0.0 (fallback 0.0)
  out.axis_tilt_deg = _spin_num(spin, "axisTiltDeg", 0.0);
  out.axis_azimuth_deg = _spin_num(spin, "axisAzimuthDeg", 0.0);
  out.period_seconds = _spin_num(spin, "periodSeconds", 86400.0);
  out.retrograde = _spin_bool(spin, "retrograde", false);
  // normalize: if period came as falsy 0 we got fallback 86400; if negative keep (velocity_at will throw)
  return out;
}
inline SpinData spinDataFromJson(const worldsim::JsonValue& spin) { return spin_data_from_json(spin); }

// ---- Math primitives ----
struct Vec3 { double x = 0.0; double y = 0.0; double z = 0.0; };

inline Vec3 _cross(const Vec3& a, const Vec3& b) {
  return Vec3{a.y * b.z - a.z * b.y,
              a.z * b.x - a.x * b.z,
              a.x * b.y - a.y * b.x};
}
inline double _dot(const Vec3& a, const Vec3& b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 _norm(const Vec3& v) {
  const double len = std::sqrt(_dot(v, v));
  const double d = (len != 0.0) ? len : 1.0;
  return Vec3{v.x / d, v.y / d, v.z / d};
}

inline Vec3 spin_axis(const worldsim::JsonValue& spin) {
  const SpinData s = spin_data_from_json(spin);
  const double tilt = s.axis_tilt_deg * std::numbers::pi / 180.0;
  const double az = s.axis_azimuth_deg * std::numbers::pi / 180.0;
  return Vec3{std::sin(tilt) * std::cos(az),
              std::sin(tilt) * std::sin(az),
              std::cos(tilt)};
}
inline Vec3 spin_axis(const SpinData& s) {
  const double tilt = s.axis_tilt_deg * std::numbers::pi / 180.0;
  const double az = s.axis_azimuth_deg * std::numbers::pi / 180.0;
  return Vec3{std::sin(tilt) * std::cos(az),
              std::sin(tilt) * std::sin(az),
              std::cos(tilt)};
}
inline Vec3 spinAxis(const worldsim::JsonValue& spin) { return spin_axis(spin); }
inline Vec3 spinAxis(const SpinData& s) { return spin_axis(s); }

inline Vec3 unit_vector(double lon_deg, double lat_deg) {
  const double lon = lon_deg * std::numbers::pi / 180.0;
  const double lat = lat_deg * std::numbers::pi / 180.0;
  return Vec3{std::cos(lat) * std::cos(lon),
              std::cos(lat) * std::sin(lon),
              std::sin(lat)};
}
inline Vec3 unitVector(double lon_deg, double lat_deg) { return unit_vector(lon_deg, lat_deg); }

inline std::pair<Vec3, Vec3> east_north(double lon_deg, double lat_deg) {
  const double lon = lon_deg * std::numbers::pi / 180.0;
  const double lat = lat_deg * std::numbers::pi / 180.0;
  const Vec3 east{-std::sin(lon), std::cos(lon), 0.0};
  const Vec3 north{-std::sin(lat) * std::cos(lon),
                   -std::sin(lat) * std::sin(lon),
                   std::cos(lat)};
  return {east, north};
}
inline std::pair<Vec3, Vec3> eastNorth(double lon_deg, double lat_deg) { return east_north(lon_deg, lat_deg); }

// ---- Velocity ----
struct Velocity {
  double u = 0.0;      // east, m/s
  double v = 0.0;      // north, m/s
  double speed = 0.0;  // m/s
};

inline Velocity velocity_at(double lon_deg, double lat_deg, const worldsim::JsonValue& spin, double radius_km) {
  const SpinData s = spin_data_from_json(spin);
  const double period = s.period_seconds;
  if (period <= 0.0) {
    throw std::invalid_argument("periodSeconds must be > 0, got " + std::to_string(period));
  }
  const double sign = s.retrograde ? -1.0 : 1.0;
  const double omega = sign * 2.0 * std::numbers::pi / period;
  const Vec3 axis = spin_axis(s);
  const double radius_m = radius_km * 1000.0;
  const Vec3 point = unit_vector(lon_deg, lat_deg);
  const Vec3 radius_vec{radius_m * point.x, radius_m * point.y, radius_m * point.z};
  const Vec3 omega_vec{omega * axis.x, omega * axis.y, omega * axis.z};
  const Vec3 vel = _cross(omega_vec, radius_vec);
  const auto en = east_north(lon_deg, lat_deg);
  const double u = _dot(vel, en.first);
  const double v = _dot(vel, en.second);
  return Velocity{u, v, std::hypot(u, v)};
}
inline Velocity velocity_at(double lon_deg, double lat_deg, const SpinData& spin, double radius_km) {
  // delegate via same logic
  worldsim::JsonObject o;
  o.push_back({"axisTiltDeg", worldsim::JsonValue(spin.axis_tilt_deg)});
  o.push_back({"axisAzimuthDeg", worldsim::JsonValue(spin.axis_azimuth_deg)});
  o.push_back({"periodSeconds", worldsim::JsonValue(spin.period_seconds)});
  o.push_back({"retrograde", worldsim::JsonValue(spin.retrograde)});
  // but this would re-apply "or fallback" for zeros; handle directly:
  const double period = spin.period_seconds;
  if (period <= 0.0) {
    throw std::invalid_argument("periodSeconds must be > 0, got " + std::to_string(period));
  }
  const double sign = spin.retrograde ? -1.0 : 1.0;
  const double omega = sign * 2.0 * std::numbers::pi / period;
  const Vec3 axis = spin_axis(spin);
  const double radius_m = radius_km * 1000.0;
  const Vec3 point = unit_vector(lon_deg, lat_deg);
  const Vec3 radius_vec{radius_m * point.x, radius_m * point.y, radius_m * point.z};
  const Vec3 omega_vec{omega * axis.x, omega * axis.y, omega * axis.z};
  const Vec3 vel = _cross(omega_vec, radius_vec);
  const auto en = east_north(lon_deg, lat_deg);
  const double u = _dot(vel, en.first);
  const double v = _dot(vel, en.second);
  return Velocity{u, v, std::hypot(u, v)};
}
inline Velocity velocityAt(double lon_deg, double lat_deg, const worldsim::JsonValue& spin, double radius_km) {
  return velocity_at(lon_deg, lat_deg, spin, radius_km);
}
inline Velocity velocityAt(double lon_deg, double lat_deg, const SpinData& spin, double radius_km) {
  return velocity_at(lon_deg, lat_deg, spin, radius_km);
}

// ---- Rounding (Python round-half-to-even) ----
inline double py_round(double x, int decimals) {
  const double factor = std::pow(10.0, static_cast<double>(decimals));
  if (factor == 0.0) return std::round(x);
  const double scaled = x * factor;
  double intpart = 0.0;
  const double frac = std::modf(scaled, &intpart);
  const double afrac = std::abs(frac);
  double rounded = 0.0;
  if (std::abs(afrac - 0.5) <= 1e-9) {
    const long long ip = static_cast<long long>(intpart);
    if ((ip % 2LL) == 0LL) {
      rounded = intpart;
    } else {
      rounded = intpart + ((scaled >= 0.0) ? 1.0 : -1.0);
    }
  } else {
    rounded = std::round(scaled);
  }
  return rounded / factor;
}
inline double pyRound(double x, int decimals) { return py_round(x, decimals); }

struct VelocityPoint {
  double lon = 0.0;
  double lat = 0.0;
  double u = 0.0;
  double v = 0.0;
  double speed = 0.0;
};

inline std::vector<VelocityPoint> velocity_grid(const worldsim::JsonValue& spin, double radius_km) {
  std::vector<VelocityPoint> points;
  points.reserve(static_cast<std::size_t>(kVelocityLatCount) * static_cast<std::size_t>(kVelocityLonCount));
  for (int iy = 0; iy < kVelocityLatCount; ++iy) {
    const double lat = kVelocityLatMin + static_cast<double>(iy) * kVelocityLatStep;
    for (int ix = 0; ix < kVelocityLonCount; ++ix) {
      const double lon = kVelocityLonMin + static_cast<double>(ix) * kVelocityLonStep;
      const Velocity vel = velocity_at(lon, lat, spin, radius_km);
      VelocityPoint p;
      p.lon = py_round(lon, 2);
      p.lat = py_round(lat, 2);
      p.u = py_round(vel.u, 3);
      p.v = py_round(vel.v, 3);
      p.speed = py_round(vel.speed, 3);
      points.push_back(p);
    }
  }
  return points;
}
inline std::vector<VelocityPoint> velocity_grid(const SpinData& spin, double radius_km) {
  std::vector<VelocityPoint> points;
  points.reserve(static_cast<std::size_t>(kVelocityLatCount) * static_cast<std::size_t>(kVelocityLonCount));
  for (int iy = 0; iy < kVelocityLatCount; ++iy) {
    const double lat = kVelocityLatMin + static_cast<double>(iy) * kVelocityLatStep;
    for (int ix = 0; ix < kVelocityLonCount; ++ix) {
      const double lon = kVelocityLonMin + static_cast<double>(ix) * kVelocityLonStep;
      const Velocity vel = velocity_at(lon, lat, spin, radius_km);
      VelocityPoint p;
      p.lon = py_round(lon, 2);
      p.lat = py_round(lat, 2);
      p.u = py_round(vel.u, 3);
      p.v = py_round(vel.v, 3);
      p.speed = py_round(vel.speed, 3);
      points.push_back(p);
    }
  }
  return points;
}
inline std::vector<VelocityPoint> velocityGrid(const worldsim::JsonValue& spin, double radius_km) { return velocity_grid(spin, radius_km); }
inline std::vector<VelocityPoint> velocityGrid(const SpinData& spin, double radius_km) { return velocity_grid(spin, radius_km); }

// ---- Compact JSON dump (Python json.dumps(..., ensure_ascii=False, separators=(",",":"))) ----
inline bool _vel_is_int_key(const std::string& key) {
  return key == "lonCount" || key == "latCount" || key == "points" ||
         key == "features" || key == "pairs" || key == "bytes" ||
         key == "level" || key == "areaCells" || key == "plateId";
}

inline std::string _vel_json_number(double d) {
  if (!std::isfinite(d)) return "null";
  if (d == 0.0) {
    if (std::signbit(d)) return "-0.0";
    return "0.0";
  }
  const double intpart = std::floor(std::fabs(d));
  if (std::fabs(d) == intpart && std::fabs(d) < 1e15) {
    std::ostringstream oss;
    if (d < 0) oss << "-";
    oss << static_cast<unsigned long long>(intpart) << ".0";
    return oss.str();
  }
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.15g", d);
  std::string s(buf);
  if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) {
    s += ".0";
  }
  return s;
}

inline std::string _vel_json_int(double d) {
  if (!std::isfinite(d)) return "null";
  if (d == 0.0) return "0";
  const long long iv = static_cast<long long>(std::llround(d));
  return std::to_string(iv);
}

inline void _dump_compact(const worldsim::JsonValue& v, std::string& out, bool force_int) {
  if (v.is_null()) { out += "null"; return; }
  if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
  if (v.is_number()) { out += force_int ? _vel_json_int(v.as_number()) : _vel_json_number(v.as_number()); return; }
  if (v.is_string()) { out += worldsim::detail::escapeString(v.as_string()); return; }
  if (v.is_array()) {
    const auto& a = v.as_array();
    out += '[';
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (i != 0) out += ',';
      _dump_compact(a[i], out, false);
    }
    out += ']';
    return;
  }
  if (v.is_object()) {
    const auto& o = v.as_object();
    out += '{';
    for (std::size_t i = 0; i < o.size(); ++i) {
      if (i != 0) out += ',';
      out += worldsim::detail::escapeString(o[i].first);
      out += ':';
      _dump_compact(o[i].second, out, _vel_is_int_key(o[i].first));
    }
    out += '}';
    return;
  }
  out += "null";
}

inline std::string dump_compact(const worldsim::JsonValue& v) {
  std::string out;
  _dump_compact(v, out, false);
  return out;
}
inline std::string dumpCompact(const worldsim::JsonValue& v) { return dump_compact(v); }

// ---- Field write ----
struct VelocityFieldBlock {
  worldsim::JsonValue json; // the full data
  std::string file;
  std::size_t points = 0;
  double step_deg = kVelocityLonStep;
  worldsim::JsonValue units;
  worldsim::JsonValue source;
  double max_speed_ms = 0.0;
  std::size_t bytes = 0;
};

inline worldsim::JsonValue _velocity_units_json() {
  worldsim::JsonObject u;
  u.push_back({"lon", worldsim::JsonValue("deg")});
  u.push_back({"lat", worldsim::JsonValue("deg")});
  u.push_back({"u", worldsim::JsonValue("m/s")});
  u.push_back({"v", worldsim::JsonValue("m/s")});
  u.push_back({"speed", worldsim::JsonValue("m/s")});
  return worldsim::JsonValue(std::move(u));
}


inline VelocityFieldBlock write_velocity_field(const std::string& path,
                                               const worldsim::JsonValue& spin,
                                               double radius_km) {
  const std::vector<VelocityPoint> pts = velocity_grid(spin, radius_km);
  worldsim::JsonArray points_arr;
  points_arr.reserve(pts.size());
  double top = 0.0;
  for (const auto& p : pts) {
    worldsim::JsonObject o;
    o.push_back({"lon", worldsim::JsonValue(p.lon)});
    o.push_back({"lat", worldsim::JsonValue(p.lat)});
    o.push_back({"u", worldsim::JsonValue(p.u)});
    o.push_back({"v", worldsim::JsonValue(p.v)});
    o.push_back({"speed", worldsim::JsonValue(p.speed)});
    points_arr.push_back(worldsim::JsonValue(std::move(o)));
    if (p.speed > top) top = p.speed;
  }

  worldsim::JsonObject grid;
  grid.push_back({"lonMin", worldsim::JsonValue(kVelocityLonMin)});
  grid.push_back({"lonStep", worldsim::JsonValue(kVelocityLonStep)});
  grid.push_back({"lonCount", worldsim::JsonValue(kVelocityLonCount)});
  grid.push_back({"latMin", worldsim::JsonValue(kVelocityLatMin)});
  grid.push_back({"latStep", worldsim::JsonValue(kVelocityLatStep)});
  grid.push_back({"latCount", worldsim::JsonValue(kVelocityLatCount)});

  const worldsim::JsonValue units = _velocity_units_json();
  // Build source matching Python exactly
  const SpinData s = spin_data_from_json(spin);
  worldsim::JsonObject source;
  source.push_back({"spin", worldsim::JsonValue("maps/spin.json")});
  source.push_back({"planetRadiusKm", worldsim::JsonValue(static_cast<double>(radius_km))});
  source.push_back({"periodSeconds", worldsim::JsonValue(s.period_seconds)});
  source.push_back({"retrograde", worldsim::JsonValue(s.retrograde)});
  source.push_back({"formula", worldsim::JsonValue(
      "v = omega x r, omega = 2*pi/period вдоль оси спина (знак по retrograde); (u, v) — проекция на местные east/north")});

  worldsim::JsonObject data;
  data.push_back({"schema", worldsim::JsonValue(std::string(kVelocitySchema))});
  data.push_back({"grid", worldsim::JsonValue(std::move(grid))});
  data.push_back({"units", units});
  data.push_back({"source", worldsim::JsonValue(source)});
  data.push_back({"points", worldsim::JsonValue(std::move(points_arr))});

  const worldsim::JsonValue data_v(std::move(data));
  const std::string text = dump_compact(data_v) + "\n";

  std::filesystem::path p(path);
  if (p.has_parent_path()) {
    std::filesystem::create_directories(p.parent_path());
  }
  std::ofstream out(path, std::ios::binary);
  if (!out) {
    throw std::runtime_error("velocity: cannot open for write: " + path);
  }
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!out) {
    throw std::runtime_error("velocity: write failed: " + path);
  }
  out.close();

  VelocityFieldBlock block;
  block.json = data_v;
  block.file = std::string("maps/") + p.filename().string();
  block.points = pts.size();
  block.step_deg = kVelocityLonStep;
  block.units = units;
  // source copy for block
  {
    worldsim::JsonObject src2;
    src2.push_back({"spin", worldsim::JsonValue("maps/spin.json")});
    src2.push_back({"planetRadiusKm", worldsim::JsonValue(static_cast<double>(radius_km))});
    src2.push_back({"periodSeconds", worldsim::JsonValue(s.period_seconds)});
    src2.push_back({"retrograde", worldsim::JsonValue(s.retrograde)});
    src2.push_back({"formula", worldsim::JsonValue(
        "v = omega x r, omega = 2*pi/period вдоль оси спина (знак по retrograde); (u, v) — проекция на местные east/north")});
    block.source = worldsim::JsonValue(std::move(src2));
  }
  block.max_speed_ms = py_round(top, 3);
  block.bytes = text.size();
  return block;
}
inline VelocityFieldBlock writeVelocityField(const std::string& path,
                                             const worldsim::JsonValue& spin,
                                             double radius_km) {
  return write_velocity_field(path, spin, radius_km);
}

// ---- Arrows ----
inline std::string _speed_color(double speed, double vmax, bool /*retrograde*/,
                                const std::map<std::string, std::string>* palette = nullptr) {
  return field_color("velocity", speed, vmax, palette);
}
inline std::string speedColor(double speed, double vmax, bool retrograde,
                              const std::map<std::string, std::string>* palette = nullptr) {
  return _speed_color(speed, vmax, retrograde, palette);
}

inline double _wrap_lon_deg(double deg) {
  double x = std::fmod(deg + 540.0, 360.0);
  if (x < 0.0) x += 360.0;
  return x - 180.0;
}

inline std::pair<double, double> _destination(double lon_deg, double lat_deg,
                                              double bearing_deg, double dist_deg) {
  const double lat = lat_deg * std::numbers::pi / 180.0;
  const double bearing = bearing_deg * std::numbers::pi / 180.0;
  const double dist = dist_deg * std::numbers::pi / 180.0;
  const double sin_lat2 = std::sin(lat) * std::cos(dist) +
                          std::cos(lat) * std::sin(dist) * std::cos(bearing);
  const double clamped = std::max(-1.0, std::min(1.0, sin_lat2));
  const double lat2_rad = std::asin(clamped);
  const double lon2 = (lon_deg * std::numbers::pi / 180.0) + std::atan2(
      std::sin(bearing) * std::sin(dist) * std::cos(lat),
      std::cos(dist) - std::sin(lat) * std::sin(lat2_rad));
  const double lon2_deg = _wrap_lon_deg(lon2 * 180.0 / std::numbers::pi);
  return {py_round(lon2_deg, 4), py_round(lat2_rad * 180.0 / std::numbers::pi, 4)};
}
inline std::pair<double, double> destination(double lon_deg, double lat_deg,
                                             double bearing_deg, double dist_deg) {
  return _destination(lon_deg, lat_deg, bearing_deg, dist_deg);
}

inline worldsim::JsonValue _arrow_feature(const std::string& kind,
                                          double lon, double lat,
                                          double lon2, double lat2,
                                          double speed, double vmax,
                                          double bearing,
                                          int sign,
                                          const std::map<std::string, std::string>* palette,
                                          bool polar) {
  const std::string color = _speed_color(speed, vmax, sign < 0, palette);
  worldsim::JsonObject props;
  props.push_back({"kind", worldsim::JsonValue(kind)});
  props.push_back({"color", worldsim::JsonValue(color)});
  props.push_back({"field", worldsim::JsonValue("velocity")});
  props.push_back({"speed", worldsim::JsonValue(py_round(speed, 3))});
  props.push_back({"level", worldsim::JsonValue(py_round(speed, 3))});
  props.push_back({"bearing", worldsim::JsonValue(py_round(bearing, 2))});
  props.push_back({"sign", worldsim::JsonValue(sign)});
  props.push_back({"lon", worldsim::JsonValue(py_round(lon, 2))});
  props.push_back({"lat", worldsim::JsonValue(py_round(lat, 2))});
  if (polar) {
    props.push_back({"polar", worldsim::JsonValue(true)});
  }

  worldsim::JsonObject geom;
  if (kind == "vstem") {
    worldsim::JsonArray coords;
    worldsim::JsonArray p0;
    p0.push_back(worldsim::JsonValue(py_round(lon, 4)));
    p0.push_back(worldsim::JsonValue(py_round(lat, 4)));
    worldsim::JsonArray p1;
    p1.push_back(worldsim::JsonValue(lon2));
    p1.push_back(worldsim::JsonValue(lat2));
    coords.push_back(worldsim::JsonValue(std::move(p0)));
    coords.push_back(worldsim::JsonValue(std::move(p1)));
    geom.push_back({"type", worldsim::JsonValue("LineString")});
    geom.push_back({"coordinates", worldsim::JsonValue(std::move(coords))});
  } else {
    worldsim::JsonArray coords;
    coords.push_back(worldsim::JsonValue(lon2));
    coords.push_back(worldsim::JsonValue(lat2));
    geom.push_back({"type", worldsim::JsonValue("Point")});
    geom.push_back({"coordinates", worldsim::JsonValue(std::move(coords))});
  }

  worldsim::JsonObject feat;
  feat.push_back({"type", worldsim::JsonValue("Feature")});
  feat.push_back({"properties", worldsim::JsonValue(std::move(props))});
  feat.push_back({"geometry", worldsim::JsonValue(std::move(geom))});
  return worldsim::JsonValue(std::move(feat));
}

inline worldsim::JsonValue velocity_arrows_collection(const worldsim::JsonValue& spin,
                                                      double radius_km,
                                                      const std::map<std::string, std::string>* palette = nullptr) {
  const SpinData s = spin_data_from_json(spin);
  const double period = s.period_seconds;
  const double omega = 2.0 * std::numbers::pi / period;
  const double vmax = omega * radius_km * 1000.0;
  const bool retrograde = s.retrograde;

  // rows: sorted({-85,0,85} | {-80..80 step 10})
  std::vector<double> rows;
  rows.push_back(-kVelocityArrowLatLimit);
  rows.push_back(0.0);
  rows.push_back(kVelocityArrowLatLimit);
  for (int v = -80; v <= 80; v += 10) {
    rows.push_back(static_cast<double>(v));
  }
  std::sort(rows.begin(), rows.end());
  rows.erase(std::unique(rows.begin(), rows.end(), [](double a, double b) { return std::fabs(a - b) < 1e-9; }), rows.end());

  std::vector<double> lons;
  for (double lon = kVelocityLonMin; lon < 180.0 - 1e-9; lon += kVelocityArrowLonStep) {
    lons.push_back(py_round(lon, 2));
  }

  worldsim::JsonArray features;
  const int sign = retrograde ? -1 : 1;

  auto emit = [&](double lat, bool polar) {
    for (double lon : lons) {
      const Velocity vel = velocity_at(lon, lat, spin, radius_km);
      if (vel.speed > 0.0) {
        double bearing = std::fmod((std::atan2(vel.u, vel.v) * 180.0 / std::numbers::pi) + 360.0, 360.0);
        if (bearing < 0.0) bearing += 360.0;
        const double length = (vmax > 0.0) ? (kVelocityArrowMaxLenDeg * vel.speed / vmax) : 0.0;
        const auto dest = _destination(lon, lat, bearing, length);
        const double lon2 = dest.first;
        const double lat2 = dest.second;
        features.push_back(_arrow_feature("vstem", lon, lat, lon2, lat2, vel.speed, vmax, bearing, sign, palette, polar));
        features.push_back(_arrow_feature("vhead", lon, lat, lon2, lat2, vel.speed, vmax, bearing, sign, palette, polar));
      }
    }
  };

  for (double lat : rows) {
    emit(lat, false);
  }
  for (double lat : velocity_polar_lats()) {
    emit(lat, true);
  }

  worldsim::JsonObject out;
  out.push_back({"type", worldsim::JsonValue("FeatureCollection")});
  out.push_back({"features", worldsim::JsonValue(std::move(features))});
  return worldsim::JsonValue(std::move(out));
}
inline worldsim::JsonValue velocityArrowsCollection(const worldsim::JsonValue& spin,
                                                    double radius_km,
                                                    const std::map<std::string, std::string>* palette = nullptr) {
  return velocity_arrows_collection(spin, radius_km, palette);
}

struct VelocityArrowsBlock {
  std::size_t features = 0;
  std::size_t bytes = 0;
};

inline VelocityArrowsBlock write_velocity_arrows(const std::string& path,
                                                  const worldsim::JsonValue& spin,
                                                  double radius_km,
                                                  const std::map<std::string, std::string>* palette = nullptr) {
  const worldsim::JsonValue collection = velocity_arrows_collection(spin, radius_km, palette);
  const std::size_t size = write_collection(path, collection);
  VelocityArrowsBlock out;
  out.features = collection.get("features", worldsim::JsonValue(worldsim::JsonArray{})).as_array().size();
  out.bytes = size;
  return out;
}
inline VelocityArrowsBlock writeVelocityArrows(const std::string& path,
                                               const worldsim::JsonValue& spin,
                                               double radius_km,
                                               const std::map<std::string, std::string>* palette = nullptr) {
  return write_velocity_arrows(path, spin, radius_km, palette);
}

inline worldsim::JsonValue write_velocity_artifacts(const std::string& maps_dir,
                                                    const worldsim::JsonValue& spin,
                                                    double radius_km,
                                                    const std::map<std::string, std::string>* palette = nullptr) {
  namespace fs = std::filesystem;
  const fs::path dir(maps_dir);
  fs::create_directories(dir);
  const VelocityFieldBlock field = write_velocity_field((dir / kVelocityFieldFile).string(), spin, radius_km);
  const VelocityArrowsBlock arrows = write_velocity_arrows((dir / kVelocityArrowsFile).string(), spin, radius_km, palette);

  worldsim::JsonObject arrows_obj;
  arrows_obj.push_back({"file", worldsim::JsonValue(std::string("maps/") + kVelocityArrowsFile)});
  arrows_obj.push_back({"features", worldsim::JsonValue(static_cast<long long>(arrows.features))});
  arrows_obj.push_back({"bytes", worldsim::JsonValue(static_cast<long long>(arrows.bytes))});
  arrows_obj.push_back({"pairs", worldsim::JsonValue(static_cast<long long>(arrows.features / 2))});

  worldsim::JsonObject block;
  block.push_back({"schema", worldsim::JsonValue(std::string(kVelocitySchema))});
  block.push_back({"file", worldsim::JsonValue(field.file)});
  block.push_back({"points", worldsim::JsonValue(static_cast<long long>(field.points))});
  block.push_back({"stepDeg", worldsim::JsonValue(field.step_deg)});
  block.push_back({"units", field.units});
  block.push_back({"source", field.source});
  block.push_back({"maxSpeedMS", worldsim::JsonValue(field.max_speed_ms)});
  block.push_back({"bytes", worldsim::JsonValue(static_cast<long long>(field.bytes))});
  block.push_back({"arrows", worldsim::JsonValue(std::move(arrows_obj))});
  return worldsim::JsonValue(std::move(block));
}
inline worldsim::JsonValue writeVelocityArtifacts(const std::string& maps_dir,
                                                  const worldsim::JsonValue& spin,
                                                  double radius_km,
                                                  const std::map<std::string, std::string>* palette = nullptr) {
  return write_velocity_artifacts(maps_dir, spin, radius_km, palette);
}

} // namespace riftfall::sgm::gen
