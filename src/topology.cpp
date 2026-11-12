#include "riftfall/sgm/topology.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace riftfall::sgm {

namespace {

double polygon_signed_area_2(const std::vector<ShmVertex2i>& v) noexcept {
    if (v.size() < 3) {
        return 0.0;
    }
    double sum = 0.0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const auto& a = v[i];
        const auto& b = v[(i + 1) % v.size()];
        sum += static_cast<double>(a.x) * static_cast<double>(b.z) -
               static_cast<double>(b.x) * static_cast<double>(a.z);
    }
    return sum;
}

void compute_bounds(const std::vector<ShmVertex2i>& verts, std::int32_t& minX, std::int32_t& minZ,
                    std::int32_t& maxX, std::int32_t& maxZ) noexcept {
    minX = std::numeric_limits<std::int32_t>::max();
    minZ = std::numeric_limits<std::int32_t>::max();
    maxX = std::numeric_limits<std::int32_t>::min();
    maxZ = std::numeric_limits<std::int32_t>::min();
    for (const auto& p : verts) {
        minX = std::min(minX, p.x);
        minZ = std::min(minZ, p.z);
        maxX = std::max(maxX, p.x);
        maxZ = std::max(maxZ, p.z);
    }
}

bool aabb_overlap(std::int32_t ax0, std::int32_t az0, std::int32_t ax1, std::int32_t az1,
                  std::int32_t bx0, std::int32_t bz0, std::int32_t bx1, std::int32_t bz1) noexcept {
    return !(ax1 < bx0 || ax0 > bx1 || az1 < bz0 || az0 > bz1);
}

bool point_in_poly_world(std::int32_t x, std::int32_t y, std::int32_t z, const PolygonVolume3D& poly,
                         std::int32_t widthBlocks, bool cyclicX) noexcept {
    if (y < poly.yMin || y > poly.yMax || poly.vertices.size() < 3) {
        return false;
    }
    std::int32_t minX{}, minZ{}, maxX{}, maxZ{};
    compute_bounds(poly.vertices, minX, minZ, maxX, maxZ);
    if (z < minZ || z > maxZ) {
        return false;
    }
    const auto* v = poly.vertices.data();
    const auto vc = static_cast<std::uint16_t>(poly.vertices.size());
    if (!cyclicX || widthBlocks <= 0) {
        if (x < minX || x > maxX) {
            return false;
        }
        return point_in_polygon_2d(x, z, v, vc);
    }
    const std::int32_t fx = fold_coord(x, widthBlocks);
    for (std::int32_t shift : {0, -widthBlocks, widthBlocks}) {
        const std::int32_t sx = fx + shift;
        if (sx >= minX && sx <= maxX && point_in_polygon_2d(sx, z, v, vc)) {
            return true;
        }
    }
    return false;
}

bool polygon_hits_chunk(const PolygonVolume3D& poly, std::int32_t cx0, std::int32_t cz0,
                        std::int32_t cx1, std::int32_t cz1, std::int32_t widthBlocks,
                        bool cyclicX) noexcept {
    if (poly.vertices.size() < 3) {
        return false;
    }
    std::int32_t minX{}, minZ{}, maxX{}, maxZ{};
    compute_bounds(poly.vertices, minX, minZ, maxX, maxZ);
    if (cz1 < minZ || cz0 > maxZ) {
        return false;
    }

    const std::array<std::int32_t, 3> shifts =
        (cyclicX && widthBlocks > 0) ? std::array<std::int32_t, 3>{0, -widthBlocks, widthBlocks}
                                     : std::array<std::int32_t, 3>{0, 0, 0};

    const std::size_t shiftCount = (cyclicX && widthBlocks > 0) ? 3U : 1U;
    for (std::size_t si = 0; si < shiftCount; ++si) {
        const std::int32_t s = shifts[si];
        if (!aabb_overlap(cx0 + s, cz0, cx1 + s, cz1, minX, minZ, maxX, maxZ)) {
            continue;
        }
        // Check chunk corners & center + polygon vertices inside chunk
        const std::array<ShmVertex2i, 5> probes{{
            {cx0 + s, cz0},
            {cx1 + s, cz0},
            {cx1 + s, cz1},
            {cx0 + s, cz1},
            {(cx0 + cx1) / 2 + s, (cz0 + cz1) / 2},
        }};
        for (const auto& pr : probes) {
            if (point_in_polygon_2d(pr.x, pr.z, poly.vertices.data(),
                                    static_cast<std::uint16_t>(poly.vertices.size()))) {
                return true;
            }
        }
        for (const auto& pv : poly.vertices) {
            if (pv.x >= cx0 + s && pv.x <= cx1 + s && pv.z >= cz0 && pv.z <= cz1) {
                return true;
            }
        }
    }
    return false;
}

double dist_sq_point_segment(double px, double pz, double ax, double az, double bx, double bz) {
    const double dx = bx - ax;
    const double dz = bz - az;
    const double len2 = dx * dx + dz * dz;
    if (len2 <= 1e-9) {
        const double ex = px - ax;
        const double ez = pz - az;
        return ex * ex + ez * ez;
    }
    double t = ((px - ax) * dx + (pz - az) * dz) / len2;
    t = std::clamp(t, 0.0, 1.0);
    const double cx = ax + t * dx;
    const double cz = az + t * dz;
    const double rx = px - cx;
    const double rz = pz - cz;
    return rx * rx + rz * rz;
}

