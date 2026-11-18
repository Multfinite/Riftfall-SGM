#include "riftfall/sgm/projection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <unordered_map>

namespace riftfall::sgm {

namespace {

constexpr std::uint32_t kAbiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;

bool is_power_of_two_step(std::uint16_t yaw) noexcept { return yaw % 90U == 0U && yaw < 360U; }

} // namespace

std::string_view projection_profile_name(ProjectionProfile p) noexcept {
    switch (p) {
    case ProjectionProfile::FlatTorus:
        return "FLAT_TORUS";
    case ProjectionProfile::BoundedBox:
        return "BOUNDED_BOX";
    case ProjectionProfile::EndlessPlane:
        return "ENDLESS_PLANE";
    }
    return "UNKNOWN";
}

std::string_view seam_kind_name(SeamKind k) noexcept {
    switch (k) {
    case SeamKind::Meridian:
        return "MERIDIAN";
    case SeamKind::Pole:
        return "POLE";
    case SeamKind::CapContour:
        return "CAP_CONTOUR";
    }
    return "UNKNOWN";
}

std::optional<ProjectionProfile> parse_projection_profile(std::string_view s) noexcept {
    if (s == "FLAT_TORUS") {
        return ProjectionProfile::FlatTorus;
    }
    if (s == "BOUNDED_BOX") {
        return ProjectionProfile::BoundedBox;
    }
    if (s == "ENDLESS_PLANE") {
        return ProjectionProfile::EndlessPlane;
    }
    return std::nullopt;
}

std::optional<SeamKind> parse_seam_kind(std::string_view s) noexcept {
    if (s == "MERIDIAN") {
        return SeamKind::Meridian;
    }
    if (s == "POLE") {
        return SeamKind::Pole;
    }
    if (s == "CAP_CONTOUR") {
        return SeamKind::CapContour;
    }
    return std::nullopt;
}

// --- добавление -------------------------------------------------------------

bool ProjectionStore::add_table(ProjectionTable table, std::string& outError) {
    if (table.world.empty()) {
        outError = "world must not be empty";
        return false;
    }
    if (table.widthChunks <= 0 || table.heightChunks <= 0) {
        outError = "world size must be positive: " + table.world;
        return false;
    }
    if (tableIndex_.count(table.world) != 0) {
        outError = "duplicate projection table for world: " + table.world;
        return false;
    }
    for (const auto& seam : table.seams) {
        if (!is_power_of_two_step(seam.yaw)) {
            outError = "seam yaw must be multiple of 90: " + seam.seamId;
            return false;
        }
        if (seam.axis != 'U' && seam.axis != 'V') {
            outError = "seam axis must be U or V: " + seam.seamId;
            return false;
        }
        if (seam.targetWorld.empty()) {
            outError = "seam targetWorld is required: " + seam.seamId;
            return false;
        }
    }
    for (const auto& cap : table.caps) {
        if (cap.capHalfSideChunks <= 0) {
            outError = "cap half side must be positive: " + cap.capId;
            return false;
        }
        if (cap.side_chunks() > std::min(table.widthChunks, table.heightChunks)) {
            outError = "cap does not fit into world: " + cap.capId;
            return false;
        }
    }
    if (table.profile == ProjectionProfile::FlatTorus && table.seams.size() < 2) {
        outError = "FLAT_TORUS requires two seams: " + table.world;
        return false;
    }
    if (table.profile != ProjectionProfile::FlatTorus && !table.seams.empty()) {
        outError = "pocket world must not declare seams: " + table.world;
        return false;
    }
    if (table.caps.size() > 2) {
        outError = "at most two caps per world: " + table.world;
        return false;
    }
    tableIndex_[table.world] = tables_.size();
    tables_.push_back(std::move(table));
    rebuild_index(tables_.back().world);
    invalidate_cache();
    return true;
}

bool ProjectionStore::add_binding(ProjectionBinding binding, std::string& outError) {
    if (!binding.rect.valid()) {
        outError = "degenerate rectangle in binding: " + binding.bindingId;
        return false;
    }
    if (binding.world.empty()) {
        outError = "binding world must not be empty: " + binding.bindingId;
        return false;
    }
    if (!is_power_of_two_step(binding.yaw)) {
        outError = "binding yaw must be multiple of 90: " + binding.bindingId;
        return false;
    }
    const auto tableIt = tableIndex_.find(binding.world);
    if (tableIt == tableIndex_.end()) {
        outError = "no projection table for world: " + binding.world;
        return false;
    }
    const ProjectionTable& table = tables_[tableIt->second];
    if (binding.projectionVersion != table.projectionVersion) {
        outError = "binding version differs from table: " + binding.bindingId;
        return false;
    }
    if (!table.bounds().contains(binding.rect.cx0, binding.rect.cz0) ||
        !table.bounds().contains(binding.rect.cx1 - 1, binding.rect.cz1 - 1)) {
        outError = "binding outside world bounds: " + binding.bindingId;
        return false;
    }
    bindings_.push_back(std::move(binding));
    rebuild_index(bindings_.back().world);
    invalidate_cache();
    return true;
}

bool ProjectionStore::add_portal(ProjectionPortal portal, std::string& outError) {
    if (portal.portalId.empty()) {
        outError = "portal id must not be empty";
        return false;
    }
    if (portal.fromWorld == portal.toWorld) {
        outError = "portal inside one world is a seam, not a portal: " + portal.portalId;
        return false;
    }
    if (!portal.fromRect.valid() || !portal.toRect.valid()) {
        outError = "portal rectangle is degenerate: " + portal.portalId;
        return false;
    }
    if (!is_power_of_two_step(portal.yaw)) {
        outError = "portal yaw must be multiple of 90: " + portal.portalId;
        return false;
    }
    portals_.push_back(std::move(portal));
    invalidate_cache();
    return true;
}

// --- доступ -----------------------------------------------------------------

void ProjectionStore::clear() {
    tables_.clear();
    bindings_.clear();
    portals_.clear();
    rows_.clear();
    tableIndex_.clear();
    planCache_.clear();
    invalidate_cache();
}

void ProjectionStore::rebuild_index(std::string_view world) {
    RowIndex index;
    const std::string key(world);
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        if (bindings_[i].world == key) {
            index.order.push_back(i);
        }
    }
    std::sort(index.order.begin(), index.order.end(), [this](std::size_t a, std::size_t b) {
        const auto& ra = bindings_[a].rect;
        const auto& rb = bindings_[b].rect;
        if (ra.cx0 != rb.cx0) {
            return ra.cx0 < rb.cx0;
        }
        return ra.cz0 < rb.cz0;
    });
    index.prefixMax.reserve(index.order.size());
    std::int64_t running = std::numeric_limits<std::int64_t>::min();
    for (std::size_t idx : index.order) {
        running = std::max(running, bindings_[idx].rect.cx1);
        index.prefixMax.push_back(running);
    }
    rows_[key] = std::move(index);
}

