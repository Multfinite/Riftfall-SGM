#pragma once

// export/vector_regions_schema.hpp
// PORT of planetgen/vector_regions/vector_regions_schema.py (VEC-0/V1 additive).
// Header-only, std-only, no spherely. JSON uses worldsim::JsonValue.
//
// Schema: planet.vector-regions/1, version 1.
// Namespace: riftfall::sgm::exporters (export is a C++ keyword).
//
// [G] Simplifications / decisions:
// - params/anchors/provenance are stored as std::map<string,string> in
//   DomainGraph (existing C++ port). toJson writes them as JSON string values.
//   fromJson accepts JSON string or number (serialized to string) for those
//   maps; other value types are stringified via worldsim::dump(v,-1) for
//   roundtrip safety (documented gap vs Python's arbitrary dict values).
// - Polygon pieces are serialized as JSON arrays: pieces -> [piece...],
//   piece -> [ring...], ring -> [[lon,lat]...]. fromJson reads the same shape;
//   missing polygon -> empty vector.
// - validate report is serialized with the same field names as Python
//   (ok/n_domains/n_edges/area_sum_m2/sphere_area_m2/area_rel_error/ids_ok/
//   coords_ok/neighbors_symmetric/edge_orientation_ok/edges_match_cells/
//   lengths_ok/errors).

#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

inline constexpr const char* VECTOR_REGIONS_SCHEMA = "planet.vector-regions/1";
inline constexpr int VECTOR_REGIONS_SCHEMA_VERSION = 1;
inline constexpr const char* VECTOR_REGIONS_DEFAULT_STRATEGY = "relief-anchored";

namespace detail {

inline worldsim::JsonValue stringValue(const std::string& s) { return worldsim::JsonValue(s); }

inline std::string valueToString(const worldsim::JsonValue& v) {
    if (v.is_string()) return v.as_string();
    if (v.is_number()) {
        double d = v.as_number();
        if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 1e15) {
            return std::to_string(static_cast<long long>(d));
        }
        return worldsim::dump(v, -1);
    }
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_null()) return "null";
    // Fallback: JSON-serialize complex values to preserve roundtrip-ish info.
    return worldsim::dump(v, -1);
}

inline std::map<std::string, std::string> stringMapFromJson(const worldsim::JsonValue& v) {
    std::map<std::string, std::string> out;
    if (!v.is_object()) return out;
    for (const auto& kv : v.as_object()) {
        out[kv.first] = valueToString(kv.second);
    }
    return out;
}

inline worldsim::JsonValue stringMapToJson(const std::map<std::string, std::string>& m) {
    worldsim::JsonObject obj;
    for (const auto& kv : m) obj.push_back({kv.first, worldsim::JsonValue(kv.second)});
    return worldsim::JsonValue(std::move(obj));
}

inline worldsim::JsonValue lonLatToJson(const vector_regions::LonLat& p) {
    worldsim::JsonArray a;
    a.push_back(worldsim::JsonValue(p.lon));
    a.push_back(worldsim::JsonValue(p.lat));
    return worldsim::JsonValue(std::move(a));
}

inline vector_regions::LonLat lonLatFromJson(const worldsim::JsonValue& v) {
    if (!v.is_array() || v.as_array().size() < 2) {
        throw std::invalid_argument("lon/lat point must be [lon,lat]");
    }
    const auto& a = v.as_array();
    return vector_regions::LonLat{a[0].as_number(), a[1].as_number()};
}

inline worldsim::JsonValue polygonToJson(const std::vector<vector_regions::PolygonPiece>& pieces) {
    worldsim::JsonArray piecesArr;
    for (const auto& piece : pieces) {
        worldsim::JsonArray pieceArr;
        for (const auto& ring : piece) {
            worldsim::JsonArray ringArr;
            for (const auto& pt : ring) ringArr.push_back(lonLatToJson(pt));
            pieceArr.push_back(worldsim::JsonValue(std::move(ringArr)));
        }
        piecesArr.push_back(worldsim::JsonValue(std::move(pieceArr)));
    }
    return worldsim::JsonValue(std::move(piecesArr));
}