bool corridor_hits_chunk(const CorridorSpline& c, std::int32_t cx0, std::int32_t cz0,
                         std::int32_t cx1, std::int32_t cz1, std::int32_t widthBlocks,
                         bool cyclicX) {
    if (c.points.size() < 2) {
        return false;
    }
    const double midZ = 0.5 * static_cast<double>(cz0 + cz1);
    const double radius = static_cast<double>(c.halfWidth) + 12.0;
    const double radius2 = radius * radius;
    const std::size_t shiftCount = (cyclicX && widthBlocks > 0) ? 3U : 1U;
    const std::array<std::int32_t, 3> shifts{0, -widthBlocks, widthBlocks};

    for (std::size_t si = 0; si < shiftCount; ++si) {
        const double midX = 0.5 * static_cast<double>(cx0 + cx1) + static_cast<double>(shifts[si]);
        for (std::size_t i = 0; i + 1 < c.points.size(); ++i) {
            const double d2 = dist_sq_point_segment(
                midX, midZ, static_cast<double>(c.points[i].x), static_cast<double>(c.points[i].z),
                static_cast<double>(c.points[i + 1].x), static_cast<double>(c.points[i + 1].z));
            if (d2 <= radius2) {
                return true;
            }
        }
    }
    return false;
}

Season season_for_day(std::uint32_t dayOfYear, std::uint32_t daysPerYear) noexcept {
    if (daysPerYear == 0) {
        return Season::Spring;
    }
    const std::uint32_t q = std::max<std::uint32_t>(1U, daysPerYear / 4U);
    const std::uint32_t d = dayOfYear % daysPerYear;
    if (d < q) {
        return Season::Spring;
    }
    if (d < 2U * q) {
        return Season::Summer;
    }
    if (d < 3U * q) {
        return Season::Autumn;
    }
    return Season::Winter;
}

} // namespace

std::string_view topology_profile_name(WorldTopologyProfile p) noexcept {
    switch (p) {
    case WorldTopologyProfile::CylinderAntipodal1B:
        return "CYLINDER_ANTIPODAL_1B";
    case WorldTopologyProfile::Torus:
        return "TORUS";
    case WorldTopologyProfile::BoundedBox:
        return "BOUNDED_BOX";
    case WorldTopologyProfile::EndlessPlane:
        return "ENDLESS_PLANE";
    }
    return "CYLINDER_ANTIPODAL_1B";
}

std::string_view climate_model_name(WorldClimateModel m) noexcept {
    switch (m) {
    case WorldClimateModel::PlanetaryBaroclinic3L:
        return "PLANETARY_BAROCLINIC_3L";
    case WorldClimateModel::SubterraneanIsolated:
        return "SUBTERRANEAN_ISOLATED";
    case WorldClimateModel::StaticExtreme:
        return "STATIC_EXTREME";
    case WorldClimateModel::Vacuum:
        return "VACUUM";
    }
    return "PLANETARY_BAROCLINIC_3L";
}

std::string_view medium_type_name(MediumType m) noexcept {
    switch (m) {
    case MediumType::Land:
        return "LAND";
    case MediumType::WaterSurface:
        return "WATER_SURFACE";
    case MediumType::Road:
        return "ROAD";
    case MediumType::Subterranean:
        return "SUBTERRANEAN";
    case MediumType::Portal:
        return "PORTAL";
    }
    return "LAND";
}

std::string_view polygon_kind_name(PolygonKind k) noexcept {
    switch (k) {
    case PolygonKind::Continent:
        return "CONTINENT";
    case PolygonKind::OceanBasin:
        return "OCEAN_BASIN";
    case PolygonKind::MountainRange:
        return "MOUNTAIN_RANGE";
    case PolygonKind::ClimateBelt:
        return "CLIMATE_BELT";
    case PolygonKind::Settlement:
        return "SETTLEMENT";
    case PolygonKind::District:
        return "DISTRICT";
    case PolygonKind::AnomalyZone:
        return "ANOMALY_ZONE";
    case PolygonKind::SubterraneanBiome:
        return "SUBTERRANEAN_BIOME";
    }
    return "CONTINENT";
}

std::string_view corridor_kind_name(CorridorKind k) noexcept {
    switch (k) {
    case CorridorKind::Road:
        return "ROAD";
    case CorridorKind::Highway:
        return "HIGHWAY";
    case CorridorKind::River:
        return "RIVER";
    case CorridorKind::Subway:
        return "SUBWAY";
    case CorridorKind::Tunnel:
        return "TUNNEL";
    case CorridorKind::Bridge:
        return "BRIDGE";
    }
    return "ROAD";
}

std::string_view season_name(Season s) noexcept {
    switch (s) {
    case Season::Spring:
        return "SPRING";
    case Season::Summer:
        return "SUMMER";
    case Season::Autumn:
        return "AUTUMN";
    case Season::Winter:
        return "WINTER";
    }
    return "SPRING";
}