const ProjectionTable* ProjectionStore::find_table(std::string_view world) const noexcept {
    const auto it = tableIndex_.find(world);
    return it == tableIndex_.end() ? nullptr : &tables_[it->second];
}

const ProjectionBinding* ProjectionStore::find_binding_at(std::string_view world, std::int64_t cx,
                                                         std::int64_t cz) const noexcept {
    const auto it = rows_.find(world);
    if (it == rows_.end()) {
        return nullptr;
    }
    const RowIndex& index = it->second;
    // Кандидаты: все привязки с cx0 <= cx; идём назад, пока префиксный максимум cx1
    // перекрывает cx (классический интервальный поиск).
    auto upper = std::upper_bound(index.order.begin(), index.order.end(), cx,
                                  [this](std::int64_t value, std::size_t idx) {
                                      return value < bindings_[idx].rect.cx0;
                                  });
    if (upper == index.order.begin()) {
        return nullptr;
    }
    std::size_t pos = static_cast<std::size_t>(upper - index.order.begin());
    while (pos > 0) {
        --pos;
        if (index.prefixMax[pos] <= cx) {
            break;
        }
        const ProjectionBinding& candidate = bindings_[index.order[pos]];
        if (candidate.rect.contains(cx, cz)) {
            return &candidate;
        }
    }
    return nullptr;
}

