#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/cli.hpp"
#include "riftfall/sgm/http_server.hpp"
#include "riftfall/sgm/projection.hpp"
#include "riftfall/sgm/projection_router.hpp"

#include <filesystem>
#include <fstream>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <string>

using namespace riftfall::sgm;
using namespace riftfall::contracts;

namespace {

// Фикстура: четыре региона чанков (ЧР) по 32×32 чанка, каждый мир — отдельное
// измерение. Мир `r00` имеет полюсную крышку 16×16 в углу (0,0).
ProjectionTable table_of(std::string world, std::uint32_t version = 3, bool withSeams = true,
                         std::string targetU = "riftfall:r10", std::string targetV = "riftfall:r01") {
    ProjectionTable t;
    t.world = std::move(world);
    t.projectionVersion = version;
    t.planetRadiusBlocks = 9556500;
    t.widthChunks = 32;
    t.heightChunks = 32;
    t.profile = ProjectionProfile::FlatTorus;
    if (withSeams) {
        SeamSpec u;
        u.seamId = "meridian";
        u.kind = SeamKind::Meridian;
        u.axis = 'U';
        u.at = 0;
        u.shiftU = 0;
        u.shiftV = 0;
        u.yaw = 0;
        u.targetWorld = std::move(targetU);
        t.seams.push_back(u);
        SeamSpec v;
        v.seamId = "pole";
        v.kind = SeamKind::Pole;
        v.axis = 'V';
        v.at = 0;
        v.shiftU = 16;
        v.shiftV = 0;
        v.yaw = 180;
        v.targetWorld = std::move(targetV);
        t.seams.push_back(v);
    }
    return t;
}

ProjectionBinding binding_of(std::string world, std::string id, ChunkRect rect, std::uint32_t index,
                             std::uint32_t version = 3) {
    ProjectionBinding b;
    b.bindingId = std::move(id);
    b.world = std::move(world);
    b.projectionVersion = version;
    b.rect = rect;
    b.regionRef = EntityRef::from_domain(DomainId::Projection, index);
    return b;
}

} // namespace

TEST_CASE("projection: граф из четырёх взаимных ЧР проходит все инварианты (Q-SW-104)") {
    ProjectionStore store;
    std::string err;

    struct Spec {
        const char* world;
        const char* targetU;
        const char* targetV;
        std::uint32_t base;
    };
    const Spec specs[] = {
        {"riftfall:r00", "riftfall:r10", "riftfall:r01", 0},
        {"riftfall:r10", "riftfall:r11", "riftfall:r00", 10},
        {"riftfall:r01", "riftfall:r00", "riftfall:r11", 20},
        {"riftfall:r11", "riftfall:r01", "riftfall:r10", 30},
    };

    for (const auto& spec : specs) {
        auto table = table_of(spec.world, 3, true, spec.targetU, spec.targetV);
        for (auto& seam : table.seams) {
            seam.kind = SeamKind::Meridian; // границы между ЧР — меридианные швы
        }
        REQUIRE(store.add_table(std::move(table), err));
        const std::string world = spec.world;
        REQUIRE(store.add_binding(binding_of(world, world + "-sw", {0, 0, 16, 16}, spec.base + 0), err));
        REQUIRE(store.add_binding(binding_of(world, world + "-se", {16, 0, 32, 16}, spec.base + 1), err));
        REQUIRE(store.add_binding(binding_of(world, world + "-nw", {0, 16, 16, 32}, spec.base + 2), err));
        REQUIRE(store.add_binding(binding_of(world, world + "-ne", {16, 16, 32, 32}, spec.base + 3), err));
    }

    const auto validation = store.validate();
    INFO("validate: " << (validation.errors.empty() ? "" : validation.errors.front()));
    CHECK(validation.ok);
    const auto graph = store.validate_graph();
    INFO("graph: " << (graph.errors.empty() ? "" : graph.errors.front()));
    CHECK(graph.ok);
    CHECK(store.binding_count() == 16);
    CHECK(store.tables().size() == 4);

    // Обратная выборка точки в каждом ЧР возвращает свою привязку.
    for (const auto& spec : specs) {
        const auto* hit = store.find_binding_at(spec.world, 5, 5);
        REQUIRE(hit != nullptr);
        CHECK(hit->bindingId == std::string(spec.world) + "-sw");
    }
}