SgmUniverse::SgmUniverse() {
    ecs_.component<EcsTopoMeta>();
    ecs_.component<EcsContainsRel>();
}

void SgmUniverse::clear() {
    worlds_.clear();
    denseSlots_.clear();
    ecs_ = flecs::world{};
    ecs_.component<EcsTopoMeta>();
    ecs_.component<EcsContainsRel>();
}

std::size_t SgmUniverse::flecs_entity_count() const noexcept {
    return static_cast<std::size_t>(ecs_.count<EcsTopoMeta>());
}

WorldRecord& SgmUniverse::add_empty_world(WorldPassport passport, WorldClockState clock) {
    worlds_.push_back(WorldRecord{std::move(passport), std::move(clock), {}, {}, {}, {}, {}, {}});
    return worlds_.back();
}

EntityRef SgmUniverse::add_topo_node(WorldRecord& world, std::optional<EntityRef> parentRef,
                                     TopologyLevel level, DomainId domain, std::string kind,
                                     std::string name, MediumType medium, std::int16_t yMin,
                                     std::int16_t yMax, std::uint16_t priority,
                                     std::string cityStyle, std::int32_t centerX,
                                     std::int32_t centerZ) {
    flecs::entity ent = ecs_.entity();
    const std::uint64_t rawId = static_cast<std::uint64_t>(ent.id());
    const EntityRef ref = EntityRef::from_flecs_raw(ServiceId::SGM, domain, rawId);

    const std::uint32_t idx = ref.index();
    if (idx >= denseSlots_.size()) {
        denseSlots_.resize(static_cast<std::size_t>(idx) + 1U);
    }

    TopoNode node{};
    node.ref = ref;
    node.parentRef = parentRef ? *parentRef : EntityRef{};
    node.level = level;
    node.kind = std::move(kind);
    node.name = std::move(name);
    node.medium = medium;
    node.yMin = yMin;
    node.yMax = yMax;
    node.priority = priority;
    node.cityStyle = std::move(cityStyle);
    node.centerX = centerX;
    node.centerZ = centerZ;

    denseSlots_[idx].generation = ref.generation();
    denseSlots_[idx].alive = true;
    denseSlots_[idx].node = node;

    ent.set<EcsTopoMeta>(EcsTopoMeta{ref, level, idx});
    if (parentRef && parentRef->is_valid()) {
        flecs::entity parentEnt(ecs_, static_cast<flecs::entity_t>(parentRef->ecsId));
        if (parentEnt.is_alive()) {
            ent.add<EcsContainsRel>(parentEnt);
        }
    }

    world.nodeRefs.push_back(ref);
    return ref;
}

bool SgmUniverse::restore_topo_node(WorldRecord& world, TopoNode saved) {
    if (!saved.ref.is_valid()) {
        return false;
    }
    const flecs::entity_t raw = static_cast<flecs::entity_t>(saved.ref.ecsId);
    flecs::entity ent = ecs_.make_alive(raw);
    const std::uint32_t idx = saved.ref.index();
    if (idx >= denseSlots_.size()) {
        denseSlots_.resize(static_cast<std::size_t>(idx) + 1U);
    }
    denseSlots_[idx].generation = saved.ref.generation();
    denseSlots_[idx].alive = true;
    denseSlots_[idx].node = saved;

    ent.set<EcsTopoMeta>(EcsTopoMeta{saved.ref, saved.level, idx});
    if (saved.parentRef.is_valid()) {
        flecs::entity parentEnt(ecs_, static_cast<flecs::entity_t>(saved.parentRef.ecsId));
        if (parentEnt.is_alive()) {
            ent.add<EcsContainsRel>(parentEnt);
        }
    }
    world.nodeRefs.push_back(saved.ref);
    return true;
}

bool SgmUniverse::remove_topo_node(const EntityRef& ref) {
    const std::uint32_t idx = ref.index();
    if (idx >= denseSlots_.size()) {
        return false;
    }
    auto& slot = denseSlots_[idx];
    if (!slot.alive || slot.generation != ref.generation()) {
        return false;
    }
    flecs::entity ent(ecs_, static_cast<flecs::entity_t>(ref.ecsId));
    if (ent.is_alive()) {
        ent.destruct();
    }
    slot.alive = false;
    return true;
}

void SgmUniverse::add_connects_edge(WorldRecord& world, const EntityRef& fromRef,
                                    const EntityRef& toRef, MediumType medium, float travelCost,
                                    bool bidirectional, bool antipodalPole, std::string label) {
    world.edges.push_back(ConnectsEdge{fromRef, toRef, medium, travelCost, bidirectional,
                                       antipodalPole, std::move(label)});
}

const TopoNode* SgmUniverse::find_node(const EntityRef& ref) const noexcept {
    const std::uint32_t idx = ref.index();
    if (idx >= denseSlots_.size()) {
        return nullptr;
    }
    const auto& slot = denseSlots_[idx];
    if (!slot.alive || slot.generation != ref.generation()) {
        return nullptr;
    }
    if (slot.node.ref != ref) {
        return nullptr;
    }
    return &slot.node;
}