std::vector<const ProjectionBinding*> ProjectionStore::bindings_in_rect(std::string_view world,
                                                                       const ChunkRect& rect) const {
    std::vector<const ProjectionBinding*> out;
    for (const auto& binding : bindings_) {
        if (binding.world == world && binding.rect.overlaps(rect)) {
            out.push_back(&binding);
        }
    }
    return out;
}

std::vector<const ProjectionBinding*> ProjectionStore::bindings_for_region(const EntityRef& ref) const {
    std::vector<const ProjectionBinding*> out;
    for (const auto& binding : bindings_) {
        if (binding.regionRef.index() == ref.index() && binding.regionRef.domain() == ref.domain() &&
            binding.regionRef.service() == ref.service()) {
            out.push_back(&binding);
        }
    }
    return out;
}

std::vector<const ProjectionPortal*> ProjectionStore::portals_between(std::string_view from,
                                                                     std::string_view to) const {
    std::vector<const ProjectionPortal*> out;
    for (const auto& portal : portals_) {
        const bool forward = portal.fromWorld == from && portal.toWorld == to;
        const bool backward = portal.bidirectional && portal.fromWorld == to && portal.toWorld == from;
        if (forward || backward) {
            out.push_back(&portal);
        }
    }
    return out;
}

std::vector<const ProjectionTable*> ProjectionStore::tables() const {
    std::vector<const ProjectionTable*> out;
    out.reserve(tables_.size());
    for (const auto& table : tables_) {
        out.push_back(&table);
    }
    return out;
}

// --- инварианты -------------------------------------------------------------

ProjectionValidation ProjectionStore::validate() {
    ProjectionValidation result;

    for (const auto& table : tables_) {
        if (table.abiVersion != kAbiVersion) {
            result.fail("table ABI version mismatch: " + table.world);
        }
        if (table.profile == ProjectionProfile::FlatTorus) {
            if (table.seams.size() < 2) {
                result.fail("FLAT_TORUS needs two seams: " + table.world);
            }
        } else if (!table.seams.empty() || !table.caps.empty()) {
            result.fail("pocket world must not declare seams or caps: " + table.world);
        }
    }

    // Инвариант 2 и 3: покрытие без пропусков и наложений, уникальность точки.
    for (const auto& table : tables_) {
        std::vector<const ProjectionBinding*> own;
        for (const auto& binding : bindings_) {
            if (binding.world == table.world) {
                own.push_back(&binding);
            }
        }
        std::int64_t covered = 0;
        for (const auto* binding : own) {
            covered += binding->rect.area();
        }
        const std::int64_t expected = table.bounds().area();
        if (covered != expected) {
            result.fail("world " + table.world + ": coverage " + std::to_string(covered) + " != " +
                        std::to_string(expected) + " chunk^2 (" + std::to_string(own.size()) +
                        " bindings)");
        }
        for (std::size_t i = 0; i < own.size(); ++i) {
            for (std::size_t j = i + 1; j < own.size(); ++j) {
                if (own[i]->rect.overlaps(own[j]->rect)) {
                    result.fail("world " + table.world + ": overlap " + own[i]->bindingId + " / " +
                                own[j]->bindingId);
                }
            }
        }
    }

    // Инвариант 5: целочисленные трансформации (схема уже отсекает нецелые сдвиги,
    // здесь проверяется только регистр yaw на случай ручной правки).
    for (const auto& binding : bindings_) {
        if (!is_power_of_two_step(binding.yaw)) {
            result.fail("binding yaw must be multiple of 90: " + binding.bindingId);
        }
    }
    return result;
}