TEST_CASE("projection: крышка не приклеена к кольцу — ошибка графа") {
    ProjectionStore store;
    std::string err;
    auto table = table_of("riftfall:r00");
    CapSpec cap;
    cap.capId = "N";
    cap.pole = "NORTH";
    cap.capHalfSideChunks = 8;
    cap.ringsPerHemisphere = 8;
    cap.anchorCx = 8; // крышка внутри мира, но кольца вокруг нет
    cap.anchorCz = 8;
    table.caps.push_back(cap);
    REQUIRE(store.add_table(std::move(table), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "only", {0, 0, 32, 32}, 0), err));

    const auto graph = store.validate_graph();
    CHECK(!graph.ok);
    bool mentionsCap = false;
    for (const auto& e : graph.errors) {
        if (e.find("not glued") != std::string::npos) {
            mentionsCap = true;
        }
    }
    CHECK(mentionsCap);
}

TEST_CASE("projection: крышка, приклеенная к кольцу по всем сторонам, принимается") {
    ProjectionStore store;
    std::string err;
    auto table = table_of("riftfall:r00", 3, true, "riftfall:r00", "riftfall:r00");
    for (auto& seam : table.seams) {
        seam.kind = SeamKind::Pole; // шов замыкается внутри этого же мира
    }
    CapSpec cap;
    cap.capId = "N";
    cap.pole = "NORTH";
    cap.capHalfSideChunks = 8;
    cap.ringsPerHemisphere = 8;
    cap.anchorCx = 8;
    cap.anchorCz = 8;
    table.caps.push_back(cap);
    REQUIRE(store.add_table(std::move(table), err));

    // Крышка [8,24)×[8,24) и кольцо вокруг неё.
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "cap", {8, 8, 24, 24}, 0), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "west", {0, 8, 8, 24}, 1), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "east", {24, 8, 32, 24}, 2), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "north", {0, 24, 32, 32}, 3), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "south", {0, 0, 32, 8}, 4), err));

    const auto validation = store.validate();
    INFO("validate: " << (validation.errors.empty() ? "" : validation.errors.front()));
    CHECK(validation.ok);
    const auto graph = store.validate_graph();
    INFO("graph: " << (graph.errors.empty() ? "" : graph.errors.front()));
    CHECK(graph.ok);
}

TEST_CASE("projection: наложение и пропуск покрытия ловятся") {
    ProjectionStore overlapping;
    std::string err;
    REQUIRE(overlapping.add_table(table_of("riftfall:r00"), err));
    REQUIRE(overlapping.add_binding(binding_of("riftfall:r00", "a", {0, 0, 20, 32}, 0), err));
    REQUIRE(overlapping.add_binding(binding_of("riftfall:r00", "b", {16, 0, 32, 32}, 1), err));
    const auto overlap = overlapping.validate();
    CHECK(!overlap.ok);

    ProjectionStore gap;
    REQUIRE(gap.add_table(table_of("riftfall:r00"), err));
    REQUIRE(gap.add_binding(binding_of("riftfall:r00", "a", {0, 0, 16, 32}, 0), err));
    const auto hole = gap.validate();
    CHECK(!hole.ok);
}

