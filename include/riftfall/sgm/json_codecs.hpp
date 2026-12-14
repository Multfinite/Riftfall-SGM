#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/topology.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace riftfall::sgm {

using namespace riftfall::contracts;

inline nlohmann::json entity_ref_to_json(const EntityRef& ref) {
    return nlohmann::json{
        {"serviceId", ref.serviceId},
        {"domainId", ref.domainId},
        {"flags", ref.flags},
        {"ecsId", ref.ecsId},
        {"ref", to_canonical_string(ref)},
        {"shortRef", to_short_string(ref)},
    };
}

inline EntityRef entity_ref_from_json(const nlohmann::json& j) {
    EntityRef ref{};
    ref.serviceId = j.at("serviceId").get<std::uint16_t>();
    ref.domainId = j.at("domainId").get<std::uint16_t>();
    ref.flags = j.value("flags", 0U);
    ref.ecsId = j.at("ecsId").get<std::uint64_t>();
    return ref;
}

inline WorldTopologyProfile parse_topology_profile(const std::string& s) {
    if (s == "TORUS") {
        return WorldTopologyProfile::Torus;
    }
    if (s == "BOUNDED_BOX") {
        return WorldTopologyProfile::BoundedBox;
    }
    if (s == "ENDLESS_PLANE") {
        return WorldTopologyProfile::EndlessPlane;
    }
    return WorldTopologyProfile::CylinderAntipodal1B;
}

inline WorldClimateModel parse_climate_model(const std::string& s) {
    if (s == "SUBTERRANEAN_ISOLATED") {
        return WorldClimateModel::SubterraneanIsolated;
    }
    if (s == "STATIC_EXTREME") {
        return WorldClimateModel::StaticExtreme;
    }
    if (s == "VACUUM") {
        return WorldClimateModel::Vacuum;
    }
    return WorldClimateModel::PlanetaryBaroclinic3L;
}

inline nlohmann::json world_clock_to_json(const WorldClockState& c) {
    return nlohmann::json{
        {"worldTimeTicks", c.worldTimeTicks},
        {"ticksPerDay", c.ticksPerDay},
        {"daysPerYear", c.daysPerYear},
        {"dayOfYear", c.dayOfYear},
        {"year", c.year},
        {"season", season_name(c.season)},
    };
}

inline nlohmann::json world_summary_to_json(const WorldRecord& w) {
    return nlohmann::json{
        {"worldId", w.passport.worldId},
        {"name", w.passport.name},
        {"worldRef", to_canonical_string(w.passport.ref)},
        {"widthChunks", w.passport.widthChunks},
        {"heightChunks", w.passport.heightChunks},
        {"widthBlocks", w.passport.width_blocks()},
        {"heightBlocks", w.passport.height_blocks()},
        {"topologyProfile", topology_profile_name(w.passport.topologyProfile)},
        {"climateModel", climate_model_name(w.passport.climateModel)},
        {"baseSurfaceY", w.passport.baseSurfaceY},
        {"worldSeed", w.passport.worldSeed},
        {"clock", world_clock_to_json(w.clock)},
        {"nodeCount", w.nodeRefs.size()},
        {"edgeCount", w.edges.size()},
        {"polygonCount", w.polygons.size()},
        {"corridorCount", w.corridors.size()},
        {"excessCount", w.excessMarkers.size()},
    };
}

inline nlohmann::json chunk_build_plan_to_json(const ChunkBuildPlan& plan) {
    nlohmann::json districts = nlohmann::json::array();
    for (const auto& d : plan.districts) {
        districts.push_back(nlohmann::json{
            {"ref", to_canonical_string(d.ref)},
            {"kind", d.kind},
            {"name", d.name},
            {"priority", d.priority},
            {"yMin", d.yMin},
            {"yMax", d.yMax},
        });
    }

    nlohmann::json corridors = nlohmann::json::array();
    for (const auto& c : plan.corridors) {
        corridors.push_back(nlohmann::json{
            {"ref", to_canonical_string(c.ref)},
            {"kind", corridor_kind_name(c.kind)},
            {"medium", medium_type_name(c.medium)},
            {"halfWidth", c.halfWidth},
            {"deckY", c.deckY},
        });
    }

    nlohmann::json excesses = nlohmann::json::array();
    for (const auto& e : plan.excessMarkers) {
        excesses.push_back(nlohmann::json{
            {"excessId", e.excessId},
            {"pattern", e.pattern},
            {"reasonCode", e.reasonCode},
            {"x", e.x},
            {"y", e.y},
            {"z", e.z},
        });
    }

    nlohmann::json anchors = nlohmann::json::array();
    for (const auto& a : plan.networkAnchors) {
        anchors.push_back(nlohmann::json{
            {"anchorId", a.anchorId},
            {"networkKind", a.networkKind},
            {"x", a.x},
            {"y", a.y},
            {"z", a.z},
        });
    }

    return nlohmann::json{
        {"abiVersion", plan.abiVersion},
        {"worldId", plan.worldId},
        {"worldRef", to_canonical_string(plan.worldRef)},
        {"cx", plan.cx},
        {"cz", plan.cz},
        {"foldedCx", plan.foldedCx},
        {"topologyProfile", topology_profile_name(plan.topologyProfile)},
        {"baseSurfaceY", plan.baseSurfaceY},
        {"cityStyle", plan.cityStyle},
        {"districts", districts},
        {"corridors", corridors},
        {"excessMarkers", excesses},
        {"networkAnchors", anchors},
    };
}