ProjectionValidation ProjectionStore::validate_graph() const {
    ProjectionValidation result;

    // Инвариант 4: у каждого шва есть сосед с таблицей, и пара взаимна.
    std::map<std::pair<std::string, std::string>, std::size_t> seamPairs;
    for (const auto& table : tables_) {
        for (const auto& seam : table.seams) {
            if (tableIndex_.count(seam.targetWorld) == 0) {
                result.fail("seam " + seam.seamId + " of world " + table.world +
                            " targets unknown world " + seam.targetWorld);
                continue;
            }
            seamPairs[{table.world, seam.targetWorld}] += 1;
        }
    }
    for (const auto& [pair, count] : seamPairs) {
        if (pair.first == pair.second) {
            continue; // полюсной шов замыкается внутри мира
        }
        const bool mutual = seamPairs.count({pair.second, pair.first}) != 0;
        if (!mutual) {
            result.fail("seam " + pair.first + " -> " + pair.second + " has no reciprocal seam");
        }
    }

    // Инвариант 6: контур крышки склеен 1:1 с кольцом. Сторона крышки, лежащая на
    // границе мира, считается склеенной, если на этой оси объявлен полюсной шов.
    for (const auto& table : tables_) {
        for (const auto& cap : table.caps) {
            const ChunkRect capRect = cap.rect();
            if (!table.bounds().contains(capRect.cx0, capRect.cz0) ||
                !table.bounds().contains(capRect.cx1 - 1, capRect.cz1 - 1)) {
                result.fail("cap " + cap.capId + " of world " + table.world + " leaves the world");
                continue;
            }
            const bool poleOnU = std::any_of(table.seams.begin(), table.seams.end(),
                                             [](const SeamSpec& s) { return s.kind == SeamKind::Pole && s.axis == 'U'; });
            const bool poleOnV = std::any_of(table.seams.begin(), table.seams.end(),
                                             [](const SeamSpec& s) { return s.kind == SeamKind::Pole && s.axis == 'V'; });
            std::array<bool, 4> glued{false, false, false, false}; // west, east, north, south
            glued[0] = capRect.cx0 == 0 && poleOnU;
            glued[2] = capRect.cz0 == 0 && poleOnV;
            for (const auto& binding : bindings_) {
                if (binding.world != table.world) {
                    continue;
                }
                const ChunkRect& r = binding.rect;
                if (r.cz0 <= capRect.cz0 && r.cz1 >= capRect.cz1 && r.cx1 == capRect.cx0) {
                    glued[0] = true;
                }
                if (r.cz0 <= capRect.cz0 && r.cz1 >= capRect.cz1 && r.cx0 == capRect.cx1) {
                    glued[1] = true;
                }
                if (r.cx0 <= capRect.cx0 && r.cx1 >= capRect.cx1 && r.cz1 == capRect.cz0) {
                    glued[2] = true;
                }
                if (r.cx0 <= capRect.cx0 && r.cx1 >= capRect.cx1 && r.cz0 == capRect.cz1) {
                    glued[3] = true;
                }
            }
            const bool all = std::all_of(glued.begin(), glued.end(), [](bool v) { return v; });
            if (!all) {
                result.fail("cap " + cap.capId + " of world " + table.world +
                            " is not glued to a ring on all four sides");
            }
        }
    }

    // Инвариант 7: портал не соединяет мир сам с собой.
    for (const auto& portal : portals_) {
        if (portal.fromWorld == portal.toWorld) {
            result.fail("portal " + portal.portalId + " connects a world to itself");
        }
        if (tableIndex_.count(portal.fromWorld) == 0 || tableIndex_.count(portal.toWorld) == 0) {
            result.fail("portal " + portal.portalId + " references an unknown world");
        }
    }
    return result;
}

// --- план чанка -------------------------------------------------------------

