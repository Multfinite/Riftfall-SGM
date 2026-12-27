#pragma once

// GeoJSON collections for SGM maps (port of planetgen/geojson.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Coordinates: lon = x - 180, lat = 90 - y (degrees). Compact JSON like
// json.dumps(..., ensure_ascii=False, separators=(",", ":")).

#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

using worldsim::JsonValue;
using worldsim::JsonArray;
using worldsim::JsonObject;

// ---- Plate view (minimal fields used by geojson). ----
// [G] Adapter struct: real plates::Plate can be converted to this.
struct PlateView {
    int plate_id = 0;
    std::string crust;
    double pole_lat = 0.0;
    double pole_lon = 0.0;
    double omega_deg_my = 0.0;
    double radius_deg = 0.0;
    double mean_height_m = 0.0;
    double area_value = 0.0; // precomputed area in map units^2 (cells area)
    std::vector<std::vector<std::pair<double, double>>> outline; // pieces, each ring of (x,y)
    std::vector<std::vector<std::pair<double, double>>> cells;   // fallback pieces
};

struct LakeView {
    double cx = 0.0;
    double cy = 0.0;
    int area_cells = 0;
    double level = 0.0;
};

struct CoastChain {
    std::vector<std::pair<double, double>> points; // (lon,lat) in degrees
};

// ---- JSON number formatting (Python-like). ----
inline std::string _json_number(double d) {
    if (!std::isfinite(d)) return "null";
    // Preserve -0.0
    if (d == 0.0) {
        if (std::signbit(d)) return "-0.0";
        return "0.0";
    }
    // integral?
    const double intpart = std::floor(std::fabs(d));
    if (std::fabs(d) == intpart && std::fabs(d) < 1e15) {
        // emit as integer with .0 like Python json for floats
        // but Python prints 1.0 as 1.0 (keeps float repr). Our values come as doubles.
        // Use fixed .0 form.
        std::ostringstream oss;
        if (d < 0) oss << "-";
        oss << static_cast<unsigned long long>(intpart) << ".0";
        return oss.str();
    }
    // non-integral: shortest round-trip repr like Python repr(float)
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), d);
    std::string s(buf, res.ptr);
    // ensure it looks like a JSON float (has . or exponent)
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

inline double py_round_dec(double v, int ndigits) {
    if (!std::isfinite(v)) return v;
    if (ndigits < 0) ndigits = 0;
    if (ndigits > 15) ndigits = 15;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", ndigits, v);
    char* end = nullptr;
    double out = std::strtod(buf, &end);
    if (out == 0.0 && std::signbit(v)) return -0.0;
    return out;
}

inline bool _is_int_key(const std::string& key) {
    return key == "plateId" || key == "areaCells" || key == "level";
}

inline std::string _json_number_for_key(double d, bool force_int) {
    if (!std::isfinite(d)) return "null";
    if (force_int) {
        // integer field
        if (d == 0.0) return "0";
        const long long iv = static_cast<long long>(std::llround(d));
        return std::to_string(iv);
    }
    return _json_number(d);
}

inline void _dump_geojson(const JsonValue& v, std::string& out, bool force_int = false) {
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
    if (v.is_number()) { out += _json_number_for_key(v.as_number(), force_int); return; }
    if (v.is_string()) { out += worldsim::detail::escapeString(v.as_string()); return; }
    if (v.is_array()) {
        const auto& a = v.as_array();
        out += '[';
        for (std::size_t k = 0; k < a.size(); ++k) {
            if (k) out += ',';
            _dump_geojson(a[k], out, false);
        }
        out += ']';
        return;
    }
    if (v.is_object()) {
        const auto& o = v.as_object();
        out += '{';
        for (std::size_t k = 0; k < o.size(); ++k) {
            if (k) out += ',';
            out += worldsim::detail::escapeString(o[k].first);
            out += ':';
            const bool fi = _is_int_key(o[k].first);
            _dump_geojson(o[k].second, out, fi);
        }
        out += '}';
        return;
    }
    out += "null";
}

inline std::string dump_geojson(const JsonValue& v) {
    std::string out;
    _dump_geojson(v, out);
    return out;
}

inline std::string dumpGeojson(const JsonValue& v) { return dump_geojson(v); }

