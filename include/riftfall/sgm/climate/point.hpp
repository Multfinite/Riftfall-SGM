#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/worldsim/json_lite.hpp"
#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/classify.hpp"
#include "riftfall/sgm/climate/mesh.hpp"

namespace riftfall::sgm::climate {

inline constexpr const char* kNearestMethod = "nearest-center";

// [G] banker's rounding (round half to even) to N decimals, matching Python round().
inline double roundBankers(double x, int decimals) {
    // [G] Match Python round() banker's (half-to-even) on decimal representation.
    // Compensate for binary FP (e.g. 0.0015*1000 == 1.4999999999999998 in IEEE754).
    double factor = std::pow(10.0, (double)decimals);
    double scaled = x * factor;
    double fl = std::floor(scaled);
    double frac = scaled - fl;
    if (std::fabs(frac - 0.5) < 1e-9) {
        // true halfway: banker's (round half to even)
        double n = fl;
        double even = std::fmod(std::fabs(n), 2.0);
        if (even < 0.5) return n / factor; // even
        return (n + 1.0) / factor;        // odd -> round up
    }
    return std::nearbyint(scaled) / factor;
}

// [G] Minimal python-like str() for int used in fallbacks.
inline std::string toStringInt(int v) { return std::to_string(v); }

struct ClimatePointAnswer {
    double lat = 0.0;
    double lon = 0.0;
    bool has_cell = false;
    int cell = 0;
    std::string lookup;
    bool has_rowcol = false;
    int row = 0;
    int col = 0;
    bool ocean = false;
    std::string surface;
    int koppenCode = 0;
    std::string koppen;
    bool has_biome_id = false;
    int biomeId = 0;
    bool has_biome = false;
    std::string biome;

    worldsim::JsonValue toJson() const {
        worldsim::JsonValue out(worldsim::JsonObject{});
        out.set("lat", lat);
        out.set("lon", lon);
        if (has_cell) {
            out.set("cell", cell);
            out.set("lookup", lookup);
        }
        if (has_rowcol) {
            out.set("row", row);
            out.set("col", col);
        }
        out.set("ocean", ocean);
        out.set("surface", surface);
        out.set("koppenCode", koppenCode);
        out.set("koppen", koppen);
        if (has_biome_id) out.set("biomeId", biomeId);
        else out.set("biomeId", worldsim::JsonValue(nullptr));
        if (has_biome) out.set("biome", biome);
        else out.set("biome", worldsim::JsonValue(nullptr));
        return out;
    }
};

inline std::string koppenName(int code) {
    // koppen_str is the C++ name in classify.hpp
    try {
        return koppen_str(code);
    } catch (...) {
        return toStringInt(code);
    }
}
inline std::string _koppen_name(int code) { return koppenName(code); }

inline std::string biomeNameFromId(int biome_id) {
    try {
        return biome_name(biome_id);
    } catch (...) {
        return "?";
    }
}

inline std::string formatAnswer(const ClimatePointAnswer& a) {
    std::string where = a.ocean ? std::string("океан/море") : std::string("суша");
    std::string biome = a.has_biome ? a.biome : std::string("?");
    std::string place;
    if (a.has_cell) place = ", ячейка " + std::to_string(a.cell);
    // lat/lon formatting: Python prints default float repr; we use shortest-ish.
    // But easier to match by constructing from stored doubles.
    auto fmtNum = [](double v) -> std::string {
        // Python repr for 0.0 is '0.0', for 45.0 '45.0', for -135.0 '-135.0'
        // Use ostringstream-like but keep .0 for integers.
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.12g", v);
        std::string s(buf);
        if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) s += ".0";
        return s;
    };
    std::string out = "Точка lat=" + fmtNum(a.lat) + ", lon=" + fmtNum(a.lon) + place + ": " + where
        + "; климат Кёппена " + a.koppen + " (код " + std::to_string(a.koppenCode) + "), "
        + "биом " + biome + " (id " + (a.has_biome_id ? std::to_string(a.biomeId) : std::string("None")) + ")";
    return out;
}
inline std::string format_answer(const ClimatePointAnswer& a) { return formatAnswer(a); }

