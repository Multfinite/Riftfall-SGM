#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/topology.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace riftfall::sgm {

using namespace riftfall::contracts;

// Прямоугольник в чанках: полуинтервал [cx0, cx1) × [cz0, cz1).
struct ChunkRect {
    std::int64_t cx0{0};
    std::int64_t cz0{0};
    std::int64_t cx1{0};
    std::int64_t cz1{0};

    bool valid() const noexcept { return cx0 < cx1 && cz0 < cz1; }
    std::int64_t area() const noexcept { return valid() ? (cx1 - cx0) * (cz1 - cz0) : 0; }
    bool contains(std::int64_t cx, std::int64_t cz) const noexcept {
        return cx >= cx0 && cx < cx1 && cz >= cz0 && cz < cz1;
    }
    bool overlaps(const ChunkRect& o) const noexcept {
        return cx0 < o.cx1 && o.cx0 < cx1 && cz0 < o.cz1 && o.cz0 < cz1;
    }
};

enum class ProjectionProfile : std::uint8_t {
    FlatTorus = 1,
    BoundedBox = 2,
    EndlessPlane = 3,
};

enum class SeamKind : std::uint8_t {
    Meridian = 1,
    Pole = 2,
    CapContour = 3,
};

// Шов в таблице мира. `targetWorld` — соседний ЧР по ту сторону шва;
// равен `world`, если шов замыкается внутри этого же мира (полюсной).
struct SeamSpec {
    std::string seamId;
    SeamKind kind{SeamKind::Meridian};
    char axis{'U'}; // 'U' или 'V'
    std::int64_t at{0};
    std::int64_t shiftU{0};
    std::int64_t shiftV{0};
    std::uint16_t yaw{0};
    std::string targetWorld;
};

// Полярная крышка: квадрат чанков, пристыкованный к внутреннему краю кольца.
// В этой редакции крышка привязана к углу мира (начало координат).
struct CapSpec {
    std::string capId;
    std::string pole; // "NORTH" | "SOUTH"
    std::int64_t capHalfSideChunks{0};
    std::uint16_t ringsPerHemisphere{0};
    std::uint16_t guardBlocks{0};
    std::int64_t anchorCx{0}; // положение угла крышки в чанках мира
    std::int64_t anchorCz{0};

    std::int64_t side_chunks() const noexcept { return capHalfSideChunks * 2; }
    ChunkRect rect() const noexcept {
        return {anchorCx, anchorCz, anchorCx + side_chunks(), anchorCz + side_chunks()};
    }
};

struct ProjectionTable {
    std::uint32_t abiVersion{1};
    std::string world;
    std::uint32_t projectionVersion{0};
    std::int64_t planetRadiusBlocks{0};
    std::int64_t widthChunks{0};
    std::int64_t heightChunks{0};
    ProjectionProfile profile{ProjectionProfile::FlatTorus};
    std::vector<SeamSpec> seams;
    std::vector<CapSpec> caps;

    ChunkRect bounds() const noexcept { return {0, 0, widthChunks, heightChunks}; }
};

struct ProjectionBinding {
    std::uint32_t abiVersion{1};
    std::string bindingId;
    std::string world;
    std::uint32_t projectionVersion{0};
    ChunkRect rect{};
    EntityRef regionRef{};
    std::uint32_t band{0};
    std::string seamId; // пусто — обычная привязка
    std::uint16_t yaw{0};
    std::int64_t du{0};
    std::int64_t dv{0};
};

// Переход между мирами. Шов — внутренняя граница одного тора, портал — граница
// между измерениями; смешивать их нельзя.
struct ProjectionPortal {
    std::string portalId;
    std::string fromWorld;
    std::string toWorld;
    ChunkRect fromRect{};
    ChunkRect toRect{};
    std::uint16_t yaw{0};
    bool bidirectional{true};
};

struct ProjectionValidation {
    bool ok{true};
    std::vector<std::string> errors;

    void fail(std::string message) {
        ok = false;
        errors.push_back(std::move(message));
    }
};

// План чанка по привязке: что игра должна построить в этой точке.
// Содержимое (районы, коридоры) появится, когда к `L3` будет подключён `L1`;
// на срезе S2 план несёт трансформированные координаты и ссылку на регион.
struct ProjectionPlan {
    std::string world;
    std::int64_t cx{0};
    std::int64_t cz{0};
    std::int64_t localCx{0}; // координаты после трансформации привязки
    std::int64_t localCz{0};
    std::string bindingId;
    EntityRef regionRef{};
    std::uint32_t band{0};
    std::uint16_t yaw{0};
    std::string seamId;
    bool onSeam{false};
    std::string profile;
};

