#pragma once
// [G] C++ port of planetgen/landforms core: context, base utils, adapter/registry, classifier.
// External python/native plugin loading is not ported (no importlib/dlopen). Builtin forms supported.
// See landforms_schema.hpp for [G] notes.
#include "landforms_schema.hpp"
#include <iostream>
#include <sstream>

namespace riftfall::sgm::gen::landforms {

using ParamValue = std::variant<bool, int, double, std::string>;
using Params = std::map<std::string, ParamValue>;
using Grid = std::vector<std::vector<double>>;
using IntGrid = std::vector<std::vector<int>>;

inline double paramAsDouble(const Params& p, const std::string& k, double defv) {
  auto it = p.find(k);
  if (it == p.end()) return defv;
  if (std::holds_alternative<double>(it->second)) return std::get<double>(it->second);
  if (std::holds_alternative<int>(it->second)) return static_cast<double>(std::get<int>(it->second));
  if (std::holds_alternative<bool>(it->second)) return std::get<bool>(it->second) ? 1.0 : 0.0;
  return defv;
}
inline int paramAsInt(const Params& p, const std::string& k, int defv) {
  auto it = p.find(k);
  if (it == p.end()) return defv;
  if (std::holds_alternative<int>(it->second)) return std::get<int>(it->second);
  if (std::holds_alternative<double>(it->second)) return static_cast<int>(std::get<double>(it->second));
  if (std::holds_alternative<bool>(it->second)) return std::get<bool>(it->second) ? 1 : 0;
  return defv;
}
inline bool paramAsBool(const Params& p, const std::string& k, bool defv) {
  auto it = p.find(k);
  if (it == p.end()) return defv;
  if (std::holds_alternative<bool>(it->second)) return std::get<bool>(it->second);
  if (std::holds_alternative<int>(it->second)) return std::get<int>(it->second) != 0;
  if (std::holds_alternative<double>(it->second)) return std::get<double>(it->second) != 0.0;
  return defv;
}
inline std::string paramAsString(const ParamValue& v) {
  if (std::holds_alternative<std::string>(v)) return std::get<std::string>(v);
  if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "true" : "false";
  if (std::holds_alternative<int>(v)) return std::to_string(std::get<int>(v));
  if (std::holds_alternative<double>(v)) { std::ostringstream os; os << std::get<double>(v); return os.str(); }
  return "";
}

struct LandformContext {
  Grid* field = nullptr;
  int nx = 0;
  int ny = 0;
  double width = 360.0;
  double height = 180.0;
  Params params = {};
  std::map<std::string, double> relief = {};

  std::vector<double> latitudes() const {
    std::vector<double> out;
    out.reserve(static_cast<size_t>(ny + 1));
    for (int j = 0; j <= ny; ++j) out.push_back(90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny));
    return out;
  }
  std::vector<double> longitudes() const {
    std::vector<double> out;
    out.reserve(static_cast<size_t>(nx + 1));
    for (int i = 0; i <= nx; ++i) out.push_back(360.0 * static_cast<double>(i) / static_cast<double>(nx) - 180.0);
    return out;
  }
};

using PluginContext = LandformContext; // Backward-compatible alias

// ---- base utils (forms/base.py) ----
inline double cellValue(const LandformContext& ctx, int j, int i) {
  const auto& row = (*ctx.field)[static_cast<size_t>(j)];
  if (i < static_cast<int>(row.size())) return row[static_cast<size_t>(i)];
  return row.back();
}

inline std::pair<double,double> latLon(const LandformContext& ctx, int j, int i) {
  const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ctx.ny);
  const double lon = 360.0 * static_cast<double>(i) / static_cast<double>(ctx.nx) - 180.0;
  return {lat, lon};
}

inline double wrapDlon(double dlon) {
  if (dlon > 180.0) dlon -= 360.0;
  if (dlon < -180.0) dlon += 360.0;
  return dlon;
}

inline std::pair<double,double> localXyDeg(double latDeg, double lonDeg, double centerLatDeg, double centerLonDeg) {
  const double dlat = latDeg - centerLatDeg;
  double dlon = std::abs(lonDeg - centerLonDeg);
  dlon = std::min(dlon, 360.0 - dlon) * std::cos(centerLatDeg * 3.141592653589793 / 180.0);
  return {dlat, dlon};
}

inline std::pair<double,double> greatCircleDeg(double latDeg, double lonDeg, double centerLatDeg, double centerLonDeg) {
  const auto [dlat, dlon] = localXyDeg(latDeg, lonDeg, centerLatDeg, centerLonDeg);
  const double distance = std::hypot(dlat, dlon);
  const double azimuth = (distance > 1e-9) ? std::atan2(dlat, dlon) : 0.0;
  return {distance, azimuth};
}

inline void collapsePoles(LandformContext& ctx, const std::vector<int>& referenceOffsets = {2,3,4}) {
  const int ny = ctx.ny;
  const std::vector<std::pair<int,int>> poles = {{0, 1}, {ny, -1}};
  for (const auto& [poleRow, step] : poles) {
    if (poleRow < 0 || poleRow >= static_cast<int>(ctx.field->size())) continue;
    auto& row = (*ctx.field)[static_cast<size_t>(poleRow)];
    if (row.empty()) continue;
    std::vector<std::vector<double>*> refs;
    for (int off : referenceOffsets) {
      const int jj = poleRow + step * off;
      if (jj >= 0 && jj < static_cast<int>(ctx.field->size())) {
        auto& r = (*ctx.field)[static_cast<size_t>(jj)];
        if (!r.empty()) refs.push_back(&r);
      }
    }
    double total = 0.0;
    size_t count = 0;
    if (!refs.empty()) {
      for (auto* r : refs) { for (double v : *r) { total += v; count += 1; } }
    } else {
      for (double v : row) { total += v; count += 1; }
    }
    const double poleMean = (count > 0) ? (total / static_cast<double>(count)) : 0.0;
    for (double& v : row) v = poleMean;
  }
}
// (namespace continued)