const WorldRecord* SgmUniverse::find_world(std::string_view worldId) const noexcept {
    for (const auto& w : worlds_) {
        if (w.passport.worldId == worldId) {
            return &w;
        }
    }
    return nullptr;
}

WorldRecord* SgmUniverse::find_world_mut(std::string_view worldId) noexcept {
    for (auto& w : worlds_) {
        if (w.passport.worldId == worldId) {
            return &w;
        }
    }
    return nullptr;
}

WorldRecord& SgmUniverse::create_default_planet_world(std::string worldId, std::string name,
                                                      std::uint32_t widthChunks,
                                                      std::uint32_t heightChunks,
                                                      WorldTopologyProfile profile,
                                                      std::uint64_t seed) {
    // Remove existing world with the same id if replaced
    worlds_.erase(std::remove_if(worlds_.begin(), worlds_.end(),
                                 [&](const WorldRecord& w) { return w.passport.worldId == worldId; }),
                  worlds_.end());

    WorldPassport pass{};
    pass.worldId = std::move(worldId);
    pass.name = std::move(name);
    pass.widthChunks = widthChunks;
    pass.heightChunks = heightChunks;
    pass.topologyProfile = profile;
    pass.climateModel = WorldClimateModel::PlanetaryBaroclinic3L;
    pass.baseSurfaceY = 68;
    pass.worldSeed = seed;

    WorldClockState clock{};
    clock.ticksPerDay = 24000U;
    clock.daysPerYear = 120U;
    clock.dayOfYear = 18U;
    clock.year = 1U;
    clock.worldTimeTicks = static_cast<std::uint64_t>(clock.dayOfYear) * clock.ticksPerDay + 8000ULL;
    clock.season = season_for_day(clock.dayOfYear, clock.daysPerYear);

    WorldRecord& w = add_empty_world(pass, clock);

    const std::int32_t W = w.passport.width_blocks();
    const std::int32_t H = w.passport.height_blocks();
    const std::int32_t halfH = H / 2;

    auto scaleX = [W](double frac) -> std::int32_t {
        return static_cast<std::int32_t>(std::llround(frac * static_cast<double>(W)));
    };
    auto scaleZ = [halfH](double frac) -> std::int32_t {
        return static_cast<std::int32_t>(std::llround(frac * static_cast<double>(halfH)));
    };

    // Level 1: World
    const EntityRef worldRef = add_topo_node(
        w, std::nullopt, TopologyLevel::World, DomainId::Planet, "WORLD", w.passport.name,
        MediumType::Land, -64, 320, 0, "wilderness", scaleX(0.5), 0);
    w.passport.ref = worldRef;

    // Level 2: Ocean Basin + Seam-Crossing Continent + Eastern Continent
    const EntityRef oceanRef = add_topo_node(
        w, worldRef, TopologyLevel::MacroLandOcean, DomainId::Topo, "OCEAN_BASIN",
        "Global Boreal & Equatorial Ocean", MediumType::WaterSurface, 0, 128, 1, "ocean",
        scaleX(0.50), 0);
    w.polygons.push_back(PolygonVolume3D{
        oceanRef,
        "Global Ocean Basin",
        PolygonKind::OceanBasin,
        MediumType::WaterSurface,
        1,
        0,
        128,
        8,
        "ocean",
        false,
        {{0, -halfH}, {W, -halfH}, {W, halfH}, {0, halfH}},
        std::nullopt,
    });

    const EntityRef westContRef = add_topo_node(
        w, worldRef, TopologyLevel::MacroLandOcean, DomainId::Topo, "CONTINENT",
        "Western Auroral Continent", MediumType::Land, 40, 260, 2, "wilderness", scaleX(0.25),
        scaleZ(-0.15));
    w.polygons.push_back(PolygonVolume3D{
        westContRef,
        "Western Auroral Continent",
        PolygonKind::Continent,
        MediumType::Land,
        2,
        40,
        260,
        16,
        "wilderness",
        false,
        {
            {scaleX(0.08), scaleZ(-0.68)},
            {scaleX(0.44), scaleZ(-0.62)},
            {scaleX(0.47), scaleZ(0.32)},
            {scaleX(0.12), scaleZ(0.42)},
        },
        std::nullopt,
    });

    // Seam-crossing continent around x = W / 0 to exercise cyclic foldX across seam!
    const EntityRef seamContRef = add_topo_node(
        w, worldRef, TopologyLevel::MacroLandOcean, DomainId::Topo, "CONTINENT",
        "Seam-Bridge Continent", MediumType::Land, 40, 260, 2, "wilderness", scaleX(0.95),
        scaleZ(0.10));
    w.polygons.push_back(PolygonVolume3D{
        seamContRef,
        "Seam-Bridge Continent",
        PolygonKind::Continent,
        MediumType::Land,
        2,
        40,
        260,
        16,
        "wilderness",
        true,
        {
            {scaleX(0.84), scaleZ(-0.35)},
            {scaleX(1.14), scaleZ(-0.32)},
            {scaleX(1.16), scaleZ(0.48)},
            {scaleX(0.86), scaleZ(0.45)},
        },
        std::nullopt,
    });

    // Level 3: Mountain range, Cities, River chain, Subterranean Karst & Metro
    const EntityRef mtnRef = add_topo_node(
        w, westContRef, TopologyLevel::LargeFeature, DomainId::Mountains, "MOUNTAIN_RANGE",
        "Ural Ridge Spine", MediumType::Land, 72, 290, 5, "alpine", scaleX(0.20), scaleZ(-0.22));
    w.polygons.push_back(PolygonVolume3D{
        mtnRef,
        "Ural Ridge Spine",
        PolygonKind::MountainRange,
        MediumType::Land,
        5,
        72,
        290,
        12,
        "alpine",
        false,
        {
            {scaleX(0.15), scaleZ(-0.52)},
            {scaleX(0.25), scaleZ(-0.50)},
            {scaleX(0.26), scaleZ(0.05)},
            {scaleX(0.16), scaleZ(0.02)},
        },
        std::nullopt,
    });

    const EntityRef cityNovoRef = add_topo_node(
        w, westContRef, TopologyLevel::LargeFeature, DomainId::Settlement, "SETTLEMENT",
        "Novograd", MediumType::Road, 48, 200, 10, "post_collapse_metro", scaleX(0.32),
        scaleZ(-0.18));
    w.polygons.push_back(PolygonVolume3D{
        cityNovoRef,
        "Novograd",
        PolygonKind::Settlement,
        MediumType::Road,
        10,
        48,
        200,
        8,
        "post_collapse_metro",
        false,
        {
            {scaleX(0.27), scaleZ(-0.32)},
            {scaleX(0.38), scaleZ(-0.32)},
            {scaleX(0.38), scaleZ(-0.04)},
            {scaleX(0.27), scaleZ(-0.04)},
        },
        std::nullopt,
    });

    const EntityRef portCityRef = add_topo_node(
        w, seamContRef, TopologyLevel::LargeFeature, DomainId::Settlement, "SETTLEMENT",
        "Severomorsk Harbor", MediumType::Road, 56, 180, 10, "industrial_port", scaleX(0.92),
        scaleZ(0.10));
    w.polygons.push_back(PolygonVolume3D{
        portCityRef,
        "Severomorsk Harbor",
        PolygonKind::Settlement,
        MediumType::Road,
        10,
        56,
        180,
        8,
        "industrial_port",
        false,
        {
            {scaleX(0.87), scaleZ(-0.05)},
            {scaleX(0.98), scaleZ(-0.05)},
            {scaleX(0.98), scaleZ(0.24)},
            {scaleX(0.87), scaleZ(0.24)},
        },
        std::nullopt,
    });

    const EntityRef riverRef = add_topo_node(
        w, westContRef, TopologyLevel::LargeFeature, DomainId::Topo, "RIVER_CHAIN",
        "Belaya River", MediumType::WaterSurface, 58, 72, 6, "riverbank", scaleX(0.29),
        scaleZ(0.05));
    w.corridors.push_back(CorridorSpline{
        riverRef,
        "Belaya River",
        CorridorKind::River,
        MediumType::WaterSurface,
        12,
        63,
        {
            {scaleX(0.22), scaleZ(-0.34)},
            {scaleX(0.28), scaleZ(-0.18)},
            {scaleX(0.35), scaleZ(0.06)},
            {scaleX(0.45), scaleZ(0.26)},
        },
    });

    const EntityRef highwayRef = add_topo_node(
        w, westContRef, TopologyLevel::LargeFeature, DomainId::Topo, "HIGHWAY",
        "M-12 Trans-Continental Highway", MediumType::Road, 64, 80, 7, "highway", scaleX(0.34),
        scaleZ(0.18));
    w.corridors.push_back(CorridorSpline{
        highwayRef,
        "M-12 Trans-Continental Highway",
        CorridorKind::Highway,
        MediumType::Road,
        8,
        68,
        {
            {scaleX(0.32), scaleZ(-0.18)},
            {scaleX(0.40), scaleZ(0.02)},
            {scaleX(0.45), scaleZ(0.20)},
        },
    });

    // Subterranean cave & metro system strictly bounded in [y=-48, y=-12]
    const EntityRef caveSysRef = add_topo_node(
        w, westContRef, TopologyLevel::LargeFeature, DomainId::Topo, "CAVE_SYSTEM",
        "Deep Metro & Karst Sector B", MediumType::Subterranean, -48, -12, 15, "subterranean_metro",
        scaleX(0.32), scaleZ(-0.18));
    w.polygons.push_back(PolygonVolume3D{
        caveSysRef,
        "Deep Metro & Karst Sector B",
        PolygonKind::SubterraneanBiome,
        MediumType::Subterranean,
        15,
        -48,
        -12,
        4,
        "subterranean_metro",
        false,
        {
            {scaleX(0.24), scaleZ(-0.30)},
            {scaleX(0.37), scaleZ(-0.30)},
            {scaleX(0.37), scaleZ(-0.08)},
            {scaleX(0.24), scaleZ(-0.08)},
        },
        SubterraneanClimate{-65, 22, 85, "DAMP_CO2_TRACE", {cityNovoRef}},
    });

    // Level 4: Districts, Streets, Cave Halls
    const EntityRef centerDistRef = add_topo_node(
        w, cityNovoRef, TopologyLevel::SmallFeature, DomainId::Settlement, "DISTRICT",
        "Novograd Central Quarter", MediumType::Road, 54, 180, 12, "dense_downtown", scaleX(0.32),
        scaleZ(-0.18));
    w.polygons.push_back(PolygonVolume3D{
        centerDistRef,
        "Novograd Central Quarter",
        PolygonKind::District,
        MediumType::Road,
        12,
        54,
        180,
        4,
        "dense_downtown",
        false,
        {
            {scaleX(0.30), scaleZ(-0.24)},
            {scaleX(0.35), scaleZ(-0.24)},
            {scaleX(0.35), scaleZ(-0.12)},
            {scaleX(0.30), scaleZ(-0.12)},
        },
        std::nullopt,
    });

    const EntityRef caveHallRef = add_topo_node(
        w, caveSysRef, TopologyLevel::SmallFeature, DomainId::Topo, "CAVE_HALL",
        "Station Arsenal Vault", MediumType::Subterranean, -44, -16, 16, "metro_station",
        scaleX(0.32), scaleZ(-0.18));

    // Level 5: Leaf rooms, rival twin pharmacies (§57 excess), ford segment, metro tunnel
    const EntityRef pharmARef = add_topo_node(
        w, centerDistRef, TopologyLevel::LeafSegment, DomainId::Settlement, "BUILDING_ROOM",
        "Pharmacy Dawn (Excess Partner A)", MediumType::Land, 64, 78, 20, "shop_pharmacy",
        scaleX(0.325), scaleZ(-0.18));
    const EntityRef pharmBRef = add_topo_node(
        w, centerDistRef, TopologyLevel::LeafSegment, DomainId::Settlement, "BUILDING_ROOM",
        "Pharmacy Zenith (Excess Partner B)", MediumType::Land, 64, 78, 20, "shop_pharmacy",
        scaleX(0.325) + 12, scaleZ(-0.18));
    const EntityRef fordRef = add_topo_node(
        w, riverRef, TopologyLevel::LeafSegment, DomainId::Topo, "WATER_SEGMENT",
        "Belaya Ford Crossing", MediumType::WaterSurface, 60, 68, 8, "ford", scaleX(0.35),
        scaleZ(0.06));
    const EntityRef tunnelRef = add_topo_node(
        w, caveHallRef, TopologyLevel::LeafSegment, DomainId::Topo, "CAVE_TUNNEL",
        "Metro Maintenance Bore #2", MediumType::Subterranean, -42, -26, 18, "metro_tunnel",
        scaleX(0.32), scaleZ(-0.16));

    // CONNECTS edges: harbor <-> ocean <-> harbor, mountain -> river, surface <-> cave entrance, polar 1B link
    add_connects_edge(w, cityNovoRef, oceanRef, MediumType::WaterSurface, 3.0F, true, false,
                      "Novograd River Dock");
    add_connects_edge(w, oceanRef, portCityRef, MediumType::WaterSurface, 2.5F, true, false,
                      "Severomorsk Sea Ferry");
    add_connects_edge(w, centerDistRef, tunnelRef, MediumType::Subterranean, 1.5F, true, false,
                      "Metro Escalator Shaft");
    add_connects_edge(w, pharmARef, pharmBRef, MediumType::Road, 0.2F, true, false,
                      "Door-to-Door Street Front");
    add_connects_edge(w, oceanRef, oceanRef, MediumType::Portal, 1.0F, true, true,
                      "Antipodal Polar Sea Gate (1B)");
    add_connects_edge(w, highwayRef, fordRef, MediumType::Road, 1.2F, true, false,
                      "River Ferry / Ice Crossing");

    // Intentional excess (§57): Two competing pharmacies door-to-door after schism of students
    w.excessMarkers.push_back(ExcessMarker{
        "excess-twin-pharmacies-01",
        "TWIN_RIVAL_SHOPS",
        "SCHISM_OF_APOTHECARY_STUDENTS",
        "Two rival pharmacies stand door-to-door: former master's pupils split the inheritance",
        scaleX(0.325),
        68,
        scaleZ(-0.18),
        {pharmARef, pharmBRef},
    });

    // NetworkAnchor points for SIT (S23)
    w.networkAnchors.push_back(NetworkAnchor{"anchor-novo-power-01", "POWER", scaleX(0.32), 62,
                                             scaleZ(-0.18)});
    w.networkAnchors.push_back(NetworkAnchor{"anchor-novo-water-01", "WATER", scaleX(0.33), 58,
                                             scaleZ(-0.16)});
    w.networkAnchors.push_back(NetworkAnchor{"anchor-port-power-01", "POWER", scaleX(0.92), 64,
                                             scaleZ(0.10)});

    return w;
}