inline nlohmann::json point_query_to_json(const PointQueryResult& q) {
    nlohmann::json hits = nlohmann::json::array();
    for (const auto& h : q.hits) {
        hits.push_back(nlohmann::json{
            {"ref", to_canonical_string(h.ref)},
            {"shortRef", to_short_string(h.ref)},
            {"name", h.name},
            {"kind", h.kind},
            {"medium", medium_type_name(h.medium)},
            {"priority", h.priority},
            {"yMin", h.yMin},
            {"yMax", h.yMax},
            {"subterranean", h.subterranean},
        });
    }
    nlohmann::json out{
        {"worldId", q.worldId},
        {"inputX", q.inputX},
        {"foldedX", q.foldedX},
        {"y", q.y},
        {"z", q.z},
        {"outOfBoundsZ", q.outOfBoundsZ},
        {"nearPolarEdge", q.nearPolarEdge},
        {"antipodalX", q.antipodalX},
        {"antipodalZ", q.antipodalZ},
        {"hits", hits},
    };
    if (q.dominant) {
        out["dominant"] = nlohmann::json{
            {"ref", to_canonical_string(q.dominant->ref)},
            {"shortRef", to_short_string(q.dominant->ref)},
            {"name", q.dominant->name},
            {"kind", q.dominant->kind},
            {"medium", medium_type_name(q.dominant->medium)},
            {"priority", q.dominant->priority},
            {"yMin", q.dominant->yMin},
            {"yMax", q.dominant->yMax},
            {"subterranean", q.dominant->subterranean},
        };
    } else {
        out["dominant"] = nullptr;
    }
    return out;
}

inline nlohmann::json topology_graph_to_json(const SgmUniverse& uni, const WorldRecord& w) {
    nlohmann::json nodes = nlohmann::json::array();
    for (const auto& ref : w.nodeRefs) {
        const auto* n = uni.find_node(ref);
        if (!n) {
            continue;
        }
        nodes.push_back(nlohmann::json{
            {"ref", to_canonical_string(n->ref)},
            {"shortRef", to_short_string(n->ref)},
            {"parentRef", n->parentRef.is_valid() ? to_canonical_string(n->parentRef) : ""},
            {"level", static_cast<int>(n->level)},
            {"kind", n->kind},
            {"name", n->name},
            {"medium", medium_type_name(n->medium)},
            {"yMin", n->yMin},
            {"yMax", n->yMax},
            {"priority", n->priority},
            {"cityStyle", n->cityStyle},
            {"centerX", n->centerX},
            {"centerZ", n->centerZ},
        });
    }

    nlohmann::json edges = nlohmann::json::array();
    for (const auto& e : w.edges) {
        edges.push_back(nlohmann::json{
            {"fromRef", to_canonical_string(e.fromRef)},
            {"toRef", to_canonical_string(e.toRef)},
            {"medium", medium_type_name(e.medium)},
            {"travelCost", e.travelCost},
            {"bidirectional", e.bidirectional},
            {"antipodalPole", e.antipodalPole},
            {"label", e.label},
        });
    }

    return nlohmann::json{
        {"world", world_summary_to_json(w)},
        {"nodes", nodes},
        {"edges", edges},
    };
}