TEST_CASE("projection: некорректные привязки отклоняются при добавлении") {
    ProjectionStore store;
    std::string err;
    REQUIRE(store.add_table(table_of("riftfall:r00"), err));

    ProjectionBinding degenerate = binding_of("riftfall:r00", "bad", {5, 5, 5, 9}, 0);
    CHECK(!store.add_binding(degenerate, err));

    ProjectionBinding badYaw = binding_of("riftfall:r00", "yaw45", {0, 0, 8, 8}, 0);
    badYaw.yaw = 45;
    CHECK(!store.add_binding(badYaw, err));

    ProjectionBinding wrongVersion = binding_of("riftfall:r00", "v99", {0, 0, 8, 8}, 0, 99);
    CHECK(!store.add_binding(wrongVersion, err));

    ProjectionBinding unknownWorld = binding_of("riftfall:nowhere", "w", {0, 0, 8, 8}, 0);
    CHECK(!store.add_binding(unknownWorld, err));

    ProjectionBinding outside = binding_of("riftfall:r00", "out", {24, 24, 40, 40}, 0);
    CHECK(!store.add_binding(outside, err));
}

TEST_CASE("projection: шов в несуществующий мир и портал внутри мира отклоняются") {
    ProjectionStore store;
    std::string err;
    auto table = table_of("riftfall:r00");
    table.seams[0].targetWorld = "riftfall:missing";
    REQUIRE(store.add_table(std::move(table), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "only", {0, 0, 32, 32}, 0), err));

    const auto graph = store.validate_graph();
    bool mentionsMissing = false;
    for (const auto& e : graph.errors) {
        if (e.find("riftfall:missing") != std::string::npos) {
            mentionsMissing = true;
        }
    }
    CHECK(mentionsMissing);

    ProjectionPortal sameWorld;
    sameWorld.portalId = "p1";
    sameWorld.fromWorld = "riftfall:r00";
    sameWorld.toWorld = "riftfall:r00";
    sameWorld.fromRect = {0, 0, 8, 8};
    sameWorld.toRect = {8, 8, 16, 16};
    CHECK(!store.add_portal(sameWorld, err));
}

TEST_CASE("projection: поиск точки, прямоугольника и региона") {
    ProjectionStore store;
    std::string err;
    REQUIRE(store.add_table(table_of("riftfall:r00"), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "sw", {0, 0, 16, 16}, 7), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "se", {16, 0, 32, 16}, 8), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "nw", {0, 16, 16, 32}, 9), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "ne", {16, 16, 32, 32}, 10), err));

    const ProjectionBinding* hit = store.find_binding_at("riftfall:r00", 3, 5);
    REQUIRE(hit != nullptr);
    CHECK(hit->bindingId == "sw");
    CHECK(store.find_binding_at("riftfall:r00", 31, 31)->bindingId == "ne");
    CHECK(store.find_binding_at("riftfall:r00", 32, 5) == nullptr);
    CHECK(store.find_binding_at("riftfall:unknown", 1, 1) == nullptr);

    const auto inside = store.bindings_in_rect("riftfall:r00", {14, 14, 18, 18});
    CHECK(inside.size() == 4);

    const EntityRef region = EntityRef::from_domain(DomainId::Projection, 8);
    const auto ofRegion = store.bindings_for_region(region);
    REQUIRE(ofRegion.size() == 1);
    CHECK(ofRegion.front()->bindingId == "se");
}

TEST_CASE("projection: JSON round-trip сохраняет состояние и инварианты") {
    ProjectionStore store;
    std::string err;
    REQUIRE(store.add_table(table_of("riftfall:r00"), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "sw", {0, 0, 16, 16}, 0), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "se", {16, 0, 32, 16}, 1), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "nw", {0, 16, 16, 32}, 2), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "ne", {16, 16, 32, 32}, 3), err));

    const std::string dump = store.dump_json();

    ProjectionStore restored;
    REQUIRE(restored.load_json(dump, err));
    CHECK(restored.binding_count() == store.binding_count());
    CHECK(restored.portal_count() == store.portal_count());
    CHECK(restored.find_table("riftfall:r00") != nullptr);
    CHECK(restored.validate().ok);
    const auto* hit = restored.find_binding_at("riftfall:r00", 20, 20);
    REQUIRE(hit != nullptr);
    CHECK(hit->bindingId == "ne");
}