ValidationReport SgmUniverse::validate_world(std::string_view worldId) const {
    ValidationReport rep{};
    const WorldRecord* w = find_world(worldId);
    if (!w) {
        rep.ok = false;
        rep.errors.push_back("World not found");
        return rep;
    }

    std::unordered_set<EntityRef> worldSet;
    for (const auto& ref : w->nodeRefs) {
        const TopoNode* n = find_node(ref);
        if (!n) {
            rep.ok = false;
            rep.errors.push_back("Dangling or stale TopoNode ref: " + to_canonical_string(ref));
            continue;
        }
        worldSet.insert(ref);
        if (n->medium == MediumType::Subterranean && n->yMin >= n->yMax) {
            rep.ok = false;
            rep.errors.push_back("Invalid subterranean [yMin, yMax] on " + n->name);
        }
        if (n->parentRef.is_valid()) {
            const TopoNode* p = find_node(n->parentRef);
            if (!p) {
                rep.ok = false;
                rep.errors.push_back("Missing parent for " + n->name);
            } else if (static_cast<std::uint8_t>(n->level) <=
                       static_cast<std::uint8_t>(p->level)) {
                rep.ok = false;
                rep.errors.push_back("Level inversion: " + n->name + " under " + p->name);
            }
        }
    }

    // Cycle check in CONTAINS parent chain
    for (const auto& ref : w->nodeRefs) {
        std::unordered_set<EntityRef> seen;
        const TopoNode* cur = find_node(ref);
        while (cur && cur->parentRef.is_valid()) {
            if (!seen.insert(cur->ref).second) {
                rep.ok = false;
                rep.errors.push_back("Cycle detected in CONTAINS graph at " + cur->name);
                break;
            }
            cur = find_node(cur->parentRef);
        }
    }

    // Validate polygons
    for (const auto& poly : w->polygons) {
        if (poly.vertices.size() < 3) {
            rep.ok = false;
            rep.errors.push_back("Degenerate polygon (<3 verts): " + poly.name);
        } else if (std::abs(polygon_signed_area_2(poly.vertices)) < 1.0) {
            rep.ok = false;
            rep.errors.push_back("Zero-area polygon: " + poly.name);
        }
        if (poly.yMin > poly.yMax) {
            rep.ok = false;
            rep.errors.push_back("Polygon yMin > yMax: " + poly.name);
        }
    }

    // Validate CONNECTS edge endpoints belong to world
    for (const auto& e : w->edges) {
        if (!worldSet.contains(e.fromRef) || !worldSet.contains(e.toRef)) {
            rep.ok = false;
            rep.errors.push_back("CONNECTS edge references missing node: " + e.label);
        }
    }

    return rep;
}