inline nlohmann::json polygons_to_json(const WorldRecord& w) {
    nlohmann::json polys = nlohmann::json::array();
    for (const auto& p : w.polygons) {
        nlohmann::json verts = nlohmann::json::array();
        for (const auto& v : p.vertices) {
            verts.push_back(nlohmann::json::array({v.x, v.z}));
        }
        nlohmann::json obj{
            {"ref", to_canonical_string(p.ref)},
            {"shortRef", to_short_string(p.ref)},
            {"name", p.name},
            {"kind", polygon_kind_name(p.kind)},
            {"medium", medium_type_name(p.medium)},
            {"priority", p.priority},
            {"yMin", p.yMin},
            {"yMax", p.yMax},
            {"blendThickness", p.blendThickness},
            {"cityStyle", p.cityStyle},
            {"crossesSeam", p.crossesSeam},
            {"vertices", verts},
        };
        if (p.subterranean) {
            nlohmann::json links = nlohmann::json::array();
            for (const auto& l : p.subterranean->ventilationLinks) {
                links.push_back(to_canonical_string(l));
            }
            obj["subterranean"] = nlohmann::json{
                {"tempDeltaDeciC", p.subterranean->tempDeltaDeciC},
                {"geothermalFlux", p.subterranean->geothermalFlux},
                {"humidityPct", p.subterranean->humidityPct},
                {"gasType", p.subterranean->gasType},
                {"ventilationLinks", links},
            };
        }
        polys.push_back(std::move(obj));
    }

    nlohmann::json corridors = nlohmann::json::array();
    for (const auto& c : w.corridors) {
        nlohmann::json pts = nlohmann::json::array();
        for (const auto& pt : c.points) {
            pts.push_back(nlohmann::json::array({pt.x, pt.z}));
        }
        corridors.push_back(nlohmann::json{
            {"ref", to_canonical_string(c.ref)},
            {"shortRef", to_short_string(c.ref)},
            {"name", c.name},
            {"kind", corridor_kind_name(c.kind)},
            {"medium", medium_type_name(c.medium)},
            {"halfWidth", c.halfWidth},
            {"deckY", c.deckY},
            {"points", pts},
        });
    }

    nlohmann::json excesses = nlohmann::json::array();
    for (const auto& ex : w.excessMarkers) {
        nlohmann::json refs = nlohmann::json::array();
        for (const auto& r : ex.relatedRefs) {
            refs.push_back(to_canonical_string(r));
        }
        excesses.push_back(nlohmann::json{
            {"excessId", ex.excessId},
            {"pattern", ex.pattern},
            {"reasonCode", ex.reasonCode},
            {"summary", ex.summary},
            {"x", ex.x},
            {"y", ex.y},
            {"z", ex.z},
            {"relatedRefs", refs},
        });
    }

    return nlohmann::json{
        {"world", world_summary_to_json(w)},
        {"polygons", polys},
        {"corridors", corridors},
        {"excessMarkers", excesses},
    };
}

// --------------------------------------------------------------------------- //
// L1 import: public planet.topology-l1/1 document -> SgmUniverse (plan P2).
// Fresh EntityRefs are allocated; document string refs are remapped.
// --------------------------------------------------------------------------- //
inline bool parse_medium_name_l1(const std::string& s, MediumType& out) {
    if (s == "LAND") { out = MediumType::Land; return true; }
    if (s == "WATER_SURFACE") { out = MediumType::WaterSurface; return true; }
    if (s == "ROAD") { out = MediumType::Road; return true; }
    if (s == "SUBTERRANEAN") { out = MediumType::Subterranean; return true; }
    if (s == "PORTAL") { out = MediumType::Portal; return true; }
    return false;
}

inline bool parse_polygon_kind_l1(const std::string& s, PolygonKind& out) {
    if (s == "CONTINENT") { out = PolygonKind::Continent; return true; }
    if (s == "OCEAN_BASIN") { out = PolygonKind::OceanBasin; return true; }
    if (s == "MOUNTAIN_RANGE") { out = PolygonKind::MountainRange; return true; }
    if (s == "CLIMATE_BELT") { out = PolygonKind::ClimateBelt; return true; }
    if (s == "SETTLEMENT") { out = PolygonKind::Settlement; return true; }
    if (s == "DISTRICT") { out = PolygonKind::District; return true; }
    if (s == "ANOMALY_ZONE") { out = PolygonKind::AnomalyZone; return true; }
    if (s == "SUBTERRANEAN_BIOME") { out = PolygonKind::SubterraneanBiome; return true; }
    return false;
}