struct Landform {
  std::string name;
  std::string version = "1.0.0";
  std::string source;
  std::string kind = "python";
  Params parameters;
  LandformManifest manifest;
  std::function<bool(LandformContext&)> activateFn;
  std::function<void(LandformContext&)> applyFn;

  Landform() = default;
  Landform(std::string n, Params p, std::function<bool(LandformContext&)> act, std::function<void(LandformContext&)> ap, std::string src = "", std::string ver = "1.0.0", std::string k = "python")
      : name(std::move(n)), version(std::move(ver)), source(std::move(src)), kind(std::move(k)), parameters(std::move(p)), activateFn(std::move(act)), applyFn(std::move(ap)) {
    std::map<std::string,double> mp;
    for (const auto& kv : parameters) mp[kv.first] = paramAsDouble(parameters, kv.first, 0.0);
    manifest = LandformManifest{std::string("lithosphere.relief.") + name, name, version, {kReadsHeight}, {kWritesHeight}, mp};
  }

  std::string id() const { return manifest.id; }
  const std::vector<std::string>& reads() const { return manifest.reads; }
  const std::vector<std::string>& writes() const { return manifest.writes; }

  bool activate(LandformContext& ctx) const {
    if (!activateFn) return true;
    return activateFn(ctx);
  }
  void apply(LandformContext& ctx) const {
    if (!applyFn) throw std::runtime_error("landform " + name + ": missing apply");
    // propagate per-call params to ctx already done by caller; also keep parameters as-is.
    applyFn(ctx);
  }

  std::map<std::string, ParamValue> summary() const {
    std::map<std::string, ParamValue> out;
    out["id"] = manifest.id;
    out["name"] = name;
    out["kind"] = kind;
    out["source"] = source;
    // parameters/reads/writes represented as string-encoded lists in simple form? keep raw params in a nested not possible.
    // We store scalar params individually under parameters_ prefix is not faithful. Instead store as string markers.
    // For tests we use typed accessors below.
    return out;
  }
};

struct ProvenanceRecord {
  std::string id;
  std::string name;
  std::string kind;
  std::string source;
  std::string status;
  std::string detail;
  std::vector<std::string> reads;
  std::vector<std::string> writes;
  Params parameters;
};

inline ProvenanceRecord makeProvenance(const Landform& lf, const std::string& status, const std::string& detail = "") {
  ProvenanceRecord r;
  r.id = lf.id();
  r.name = lf.name;
  r.kind = lf.kind;
  r.source = lf.source;
  r.status = status;
  r.detail = detail;
  r.reads = lf.reads();
  r.writes = lf.writes();
  r.parameters = lf.parameters;
  return r;
}

inline std::map<std::string, Params> parseOverrides(const std::vector<std::string>& items) {
  std::map<std::string, Params> result;
  for (const auto& item : items) {
    const auto eq = item.find('=');
    if (eq == std::string::npos) {
      throw std::invalid_argument("expected plugin.<name>.<param>=value, got '" + item + "'");
    }
    const std::string left = item.substr(0, eq);
    const std::string rest = item.substr(eq + 1);
    // split by '.'
    std::vector<std::string> parts;
    std::string cur;
    for (char c : left) { if (c == '.') { parts.push_back(cur); cur.clear(); } else { cur.push_back(c); } }
    parts.push_back(cur);
    if (parts.size() != 3 || parts[0] != "plugin") {
      throw std::invalid_argument("expected plugin.<name>.<param>=value, got '" + item + "'");
    }
    const std::string key = parts[1];
    const std::string raw = parts[2];
    // trim rest
    std::string text = rest;
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    std::string lowered = text;
    for (char& c : lowered) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    ParamValue value;
    if (lowered == "true" || lowered == "yes" || lowered == "on" || lowered == "��") value = true;
    else if (lowered == "false" || lowered == "no" || lowered == "off" || lowered == "���") value = false;
    else {
      bool isInt = !text.empty();
      bool isFloat = false;
      size_t start = 0;
      if (!text.empty() && (text[start] == '+' || text[start] == '-')) start = 1;
      if (start >= text.size()) isInt = false;
      bool hasDot = false;
      for (size_t i = start; i < text.size(); ++i) {
        if (text[i] == '.') { if (hasDot) { isInt = false; isFloat = false; break; } hasDot = true; isFloat = true; isInt = false; }
        else if (text[i] < '0' || text[i] > '9') { isInt = false; isFloat = false; break; }
      }
      if (isInt) {
        try { value = static_cast<int>(std::stoll(text)); }
        catch (...) { value = text; }
      } else if (isFloat) {
        try { value = std::stod(text); }
        catch (...) { value = text; }
      } else {
        // try int then float
        try {
          size_t idx = 0;
          int iv = std::stoi(text, &idx);
          if (idx == text.size()) value = iv;
          else { double dv = std::stod(text, &idx); if (idx == text.size()) value = dv; else value = text; }
        } catch (...) {
          try { size_t idx=0; double dv = std::stod(text,&idx); if (idx==text.size()) value=dv; else value=text; }
          catch (...) { value = text; }
        }
      }
    }
    result[key][raw] = value;
  }
  return result;
}


} // namespace riftfall::sgm::gen::landforms