std::optional<ProjectionPlan> ProjectionStore::plan_chunk(std::string_view world, std::int64_t cx,
                                                          std::int64_t cz) {
    const std::tuple<std::string, std::int64_t, std::int64_t> key{std::string(world), cx, cz};
    const auto cached = planCache_.find(key);
    if (cached != planCache_.end() && cached->second.generation == generation_) {
        return cached->second.plan;
    }

    const ProjectionBinding* binding = find_binding_at(world, cx, cz);
    if (binding == nullptr) {
        return std::nullopt;
    }
    const ProjectionTable* table = find_table(world);
    if (table == nullptr) {
        return std::nullopt;
    }

    ProjectionPlan plan;
    plan.world = std::string(world);
    plan.cx = cx;
    plan.cz = cz;
    plan.bindingId = binding->bindingId;
    plan.regionRef = binding->regionRef;
    plan.band = binding->band;
    plan.yaw = binding->yaw;
    plan.seamId = binding->seamId;
    plan.onSeam = !binding->seamId.empty();
    plan.profile = std::string(projection_profile_name(table->profile));

    // Координаты внутри региона после снятия сдвига шва, приведённые к границам мира.
    std::int64_t localX = cx - binding->du;
    std::int64_t localZ = cz - binding->dv;
    if (table->widthChunks > 0) {
        localX = ((localX % table->widthChunks) + table->widthChunks) % table->widthChunks;
    }
    if (table->heightChunks > 0) {
        localZ = ((localZ % table->heightChunks) + table->heightChunks) % table->heightChunks;
    }
    plan.localCx = localX;
    plan.localCz = localZ;

    planCache_[key] = CachedPlan{generation_, plan};
    return plan;
}

// --- широта/долгота ---------------------------------------------------------

std::optional<LatLonLookup> ProjectionStore::locate_lat_lon(std::string_view world, double latDeg,
                                                           double lonDeg) const {
    const ProjectionTable* table = find_table(world);
    if (table == nullptr || table->widthChunks <= 0 || table->heightChunks <= 0) {
        return std::nullopt;
    }

    // Долгота заворачивается в [−180, 180), широта — в [−90, 90].
    double lon = std::fmod(lonDeg + 180.0, 360.0);
    if (lon < 0.0) {
        lon += 360.0;
    }
    lon -= 180.0;
    const double lat = std::clamp(latDeg, -90.0, 90.0);

    // Спека А §3.2: u по долготе, v — от северного полюса (v = 0) к южному (v = H).
    const double uNorm = (lon + 180.0) / 360.0;
    const double vNorm = (90.0 - lat) / 180.0;

    const double width = static_cast<double>(table->widthChunks);
    const double height = static_cast<double>(table->heightChunks);

    const double uPos = std::clamp(uNorm * width, 0.0, std::nextafter(width, 0.0));
    const double vPos = std::clamp(vNorm * height, 0.0, std::nextafter(height, 0.0));

    LatLonLookup lookup;
    lookup.world = std::string(world);
    lookup.latDeg = lat;
    lookup.lonDeg = lon;
    lookup.cx = static_cast<std::int64_t>(uPos);
    lookup.cz = static_cast<std::int64_t>(vPos);
    lookup.fx = uPos - static_cast<double>(lookup.cx);
    lookup.fz = vPos - static_cast<double>(lookup.cz);

    const ProjectionBinding* binding = find_binding_at(world, lookup.cx, lookup.cz);
    if (binding == nullptr) {
        return std::nullopt; // проекция мира не покрывает эту точку
    }
    lookup.bindingId = binding->bindingId;
    lookup.regionRef = binding->regionRef;
    lookup.band = binding->band;
    lookup.onSeam = !binding->seamId.empty();
    return lookup;
}

// --- JSON -------------------------------------------------------------------