// ---- CentersIndex (nearest-center, no polygons) ----
struct CentersIndex {
    int n = 0;
    std::vector<double> lon; // degrees
    std::vector<double> lat; // degrees
    std::vector<std::array<double,3>> xyz; // unit

    CentersIndex() = default;
    explicit CentersIndex(const worldsim::JsonArray& centers) {
        if (centers.empty()) throw std::invalid_argument("climate-points (mesh): centers пусты");
        n = (int)centers.size();
        lon.resize(n);
        lat.resize(n);
        xyz.resize(n);
        for (int i = 0; i < n; ++i) {
            if (!centers[i].is_array() || centers[i].as_array().size() != 2)
                throw std::invalid_argument("climate-points (mesh): centers bad shape");
            lon[i] = centers[i].as_array()[0].as_number();
            lat[i] = centers[i].as_array()[1].as_number();
            double cl = std::cos(kDegToRad * lat[i]);
            double lr = kDegToRad * lon[i];
            xyz[i] = {cl * std::cos(lr), cl * std::sin(lr), std::sin(kDegToRad * lat[i])};
        }
    }

    int nearest(double lat_q, double lon_q) const {
        double lat_r = kDegToRad * std::max(-90.0, std::min(90.0, (double)lat_q));
        double lon_norm = std::fmod(((double)lon_q + 180.0), 360.0);
        if (lon_norm < 0) lon_norm += 360.0;
        lon_norm -= 180.0;
        double lon_r = kDegToRad * lon_norm;
        double qx = std::cos(lat_r) * std::cos(lon_r);
        double qy = std::cos(lat_r) * std::sin(lon_r);
        double qz = std::sin(lat_r);
        int best = 0;
        double bestDot = -1e300;
        for (int i = 0; i < n; ++i) {
            double d = xyz[i][0]*qx + xyz[i][1]*qy + xyz[i][2]*qz;
            if (d > bestDot) { bestDot = d; best = i; }
        }
        return best; // first max = smallest id on tie, matches np.argmax
    }
};

struct MeshIndex {
    Mesh mesh;
    bool ready = false;
    MeshIndex() = default;
    explicit MeshIndex(Mesh m) : mesh(std::move(m)), ready(true) {}

    int cellIndex(double lat, double lon) {
        return mesh.cellIndex(lat, lon);
    }
    int nearestCenterIndex(double lat, double lon) {
        return mesh.nearestCenterIndex(lat, lon);
    }
};

struct ClimatePointsIndex {
    enum class Kind { None, Centers, MeshPoly };
    Kind kind = Kind::None;
    CentersIndex centers;
    MeshIndex mesh;
};

inline std::pair<int, std::string> meshCellOf(ClimatePointsIndex& index, double lat, double lon) {
    if (index.kind == ClimatePointsIndex::Kind::Centers) {
        return {index.centers.nearest(lat, lon), std::string(kNearestMethod)};
    }
    if (index.kind == ClimatePointsIndex::Kind::MeshPoly) {
        try {
            return {index.mesh.cellIndex(lat, lon), std::string("cell_index")};
        } catch (...) {
            return {index.mesh.nearestCenterIndex(lat, lon), std::string(kNearestMethod)};
        }
    }
    throw std::invalid_argument("climate-points (mesh): отсутствует индекс");
}