PointQueryResult SgmUniverse::query_point(std::string_view worldId, std::int32_t x, std::int32_t y,
                                          std::int32_t z) const {
    PointQueryResult res{};
    res.worldId = std::string(worldId);
    res.inputX = x;
    res.y = y;
    res.z = z;

    const WorldRecord* w = find_world(worldId);
    if (!w) {
        return res;
    }

    const std::int32_t W = w->passport.width_blocks();
    const std::int32_t H = w->passport.height_blocks();
    const std::int32_t halfH = H / 2;
    const bool cyclicX = (w->passport.topologyProfile == WorldTopologyProfile::CylinderAntipodal1B ||
                          w->passport.topologyProfile == WorldTopologyProfile::Torus);

    res.foldedX = cyclicX ? fold_coord(x, W) : x;
    res.outOfBoundsZ = (w->passport.topologyProfile != WorldTopologyProfile::EndlessPlane &&
                        (z < -halfH || z > halfH));

    const auto anti = query_antipode(worldId, x, z, 0.0F);
    res.nearPolarEdge = anti.crossesPole || (std::abs(z) >= (halfH - 64));
    res.antipodalX = anti.exitX;
    res.antipodalZ = anti.exitZ;

    for (const auto& poly : w->polygons) {
        if (point_in_poly_world(res.foldedX, y, z, poly, W, cyclicX)) {
            res.hits.push_back(PointQueryHit{
                poly.ref,
                poly.name,
                std::string(polygon_kind_name(poly.kind)),
                poly.medium,
                poly.priority,
                poly.yMin,
                poly.yMax,
                poly.subterranean.has_value(),
            });
        }
    }

    std::sort(res.hits.begin(), res.hits.end(), [](const PointQueryHit& a, const PointQueryHit& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.subterranean && !b.subterranean;
    });
    if (!res.hits.empty()) {
        res.dominant = res.hits.front();
    }
    return res;
}