inline bool parse_corridor_kind_l1(const std::string& s, CorridorKind& out) {
    if (s == "ROAD") { out = CorridorKind::Road; return true; }
    if (s == "HIGHWAY") { out = CorridorKind::Highway; return true; }
    if (s == "RIVER") { out = CorridorKind::River; return true; }
    if (s == "SUBWAY") { out = CorridorKind::Subway; return true; }
    if (s == "TUNNEL") { out = CorridorKind::Tunnel; return true; }
    if (s == "BRIDGE") { out = CorridorKind::Bridge; return true; }
    return false;
}

inline bool import_topology_document(SgmUniverse& uni, const nlohmann::json& doc,
                                     std::string& outError) {
    outError.clear();
    if (!doc.is_object()) { outError = "L1 document must be an object"; return false; }
    if (doc.contains("schema") && doc.at("schema").get<std::string>() != "planet.topology-l1/1") {
        outError = "unsupported schema for L1 import";
        return false;
    }
    const std::string worldId = doc.value("worldId", std::string{});
    if (worldId.empty()) { outError = "worldId is required"; return false; }
    if (uni.find_world(worldId) != nullptr) { outError = "world already exists: " + worldId; return false; }
    if (!doc.contains("nodes") || !doc.at("nodes").is_array() || doc.at("nodes").empty()) {
        outError = "nodes must be a non-empty array";
        return false;
    }

    // Pre-validate nodes/polygons/corridors/edges before mutating the universe.
    std::vector<std::string> refs;
    std::map<std::string, int> level_by_ref;
    for (const auto& nj : doc.at("nodes")) {
        const std::string ref = nj.value("ref", std::string{});
        if (ref.empty() || level_by_ref.count(ref)) {
            outError = "duplicate/missing node ref: " + ref;
            return false;
        }
        const int level = nj.value("level", 0);
        if (level < 1 || level > 5) { outError = "bad level for node " + ref; return false; }
        MediumType med{};
        if (!parse_medium_name_l1(nj.value("medium", std::string{"LAND"}), med)) {
            outError = "bad medium for node " + ref;
            return false;
        }
        level_by_ref[ref] = level;
        refs.push_back(ref);
    }
    for (const auto& nj : doc.at("nodes")) {
        const std::string par = nj.value("parentRef", std::string{});
        if (!par.empty()) {
            const auto it = level_by_ref.find(par);
            if (it == level_by_ref.end()) { outError = "missing parent " + par; return false; }
            if (!(it->second < nj.value("level", 0))) {
                outError = "level does not rise at " + nj.value("ref", std::string{});
                return false;
            }
        }
    }
    if (doc.contains("polygons")) {
        for (const auto& pj : doc.at("polygons")) {
            PolygonKind pk{};
            if (!level_by_ref.count(pj.value("ref", std::string{})) ||
                !parse_polygon_kind_l1(pj.value("kind", std::string{}), pk)) {
                outError = "bad polygon ref/kind";
                return false;
            }
        }
    }
    if (doc.contains("corridors")) {
        for (const auto& cj : doc.at("corridors")) {
            CorridorKind ck{};
            if (!level_by_ref.count(cj.value("ref", std::string{})) ||
                !parse_corridor_kind_l1(cj.value("kind", std::string{}), ck)) {
                outError = "bad corridor ref/kind";
                return false;
            }
        }
    }
    if (doc.contains("edges")) {
        for (const auto& ej : doc.at("edges")) {
            if (!level_by_ref.count(ej.value("fromRef", std::string{})) ||
                !level_by_ref.count(ej.value("toRef", std::string{}))) {
                outError = "edge references unknown node";
                return false;
            }
            MediumType med{};
            if (!parse_medium_name_l1(ej.value("medium", std::string{"LAND"}), med)) {
                outError = "bad edge medium";
                return false;
            }
        }
    }

    WorldPassport pass{};
    pass.worldId = worldId;
    pass.name = doc.value("worldName", std::string{"Imported Planet"});
    pass.widthChunks = doc.value("widthChunks", 128U);
    pass.heightChunks = doc.value("heightChunks", 64U);
    pass.topologyProfile = parse_topology_profile(doc.value("topologyProfile", std::string{"CYLINDER_ANTIPODAL_1B"}));
    pass.climateModel = WorldClimateModel::PlanetaryBaroclinic3L;
    pass.baseSurfaceY = static_cast<std::int16_t>(doc.value("baseSurfaceY", 68));
    pass.worldSeed = doc.value("seed", 0ULL);
    WorldRecord& w = uni.add_empty_world(pass, WorldClockState{});

    std::vector<const nlohmann::json*> order;
    order.reserve(doc.at("nodes").size());
    for (const auto& nj : doc.at("nodes")) order.push_back(&nj);
    std::stable_sort(order.begin(), order.end(),
                     [](const nlohmann::json* a, const nlohmann::json* b) {
                         return a->value("level", 0) < b->value("level", 0);
                     });

    std::map<std::string, EntityRef> remap;
    for (const auto* njp : order) {
        const auto& nj = *njp;
        MediumType med{MediumType::Land};
        parse_medium_name_l1(nj.value("medium", std::string{"LAND"}), med);
        const std::string par = nj.value("parentRef", std::string{});
        std::optional<EntityRef> parentRef;
        if (!par.empty()) parentRef = remap.at(par);
        const std::string kind = nj.value("kind", std::string{"NODE"});
        const DomainId domain = (kind == "WORLD") ? DomainId::Planet : DomainId::Topo;
        const EntityRef ref = uni.add_topo_node(
            w, parentRef, static_cast<TopologyLevel>(nj.value("level", 1)), domain, kind,
            nj.value("name", kind), med,
            static_cast<std::int16_t>(nj.value("yMin", -64)),
            static_cast<std::int16_t>(nj.value("yMax", 320)),
            static_cast<std::uint16_t>(nj.value("priority", 0)),
            nj.value("cityStyle", std::string{"wilderness"}),
            nj.value("centerX", 0), nj.value("centerZ", 0));
        remap[nj.value("ref", std::string{})] = ref;
        if (kind == "WORLD") w.passport.ref = ref;
    }

    if (doc.contains("polygons")) {
        for (const auto& pj : doc.at("polygons")) {
            PolygonVolume3D poly{};
            poly.ref = remap.at(pj.at("ref").get<std::string>());
            poly.name = pj.value("name", std::string{});
            parse_polygon_kind_l1(pj.at("kind").get<std::string>(), poly.kind);
            MediumType med{MediumType::Land};
            parse_medium_name_l1(pj.value("medium", std::string{"LAND"}), med);
            poly.medium = med;
            poly.priority = static_cast<std::uint16_t>(pj.value("priority", 0));
            poly.yMin = static_cast<std::int16_t>(pj.value("yMin", -64));
            poly.yMax = static_cast<std::int16_t>(pj.value("yMax", 320));
            poly.blendThickness = static_cast<std::uint16_t>(pj.value("blendThickness", 4));
            poly.cityStyle = pj.value("cityStyle", std::string{"wilderness"});
            poly.crossesSeam = pj.value("crossesSeam", false);
            for (const auto& v : pj.value("vertices", nlohmann::json::array())) {
                poly.vertices.push_back(ShmVertex2i{v.at(0).get<std::int32_t>(), v.at(1).get<std::int32_t>()});
            }
            w.polygons.push_back(std::move(poly));
        }
    }
    if (doc.contains("corridors")) {
        for (const auto& cj : doc.at("corridors")) {
            CorridorSpline cor{};
            cor.ref = remap.at(cj.at("ref").get<std::string>());
            cor.name = cj.value("name", std::string{});
            parse_corridor_kind_l1(cj.at("kind").get<std::string>(), cor.kind);
            MediumType med{MediumType::Land};
            parse_medium_name_l1(cj.value("medium", std::string{"LAND"}), med);
            cor.medium = med;
            cor.halfWidth = static_cast<std::uint16_t>(cj.value("halfWidth", 4));
            cor.deckY = static_cast<std::int16_t>(cj.value("deckY", 64));
            for (const auto& pt : cj.value("points", nlohmann::json::array())) {
                cor.points.push_back(ShmVertex2i{pt.at(0).get<std::int32_t>(), pt.at(1).get<std::int32_t>()});
            }
            w.corridors.push_back(std::move(cor));
        }
    }
    if (doc.contains("edges")) {
        for (const auto& ej : doc.at("edges")) {
            MediumType med{MediumType::Land};
            parse_medium_name_l1(ej.value("medium", std::string{"LAND"}), med);
            w.edges.push_back(ConnectsEdge{
                remap.at(ej.at("fromRef").get<std::string>()),
                remap.at(ej.at("toRef").get<std::string>()),
                med,
                static_cast<float>(ej.value("travelCost", 1.0)),
                ej.value("bidirectional", true),
                ej.value("antipodalPole", false),
                ej.value("label", std::string{}),
            });
        }
    }

    const auto rep = uni.validate_world(worldId);
    if (!rep.ok) {
        outError = "imported world failed validation: " +
                   (rep.errors.empty() ? std::string{} : rep.errors.front());
        return false;
    }
    return true;
}

} // namespace riftfall::sgm