// Build mesh index from points doc (no caching inside JsonValue; caller can hold ClimatePointsIndex).
inline ClimatePointsIndex buildMeshIndex(const worldsim::JsonValue& points) {
    ClimatePointsIndex out;
    const worldsim::JsonValue* gridPtr = points.find("grid");
    if (!gridPtr || !gridPtr->is_object()) return out;
    const worldsim::JsonValue& grid = *gridPtr;
    if (!(grid.contains("mode") && grid.get("mode").is_string() && grid.get("mode").as_string() == "mesh")) return out;
    const worldsim::JsonValue* centersPtr = points.find("centers");
    if (!centersPtr || !centersPtr->is_array() || centersPtr->as_array().empty()) return out;
    const worldsim::JsonValue& centers = *centersPtr;
    // cells with polygons?
    bool hasPolys = false;
    const worldsim::JsonValue* cellsDocPtr = points.find("cells");
    if (cellsDocPtr && cellsDocPtr->is_array()) {
        hasPolys = true;
        for (const auto& c : cellsDocPtr->as_array()) {
            if (!c.is_object() || !c.contains("polygon")) { hasPolys = false; break; }
        }
        if (cellsDocPtr->as_array().empty()) hasPolys = false;
    }
    if (hasPolys) {
        try {
            // build Mesh from cells doc
            Mesh m;
            m.radius_m = 1.0;
            m.strategy = "";
            const auto* cellsPtr = points.find("cells"); const auto& cellsArr = cellsPtr->as_array();
            m.cells.clear();
            m.cells.reserve(cellsArr.size());
            for (std::size_t i = 0; i < cellsArr.size(); ++i) {
                const auto& c = cellsArr[i];
                if (!c.is_object()) throw std::invalid_argument("cell not object");
                Cell cell;
                cell.id = (int)i;
                const worldsim::JsonValue& center = c.get("center");
                cell.center_lon = center.get("lon").as_number();
                cell.center_lat = center.get("lat").as_number();
                cell.area_m2 = c.contains("areaM2") ? c.get("areaM2").as_number() : 1.0;
                // polygon
                const worldsim::JsonValue& poly = c.get("polygon");
                if (!poly.is_array()) throw std::invalid_argument("polygon not array");
                for (const auto& piecev : poly.as_array()) {
                    vector_regions::PolygonPiece piece;
                    for (const auto& ringv : piecev.as_array()) {
                        vector_regions::Ring ring;
                        for (const auto& ptv : ringv.as_array()) {
                            vector_regions::LonLat pt;
                            pt.lon = ptv.as_array()[0].as_number();
                            pt.lat = ptv.as_array()[1].as_number();
                            ring.push_back(pt);
                        }
                        piece.push_back(ring);
                    }
                    cell.polygon.push_back(piece);
                }
                // neighbors
                if (c.contains("neighbors") && c.get("neighbors").is_array()) {
                    const worldsim::JsonValue* nbrPtr = c.find("neighbors");
                    if (nbrPtr && nbrPtr->is_array()) {
                        for (const auto& nv : nbrPtr->as_array()) cell.neighbors.push_back((int)nv.as_number());
                    }
                }
                m.cells.push_back(cell);
            }
            // edges not needed for lookup but keep empty
            m.ensureCentersXyz();
            m.ensureIndex();
            out.kind = ClimatePointsIndex::Kind::MeshPoly;
            out.mesh = MeshIndex(std::move(m));
            return out;
        } catch (...) {
            // fallback to nearest-center
            out.kind = ClimatePointsIndex::Kind::Centers;
            out.centers = CentersIndex(centers.as_array());
            return out;
        }
    }
    out.kind = ClimatePointsIndex::Kind::Centers;
    out.centers = CentersIndex(centers.as_array());
    return out;
}

inline ClimatePointsIndex meshIndex(const worldsim::JsonValue& points) {
    return buildMeshIndex(points);
}
inline ClimatePointsIndex _mesh_index(const worldsim::JsonValue& points) { return buildMeshIndex(points); }