AntipodeResult SgmUniverse::query_antipode(std::string_view worldId, std::int32_t x, std::int32_t z,
                                           float yawDeg) const {
    AntipodeResult out{};
    out.worldId = std::string(worldId);
    out.x = x;
    out.z = z;
    out.yawDeg = yawDeg;

    const WorldRecord* w = find_world(worldId);
    if (!w) {
        return out;
    }

    const std::int32_t W = w->passport.width_blocks();
    const std::int32_t halfH = w->passport.height_blocks() / 2;
    const std::int32_t fx = fold_coord(x, W);

    if (w->passport.topologyProfile == WorldTopologyProfile::CylinderAntipodal1B) {
        out.exitX = antipodal_x(fx, W);
        out.exitYawDeg = antipodal_yaw(yawDeg);
        if (z >= halfH) {
            out.crossesPole = true;
            out.poleSide = "SOUTH_POLE";
            out.exitZ = halfH - 1 - (z - halfH);
        } else if (z <= -halfH) {
            out.crossesPole = true;
            out.poleSide = "NORTH_POLE";
            out.exitZ = -halfH + 1 + (-halfH - z);
        } else {
            out.crossesPole = false;
            out.poleSide = z >= 0 ? "SOUTH_HEMISPHERE" : "NORTH_HEMISPHERE";
            out.exitZ = z;
        }
    } else if (w->passport.topologyProfile == WorldTopologyProfile::Torus) {
        out.exitX = fx;
        out.exitZ = fold_coord(z + halfH, w->passport.height_blocks()) - halfH;
        out.exitYawDeg = yawDeg;
    } else {
        out.exitX = x;
        out.exitZ = z;
        out.exitYawDeg = yawDeg;
    }
    return out;
}