TEST_CASE("projection: HTTP отдаёт состояние, мир, швы, регион и привязки") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "riftfall_sgm_projection_http";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    ProjectionStore builder;
    std::string err;
    REQUIRE(builder.add_table(table_of("riftfall:r00", 3, true, "riftfall:r00", "riftfall:r00"), err));
    REQUIRE(builder.add_binding(binding_of("riftfall:r00", "sw", {0, 0, 16, 16}, 0), err));
    REQUIRE(builder.add_binding(binding_of("riftfall:r00", "se", {16, 0, 32, 16}, 1), err));
    REQUIRE(builder.add_binding(binding_of("riftfall:r00", "nw", {0, 16, 16, 32}, 2), err));
    REQUIRE(builder.add_binding(binding_of("riftfall:r00", "ne", {16, 16, 32, 32}, 3), err));
    {
        std::ofstream out(dir / "projection.json", std::ios::binary);
        out << builder.dump_json();
    }

    SgmHttpServer server(dir.string(), "");
    REQUIRE(server.start_async("127.0.0.1", 0));
    const std::uint16_t port = server.bound_port();
    REQUIRE(port != 0);

    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(5, 0);

    SUBCASE("состояние проекции готово") {
        const auto res = cli.Get("/projection/state");
        REQUIRE(res);
        CHECK(res->status == 200);
        const auto body = nlohmann::json::parse(res->body);
        CHECK(body["ready"].get<bool>());
        CHECK(body["worlds"].get<std::size_t>() == 1);
        CHECK(body["bindings"].get<std::size_t>() == 4);
        CHECK(body["errors"].empty());
    }

    SUBCASE("список миров и швы") {
        const auto worlds = cli.Get("/projection/worlds");
        REQUIRE(worlds);
        CHECK(worlds->status == 200);
        const auto list = nlohmann::json::parse(worlds->body);
        REQUIRE(list["worlds"].size() == 1);
        CHECK(list["worlds"][0]["world"].get<std::string>() == "riftfall:r00");
        CHECK(list["worlds"][0]["seams"].get<std::size_t>() == 2);

        const auto seams = cli.Get("/projection/worlds/riftfall:r00/seams");
        REQUIRE(seams);
        CHECK(seams->status == 200);
        const auto seamBody = nlohmann::json::parse(seams->body);
        REQUIRE(seamBody["seams"].size() == 2);
        CHECK(seamBody["seams"][1]["targetWorld"].get<std::string>() == "riftfall:r00");
        CHECK(seamBody["seams"][1]["yaw"].get<int>() == 180);
    }

    SUBCASE("регион по точке и ошибка вне мира") {
        const auto hit = cli.Get("/projection/worlds/riftfall:r00/region?cx=20&cz=20");
        REQUIRE(hit);
        CHECK(hit->status == 200);
        const auto body = nlohmann::json::parse(hit->body);
        CHECK(body["bindingId"].get<std::string>() == "ne");
        CHECK(body["regionRef"]["domainId"].get<int>() == static_cast<int>(DomainId::Projection));

        const auto miss = cli.Get("/projection/worlds/riftfall:r00/region?cx=99&cz=99");
        REQUIRE(miss);
        CHECK(miss->status == 404);
    }

    SUBCASE("привязки в прямоугольнике") {
        const auto res = cli.Get("/projection/worlds/riftfall:r00/bindings?cx0=14&cz0=14&cx1=18&cz1=18");
        REQUIRE(res);
        CHECK(res->status == 200);
        const auto body = nlohmann::json::parse(res->body);
        CHECK(body["bindings"].size() == 4);
    }

    SUBCASE("план чанка") {
        const auto ok = cli.Get("/projection/worlds/riftfall:r00/build-plan?cx=20&cz=20");
        REQUIRE(ok);
        CHECK(ok->status == 200);
        const auto body = nlohmann::json::parse(ok->body);
        CHECK(body["bindingId"].get<std::string>() == "ne");
        CHECK(body["localCx"].get<std::int64_t>() == 20);
        CHECK(body["onSeam"].get<bool>() == false);
        CHECK(body["profile"].get<std::string>() == "FLAT_TORUS");

        const auto miss = cli.Get("/projection/worlds/riftfall:r00/build-plan?cx=99&cz=1");
        REQUIRE(miss);
        CHECK(miss->status == 404);
    }

    SUBCASE("перевод широты и долготы в чанк") {
        const auto hit = cli.Get("/projection/worlds/riftfall:r00/locate?lat=0&lon=0");
        REQUIRE(hit);
        CHECK(hit->status == 200);
        const auto body = nlohmann::json::parse(hit->body);
        CHECK(body["cx"].get<std::int64_t>() == 16); // 32 чанка ширины, середина
        CHECK(body["cz"].get<std::int64_t>() == 16);
        CHECK(body["bindingId"].get<std::string>() == "ne");
        CHECK(body["lat"].get<double>() == 0.0);

        const auto bad = cli.Get("/projection/worlds/riftfall:r00/locate?lat=123&lon=0");
        REQUIRE(bad);
        CHECK(bad->status == 400);

        const auto unknown = cli.Get("/projection/worlds/riftfall:none/locate?lat=0&lon=0");
        REQUIRE(unknown);
        CHECK(unknown->status == 404);
    }

    server.stop();
    fs::remove_all(dir, ec);
}

