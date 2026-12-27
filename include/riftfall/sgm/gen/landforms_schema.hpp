#pragma once
// [G] C++ port of tools/planet-gen/planetgen/landforms (schema/context/adapter/registry/classifier/forms).
// Ported literally where practical. Simplifications [G]: no Python dynamic plugin loading (importlib/path);
// external plugin_dir is accepted but only builtin forms are loaded (no-op for external modules, documented);
// loadLandforms supports include_builtin and overrides for builtins. Provenance/summary use std::map<string,ParamValue>
// for the same keys/semantics as Python (landforms, landformProvenance, pluginSummaries, extras classifier keys).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace riftfall::sgm::gen::landforms {

using std::size_t;

inline constexpr const char* kReadsHeight = "relief.height";
inline constexpr const char* kWritesHeight = "relief.height";
inline constexpr const char* kClassifierId = "topography.landform_classifier";
inline constexpr const char* kClassifierReads = "relief.height";
inline constexpr const char* kClassifierWritesClass = "topography.landform_class";
inline constexpr const char* kClassifierWritesId = "topography.landform_id";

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

inline const std::map<int, std::string>& landformClassNames() {
  static const std::map<int, std::string> names = {
    {LandformClass::NONE, "none"},
    {LandformClass::MOUNTAIN, "mountain"},
    {LandformClass::HILL, "hill"},
    {LandformClass::PLATEAU, "plateau"},
    {LandformClass::BASIN, "basin"},
    {LandformClass::RIDGE, "ridge"},
    {LandformClass::CANYON, "canyon"},
    {LandformClass::VOLCANO, "volcano"},
    {LandformClass::ABYSSAL_HILL, "abyssal_hill"},
    {LandformClass::IMPACT_CRATER, "impact_crater"},
    {LandformClass::DUNE_FIELD, "dune_field"},
    {LandformClass::MID_OCEAN_RIDGE, "mid_ocean_ridge"},
    {LandformClass::TRENCH, "trench"},
    {LandformClass::RIFT, "rift"},
    {LandformClass::SHELF, "shelf"},
  };
  return names;
}

inline const std::vector<int>& landformClassValues() {
  static const std::vector<int> values = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14};
  return values;
}

inline const std::map<std::string, int>& landformClassByName() {
  static const std::map<std::string, int> byName = []{
    std::map<std::string, int> m;
    for (const auto& kv : landformClassNames()) m[kv.second] = kv.first;
    return m;
  }();
  return byName;
}

inline bool isNone(int v) { return v == LandformClass::NONE; }
inline bool isMountain(int v) { return v == LandformClass::MOUNTAIN; }
inline bool isHill(int v) { return v == LandformClass::HILL; }
inline bool isPlateau(int v) { return v == LandformClass::PLATEAU; }
inline bool isBasin(int v) { return v == LandformClass::BASIN; }
inline bool isRidge(int v) { return v == LandformClass::RIDGE; }
inline bool isCanyon(int v) { return v == LandformClass::CANYON; }
inline bool isVolcano(int v) { return v == LandformClass::VOLCANO; }
inline bool isAbyssalHill(int v) { return v == LandformClass::ABYSSAL_HILL; }
inline bool isImpactCrater(int v) { return v == LandformClass::IMPACT_CRATER; }
inline bool isDuneField(int v) { return v == LandformClass::DUNE_FIELD; }
inline bool isMidOceanRidge(int v) { return v == LandformClass::MID_OCEAN_RIDGE; }
inline bool isTrench(int v) { return v == LandformClass::TRENCH; }
inline bool isRift(int v) { return v == LandformClass::RIFT; }
inline bool isShelf(int v) { return v == LandformClass::SHELF; }

inline bool isLandform(int value, const std::string& name) {
  auto it = landformClassByName().find(name);
  if (it == landformClassByName().end()) {
    std::string valid;
    for (const auto& kv : landformClassByName()) {
      if (!valid.empty()) valid += ", ";
      valid += kv.first;
    }
    throw std::out_of_range("unknown landform class name '" + name + "'; valid names: " + valid);
  }
  return value == it->second;
}

struct LandformManifest {
  std::string id;
  std::string name;
  std::string version = "1.0.0";
  std::vector<std::string> reads = {kReadsHeight};
  std::vector<std::string> writes = {kWritesHeight};
  std::map<std::string, double> parameters = {}; // numeric params for manifest summary
};

inline LandformManifest defaultManifest(const std::string& name, const std::map<std::string,double>& parameters = {}) {
  return LandformManifest{std::string("lithosphere.relief.") + name, name, "1.0.0", {kReadsHeight}, {kWritesHeight}, parameters};
}

inline LandformManifest classifierManifest() {
  return LandformManifest{kClassifierId, "landform_classifier", "1.0.0", {kClassifierReads}, {kClassifierWritesClass, kClassifierWritesId}, {}};
}

} // namespace riftfall::sgm::gen::landforms
