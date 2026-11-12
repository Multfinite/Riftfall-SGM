#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/topology.hpp"

#include <nlohmann/json.hpp>

#include <string>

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

} // namespace riftfall::sgm