TEST_CASE("projection: план чанка через шов снимает сдвиг и кэшируется") {
    ProjectionStore store;
    std::string err;
    auto table = table_of("riftfall:r00", 3, true, "riftfall:r00", "riftfall:r00");
    for (auto& seam : table.seams) {
        seam.kind = SeamKind::Pole;
    }
    REQUIRE(store.add_table(std::move(table), err));

    // Привязка за полюсным швом: сдвиг du = 16 чанков.
    ProjectionBinding crossed = binding_of("riftfall:r00", "across", {16, 0, 32, 16}, 5);
    crossed.du = 16;
    crossed.yaw = 180;
    crossed.seamId = "pole";
    REQUIRE(store.add_binding(crossed, err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "rest", {0, 0, 32, 32}, 6), err));

    const auto plan = store.plan_chunk("riftfall:r00", 20, 4);
    REQUIRE(plan.has_value());
    CHECK(plan->bindingId == "across");
    CHECK(plan->onSeam);
    CHECK(plan->yaw == 180);
    CHECK(plan->localCx == 4);  // 20 - 16
    CHECK(plan->localCz == 4);
    CHECK(plan->profile == "FLAT_TORUS");

    const auto plain = store.plan_chunk("riftfall:r00", 2, 30);
    REQUIRE(plain.has_value());
    CHECK(!plain->onSeam);
    CHECK(plain->localCx == 2);

    CHECK(!store.plan_chunk("riftfall:r00", 99, 99).has_value());
    CHECK(!store.plan_chunk("riftfall:unknown", 1, 1).has_value());

    // Кэш сбрасывается при изменении хранилища: после добавления привязки,
    // перекрывающей точку, план пересчитывается.
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "rest2", {0, 16, 32, 32}, 7), err));
    const auto afterChange = store.plan_chunk("riftfall:r00", 20, 4);
    REQUIRE(afterChange.has_value());
    CHECK(afterChange->bindingId == "across"); // точка по-прежнему в этой привязке
}