// ---- load ----
inline worldsim::JsonValue loadPoints(const std::string& path_or_dir) {
    std::filesystem::path p(path_or_dir);
    if (std::filesystem::is_directory(p)) {
        std::filesystem::path candidate = p / "maps" / "climate" / "climate-points.json";
        if (!std::filesystem::exists(candidate)) candidate = p / "climate" / "climate-points.json";
        p = candidate;
    }
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("loadPoints: cannot open " + p.string());
    std::stringstream ss; ss << in.rdbuf();
    worldsim::JsonValue data = worldsim::parse(ss.str());
    if (!data.is_object()) throw std::invalid_argument("climate-points: not an object");
    if (!data.contains("schema") || !data.get("schema").is_string() || data.get("schema").as_string() != "planet.climate-points/1") {
        std::string got = data.contains("schema") && data.get("schema").is_string() ? data.get("schema").as_string() : std::string("?");
        throw std::invalid_argument(std::string("unsupported schema: '") + got + "'");
    }
    return data;
}
inline worldsim::JsonValue load_points(const std::string& path_or_dir) { return loadPoints(path_or_dir); }

// ---- answer builder ----
inline ClimatePointAnswer makeAnswer(int koppen_code, bool has_biome_id, int biome_id, bool water,
                                     const worldsim::JsonValue& legend,
                                     const worldsim::JsonValue& biome_legend,
                                     double lat, double lon,
                                     bool has_cell, int cell, const std::string& lookup,
                                     bool has_rowcol, int row, int col) {
    ClimatePointAnswer out;
    out.lat = roundBankers(lat, 3);
    out.lon = roundBankers(lon, 3);
    out.has_cell = has_cell;
    out.cell = cell;
    out.lookup = lookup;
    out.has_rowcol = has_rowcol;
    out.row = row;
    out.col = col;
    out.ocean = water;
    out.surface = water ? "ocean" : "land";
    out.koppenCode = (int)koppen_code;
    // koppen name
    std::string key = std::to_string((int)koppen_code);
    std::string koppenNameStr;
    if (legend.is_object() && legend.contains(key) && legend.get(key).is_string()) {
        koppenNameStr = legend.get(key).as_string();
    } else {
        koppenNameStr = koppenName((int)koppen_code);
    }
    out.koppen = koppenNameStr;
    out.has_biome_id = has_biome_id;
    out.biomeId = biome_id;
    if (has_biome_id) {
        std::string bkey = std::to_string(biome_id);
        if (biome_legend.is_object() && biome_legend.contains(bkey) && biome_legend.get(bkey).is_string()) {
            out.has_biome = true;
            out.biome = biome_legend.get(bkey).as_string();
        } else {
            out.has_biome = true;
            out.biome = biomeNameFromId(biome_id);
        }
    } else {
        out.has_biome = false;
    }
    return out;
}