// Результат перевода «широта/долгота → координаты карты». Используется командой
// телепортации и мостом игры: чанк, дробное положение внутри него и привязка.
struct LatLonLookup {
    std::string world;
    double latDeg{0.0};
    double lonDeg{0.0};
    std::int64_t cx{0};
    std::int64_t cz{0};
    double fx{0.0}; // доля внутри чанка по X, [0, 1)
    double fz{0.0}; // доля внутри чанка по Z, [0, 1)
    std::string bindingId;
    EntityRef regionRef{};
    std::uint32_t band{0};
    bool onSeam{false};
};

// Таблицы, привязки и порталы проекции L3. Валидирует инварианты Спеки А §5.3.
class ProjectionStore {
public:
    bool add_table(ProjectionTable table, std::string& outError);
    bool add_binding(ProjectionBinding binding, std::string& outError);
    bool add_portal(ProjectionPortal portal, std::string& outError);

    const ProjectionTable* find_table(std::string_view world) const noexcept;
    const ProjectionBinding* find_binding_at(std::string_view world, std::int64_t cx,
                                             std::int64_t cz) const noexcept;
    std::vector<const ProjectionBinding*> bindings_in_rect(std::string_view world,
                                                          const ChunkRect& rect) const;
    std::vector<const ProjectionBinding*> bindings_for_region(const EntityRef& ref) const;
    std::vector<const ProjectionPortal*> portals_between(std::string_view from,
                                                       std::string_view to) const;

    const std::vector<ProjectionBinding>& bindings() const noexcept { return bindings_; }
    const std::vector<ProjectionPortal>& portals() const noexcept { return portals_; }
    std::vector<const ProjectionTable*> tables() const;

    std::size_t binding_count() const noexcept { return bindings_.size(); }
    std::size_t portal_count() const noexcept { return portals_.size(); }
    void clear();

    // План чанка: привязка + трансформация. Результат кэшируется на привязку и
    // сбрасывается при любом изменении хранилища.
    std::optional<ProjectionPlan> plan_chunk(std::string_view world, std::int64_t cx,
                                             std::int64_t cz);

    // Перевод «широта/долгота → чанк» по проекции мира (Спека А §3.2).
    // Долгота заворачивается в [−180, 180), широта ограничивается полюсами.
    std::optional<LatLonLookup> locate_lat_lon(std::string_view world, double latDeg,
                                               double lonDeg) const;

    // Инварианты 1..5: таблица на мир, версии, покрытие без пропусков и наложений,
    // уникальность точки, целочисленные трансформации.
    ProjectionValidation validate();
    // Инварианты 4, 6, 7: взаимность швов и существование соседа, стыковка крышки
    // по всему контуру, портал не внутри одного мира.
    ProjectionValidation validate_graph() const;

    std::string dump_json() const;
    bool load_json(std::string_view json, std::string& outError);

private:
    struct RowIndex {
        std::vector<std::size_t> order;     // индексы привязок, отсортированные по cx0
        std::vector<std::int64_t> prefixMax; // префиксный максимум cx1
    };

    std::vector<ProjectionTable> tables_;
    std::vector<ProjectionBinding> bindings_;
    std::vector<ProjectionPortal> portals_;
    std::map<std::string, RowIndex, std::less<>> rows_; // world -> индекс по строкам
    std::map<std::string, std::size_t, std::less<>> tableIndex_; // world -> позиция таблицы

    // Кэш планов: ключ — (world, cx, cz); сбрасывается ростом generation_.
    struct CachedPlan {
        std::uint64_t generation{0};
        ProjectionPlan plan;
    };
    std::uint64_t generation_{1};
    std::map<std::tuple<std::string, std::int64_t, std::int64_t>, CachedPlan> planCache_;

    void rebuild_index(std::string_view world);
    void invalidate_cache() noexcept { ++generation_; }
};

std::string_view projection_profile_name(ProjectionProfile p) noexcept;
std::string_view seam_kind_name(SeamKind k) noexcept;
std::optional<ProjectionProfile> parse_projection_profile(std::string_view s) noexcept;
std::optional<SeamKind> parse_seam_kind(std::string_view s) noexcept;

} // namespace riftfall::sgm