// ---- geometry builders ----

inline JsonValue _feature(const JsonValue& geometry, const JsonValue& properties) {
    JsonObject o;
    o.push_back({"type", JsonValue("Feature")});
    o.push_back({"geometry", geometry});
    o.push_back({"properties", properties});
    return JsonValue(std::move(o));
}

inline JsonValue _polygon(const std::vector<std::vector<std::pair<double, double>>>& rings) {
    JsonArray coords;
    for (const auto& ring : rings) {
        JsonArray r;
        for (const auto& pt : ring) {
            JsonArray p;
            p.push_back(JsonValue(pt.first));
            p.push_back(JsonValue(pt.second));
            r.push_back(JsonValue(std::move(p)));
        }
        coords.push_back(JsonValue(std::move(r)));
    }
    JsonObject o;
    o.push_back({"type", JsonValue("Polygon")});
    o.push_back({"coordinates", JsonValue(std::move(coords))});
    return JsonValue(std::move(o));
}

inline JsonValue _multi_polygon(const std::vector<std::vector<std::vector<std::pair<double, double>>>>& polygons) {
    JsonArray coords;
    for (const auto& polygon : polygons) {
        JsonArray poly;
        for (const auto& ring : polygon) {
            JsonArray r;
            for (const auto& pt : ring) {
                JsonArray p;
                p.push_back(JsonValue(pt.first));
                p.push_back(JsonValue(pt.second));
                r.push_back(JsonValue(std::move(p)));
            }
            poly.push_back(JsonValue(std::move(r)));
        }
        coords.push_back(JsonValue(std::move(poly)));
    }
    JsonObject o;
    o.push_back({"type", JsonValue("MultiPolygon")});
    o.push_back({"coordinates", JsonValue(std::move(coords))});
    return JsonValue(std::move(o));
}

inline std::pair<double, double> _to_degrees(double x, double y) {
    // round(x - 180.0, 4), round(90.0 - y, 4)
    auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
    return {r4(x - 180.0), r4(90.0 - y)};
}

inline std::pair<double, double> toDegrees(double x, double y) { return _to_degrees(x, y); }

// ---- collections ----

