#pragma once

#include "riftfall/contracts/contracts.hpp"

#include <flecs.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace riftfall::sgm {

using namespace riftfall::contracts;

struct SubterraneanClimate {
    std::int16_t tempDeltaDeciC{-20};
    std::uint16_t geothermalFlux{10};
    std::uint8_t humidityPct{75};
    std::string gasType{"NORMAL"};
    std::vector<EntityRef> ventilationLinks;
};

struct PolygonVolume3D {
    EntityRef ref{};
    std::string name;
    PolygonKind kind{PolygonKind::Continent};
    MediumType medium{MediumType::Land};
    std::uint16_t priority{0};
    std::int16_t yMin{-64};
    std::int16_t yMax{320};
    std::uint16_t blendThickness{4};
    std::string cityStyle{"wilderness"};
    bool crossesSeam{false};
    std::vector<ShmVertex2i> vertices;
    std::optional<SubterraneanClimate> subterranean;
};

enum class CorridorKind : std::uint8_t {
    Road = 1,
    Highway = 2,
    River = 3,
    Subway = 4,
    Tunnel = 5,
    Bridge = 6,
};

struct CorridorSpline {
    EntityRef ref{};
    std::string name;
    CorridorKind kind{CorridorKind::Road};
    MediumType medium{MediumType::Road};
    std::uint16_t halfWidth{4};
    std::int16_t deckY{64};
    std::vector<ShmVertex2i> points;
};

struct ExcessMarker {
    std::string excessId;
    std::string pattern;
    std::string reasonCode;
    std::string summary;
    std::int32_t x{0};
    std::int32_t y{64};
    std::int32_t z{0};
    std::vector<EntityRef> relatedRefs;
};

struct NetworkAnchor {
    std::string anchorId;
    std::string networkKind; // POWER, WATER, GAS, TELECOM, SEWAGE
    std::int32_t x{0};
    std::int32_t y{64};
    std::int32_t z{0};
};

enum class Season : std::uint8_t {
    Spring = 1,
    Summer = 2,
    Autumn = 3,
    Winter = 4,
};

struct WorldClockState {
    std::uint64_t worldTimeTicks{6000};
    std::uint32_t ticksPerDay{24000};
    std::uint32_t daysPerYear{120};
    std::uint32_t dayOfYear{15};
    std::uint32_t year{1};
    Season season{Season::Spring};
};

struct WorldPassport {
    std::string worldId;
    std::string name;
    EntityRef ref{};
    std::uint32_t widthChunks{128};
    std::uint32_t heightChunks{64};
    WorldTopologyProfile topologyProfile{WorldTopologyProfile::CylinderAntipodal1B};
    WorldClimateModel climateModel{WorldClimateModel::PlanetaryBaroclinic3L};
    std::int16_t baseSurfaceY{68};
    std::uint64_t worldSeed{20261112ULL};

    std::int32_t width_blocks() const noexcept {
        return static_cast<std::int32_t>(widthChunks * 16U);
    }
    std::int32_t height_blocks() const noexcept {
        return static_cast<std::int32_t>(heightChunks * 16U);
    }
};

struct TopoNode {
    EntityRef ref{};
    EntityRef parentRef{};
    TopologyLevel level{TopologyLevel::World};
    std::string kind;
    std::string name;
    MediumType medium{MediumType::Land};
    std::int16_t yMin{-64};
    std::int16_t yMax{320};
    std::uint16_t priority{0};
    std::string cityStyle{"wilderness"};
    std::int32_t centerX{0};
    std::int32_t centerZ{0};
};

struct ConnectsEdge {
    EntityRef fromRef{};
    EntityRef toRef{};
    MediumType medium{MediumType::Land};
    float travelCost{1.0F};
    bool bidirectional{true};
    bool antipodalPole{false};
    std::string label;
};

// flecs components stored natively in ECS world
struct EcsTopoMeta {
    EntityRef ref{};
    TopologyLevel level{TopologyLevel::World};
    std::uint32_t denseIndex{0};
};

struct EcsContainsRel {};

struct PointQueryHit {
    EntityRef ref{};
    std::string name;
    std::string kind;
    MediumType medium{MediumType::Land};
    std::uint16_t priority{0};
    std::int16_t yMin{-64};
    std::int16_t yMax{320};
    bool subterranean{false};
};

struct PointQueryResult {
    std::string worldId;
    std::int32_t inputX{0};
    std::int32_t foldedX{0};
    std::int32_t y{0};
    std::int32_t z{0};
    bool outOfBoundsZ{false};
    bool nearPolarEdge{false};
    std::int32_t antipodalX{0};
    std::int32_t antipodalZ{0};
    std::vector<PointQueryHit> hits;
    std::optional<PointQueryHit> dominant;
};

struct AntipodeResult {
    std::string worldId;
    std::int32_t x{0};
    std::int32_t z{0};
    float yawDeg{0.0F};
    std::int32_t exitX{0};
    std::int32_t exitZ{0};
    float exitYawDeg{180.0F};
    bool crossesPole{false};
    std::string poleSide;
};

struct ChunkBuildDistrict {
    EntityRef ref{};
    std::string kind;
    std::string name;
    std::uint16_t priority{0};
    std::int16_t yMin{-64};
    std::int16_t yMax{320};
};