inline std::vector<vector_regions::PolygonPiece> polygonFromJson(const worldsim::JsonValue& v) {
    std::vector<vector_regions::PolygonPiece> pieces;
    if (!v.is_array()) return pieces;
    for (const auto& pieceV : v.as_array()) {
        vector_regions::PolygonPiece piece;
        if (!pieceV.is_array()) { pieces.push_back(std::move(piece)); continue; }
        for (const auto& ringV : pieceV.as_array()) {
            vector_regions::Ring ring;
            if (ringV.is_array()) {
                for (const auto& ptV : ringV.as_array()) ring.push_back(lonLatFromJson(ptV));
            }
            piece.push_back(std::move(ring));
        }
        pieces.push_back(std::move(piece));
    }
    return pieces;
}

inline worldsim::JsonValue validateToJson(const vector_regions::ValidationReport& r) {
    worldsim::JsonObject o;
    o.push_back({"ok", worldsim::JsonValue(r.ok)});
    o.push_back({"n_domains", worldsim::JsonValue(r.n_domains)});
    o.push_back({"n_edges", worldsim::JsonValue(r.n_edges)});
    o.push_back({"area_sum_m2", worldsim::JsonValue(r.area_sum_m2)});
    o.push_back({"sphere_area_m2", worldsim::JsonValue(r.sphere_area_m2)});
    o.push_back({"area_rel_error", worldsim::JsonValue(r.area_rel_error)});
    o.push_back({"ids_ok", worldsim::JsonValue(r.ids_ok)});
    o.push_back({"coords_ok", worldsim::JsonValue(r.coords_ok)});
    o.push_back({"neighbors_symmetric", worldsim::JsonValue(r.neighbors_symmetric)});
    o.push_back({"edge_orientation_ok", worldsim::JsonValue(r.edge_orientation_ok)});
    o.push_back({"edges_match_cells", worldsim::JsonValue(r.edges_match_cells)});
    o.push_back({"lengths_ok", worldsim::JsonValue(r.lengths_ok)});
    worldsim::JsonArray errs;
    for (const auto& e : r.errors) errs.push_back(worldsim::JsonValue(e));
    o.push_back({"errors", worldsim::JsonValue(std::move(errs))});
    return worldsim::JsonValue(std::move(o));
}

} // namespace detail