inline JsonValue plates_collection(const std::vector<PlateView>& plates, double total_area) {
    JsonArray features;
    for (const auto& plate : plates) {
        const auto& pieces = !plate.outline.empty() ? plate.outline : plate.cells;
        std::vector<std::vector<std::pair<double, double>>> rings;
        for (const auto& piece : pieces) {
            if (piece.size() >= 3) rings.push_back(piece);
        }
        if (rings.empty()) continue;

        JsonArray polys;
        for (const auto& ring : rings) {
            JsonArray r;
            for (const auto& pt : ring) {
                const auto ll = _to_degrees(pt.first, pt.second);
                JsonArray p;
                p.push_back(JsonValue(ll.first));
                p.push_back(JsonValue(ll.second));
                r.push_back(JsonValue(std::move(p)));
            }
            JsonArray poly;
            poly.push_back(JsonValue(std::move(r)));
            polys.push_back(JsonValue(std::move(poly)));
        }
        JsonObject geom;
        geom.push_back({"type", JsonValue("MultiPolygon")});
        geom.push_back({"coordinates", JsonValue(std::move(polys))});

        auto r3 = [](double v) -> double { return py_round_dec(v, 3); };
        auto r2 = [](double v) -> double { return py_round_dec(v, 2); };
        auto r1 = [](double v) -> double { return py_round_dec(v, 1); };
        auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
        auto r5 = [](double v) -> double { return py_round_dec(v, 5); };

        JsonObject props;
        props.push_back({"plateId", JsonValue(plate.plate_id)});
        props.push_back({"crust", JsonValue(plate.crust)});
        props.push_back({"poleLat", JsonValue(r3(plate.pole_lat))});
        props.push_back({"poleLon", JsonValue(r3(plate.pole_lon))});
        props.push_back({"omegaDegMy", JsonValue(r4(plate.omega_deg_my))});
        props.push_back({"radiusDeg", JsonValue(r2(plate.radius_deg))});
        props.push_back({"meanHeightM", JsonValue(r1(plate.mean_height_m))});
        const double frac = (total_area != 0.0) ? (plate.area_value / total_area) : 0.0;
        props.push_back({"areaFraction", JsonValue(r5(frac))});

        features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

inline JsonValue platesCollection(const std::vector<PlateView>& plates, double total_area) {
    return plates_collection(plates, total_area);
}

// plate_poles_collection: accepts PlateView-like or JsonValue dicts.
inline JsonValue plate_poles_collection(const std::vector<PlateView>& plates) {
    JsonArray features;
    for (const auto& plate : plates) {
        auto r3 = [](double v) -> double { return py_round_dec(v, 3); };
        auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
        const double pole_lat = plate.pole_lat;
        const double pole_lon = plate.pole_lon;
        const double omega = plate.omega_deg_my;

        JsonArray coords;
        coords.push_back(JsonValue(r3(static_cast<double>(pole_lon))));
        coords.push_back(JsonValue(r3(static_cast<double>(pole_lat))));
        JsonObject geom;
        geom.push_back({"type", JsonValue("Point")});
        geom.push_back({"coordinates", JsonValue(std::move(coords))});

        JsonObject props;
        props.push_back({"plateId", JsonValue(plate.plate_id)});
        props.push_back({"crust", JsonValue(plate.crust)});
        props.push_back({"poleLat", JsonValue(r3(static_cast<double>(pole_lat)))});
        props.push_back({"poleLon", JsonValue(r3(static_cast<double>(pole_lon)))});
        props.push_back({"omegaDegMy", JsonValue(r4(static_cast<double>(omega)))});

        features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

inline JsonValue plate_poles_collection(const JsonArray& plates) {
    JsonArray features;
    for (const auto& p : plates) {
        auto r3 = [](double v) -> double { return py_round_dec(v, 3); };
        auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
        int plate_id = 0;
        std::string crust;
        double pole_lat = 0.0;
        double pole_lon = 0.0;
        double omega = 0.0;
        if (p.is_object()) {
            plate_id = static_cast<int>(p.get("plateId", JsonValue(0)).as_number(0.0));
            crust = p.get("crust", JsonValue("")).as_string();
            pole_lat = p.get("poleLat", JsonValue(0.0)).as_number(0.0);
            pole_lon = p.get("poleLon", JsonValue(0.0)).as_number(0.0);
            omega = p.get("omegaDegMy", JsonValue(0.0)).as_number(0.0);
        }

        JsonArray coords;
        coords.push_back(JsonValue(r3(static_cast<double>(pole_lon))));
        coords.push_back(JsonValue(r3(static_cast<double>(pole_lat))));
        JsonObject geom;
        geom.push_back({"type", JsonValue("Point")});
        geom.push_back({"coordinates", JsonValue(std::move(coords))});

        JsonObject props;
        props.push_back({"plateId", JsonValue(plate_id)});
        props.push_back({"crust", JsonValue(crust)});
        props.push_back({"poleLat", JsonValue(r3(static_cast<double>(pole_lat)))});
        props.push_back({"poleLon", JsonValue(r3(static_cast<double>(pole_lon)))});
        props.push_back({"omegaDegMy", JsonValue(r4(static_cast<double>(omega)))});

        features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

inline JsonValue platePolesCollection(const std::vector<PlateView>& plates) { return plate_poles_collection(plates); }
inline JsonValue platePolesCollection(const JsonArray& plates) { return plate_poles_collection(plates); }

// ---- relief / hillshade ----

struct ReliefBand {
    double low = 0.0;
    double high = 0.0;
    std::vector<std::vector<std::vector<std::pair<double, double>>>> polygons; // polygons -> rings -> (lon,lat)
};

template <typename BandT>
inline JsonValue relief_collection(const std::vector<BandT>& bands,
                                   const std::vector<std::string>& colors) {
    JsonArray features;
    const std::size_t n = bands.size() < colors.size() ? bands.size() : colors.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto& b = bands[i];
        if (b.polygons.empty()) continue;
        // Convert polygons (vector of rings of LonLat/pair) to pair<double,double>
        std::vector<std::vector<std::vector<std::pair<double, double>>>> polys;
        polys.reserve(b.polygons.size());
        for (const auto& poly : b.polygons) {
            std::vector<std::vector<std::pair<double, double>>> p2;
            p2.reserve(poly.size());
            for (const auto& ring : poly) {
                std::vector<std::pair<double, double>> r2;
                r2.reserve(ring.size());
                for (const auto& pt : ring) {
                    r2.push_back(std::pair<double,double>(static_cast<double>(pt.first), static_cast<double>(pt.second)));
                }
                p2.push_back(std::move(r2));
            }
            polys.push_back(std::move(p2));
        }
        JsonValue geom = _multi_polygon(polys);
        auto r1 = [](double v) -> double { return py_round_dec(v, 1); };
        JsonObject props;
        props.push_back({"levelM", JsonValue(r1(static_cast<double>(b.low)))});
        props.push_back({"maxM", JsonValue(r1(static_cast<double>(b.high)))});
        props.push_back({"color", JsonValue(colors[i])});
        features.push_back(_feature(geom, JsonValue(std::move(props))));
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

template <typename BandT>
inline JsonValue reliefCollection(const std::vector<BandT>& bands,
                                  const std::vector<std::string>& colors) {
    return relief_collection(bands, colors);
}

template <typename BandT>
inline JsonValue hillshade_collection(const std::vector<BandT>& bands,
                                      const std::vector<std::string>& colors) {
    JsonArray features;
    const std::size_t n = bands.size() < colors.size() ? bands.size() : colors.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto& b = bands[i];
        if (b.polygons.empty()) continue;
        std::vector<std::vector<std::vector<std::pair<double, double>>>> polys;
        polys.reserve(b.polygons.size());
        for (const auto& poly : b.polygons) {
            std::vector<std::vector<std::pair<double, double>>> p2;
            p2.reserve(poly.size());
            for (const auto& ring : poly) {
                std::vector<std::pair<double, double>> r2;
                r2.reserve(ring.size());
                for (const auto& pt : ring) {
                    r2.push_back(std::pair<double,double>(static_cast<double>(pt.first), static_cast<double>(pt.second)));
                }
                p2.push_back(std::move(r2));
            }
            polys.push_back(std::move(p2));
        }
        JsonValue geom = _multi_polygon(polys);
        auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
        JsonObject props;
        props.push_back({"level", JsonValue(static_cast<int>(i))});
        props.push_back({"shade", JsonValue(r4(static_cast<double>(b.low)))});
        props.push_back({"color", JsonValue(colors[i])});
        props.push_back({"opacity", JsonValue(1.0)});
        features.push_back(_feature(geom, JsonValue(std::move(props))));
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

template <typename BandT>
inline JsonValue hillshadeCollection(const std::vector<BandT>& bands,
                                     const std::vector<std::string>& colors) {
    return hillshade_collection(bands, colors);
}

// ---- antimeridian split ----

inline std::vector<std::vector<std::pair<double, double>>> split_antimeridian(
    const std::vector<std::pair<double, double>>& line) {
    std::vector<std::vector<std::pair<double, double>>> parts;
    if (line.empty()) return parts;
    std::vector<std::pair<double, double>> current;
    current.push_back(line[0]);
    for (std::size_t index = 1; index < line.size(); ++index) {
        const auto& previous = line[index - 1];
        const auto& point = line[index];
        if (std::fabs(point.first - previous.first) > 180.0) {
            if (current.size() >= 2) {
                parts.push_back(current);
            }
            current.clear();
            current.push_back(point);
        } else {
            current.push_back(point);
        }
    }
    if (current.size() >= 2) {
        parts.push_back(current);
    }
    return parts;
}

inline std::vector<std::vector<std::pair<double, double>>> splitAntimeridian(
    const std::vector<std::pair<double, double>>& line) {
    return split_antimeridian(line);
}

// ---- coast / water ----

inline JsonValue coast_collection(const std::vector<std::vector<std::pair<double, double>>>& chains) {
    JsonArray features;
    auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
    for (const auto& line : chains) {
        if (line.size() < 2) continue;
        const auto parts = split_antimeridian(line);
        for (const auto& piece : parts) {
            JsonArray coords;
            for (const auto& pt : piece) {
                JsonArray p;
                p.push_back(JsonValue(r4(pt.first)));
                p.push_back(JsonValue(r4(pt.second)));
                coords.push_back(JsonValue(std::move(p)));
            }
            JsonObject geom;
            geom.push_back({"type", JsonValue("LineString")});
            geom.push_back({"coordinates", JsonValue(std::move(coords))});
            JsonObject props;
            props.push_back({"kind", JsonValue("coast")});
            features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
        }
    }
    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

inline JsonValue coastCollection(const std::vector<std::vector<std::pair<double, double>>>& chains) {
    return coast_collection(chains);
}

inline JsonValue water_collection(
    const std::vector<std::vector<std::vector<std::pair<double, double>>>>& land_polygons,
    const std::vector<LakeView>& lakes,
    const std::vector<std::vector<std::pair<double, double>>>& rivers_geo,
    int nx, int ny, double width, double height) {
    JsonArray features;
    auto r4 = [](double v) -> double { return py_round_dec(v, 4); };
    auto r1 = [](double v) -> double { return py_round_dec(v, 1); };

    // ocean = world rectangle minus land polygon rings as holes
    std::vector<std::vector<std::pair<double, double>>> ocean_rings;
    ocean_rings.push_back(std::vector<std::pair<double, double>>{
        {-180.0, -90.0}, {180.0, -90.0}, {180.0, 90.0}, {-180.0, 90.0}, {-180.0, -90.0}
    });
    for (const auto& polygon : land_polygons) {
        for (const auto& ring : polygon) {
            if (ring.size() >= 3) {
                ocean_rings.push_back(ring);
            }
        }
    }
    {
        JsonObject props;
        props.push_back({"kind", JsonValue("ocean")});
        props.push_back({"levelM", JsonValue(0.0)});
        features.push_back(_feature(_polygon(ocean_rings), JsonValue(std::move(props))));
    }

    for (const auto& lake : lakes) {
        const double cx = lake.cx;
        const double cy = lake.cy;
        JsonArray coords;
        coords.push_back(JsonValue(r4((cx + 0.5) * width / static_cast<double>(nx) - 180.0)));
        coords.push_back(JsonValue(r4(90.0 - (cy + 0.5) * height / static_cast<double>(ny))));
        JsonObject geom;
        geom.push_back({"type", JsonValue("Point")});
        geom.push_back({"coordinates", JsonValue(std::move(coords))});
        JsonObject props;
        props.push_back({"kind", JsonValue("lake")});
        props.push_back({"areaCells", JsonValue(lake.area_cells)});
        props.push_back({"surfaceM", JsonValue(r1(lake.level))});
        features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
    }

    for (const auto& chain : rivers_geo) {
        if (chain.size() < 2) continue;
        const auto parts = split_antimeridian(chain);
        for (const auto& piece : parts) {
            JsonArray coords;
            for (const auto& pt : piece) {
                JsonArray p;
                p.push_back(JsonValue(r4(pt.first)));
                p.push_back(JsonValue(r4(pt.second)));
                coords.push_back(JsonValue(std::move(p)));
            }
            JsonObject geom;
            geom.push_back({"type", JsonValue("LineString")});
            geom.push_back({"coordinates", JsonValue(std::move(coords))});
            JsonObject props;
            props.push_back({"kind", JsonValue("river")});
            features.push_back(_feature(JsonValue(std::move(geom)), JsonValue(std::move(props))));
        }
    }

    JsonObject out;
    out.push_back({"type", JsonValue("FeatureCollection")});
    out.push_back({"features", JsonValue(std::move(features))});
    return JsonValue(std::move(out));
}

inline JsonValue waterCollection(
    const std::vector<std::vector<std::vector<std::pair<double, double>>>>& land_polygons,
    const std::vector<LakeView>& lakes,
    const std::vector<std::vector<std::pair<double, double>>>& rivers_geo,
    int nx, int ny, double width, double height) {
    return water_collection(land_polygons, lakes, rivers_geo, nx, ny, width, height);
}

// ---- write ----

inline std::size_t write_collection(const std::string& path, const JsonValue& collection) {
    const std::string text = dump_geojson(collection);
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("geojson: cannot open for write: " + path);
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        throw std::runtime_error("geojson: write failed: " + path);
    }
    return text.size();
}

inline std::size_t writeCollection(const std::string& path, const JsonValue& collection) {
    return write_collection(path, collection);
}

} // namespace riftfall::sgm::gen