// ---- climateAt ----
inline ClimatePointAnswer climateAt(const worldsim::JsonValue& points, double lat, double lon,
                                    ClimatePointsIndex* cachedIndex = nullptr) {
    if (!points.is_object()) throw std::invalid_argument("climate-points: not object");
    const worldsim::JsonValue* gridPtr = points.find("grid");
    if (!gridPtr || !gridPtr->is_object()) throw std::invalid_argument("climate-points: missing grid");
    const worldsim::JsonValue& grid = *gridPtr;
    // normalize lon/lat as Python
    double lonN = std::fmod(((double)lon + 180.0), 360.0);
    if (lonN < 0) lonN += 360.0;
    lonN = lonN - 180.0;
    double latN = std::max(-90.0, std::min(90.0, (double)lat));
    worldsim::JsonValue legend = points.contains("legend") ? points.get("legend") : worldsim::JsonValue(worldsim::JsonObject{});
    worldsim::JsonValue biomeLegend = points.contains("legendBiomes") ? points.get("legendBiomes") : worldsim::JsonValue(worldsim::JsonObject{});
    const bool isMesh = grid.contains("mode") && grid.get("mode").is_string() && grid.get("mode").as_string() == "mesh";
    if (isMesh) {
        ClimatePointsIndex local;
        ClimatePointsIndex* idx = cachedIndex ? cachedIndex : &local;
        if (!cachedIndex) local = buildMeshIndex(points);
        if (idx->kind == ClimatePointsIndex::Kind::None) {
            // try building (maybe cachedIndex was empty)
            *idx = buildMeshIndex(points);
        }
        if (idx->kind == ClimatePointsIndex::Kind::None) {
            throw std::invalid_argument("climate-points (mesh): отсутствуют centers");
        }
        auto [cell, lookup] = meshCellOf(*idx, latN, lonN);
        if (!points.contains("koppen") || !points.get("koppen").is_array())
            throw std::invalid_argument("climate-points: missing koppen");
        const auto* kopPtr = points.find("koppen"); const auto& kopArr = kopPtr->as_array();
        if (cell < 0 || (std::size_t)cell >= kopArr.size()) throw std::invalid_argument("climate-points: koppen index out of range");
        int code = (int)kopArr[cell].as_number();
        bool hasBiome = false; int biomeId = 0;
        if (points.contains("biome_id") && points.get("biome_id").is_array()) {
            const auto* bPtr = points.find("biome_id"); const auto& b = bPtr->as_array();
            if ((std::size_t)cell < b.size() && !b[cell].is_null()) { hasBiome = true; biomeId = (int)b[cell].as_number(); }
        }
        bool water = false;
        if (points.contains("is_water") && points.get("is_water").is_array()) {
            const auto* wPtr = points.find("is_water"); const auto& w = wPtr->as_array();
            if ((std::size_t)cell < w.size()) {
                const auto& v = w[cell];
                if (v.is_bool()) water = v.as_bool();
                else if (v.is_number()) water = v.as_number() != 0.0;
            }
        }
        return makeAnswer(code, hasBiome, biomeId, water, legend, biomeLegend, latN, lonN,
                          true, cell, lookup, false, 0, 0);
    }
    // grid mode
    int nx = (int)grid.get("nx").as_number();
    int ny = (int)grid.get("ny").as_number();
    double lonMin = grid.get("lonMin").as_number();
    double latMax = grid.get("latMax").as_number();
    double lonStep = grid.get("lonStep").as_number();
    double latStep = grid.get("latStep").as_number();
    int col = (int)std::floor((lonN - lonMin) / lonStep) % nx;
    if (col < 0) col += nx;
    int row = (int)std::floor((latMax - latN) / latStep);
    row = std::max(0, std::min(ny - 1, row));
    const auto* kopPtr2 = points.find("koppen"); const auto& kop = kopPtr2->as_array();
    int code = (int)kop[row].as_array()[col].as_number();
    bool hasBiome = false; int biomeId = 0;
    if (points.contains("biome_id") && points.get("biome_id").is_array()) {
        hasBiome = true;
        const auto* bioPtr = points.find("biome_id");
        biomeId = (int)bioPtr->as_array()[row].as_array()[col].as_number();
    }
    bool water = false;
    if (points.contains("is_water") && points.get("is_water").is_array()) {
        const auto* wPtr2 = points.find("is_water"); const auto& v = wPtr2->as_array()[row].as_array()[col];
        if (v.is_bool()) water = v.as_bool();
        else if (v.is_number()) water = v.as_number() != 0.0;
    }
    return makeAnswer(code, hasBiome, biomeId, water, legend, biomeLegend, latN, lonN,
                      false, 0, "", true, row, col);
}

inline ClimatePointAnswer climate_at(const worldsim::JsonValue& points, double lat, double lon) {
    return climateAt(points, lat, lon, nullptr);
}

inline worldsim::JsonValue climateAtJson(const worldsim::JsonValue& points, double lat, double lon) {
    return climateAt(points, lat, lon, nullptr).toJson();
}

} // namespace riftfall::sgm::climate