inline worldsim::JsonValue toJson(const vector_regions::DomainGraph& graph, bool include_polygons = true) {
    worldsim::JsonArray domains;
    for (const auto& d : graph.domains) {
        worldsim::JsonObject item;
        item.push_back({"id", worldsim::JsonValue(d.id)});
        worldsim::JsonObject centroid;
        centroid.push_back({"lon", worldsim::JsonValue(d.centroid_lon)});
        centroid.push_back({"lat", worldsim::JsonValue(d.centroid_lat)});
        item.push_back({"centroid", worldsim::JsonValue(std::move(centroid))});
        item.push_back({"area_m2", worldsim::JsonValue(d.area_m2)});
        item.push_back({"kind", worldsim::JsonValue(d.kind)});
        worldsim::JsonObject elev;
        elev.push_back({"min", d.elevation_min_m.has_value() ? worldsim::JsonValue(*d.elevation_min_m) : worldsim::JsonValue(nullptr)});
        elev.push_back({"max", d.elevation_max_m.has_value() ? worldsim::JsonValue(*d.elevation_max_m) : worldsim::JsonValue(nullptr)});
        elev.push_back({"mean", d.elevation_mean_m.has_value() ? worldsim::JsonValue(*d.elevation_mean_m) : worldsim::JsonValue(nullptr)});
        item.push_back({"elevation_m", worldsim::JsonValue(std::move(elev))});
        item.push_back({"landform_class", d.landform_class.has_value() ? worldsim::JsonValue(*d.landform_class) : worldsim::JsonValue(nullptr)});
        item.push_back({"is_water", d.is_water.has_value() ? worldsim::JsonValue(*d.is_water) : worldsim::JsonValue(nullptr)});
        item.push_back({"internal_water", worldsim::JsonValue(d.internal_water)});
        worldsim::JsonArray iwc;
        for (const auto& cell : d.internal_water_cells) {
            worldsim::JsonArray pair;
            pair.push_back(worldsim::JsonValue(cell.first));
            pair.push_back(worldsim::JsonValue(cell.second));
            iwc.push_back(worldsim::JsonValue(std::move(pair)));
        }
        item.push_back({"internal_water_cells", worldsim::JsonValue(std::move(iwc))});
        worldsim::JsonArray neigh;
        for (int n : d.neighbors) neigh.push_back(worldsim::JsonValue(n));
        item.push_back({"neighbors", worldsim::JsonValue(std::move(neigh))});
        if (d.representative_xyz.has_value()) {
            worldsim::JsonArray xyz;
            xyz.push_back(worldsim::JsonValue(d.representative_xyz->x));
            xyz.push_back(worldsim::JsonValue(d.representative_xyz->y));
            xyz.push_back(worldsim::JsonValue(d.representative_xyz->z));
            item.push_back({"representative_xyz", worldsim::JsonValue(std::move(xyz))});
        }
        if (include_polygons) {
            item.push_back({"polygon", detail::polygonToJson(d.polygon)});
        }
        domains.push_back(worldsim::JsonValue(std::move(item)));
    }

    worldsim::JsonArray edges;
    for (const auto& e : graph.edges) {
        worldsim::JsonObject item;
        item.push_back({"a", worldsim::JsonValue(e.a)});
        item.push_back({"b", worldsim::JsonValue(e.b)});
        item.push_back({"length_m", worldsim::JsonValue(e.length_m)});
        item.push_back({"shared_length_m", worldsim::JsonValue(e.shared_length_m)});
        if (e.normal_azimuth_deg_a_to_b.has_value())
            item.push_back({"normal_azimuth_deg_a_to_b", worldsim::JsonValue(*e.normal_azimuth_deg_a_to_b)});
        else
            item.push_back({"normal_azimuth_deg_a_to_b", worldsim::JsonValue(nullptr)});
        item.push_back({"kind", worldsim::JsonValue(e.kind)});
        edges.push_back(worldsim::JsonValue(std::move(item)));
    }

    worldsim::JsonObject root;
    root.push_back({"schema", worldsim::JsonValue(std::string(VECTOR_REGIONS_SCHEMA))});
    root.push_back({"version", worldsim::JsonValue(VECTOR_REGIONS_SCHEMA_VERSION)});
    root.push_back({"strategy", worldsim::JsonValue(graph.strategy.empty() ? std::string(VECTOR_REGIONS_DEFAULT_STRATEGY) : graph.strategy)});
    root.push_back({"radius_m", worldsim::JsonValue(graph.radius_m)});
    root.push_back({"domains", worldsim::JsonValue(std::move(domains))});
    root.push_back({"edges", worldsim::JsonValue(std::move(edges))});
    root.push_back({"anchors", detail::stringMapToJson(graph.anchors)});
    root.push_back({"provenance", detail::stringMapToJson(graph.provenance)});
    root.push_back({"validate", detail::validateToJson(graph.validate())});
    root.push_back({"params", detail::stringMapToJson(graph.params)});
    return worldsim::JsonValue(std::move(root));
}