std::optional<ChunkBuildPlan> SgmUniverse::build_chunk_plan(std::string_view worldId,
                                                            std::int32_t cx,
                                                            std::int32_t cz) const {
    const WorldRecord* w = find_world(worldId);
    if (!w) {
        return std::nullopt;
    }

    const std::int32_t W = w->passport.width_blocks();
    const bool cyclicX = (w->passport.topologyProfile == WorldTopologyProfile::CylinderAntipodal1B ||
                          w->passport.topologyProfile == WorldTopologyProfile::Torus);
    const std::int32_t wChunks = static_cast<std::int32_t>(w->passport.widthChunks);
    const std::int32_t foldedCx = cyclicX ? fold_coord(cx, wChunks) : cx;

    const std::int32_t bx0 = foldedCx * 16;
    const std::int32_t bz0 = cz * 16;
    const std::int32_t bx1 = bx0 + 15;
    const std::int32_t bz1 = bz0 + 15;

    ChunkBuildPlan plan{};
    plan.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
    plan.worldId = w->passport.worldId;
    plan.worldRef = w->passport.ref;
    plan.cx = cx;
    plan.cz = cz;
    plan.foldedCx = foldedCx;
    plan.topologyProfile = w->passport.topologyProfile;
    plan.baseSurfaceY = w->passport.baseSurfaceY;
    plan.cityStyle = "wilderness";

    std::uint16_t bestSurfacePriority = 0;
    bool hasSurfaceStyle = false;
    std::uint16_t bestAnyPriority = 0;
    for (const auto& poly : w->polygons) {
        if (polygon_hits_chunk(poly, bx0, bz0, bx1, bz1, W, cyclicX)) {
            plan.districts.push_back(ChunkBuildDistrict{
                poly.ref,
                std::string(polygon_kind_name(poly.kind)),
                poly.name,
                poly.priority,
                poly.yMin,
                poly.yMax,
            });
            if (!poly.cityStyle.empty() && poly.cityStyle != "wilderness") {
                if (!poly.subterranean.has_value()) {
                    if (!hasSurfaceStyle || poly.priority >= bestSurfacePriority) {
                        hasSurfaceStyle = true;
                        bestSurfacePriority = poly.priority;
                        plan.cityStyle = poly.cityStyle;
                    }
                } else if (!hasSurfaceStyle && poly.priority >= bestAnyPriority) {
                    bestAnyPriority = poly.priority;
                    plan.cityStyle = poly.cityStyle;
                }
            }
        }
    }

    for (const auto& c : w->corridors) {
        if (corridor_hits_chunk(c, bx0, bz0, bx1, bz1, W, cyclicX)) {
            plan.corridors.push_back(
                ChunkBuildCorridor{c.ref, c.kind, c.medium, c.halfWidth, c.deckY});
        }
    }

    for (const auto& ex : w->excessMarkers) {
        const std::int32_t exFoldedX = cyclicX ? fold_coord(ex.x, W) : ex.x;
        if (std::abs(exFoldedX - (bx0 + 8)) <= 48 && std::abs(ex.z - (bz0 + 8)) <= 48) {
            plan.excessMarkers.push_back(ex);
        }
    }

    for (const auto& na : w->networkAnchors) {
        const std::int32_t naFoldedX = cyclicX ? fold_coord(na.x, W) : na.x;
        if (std::abs(naFoldedX - (bx0 + 8)) <= 48 && std::abs(na.z - (bz0 + 8)) <= 48) {
            plan.networkAnchors.push_back(na);
        }
    }

    return plan;
}

WorldClockState SgmUniverse::advance_clock(std::string_view worldId, std::uint64_t deltaTicks) {
    WorldRecord* w = find_world_mut(worldId);
    if (!w) {
        return WorldClockState{};
    }
    w->clock.worldTimeTicks += deltaTicks;
    const std::uint64_t tpd = std::max<std::uint64_t>(1ULL, w->clock.ticksPerDay);
    const std::uint64_t totalDays = w->clock.worldTimeTicks / tpd;
    const std::uint32_t dpy = std::max<std::uint32_t>(1U, w->clock.daysPerYear);
    w->clock.dayOfYear = static_cast<std::uint32_t>(totalDays % dpy);
    w->clock.year = static_cast<std::uint32_t>(1ULL + (totalDays / dpy));
    w->clock.season = season_for_day(w->clock.dayOfYear, dpy);
    return w->clock;
}

} // namespace riftfall::sgm