TEST_CASE("router: маршрут внутри мира, через шов и через портал") {
    ProjectionStore store;
    std::string err;

    // Два смежных ЧР по 16 чанков и карманный мир, связанный порталом.
    for (const char* world : {"riftfall:r00", "riftfall:r10"}) {
        ProjectionTable table;
        table.world = world;
        table.projectionVersion = 1;
        table.widthChunks = 16;
        table.heightChunks = 16;
        table.profile = ProjectionProfile::FlatTorus;
        const std::string other = std::string(world) == "riftfall:r00" ? "riftfall:r10" : "riftfall:r00";
        table.seams.push_back(SeamSpec{"meridian", SeamKind::Meridian, 'U', 0, 0, 0, 0, other});
        table.seams.push_back(SeamSpec{"pole", SeamKind::Pole, 'V', 0, 0, 0, 180, world});
        REQUIRE(store.add_table(std::move(table), err));
        REQUIRE(store.add_binding(binding_of(world, std::string(world) + "-west", {0, 0, 8, 16}, 0, 1), err));
        REQUIRE(store.add_binding(binding_of(world, std::string(world) + "-east", {8, 0, 16, 16}, 1, 1), err));
    }

    ProjectionTable pocket;
    pocket.world = "riftfall:bunker";
    pocket.projectionVersion = 1;
    pocket.widthChunks = 8;
    pocket.heightChunks = 8;
    pocket.profile = ProjectionProfile::BoundedBox;
    REQUIRE(store.add_table(std::move(pocket), err));
    REQUIRE(store.add_binding(binding_of("riftfall:bunker", "bunker", {0, 0, 8, 8}, 2, 1), err));

    ProjectionPortal portal;
    portal.portalId = "lift";
    portal.fromWorld = "riftfall:r00";
    portal.toWorld = "riftfall:bunker";
    portal.fromRect = {0, 0, 4, 4};
    portal.toRect = {0, 0, 4, 4};
    REQUIRE(store.add_portal(portal, err));

    ProjectionRouter router(store);

    SUBCASE("внутри одного ЧР") {
        RouteRequest req{"riftfall:r00", 1, 1, "riftfall:r00", 6, 6, true};
        const auto res = router.route(req);
        REQUIRE(res.ok);
        CHECK(res.seamsCrossed == 0);
        CHECK(res.portalsCrossed == 0);
        CHECK(res.lengthChunks > 0.0);
    }

    SUBCASE("через шов в соседний ЧР") {
        RouteRequest req{"riftfall:r00", 2, 2, "riftfall:r10", 2, 2, true};
        const auto res = router.route(req);
        INFO("reason: " << res.reason);
        REQUIRE(res.ok);
        CHECK(res.seamsCrossed >= 1);
        CHECK(res.portalsCrossed == 0);
        CHECK(res.path.front().world == "riftfall:r00");
        CHECK(res.path.back().world == "riftfall:r10");
    }

    SUBCASE("через портал в карманный мир") {
        RouteRequest req{"riftfall:r00", 1, 1, "riftfall:bunker", 5, 5, true};
        const auto res = router.route(req);
        INFO("reason: " << res.reason);
        REQUIRE(res.ok);
        CHECK(res.portalsCrossed == 1);
        CHECK(res.path.back().world == "riftfall:bunker");
    }

    SUBCASE("порталы запрещены — маршрута в карманный мир нет") {
        RouteRequest req{"riftfall:r00", 1, 1, "riftfall:bunker", 5, 5, false};
        const auto res = router.route(req);
        CHECK(!res.ok);
    }

    SUBCASE("точка вне мира") {
        RouteRequest req{"riftfall:r00", 99, 99, "riftfall:r00", 1, 1, true};
        const auto res = router.route(req);
        CHECK(!res.ok);
        CHECK(res.reason == "no binding at start point");
    }
}