inline vector_regions::DomainGraph fromJson(const worldsim::JsonValue& data) {
    if (!data.is_object()) throw std::invalid_argument("vector-regions schema: root must be object");
    const auto* schema = data.find("schema");
    if (!schema || !schema->is_string() || schema->as_string() != VECTOR_REGIONS_SCHEMA) {
        throw std::invalid_argument(std::string("schema must be '") + VECTOR_REGIONS_SCHEMA + "'");
    }
    const auto* version = data.find("version");
    const int ver = version ? static_cast<int>(version->as_number(-1)) : -1;
    if (ver != VECTOR_REGIONS_SCHEMA_VERSION) {
        throw std::invalid_argument("version must be 1");
    }

    vector_regions::DomainGraph g;
    const auto* radius = data.find("radius_m");
    if (!radius || !radius->is_number()) throw std::invalid_argument("radius_m must be number");
    g.radius_m = radius->as_number();
    const auto* strategy = data.find("strategy");
    g.strategy = (strategy && strategy->is_string()) ? strategy->as_string() : std::string(VECTOR_REGIONS_DEFAULT_STRATEGY);

    const auto* domains = data.find("domains");
    if (domains && domains->is_array()) {
        for (const auto& raw : domains->as_array()) {
            if (!raw.is_object()) continue;
            vector_regions::Domain d;
            d.id = static_cast<int>(raw.get("id", worldsim::JsonValue(0)).as_number(0));
            const auto& c = raw.get("centroid", worldsim::JsonValue(worldsim::JsonObject{}));
            if (c.is_object()) {
                d.centroid_lon = c.get("lon", worldsim::JsonValue(0.0)).as_number(0.0);
                d.centroid_lat = c.get("lat", worldsim::JsonValue(0.0)).as_number(0.0);
            }
            d.area_m2 = raw.get("area_m2", worldsim::JsonValue(0.0)).as_number(0.0);
            d.kind = raw.get("kind", worldsim::JsonValue("unknown")).is_string() ? raw.get("kind").as_string() : std::string("unknown");
            const auto& elev = raw.get("elevation_m", worldsim::JsonValue(worldsim::JsonObject{}));
            if (elev.is_object()) {
                const auto* emin = elev.find("min");
                const auto* emax = elev.find("max");
                const auto* emean = elev.find("mean");
                if (emin && emin->is_number()) d.elevation_min_m = emin->as_number();
                if (emax && emax->is_number()) d.elevation_max_m = emax->as_number();
                if (emean && emean->is_number()) d.elevation_mean_m = emean->as_number();
            }
            const auto* lc = raw.find("landform_class");
            if (lc && lc->is_number()) d.landform_class = static_cast<int>(lc->as_number());
            const auto* iw = raw.find("is_water");
            if (iw && iw->is_bool()) d.is_water = iw->as_bool();
            else if (iw && iw->is_number()) d.is_water = (iw->as_number() != 0.0);
            const auto* internalWater = raw.find("internal_water");
            if (internalWater && internalWater->is_bool()) d.internal_water = internalWater->as_bool();
            else if (internalWater && internalWater->is_number()) d.internal_water = (internalWater->as_number() != 0.0);
            const auto* iwc = raw.find("internal_water_cells");
            if (iwc && iwc->is_array()) {
                for (const auto& cell : iwc->as_array()) {
                    if (cell.is_array() && cell.as_array().size() >= 2) {
                        d.internal_water_cells.emplace_back(
                            static_cast<int>(cell.as_array()[0].as_number()),
                            static_cast<int>(cell.as_array()[1].as_number()));
                    }
                }
            }
            const auto* neigh = raw.find("neighbors");
            if (neigh && neigh->is_array()) {
                for (const auto& nv : neigh->as_array()) d.neighbors.push_back(static_cast<int>(nv.as_number()));
            }
            const auto* rxyz = raw.find("representative_xyz");
            if (rxyz && rxyz->is_array() && rxyz->as_array().size() >= 3) {
                const auto& a = rxyz->as_array();
                d.representative_xyz = climate::Vec3{a[0].as_number(), a[1].as_number(), a[2].as_number()};
            }
            const auto* poly = raw.find("polygon");
            if (poly) d.polygon = detail::polygonFromJson(*poly);
            // missing polygon -> empty (default)
            g.domains.push_back(std::move(d));
        }
    }

    const auto* edges = data.find("edges");
    if (edges && edges->is_array()) {
        for (const auto& raw : edges->as_array()) {
            if (!raw.is_object()) continue;
            vector_regions::BoundaryEdge e;
            e.a = static_cast<int>(raw.get("a", worldsim::JsonValue(0)).as_number(0));
            e.b = static_cast<int>(raw.get("b", worldsim::JsonValue(0)).as_number(0));
            e.length_m = raw.get("length_m", worldsim::JsonValue(0.0)).as_number(0.0);
            e.shared_length_m = raw.get("shared_length_m", worldsim::JsonValue(0.0)).as_number(0.0);
            const auto* az = raw.find("normal_azimuth_deg_a_to_b");
            if (az && az->is_number()) e.normal_azimuth_deg_a_to_b = az->as_number();
            e.kind = raw.get("kind", worldsim::JsonValue("internal")).is_string() ? raw.get("kind").as_string() : std::string("internal");
            g.edges.push_back(std::move(e));
        }
    }

    // params/anchors/provenance: top-level preferred, fallback to params.* as Python.
    const auto* params = data.find("params");
    g.params = params ? detail::stringMapFromJson(*params) : std::map<std::string, std::string>{};
    const auto* anchors = data.find("anchors");
    if (anchors) g.anchors = detail::stringMapFromJson(*anchors);
    else {
        auto it = g.params.find("anchors");
        (void)it; // params is string->string in C++; no nested anchors. Keep empty.
    }
    const auto* provenance = data.find("provenance");
    if (provenance) g.provenance = detail::stringMapFromJson(*provenance);
    else {
        auto it = g.params.find("provenance");
        (void)it;
    }
    return g;
}

} // namespace riftfall::sgm::exporters