namespace {

nlohmann::json rect_to_json(const ChunkRect& r) {
    return nlohmann::json{{"cx0", r.cx0}, {"cz0", r.cz0}, {"cx1", r.cx1}, {"cz1", r.cz1}};
}

ChunkRect rect_from_json(const nlohmann::json& j) {
    ChunkRect r;
    r.cx0 = j.at("cx0").get<std::int64_t>();
    r.cz0 = j.at("cz0").get<std::int64_t>();
    r.cx1 = j.at("cx1").get<std::int64_t>();
    r.cz1 = j.at("cz1").get<std::int64_t>();
    return r;
}

nlohmann::json table_to_json(const ProjectionTable& t) {
    nlohmann::json seams = nlohmann::json::array();
    for (const auto& s : t.seams) {
        seams.push_back(nlohmann::json{{"seamId", s.seamId},
                                       {"kind", seam_kind_name(s.kind)},
                                       {"axis", std::string(1, s.axis)},
                                       {"at", s.at},
                                       {"shift", nlohmann::json::array({s.shiftU, s.shiftV})},
                                       {"yaw", s.yaw},
                                       {"targetWorld", s.targetWorld}});
    }
    nlohmann::json caps = nlohmann::json::array();
    for (const auto& c : t.caps) {
        caps.push_back(nlohmann::json{{"capId", c.capId},
                                      {"pole", c.pole},
                                      {"capHalfSideChunks", c.capHalfSideChunks},
                                      {"ringsPerHemisphere", c.ringsPerHemisphere},
                                      {"guardBlocks", c.guardBlocks},
                                      {"anchorChunks", nlohmann::json::array({c.anchorCx, c.anchorCz})}});
    }
    return nlohmann::json{{"abiVersion", t.abiVersion},
                          {"world", t.world},
                          {"projectionVersion", t.projectionVersion},
                          {"planetRadiusBlocks", t.planetRadiusBlocks},
                          {"widthChunks", t.widthChunks},
                          {"heightChunks", t.heightChunks},
                          {"profile", projection_profile_name(t.profile)},
                          {"seams", seams},
                          {"caps", caps}};
}

} // namespace

std::string ProjectionStore::dump_json() const {
    nlohmann::json tables = nlohmann::json::array();
    for (const auto& t : tables_) {
        tables.push_back(table_to_json(t));
    }
    nlohmann::json bindings = nlohmann::json::array();
    for (const auto& b : bindings_) {
        bindings.push_back(nlohmann::json{{"bindingId", b.bindingId},
                                          {"world", b.world},
                                          {"projectionVersion", b.projectionVersion},
                                          {"rect", rect_to_json(b.rect)},
                                          {"regionRef",
                                           nlohmann::json{{"serviceId", b.regionRef.serviceId},
                                                          {"domainId", b.regionRef.domainId},
                                                          {"flags", b.regionRef.flags},
                                                          {"ecsId", b.regionRef.ecsId}}},
                                          {"band", b.band},
                                          {"transform", nlohmann::json{{"yaw", b.yaw}, {"du", b.du}, {"dv", b.dv}}},
                                          {"seam", b.seamId.empty() ? nlohmann::json(nullptr)
                                                                    : nlohmann::json{{"seamId", b.seamId}}}});
    }
    nlohmann::json portals = nlohmann::json::array();
    for (const auto& p : portals_) {
        portals.push_back(nlohmann::json{{"portalId", p.portalId},
                                         {"fromWorld", p.fromWorld},
                                         {"toWorld", p.toWorld},
                                         {"fromRect", rect_to_json(p.fromRect)},
                                         {"toRect", rect_to_json(p.toRect)},
                                         {"yaw", p.yaw},
                                         {"bidirectional", p.bidirectional}});
    }
    return nlohmann::json{{"tables", tables}, {"bindings", bindings}, {"portals", portals}}.dump(2);
}

