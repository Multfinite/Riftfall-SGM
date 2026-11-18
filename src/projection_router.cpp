#include "riftfall/sgm/projection_router.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <tuple>

namespace riftfall::sgm {

namespace {

constexpr double kSeamPenaltyChunks = 4.0;   // шов стоит как 4 чанка пути
constexpr double kPortalPenaltyChunks = 16.0; // портал между измерениями дороже

using NodeKey = std::tuple<std::string, std::string>; // (world, bindingId)

std::int64_t wrap(std::int64_t value, std::int64_t size) {
    if (size <= 0) {
        return value;
    }
    return ((value % size) + size) % size;
}

} // namespace

RouteResult ProjectionRouter::route(const RouteRequest& request) const {
    RouteResult result;

    const ProjectionBinding* start = store_.find_binding_at(request.fromWorld, request.fromCx,
                                                            request.fromCz);
    if (start == nullptr) {
        result.reason = "no binding at start point";
        return result;
    }
    const ProjectionBinding* goal = store_.find_binding_at(request.toWorld, request.toCx,
                                                          request.toCz);
    if (goal == nullptr) {
        result.reason = "no binding at goal point";
        return result;
    }

    const NodeKey startKey{start->world, start->bindingId};
    const NodeKey goalKey{goal->world, goal->bindingId};

    std::map<NodeKey, double> best;
    std::map<NodeKey, NodeKey> parent;
    std::map<NodeKey, RouteWaypoint> arrival; // как вошли в узел
    std::map<NodeKey, const ProjectionBinding*> byKey;
    byKey[startKey] = start;
    byKey[goalKey] = goal;

    // Очередь хранит g-значения (Дейкстра). Эвристика не нужна: иерархию даёт
    // сам граф привязок, а расстояния между ними известны только внутри мира.
    using QueueItem = std::pair<double, NodeKey>;
    std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<>> open;
    best[startKey] = 0.0;
    open.push({0.0, startKey});

    bool reached = false;
    std::uint32_t expansions = 0;
    const std::uint32_t kMaxExpansions = 100000;

    while (!open.empty() && expansions < kMaxExpansions) {
        const auto [dist, key] = open.top();
        open.pop();
        const auto bestIt = best.find(key);
        if (bestIt == best.end() || dist > bestIt->second) {
            continue;
        }
        if (key == goalKey) {
            reached = true;
            break;
        }
        ++expansions;

        const auto bindingIt = byKey.find(key);
        if (bindingIt == byKey.end()) {
            continue;
        }
        const ProjectionBinding* current = bindingIt->second;
        const ProjectionTable* table = store_.find_table(current->world);
        if (table == nullptr) {
            continue;
        }
        const std::int64_t curCx = arrival.count(key) != 0 ? arrival[key].cx : request.fromCx;
        const std::int64_t curCz = arrival.count(key) != 0 ? arrival[key].cz : request.fromCz;

        const auto relax = [&](const ProjectionBinding* next, double cost,
                              RouteWaypoint waypoint) {
            const NodeKey nextKey{next->world, next->bindingId};
            const double candidate = dist + cost;
            const auto known = best.find(nextKey);
            if (known == best.end() || candidate < known->second) {
                best[nextKey] = candidate;
                parent[nextKey] = key;
                arrival[nextKey] = std::move(waypoint);
                byKey[nextKey] = next;
                open.push({candidate, nextKey});
            }
        };

        // 1. Соседство внутри мира: привязки, делящие ребро.
        for (const auto& other : store_.bindings()) {
            if (other.world != current->world || other.bindingId == current->bindingId) {
                continue;
            }
            const ChunkRect& a = current->rect;
            const ChunkRect& b = other.rect;
            const bool shareVertical = (a.cx1 == b.cx0 || b.cx1 == a.cx0) &&
                                       std::min(a.cz1, b.cz1) > std::max(a.cz0, b.cz0);
            const bool shareHorizontal = (a.cz1 == b.cz0 || b.cz1 == a.cz0) &&
                                         std::min(a.cx1, b.cx1) > std::max(a.cx0, b.cx0);
            if (!shareVertical && !shareHorizontal) {
                continue;
            }
            // Точка входа — середина общего ребра.
            std::int64_t ex = (a.cx0 + a.cx1 + b.cx0 + b.cx1) / 4;
            std::int64_t ez = (a.cz0 + a.cz1 + b.cz0 + b.cz1) / 4;
            ex = std::clamp(ex, other.rect.cx0, other.rect.cx1 - 1);
            ez = std::clamp(ez, other.rect.cz0, other.rect.cz1 - 1);
            const double cost = std::hypot(static_cast<double>(ex - curCx),
                                           static_cast<double>(ez - curCz));
            relax(&other, cost, RouteWaypoint{other.world, other.bindingId, ex, ez, ""});
        }

        // 2. Шов: переход в соседний ЧР через объявленный шов.
        for (const auto& seam : table->seams) {
            if (seam.targetWorld == current->world) {
                continue; // замыкание внутри мира покрывается соседством
            }
            const std::int64_t ex = std::clamp(curCx + seam.shiftU, std::int64_t{0},
                                               std::max<std::int64_t>(0, table->widthChunks - 1));
            const std::int64_t ez = std::clamp(curCz + seam.shiftV, std::int64_t{0},
                                               std::max<std::int64_t>(0, table->heightChunks - 1));
            const ProjectionBinding* next = store_.find_binding_at(seam.targetWorld, ex, ez);
            if (next == nullptr) {
                continue;
            }
            const double cost = std::hypot(static_cast<double>(ex - curCx),
                                           static_cast<double>(ez - curCz)) +
                                kSeamPenaltyChunks;
            relax(next, cost,
                  RouteWaypoint{next->world, next->bindingId, ex, ez, "seam:" + seam.seamId});
        }

        // 3. Портал между измерениями.
        if (request.allowPortals) {
            for (const auto& portal : store_.portals()) {
                const bool forward = portal.fromWorld == current->world &&
                                     portal.fromRect.overlaps(current->rect);
                const bool backward = portal.bidirectional && portal.toWorld == current->world &&
                                      portal.toRect.overlaps(current->rect);
                if (!forward && !backward) {
                    continue;
                }
                const std::string& nextWorld = forward ? portal.toWorld : portal.fromWorld;
                const ChunkRect& target = forward ? portal.toRect : portal.fromRect;
                const std::int64_t ex = (target.cx0 + target.cx1) / 2;
                const std::int64_t ez = (target.cz0 + target.cz1) / 2;
                const ProjectionBinding* next = store_.find_binding_at(nextWorld, ex, ez);
                if (next == nullptr) {
                    continue;
                }
                relax(next, kPortalPenaltyChunks,
                      RouteWaypoint{next->world, next->bindingId, ex, ez,
                                    "portal:" + portal.portalId});
            }
        }
    }

    if (!reached) {
        result.reason = "no route";
        return result;
    }

    // Восстановление пути и подсчёт длины по точкам входа.
    std::vector<RouteWaypoint> path;
    NodeKey key = goalKey;
    while (true) {
        const auto it = arrival.find(key);
        RouteWaypoint point = it != arrival.end()
                                  ? it->second
                                  : RouteWaypoint{std::get<0>(key), std::get<1>(key),
                                                  request.fromCx, request.fromCz, ""};
        path.push_back(point);
        if (key == startKey) {
            break;
        }
        const auto parentIt = parent.find(key);
        if (parentIt == parent.end()) {
            break;
        }
        key = parentIt->second;
    }
    std::reverse(path.begin(), path.end());

    double length = std::hypot(static_cast<double>(path.front().cx - request.fromCx),
                               static_cast<double>(path.front().cz - request.fromCz));
    for (std::size_t i = 1; i < path.size(); ++i) {
        if (path[i].world == path[i - 1].world) {
            length += std::hypot(static_cast<double>(path[i].cx - path[i - 1].cx),
                                 static_cast<double>(path[i].cz - path[i - 1].cz));
        }
    }
    length += std::hypot(static_cast<double>(request.toCx - path.back().cx),
                         static_cast<double>(request.toCz - path.back().cz));

    for (const auto& point : path) {
        if (point.via.rfind("seam:", 0) == 0) {
            ++result.seamsCrossed;
        } else if (point.via.rfind("portal:", 0) == 0) {
            ++result.portalsCrossed;
        }
    }

    result.ok = true;
    result.lengthChunks = length;
    result.path = std::move(path);
    return result;
}

} // namespace riftfall::sgm
