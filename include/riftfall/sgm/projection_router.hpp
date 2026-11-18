#pragma once

#include "riftfall/sgm/projection.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace riftfall::sgm {

struct RouteRequest {
    std::string fromWorld;
    std::int64_t fromCx{0};
    std::int64_t fromCz{0};
    std::string toWorld;
    std::int64_t toCx{0};
    std::int64_t toCz{0};
    bool allowPortals{true};
};

// Точка маршрута: вход в привязку (или выход из неё) с координатами в чанках.
struct RouteWaypoint {
    std::string world;
    std::string bindingId;
    std::int64_t cx{0};
    std::int64_t cz{0};
    std::string via; // "", "seam:<id>", "portal:<id>"
};

struct RouteResult {
    bool ok{false};
    std::string reason;
    double lengthChunks{0.0};
    std::uint32_t seamsCrossed{0};
    std::uint32_t portalsCrossed{0};
    std::vector<RouteWaypoint> path;
};

// Иерархический поиск пути по графу привязок L3: привязка — кластер, швы и
// порталы — входы (HPA*-схема: абстрактный слой, затем уточнение внутри кластера).
class ProjectionRouter {
public:
    explicit ProjectionRouter(const ProjectionStore& store) : store_(store) {}

    RouteResult route(const RouteRequest& request) const;

private:
    const ProjectionStore& store_;
};

} // namespace riftfall::sgm