TEST_CASE("delta: конфликт отклоняется, корректный документ применяется и сохраняется") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "riftfall_sgm_delta";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    SgmHttpServer server(dir.string(), "");
    REQUIRE(server.start_async("127.0.0.1", 0));
    const std::uint16_t port = server.bound_port();
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(5, 0);

    // Корректный документ: один мир, четыре привязки, швы внутрь мира.
    ProjectionStore good;
    std::string err;
    REQUIRE(good.add_table(table_of("riftfall:r00", 2, true, "riftfall:r00", "riftfall:r00"), err));
    REQUIRE(good.add_binding(binding_of("riftfall:r00", "sw", {0, 0, 16, 16}, 0, 2), err));
    REQUIRE(good.add_binding(binding_of("riftfall:r00", "se", {16, 0, 32, 16}, 1, 2), err));
    REQUIRE(good.add_binding(binding_of("riftfall:r00", "nw", {0, 16, 16, 32}, 2, 2), err));
    REQUIRE(good.add_binding(binding_of("riftfall:r00", "ne", {16, 16, 32, 32}, 3, 2), err));

    const std::string goodDoc = nlohmann::json{{"document", nlohmann::json::parse(good.dump_json())}}.dump();
    const auto applied = cli.Post("/internal/projection/delta", goodDoc, "application/json");
    REQUIRE(applied);
    CHECK(applied->status == 200);
    CHECK(nlohmann::json::parse(applied->body)["bindings"].get<std::size_t>() == 4);
    CHECK(fs::exists(dir / "projection.json")); // сохранилось на диск

    // Перезапуск: новый экземпляр сервиса на том же каталоге поднимает проекцию с диска.
    server.stop();
    {
        SgmHttpServer restarted(dir.string(), "");
        REQUIRE(restarted.start_async("127.0.0.1", 0));
        httplib::Client cli2("127.0.0.1", restarted.bound_port());
        cli2.set_connection_timeout(5, 0);
        const auto state = cli2.Get("/projection/state");
        REQUIRE(state);
        const auto stateBody = nlohmann::json::parse(state->body);
        CHECK(stateBody["bindings"].get<std::size_t>() == 4);
        CHECK(stateBody["worlds"].get<std::size_t>() == 1);
        CHECK(stateBody["ready"].get<bool>());
        restarted.stop();
    }

    SgmHttpServer server2(dir.string(), "");
    REQUIRE(server2.start_async("127.0.0.1", 0));
    httplib::Client cli3("127.0.0.1", server2.bound_port());
    cli3.set_connection_timeout(5, 0);
    cli3.set_read_timeout(5, 0);

    // Конфликтный документ: неполное покрытие -> 409 и состояние не меняется.
    ProjectionStore bad;
    REQUIRE(bad.add_table(table_of("riftfall:r00", 2, true, "riftfall:r00", "riftfall:r00"), err));
    REQUIRE(bad.add_binding(binding_of("riftfall:r00", "only", {0, 0, 16, 16}, 0, 2), err));
    const std::string badDoc = nlohmann::json{{"document", nlohmann::json::parse(bad.dump_json())}}.dump();
    const auto rejected = cli3.Post("/internal/projection/delta", badDoc, "application/json");
    REQUIRE(rejected);
    CHECK(rejected->status == 409);
    CHECK(nlohmann::json::parse(rejected->body)["code"].get<std::string>() == "ProjectionRejected");

    const auto state = cli3.Get("/projection/state");
    REQUIRE(state);
    const auto stateBody = nlohmann::json::parse(state->body);
    CHECK(stateBody["bindings"].get<std::size_t>() == 4); // прежнее состояние цело
    CHECK(stateBody["ready"].get<bool>());

    server2.stop();
    fs::remove_all(dir, ec);
}

TEST_CASE("cli: status и doctor дают машинный вывод и правильные коды") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "riftfall_sgm_cli";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    ProjectionStore store;
    std::string err;
    REQUIRE(store.add_table(table_of("riftfall:r00", 1, true, "riftfall:r00", "riftfall:r00"), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "sw", {0, 0, 16, 16}, 0, 1), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "se", {16, 0, 32, 16}, 1, 1), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "nw", {0, 16, 16, 32}, 2, 1), err));
    REQUIRE(store.add_binding(binding_of("riftfall:r00", "ne", {16, 16, 32, 32}, 3, 1), err));
    {
        std::ofstream out(dir / "projection.json", std::ios::binary);
        out << store.dump_json();
    }

    riftfall::sgm::cli::Options options;
    options.dataDir = dir.string();
    options.json = true;
    options.port = 1; // заведомо свободный порт

    const auto status = riftfall::sgm::cli::run_status(options);
    CHECK(status.code == riftfall::sgm::cli::kOk);
    const auto statusJson = nlohmann::json::parse(status.dataJson);
    CHECK(statusJson["projectionWorlds"].get<std::size_t>() == 1);
    CHECK(statusJson["bindings"].get<std::size_t>() == 4);
    CHECK(statusJson["ready"].get<bool>());

    const auto doctor = riftfall::sgm::cli::run_doctor(options);
    INFO("doctor: " << doctor.dataJson);
    CHECK(doctor.code == riftfall::sgm::cli::kOk);
    CHECK(nlohmann::json::parse(doctor.dataJson)["failed"].get<int>() == 0);

    fs::remove_all(dir, ec);
}