struct ChunkBuildCorridor {
    EntityRef ref{};
    CorridorKind kind{CorridorKind::Road};
    MediumType medium{MediumType::Road};
    std::uint16_t halfWidth{4};
    std::int16_t deckY{64};
};

struct ChunkBuildPlan {
    std::uint16_t abiVersion{RIFTFALL_CONTRACTS_ABI_VERSION};
    std::string worldId;
    EntityRef worldRef{};
    std::int32_t cx{0};
    std::int32_t cz{0};
    std::int32_t foldedCx{0};
    WorldTopologyProfile topologyProfile{WorldTopologyProfile::CylinderAntipodal1B};
    std::int16_t baseSurfaceY{68};
    std::string cityStyle{"wilderness"};
    std::vector<ChunkBuildDistrict> districts;
    std::vector<ChunkBuildCorridor> corridors;
    std::vector<ExcessMarker> excessMarkers;
    std::vector<NetworkAnchor> networkAnchors;
};

struct WorldRecord {
    WorldPassport passport;
    WorldClockState clock;
    std::vector<EntityRef> nodeRefs;
    std::vector<ConnectsEdge> edges;
    std::vector<PolygonVolume3D> polygons;
    std::vector<CorridorSpline> corridors;
    std::vector<ExcessMarker> excessMarkers;
    std::vector<NetworkAnchor> networkAnchors;
};

struct ValidationReport {
    bool ok{true};
    std::vector<std::string> errors;
};

std::string_view topology_profile_name(WorldTopologyProfile p) noexcept;
std::string_view climate_model_name(WorldClimateModel m) noexcept;
std::string_view medium_type_name(MediumType m) noexcept;
std::string_view polygon_kind_name(PolygonKind k) noexcept;
std::string_view corridor_kind_name(CorridorKind k) noexcept;
std::string_view season_name(Season s) noexcept;

// Owns flecs::world for SGM topology & dense O(1) slot arrays indexed by EntityRef::index().
class SgmUniverse {
public:
    SgmUniverse();

    // Creates a procedural world with 5-level topology, seam-crossing continent,
    // oceans, mountain range, river, twin cities, subterranean metro/karst, and §57 excess.
    WorldRecord& create_default_planet_world(
        std::string worldId = "earth-0", std::string name = "Terra Nova",
        std::uint32_t widthChunks = 128, std::uint32_t heightChunks = 64,
        WorldTopologyProfile profile = WorldTopologyProfile::CylinderAntipodal1B,
        std::uint64_t seed = 20261112ULL);

    WorldRecord& add_empty_world(WorldPassport passport, WorldClockState clock);

    // Allocates an EntityRef directly from flecs::world (or separate domain sub-registry backed by flecs)
    // and stores TopoNode at denseSlots_[ref.index()].
    EntityRef add_topo_node(WorldRecord& world, std::optional<EntityRef> parentRef,
                            TopologyLevel level, DomainId domain, std::string kind,
                            std::string name, MediumType medium, std::int16_t yMin,
                            std::int16_t yMax, std::uint16_t priority, std::string cityStyle,
                            std::int32_t centerX, std::int32_t centerZ);

    // Restores an exact persisted EntityRef (preserving flecs index & generation) during SaveEpoch load.
    bool restore_topo_node(WorldRecord& world, TopoNode saved);

    bool remove_topo_node(const EntityRef& ref);

    void add_connects_edge(WorldRecord& world, const EntityRef& fromRef, const EntityRef& toRef,
                           MediumType medium, float travelCost, bool bidirectional,
                           bool antipodalPole, std::string label);

    const TopoNode* find_node(const EntityRef& ref) const noexcept;
    const WorldRecord* find_world(std::string_view worldId) const noexcept;
    WorldRecord* find_world_mut(std::string_view worldId) noexcept;
    const std::vector<WorldRecord>& worlds() const noexcept { return worlds_; }

    // Checks O(1) dense slot alignment, acyclic CONTAINS tree, level ordering, and polygon validity.
    ValidationReport validate_world(std::string_view worldId) const;

    PointQueryResult query_point(std::string_view worldId, std::int32_t x, std::int32_t y,
                                 std::int32_t z) const;
    AntipodeResult query_antipode(std::string_view worldId, std::int32_t x, std::int32_t z,
                                  float yawDeg) const;
    std::optional<ChunkBuildPlan> build_chunk_plan(std::string_view worldId, std::int32_t cx,
                                                   std::int32_t cz) const;

    WorldClockState advance_clock(std::string_view worldId, std::uint64_t deltaTicks);

    // Serializes/restores full universe state (used by 2-phase SaveEpoch).
    void clear();
    std::size_t flecs_entity_count() const noexcept;
    const flecs::world& ecs() const noexcept { return ecs_; }

private:
    flecs::world ecs_;
    // Direct O(1) dense arrays indexed by EntityRef::index() with slot generation guard.
    struct DenseSlot {
        std::uint16_t generation{0};
        bool alive{false};
        TopoNode node;
    };
    std::vector<DenseSlot> denseSlots_;
    std::vector<WorldRecord> worlds_;
};

} // namespace riftfall::sgm