bool ProjectionStore::load_json(std::string_view json, std::string& outError) {
    try {
        const auto doc = nlohmann::json::parse(json.begin(), json.end());
        clear();
        for (const auto& jt : doc.value("tables", nlohmann::json::array())) {
            ProjectionTable table;
            table.world = jt.at("world").get<std::string>();
            table.projectionVersion = jt.value("projectionVersion", 0U);
            table.planetRadiusBlocks = jt.value("planetRadiusBlocks", std::int64_t{0});
            table.widthChunks = jt.at("widthChunks").get<std::int64_t>();
            table.heightChunks = jt.at("heightChunks").get<std::int64_t>();
            table.profile = parse_projection_profile(jt.value("profile", std::string("FLAT_TORUS")))
                                .value_or(ProjectionProfile::FlatTorus);
            for (const auto& js : jt.value("seams", nlohmann::json::array())) {
                SeamSpec seam;
                seam.seamId = js.at("seamId").get<std::string>();
                seam.kind = parse_seam_kind(js.value("kind", std::string("MERIDIAN")))
                                .value_or(SeamKind::Meridian);
                const std::string axis = js.value("axis", std::string("U"));
                seam.axis = axis.empty() ? 'U' : axis.front();
                seam.at = js.value("at", std::int64_t{0});
                if (js.contains("shift") && js["shift"].size() == 2) {
                    seam.shiftU = js["shift"][0].get<std::int64_t>();
                    seam.shiftV = js["shift"][1].get<std::int64_t>();
                }
                seam.yaw = js.value("yaw", std::uint16_t{0});
                seam.targetWorld = js.at("targetWorld").get<std::string>();
                table.seams.push_back(std::move(seam));
            }
            for (const auto& jc : jt.value("caps", nlohmann::json::array())) {
                CapSpec cap;
                cap.capId = jc.at("capId").get<std::string>();
                cap.pole = jc.value("pole", std::string("NORTH"));
                cap.capHalfSideChunks = jc.value("capHalfSideChunks", std::int64_t{1});
                cap.ringsPerHemisphere = jc.value("ringsPerHemisphere", std::uint16_t{1});
                cap.guardBlocks = jc.value("guardBlocks", std::uint16_t{0});
                if (jc.contains("anchorChunks") && jc["anchorChunks"].size() == 2) {
                    cap.anchorCx = jc["anchorChunks"][0].get<std::int64_t>();
                    cap.anchorCz = jc["anchorChunks"][1].get<std::int64_t>();
                }
                table.caps.push_back(std::move(cap));
            }
            if (!add_table(std::move(table), outError)) {
                return false;
            }
        }
        for (const auto& jb : doc.value("bindings", nlohmann::json::array())) {
            ProjectionBinding binding;
            binding.bindingId = jb.at("bindingId").get<std::string>();
            binding.world = jb.at("world").get<std::string>();
            binding.projectionVersion = jb.value("projectionVersion", 0U);
            binding.rect = rect_from_json(jb.at("rect"));
            const auto& ref = jb.at("regionRef");
            binding.regionRef = EntityRef::from_flecs_raw(
                static_cast<ServiceId>(ref.value("serviceId", 1)),
                static_cast<DomainId>(ref.value("domainId", 100)),
                ref.value("ecsId", std::uint64_t{0}), ref.value("flags", 0U));
            binding.band = jb.value("band", 0U);
            if (jb.contains("transform")) {
                const auto& tr = jb["transform"];
                binding.yaw = tr.value("yaw", std::uint16_t{0});
                binding.du = tr.value("du", std::int64_t{0});
                binding.dv = tr.value("dv", std::int64_t{0});
            }
            if (jb.contains("seam") && !jb["seam"].is_null()) {
                binding.seamId = jb["seam"].value("seamId", std::string{});
            }
            if (!add_binding(std::move(binding), outError)) {
                return false;
            }
        }
        for (const auto& jp : doc.value("portals", nlohmann::json::array())) {
            ProjectionPortal portal;
            portal.portalId = jp.at("portalId").get<std::string>();
            portal.fromWorld = jp.at("fromWorld").get<std::string>();
            portal.toWorld = jp.at("toWorld").get<std::string>();
            portal.fromRect = rect_from_json(jp.at("fromRect"));
            portal.toRect = rect_from_json(jp.at("toRect"));
            portal.yaw = jp.value("yaw", std::uint16_t{0});
            portal.bidirectional = jp.value("bidirectional", true);
            if (!add_portal(std::move(portal), outError)) {
                return false;
            }
        }
        return true;
    } catch (const std::exception& e) {
        outError = std::string("invalid projection document: ") + e.what();
        return false;
    }
}

} // namespace riftfall::sgm