TEST_CASE("locate: широта и долгота переводятся в чанк и находят регион") {
    ProjectionStore store;
    std::string err;
    ProjectionTable table;
    table.world = "riftfall:r00";
    table.projectionVersion = 1;
    table.widthChunks = 36;
    table.heightChunks = 18;
    table.profile = ProjectionProfile::FlatTorus;
    table.seams.push_back(SeamSpec{"meridian", SeamKind::Meridian, 'U', 0, 0, 0, 0, "riftfall:r00"});
    table.seams.push_back(SeamSpec{"pole", SeamKind::Pole, 'V', 0, 0, 0, 180, "riftfall:r00"});
    REQUIRE(store.add_table(std::move(table), err));
    // 3 × 3 привязки по 12 × 6 чанков.
    std::uint32_t index = 0;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            REQUIRE(store.add_binding(binding_of("riftfall:r00", "b" + std::to_string(index),
                                                 {col * 12, row * 6, col * 12 + 12, row * 6 + 6},
                                                 index, 1), err));
            ++index;
        }
    }

    // Эквивалент Спеки А §3.2: u от −180°, v от северного полюса.
    const auto equator0 = store.locate_lat_lon("riftfall:r00", 0.0, 0.0);
    REQUIRE(equator0.has_value());
    CHECK(equator0->cx == 18); // середина по долготе
    CHECK(equator0->cz == 9);  // середина от севера к югу
    CHECK(equator0->bindingId == "b4");
    CHECK(!equator0->onSeam);

    const auto west = store.locate_lat_lon("riftfall:r00", 0.0, -180.0);
    REQUIRE(west.has_value());
    CHECK(west->cx == 0);
    CHECK(west->bindingId == "b3"); // строка экватора (cz = 9), первая колонка

    const auto north = store.locate_lat_lon("riftfall:r00", 90.0, 0.0);
    REQUIRE(north.has_value());
    CHECK(north->cz == 0);

    const auto south = store.locate_lat_lon("riftfall:r00", -90.0, 0.0);
    REQUIRE(south.has_value());
    CHECK(south->cz == 17); // последняя строка: v = H даёт H, ограничение до H-1

    // Долгота заворачивается: 181° == −179°.
    const auto wrapped = store.locate_lat_lon("riftfall:r00", 0.0, 181.0);
    REQUIRE(wrapped.has_value());
    CHECK(wrapped->lonDeg < -178.9);
    CHECK(wrapped->cx == 0);

    // Точка вне проекции: мир без таблицы.
    CHECK(!store.locate_lat_lon("riftfall:unknown", 0.0, 0.0).has_value());
}

TEST_CASE("projection: карманный мир не объявляет швы") {
    ProjectionStore store;
    std::string err;
    ProjectionTable pocket;
    pocket.world = "riftfall:bunker";
    pocket.widthChunks = 8;
    pocket.heightChunks = 8;
    pocket.profile = ProjectionProfile::BoundedBox;
    CHECK(store.add_table(pocket, err)); // без швов — допустимо

    ProjectionTable badPocket = pocket;
    badPocket.world = "riftfall:bunker_seam";
    badPocket.seams.push_back(SeamSpec{"s", SeamKind::Meridian, 'U', 0, 0, 0, 0, "riftfall:bunker"});
    CHECK(!store.add_table(badPocket, err));
}
