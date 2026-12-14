#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/http_server.hpp"
#include "riftfall/sgm/json_codecs.hpp"
#include "riftfall/sgm/save_store.hpp"
#include "riftfall/sgm/service_bootstrap.hpp"
#include "riftfall/sgm/shm_vector_writer.hpp"
#include "riftfall/sgm/topology.hpp"

#include <httplib.h>

#include <filesystem>
#include <string>

using namespace riftfall::sgm;
using namespace riftfall::contracts;

namespace {

// Жёсткий `/tmp` на Windows указывает в корень текущего диска; берём каталог ОС.
std::filesystem::path temp_dir() {
    static const std::filesystem::path base = [] {
        std::error_code ec;
        const auto dir = std::filesystem::temp_directory_path(ec) / "riftfall_sgm_tests";
        std::filesystem::create_directories(dir, ec);
        return dir;
    }();
    return base;
}

} // namespace

TEST_CASE("5-level TopologyGraph invariants and flecs EntityRef generation guard") {
    SgmUniverse uni;
    auto& w = uni.create_default_planet_world("earth-0", "Terra Nova", 128, 64,
                                              WorldTopologyProfile::CylinderAntipodal1B);
    const auto rep = uni.validate_world("earth-0");
    INFO("Errors: " << (rep.errors.empty() ? "" : rep.errors.front()));
    CHECK(rep.ok);
    CHECK(w.nodeRefs.size() >= 12);
    CHECK(w.edges.size() >= 6);
    CHECK(w.excessMarkers.size() >= 1);

    // Check native flecs index & slot recycle generation bump.
    const EntityRef tmp1 = uni.add_topo_node(w, w.passport.ref, TopologyLevel::MacroLandOcean,
                                             DomainId::Topo, "ISLAND", "Temp Isle", MediumType::Land,
                                             0, 120, 3, "island", 500, 100);
    const auto* found1 = uni.find_node(tmp1);
    REQUIRE(found1 != nullptr);
    CHECK(found1->name == "Temp Isle");
    CHECK(uni.remove_topo_node(tmp1));
    CHECK(uni.find_node(tmp1) == nullptr);

    const EntityRef tmp2 = uni.add_topo_node(w, w.passport.ref, TopologyLevel::MacroLandOcean,
                                             DomainId::Topo, "ISLAND", "Reborn Isle", MediumType::Land,
                                             0, 120, 3, "island", 510, 100);
    // flecs recycles slot index and bumps generation
    CHECK(tmp2.index() == tmp1.index());
    CHECK(tmp2.generation() > tmp1.generation());
    CHECK(uni.find_node(tmp1) == nullptr);
    CHECK(uni.find_node(tmp2) != nullptr);
}

TEST_CASE("Negative invariant detection: level inversion & degenerate polygon") {
    SgmUniverse uni;
    auto& w = uni.create_default_planet_world("bad-world", "Bad", 64, 32);
    const EntityRef child = w.nodeRefs.back(); // Level 5 leaf
    // Attach a Level 3 node underneath Level 5 leaf -> must fail validate_world
    uni.add_topo_node(w, child, TopologyLevel::LargeFeature, DomainId::Topo, "RIVER", "Inverted",
                      MediumType::WaterSurface, 60, 70, 1, "river", 10, 10);
    w.polygons.push_back(PolygonVolume3D{
        w.passport.ref,
        "Broken",
        PolygonKind::Continent,
        MediumType::Land,
        1,
        0,
        100,
        4,
        "wild",
        false,
        {{0, 0}, {10, 0}, {20, 0}}, // collinear -> zero area
        std::nullopt,
    });
    const auto rep = uni.validate_world("bad-world");
    CHECK(!rep.ok);
    CHECK(rep.errors.size() >= 2);
}

TEST_CASE("Cylinder seam wrap, polar 1B antipodes, arbitrary sizes, and subterranean 3D bounds") {
    SgmUniverse uni;
    // Arbitrary non-2:1 square world 96x96 chunks (1536 x 1536 blocks)
    auto& w = uni.create_default_planet_world("sq-world", "Square Planet", 96, 96,
                                              WorldTopologyProfile::CylinderAntipodal1B);
    const auto rep = uni.validate_world("sq-world");
    CHECK(rep.ok);

    // Query near seam on Seam-Bridge Continent (at x = 2% of W wrapped vs x = 102% of W)
    const std::int32_t W = w.passport.width_blocks();
    const auto qWrapA = uni.query_point("sq-world", 20, 68, 50);
    const auto qWrapB = uni.query_point("sq-world", W + 20, 68, 50);
    REQUIRE(qWrapA.dominant.has_value());
    REQUIRE(qWrapB.dominant.has_value());
    CHECK(qWrapA.foldedX == qWrapB.foldedX);
    CHECK(qWrapA.dominant->ref == qWrapB.dominant->ref);
    CHECK(qWrapA.dominant->name == "Seam-Bridge Continent");

    // Query Novograd surface (y=68) vs Deep Metro & Karst (y=-30) at same (x, z)
    const std::int32_t cityX = static_cast<std::int32_t>(0.325 * W);
    const std::int32_t cityZ = static_cast<std::int32_t>(-0.18 * (w.passport.height_blocks() / 2.0));
    const auto qSurface = uni.query_point("sq-world", cityX, 68, cityZ);
    const auto qUnderground = uni.query_point("sq-world", cityX, -30, cityZ);
    REQUIRE(qSurface.dominant.has_value());
    REQUIRE(qUnderground.dominant.has_value());
    CHECK(qSurface.dominant->name == "Novograd Central Quarter");
    CHECK(qUnderground.dominant->name == "Deep Metro & Karst Sector B");
    CHECK(qUnderground.dominant->subterranean);

    // Polar 1B antipode involution
    const auto a1 = uni.query_antipode("sq-world", 300, 770, 45.0F);
    CHECK(a1.crossesPole);
    CHECK(a1.poleSide == "SOUTH_POLE");
    CHECK(a1.exitX == fold_coord(300 + W / 2, W));
    CHECK(a1.exitYawDeg == doctest::Approx(225.0F));
    const auto a2 = uni.query_antipode("sq-world", a1.exitX, 770, a1.exitYawDeg);
    CHECK(a2.exitX == 300);
    CHECK(a2.exitYawDeg == doctest::Approx(45.0F));

    // ChunkBuildPlan includes excessMarkers (§57) & NetworkAnchors for Novograd
    const auto plan = uni.build_chunk_plan("sq-world", cityX / 16, cityZ / 16);
    REQUIRE(plan.has_value());
    CHECK(!plan->districts.empty());
    CHECK(!plan->excessMarkers.empty());
    CHECK(!plan->networkAnchors.empty());
    CHECK(plan->cityStyle == "dense_downtown");
}

TEST_CASE("SHM SGM_Vector_Arena write and independent reader verification") {
    const std::string shmPath = (temp_dir() / "vector_arena.shm").string();
    std::filesystem::remove(shmPath);

    SgmUniverse uni;
    const auto& w = uni.create_default_planet_world("earth-0", "Terra Nova", 128, 64);

    ShmVectorArenaWriter writer;
    std::string err;
    REQUIRE(writer.publish_world(w, shmPath, 7ULL, 1731400000000ULL, err));

    ShmVectorArenaReader reader;
    REQUIRE(reader.open(shmPath, err));
    REQUIRE(reader.is_valid());
    CHECK(reader.header()->epoch == 7ULL);
    CHECK(reader.descriptor()->polygonCount == w.polygons.size());

    // Compare direct SgmUniverse::query_point vs independent SHM reader across 3D probes
    const std::array<std::array<std::int32_t, 3>, 4> probes{{
        {30, 68, 40},     // Seam-Bridge Continent (wrapped across seam)
        {665, 68, -92},   // Novograd Central Quarter
        {665, -30, -92},  // Deep Metro & Karst Sector B
        {1200, 64, 250},  // Global Ocean Basin
    }};
    for (const auto& p : probes) {
        const auto uniRes = uni.query_point("earth-0", p[0], p[1], p[2]);
        const auto shmHits = reader.query_point(p[0], p[1], p[2]);
        REQUIRE(uniRes.dominant.has_value());
        REQUIRE(!shmHits.empty());
        CHECK(shmHits.front().ref == uniRes.dominant->ref);
        CHECK(shmHits.front().medium == uniRes.dominant->medium);
    }

    reader.close();
    std::filesystem::remove(shmPath);
}

TEST_CASE("Disk-backed 2-phase SaveEpoch persistence, exact EntityRef restore, and ABORT rollback") {
    const std::filesystem::path dir = temp_dir() / "save_epoch";
    std::filesystem::remove_all(dir);

    EntityRef savedMtnRef{};
    {
        SgmUniverse uni;
        auto& w = uni.create_default_planet_world("earth-0", "Terra Nova");
        uni.advance_clock("earth-0", 48000ULL);
        for (const auto& r : w.nodeRefs) {
            if (r.domain() == DomainId::Mountains) {
                savedMtnRef = r;
                break;
            }
        }
        REQUIRE(savedMtnRef.is_valid());

        SaveEpochStore store(dir);
        SaveEpochPrepareRequest prep{};
        prep.epoch = 1;
        prep.previousCommittedEpoch = 0;
        prep.trigger = SaveTrigger::Manual;
        prep.worldId = "*";
        const auto pResp = store.prepare(uni, prep);
        REQUIRE(pResp.status == SaveEpochPhaseStatus::Prepared);
        CHECK(std::filesystem::exists(dir / ".staging/epoch-1/snapshot.json"));

        std::string err;
        REQUIRE(store.commit(SaveEpochCommitRequest{1, 1, 1234ULL, ""}, err));
        CHECK(store.status().lastCommittedEpoch == 1);
        CHECK(!std::filesystem::exists(dir / ".staging/epoch-1"));

        // Epoch 2 prepare then ABORT -> staging cleaned, epoch 1 remains committed
        SaveEpochPrepareRequest prep2{};
        prep2.epoch = 2;
        prep2.previousCommittedEpoch = 1;
        prep2.trigger = SaveTrigger::Autosave;
        prep2.worldId = "*";
        REQUIRE(store.prepare(uni, prep2).status == SaveEpochPhaseStatus::Prepared);
        REQUIRE(store.abort(SaveEpochAbortRequest{1, 2, 1, "sit failed", ""}));
        CHECK(store.status().lastCommittedEpoch == 1);
        CHECK(!std::filesystem::exists(dir / ".staging/epoch-2"));
    }

    // Restart with fresh SgmUniverse & SaveEpochStore from disk -> exact EntityRef preserved
    {
        SgmUniverse reloaded;
        SaveEpochStore store(dir);
        std::uint64_t restoredEpoch = 0;
        std::string err;
        REQUIRE(store.load_latest_committed(reloaded, restoredEpoch, err));
        CHECK(restoredEpoch == 1);
        const auto* w = reloaded.find_world("earth-0");
        REQUIRE(w != nullptr);
        CHECK(w->clock.worldTimeTicks == 18ULL * 24000ULL + 8000ULL + 48000ULL);
        CHECK(w->clock.dayOfYear == 20);
        const auto* mtnNode = reloaded.find_node(savedMtnRef);
        REQUIRE(mtnNode != nullptr);
        CHECK(mtnNode->name == "Ural Ridge Spine");
    }

    std::filesystem::remove_all(dir);
}

TEST_CASE("Live SgmHttpServer endpoints, ChunkBuildPlan, Observatory HTML, and SaveEpoch HTTP") {
    const std::filesystem::path dir = temp_dir() / "http_data";
    const std::string shmPath = (temp_dir() / "http.shm").string();
    std::filesystem::remove_all(dir);
    std::filesystem::remove(shmPath);

    SgmHttpServer svr(dir.string(), shmPath);
    REQUIRE(svr.start_async("127.0.0.1", 0));
    const std::uint16_t port = svr.bound_port();
    REQUIRE(port > 0);

    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(3);
    cli.set_read_timeout(5);

    auto h = cli.Get("/healthz");
    REQUIRE(h);
    CHECK(h->status == 200);
    const auto hj = nlohmann::json::parse(h->body);
    CHECK(hj.at("service") == "sgm");
    CHECK(hj.at("code") == "S20");

    auto ui = cli.Get("/");
    REQUIRE(ui);
    CHECK(ui->status == 200);
    CHECK(ui->body.find("Обсерватория мира") != std::string::npos);

    auto bp = cli.Get("/worlds/earth-0/build-plan?cx=41&cz=-6");
    REQUIRE(bp);
    CHECK(bp->status == 200);
    const auto bpj = nlohmann::json::parse(bp->body);
    CHECK(bpj.at("worldId") == "earth-0");
    CHECK(bpj.at("abiVersion") == 1);

    auto clk = cli.Post("/worlds/earth-0/clock/advance", "{\"deltaTicks\":24000}", "application/json");
    REQUIRE(clk);
    CHECK(clk->status == 200);
    const auto clkj = nlohmann::json::parse(clk->body);
    CHECK(clkj.at("clock").at("dayOfYear") == 19);
    CHECK(clkj.at("clock").at("worldTimeTicks") == (18ULL * 24000ULL + 8000ULL + 24000ULL));

    // Advance 20 days -> day 39 of 120 -> SUMMER
    auto clk2 = cli.Post("/worlds/earth-0/clock/advance", "{\"deltaTicks\":480000}", "application/json");
    REQUIRE(clk2);
    CHECK(clk2->status == 200);
    const auto clkj2 = nlohmann::json::parse(clk2->body);
    CHECK(clkj2.at("clock").at("dayOfYear") == 39);
    CHECK(clkj2.at("clock").at("season") == "SUMMER");

    // Verify SSE stream delivers SgmStreamReady + replayed WorldClockTick via Last-Event-ID
    std::string sseChunk;
    cli.Get(
        "/events/stream",
        httplib::Headers{{"Last-Event-ID", "0:0"}},
        [&](const char* data, size_t len) {
            sseChunk.append(data, len);
            if (sseChunk.find("event: SgmStreamReady") != std::string::npos &&
                sseChunk.find("event: WorldClockTick") != std::string::npos &&
                sseChunk.find("\n\n") != std::string::npos) {
                return false;
            }
            return true;
        });
    CHECK(sseChunk.find("event: SgmStreamReady") != std::string::npos);
    CHECK(sseChunk.find("event: WorldClockTick") != std::string::npos);
    CHECK(sseChunk.find("S20") != std::string::npos);

    auto prep = cli.Post("/internal/save-epoch/prepare",
                         "{\"abiVersion\":1,\"epoch\":1,\"previousCommittedEpoch\":0,"
                         "\"trigger\":\"AUTOSAVE\",\"deadlineMs\":5000,\"worldId\":\"earth-0\"}",
                         "application/json");
    REQUIRE(prep);
    CHECK(prep->status == 200);
    auto com = cli.Post("/internal/save-epoch/commit",
                        "{\"abiVersion\":1,\"epoch\":1,\"committedAtMs\":1731400000000}",
                        "application/json");
    REQUIRE(com);
    CHECK(com->status == 200);

    svr.stop();
    std::filesystem::remove_all(dir);
    std::filesystem::remove(shmPath);
}

TEST_CASE("Import public L1 document into SgmUniverse with ref remapping") {
    const auto doc = nlohmann::json::parse(R"({
      "schema": "planet.topology-l1/1", "worldId": "imported-1", "worldName": "Imported",
      "widthChunks": 6, "heightChunks": 4, "seed": 7,
      "nodes": [
        {"ref": "SGM/Topo/WORLD/1", "parentRef": "", "level": 1, "kind": "WORLD", "name": "Imported", "medium": "LAND", "yMin": -64, "yMax": 320, "priority": 0, "cityStyle": "wilderness", "centerX": 0, "centerZ": 0},
        {"ref": "SGM/Topo/CONTINENT/1", "parentRef": "SGM/Topo/WORLD/1", "level": 2, "kind": "CONTINENT", "name": "Continent 1", "medium": "LAND", "yMin": -64, "yMax": 320, "priority": 2, "cityStyle": "wilderness", "centerX": 40, "centerZ": 24},
        {"ref": "SGM/Topo/MOUNTAIN_RANGE/1", "parentRef": "SGM/Topo/CONTINENT/1", "level": 3, "kind": "MOUNTAIN_RANGE", "name": "Mountains 1", "medium": "LAND", "yMin": 0, "yMax": 320, "priority": 10, "cityStyle": "wilderness", "centerX": 72, "centerZ": 8}
      ],
      "edges": [
        {"fromRef": "SGM/Topo/WORLD/1", "toRef": "SGM/Topo/CONTINENT/1", "medium": "LAND", "travelCost": 1.0, "bidirectional": true, "antipodalPole": false, "label": "contains-link"}
      ],
      "polygons": [
        {"ref": "SGM/Topo/CONTINENT/1", "name": "Continent 1", "kind": "CONTINENT", "medium": "LAND", "priority": 2, "yMin": -64, "yMax": 320, "blendThickness": 4, "cityStyle": "wilderness", "crossesSeam": false, "vertices": [[32, 0], [96, 0], [96, 64], [32, 64]]}
      ],
      "corridors": []
    })");
    SgmUniverse uni;
    std::string err;
    REQUIRE(import_topology_document(uni, doc, err));
    INFO("import error: " << err);
    const auto* w = uni.find_world("imported-1");
    REQUIRE(w != nullptr);
    CHECK(w->nodeRefs.size() == 3);
    CHECK(w->polygons.size() == 1);
    CHECK(uni.validate_world("imported-1").ok);
    // Duplicate import must be rejected before mutation.
    std::string err2;
    CHECK(!import_topology_document(uni, doc, err2));
    // Level inversion must be rejected in pre-validation.
    auto bad = doc;
    bad["worldId"] = "imported-bad";
    bad["nodes"][1]["level"] = 1;
    std::string err3;
    CHECK(!import_topology_document(uni, bad, err3));
    CHECK(uni.find_world("imported-bad") == nullptr);
}

TEST_CASE("HTTP import-l1 endpoint accepts public L1 document") {
    const std::filesystem::path dir = temp_dir() / "import_http_data";
    std::filesystem::remove_all(dir);
    SgmHttpServer svr(dir.string(), "");
    REQUIRE(svr.start_async("127.0.0.1", 0));
    httplib::Client cli("127.0.0.1", svr.bound_port());
    cli.set_connection_timeout(3);
    cli.set_read_timeout(5);
    const std::string body = R"({
      "schema": "planet.topology-l1/1", "worldId": "http-import-1", "worldName": "HTTP Import",
      "widthChunks": 6, "heightChunks": 4,
      "nodes": [
        {"ref": "SGM/Topo/WORLD/1", "parentRef": "", "level": 1, "kind": "WORLD", "name": "HTTP Import", "medium": "LAND", "yMin": -64, "yMax": 320, "priority": 0, "cityStyle": "wilderness", "centerX": 0, "centerZ": 0},
        {"ref": "SGM/Topo/CONTINENT/1", "parentRef": "SGM/Topo/WORLD/1", "level": 2, "kind": "CONTINENT", "name": "Continent 1", "medium": "LAND", "yMin": -64, "yMax": 320, "priority": 2, "cityStyle": "wilderness", "centerX": 40, "centerZ": 24}
      ],
      "edges": [], "polygons": [], "corridors": []
    })";
    auto ok = cli.Post("/worlds/import-l1", body, "application/json");
    REQUIRE(ok);
    CHECK(ok->status == 201);
    auto topo = cli.Get("/worlds/http-import-1/topology");
    REQUIRE(topo);
    CHECK(topo->status == 200);
    auto dup = cli.Post("/worlds/import-l1", body, "application/json");
    REQUIRE(dup);
    CHECK(dup->status == 400);
    svr.stop();
    std::filesystem::remove_all(dir);
}

TEST_CASE("HTTP delta intake appends JSONL and rejects records without causality") {
    const std::filesystem::path dir = temp_dir() / "deltas_http";
    std::filesystem::remove_all(dir);
    SgmHttpServer svr(dir.string(), "");
    REQUIRE(svr.start_async("127.0.0.1", 0));
    httplib::Client cli("127.0.0.1", svr.bound_port());
    cli.set_connection_timeout(3);
    cli.set_read_timeout(5);

    const std::string ok = R"({"deltas":[
      {"deltaId":"d-1","category":"BLOCK_PLACED","t":5,
       "target":{"x":1,"y":64,"z":-2,"blockBefore":"minecraft:air","blockAfter":"minecraft:stone"},
       "cause":{"kind":"PLAYER","refId":"p-1","reasonCode":"PLAYER_PLACE"},
       "actor":{"kind":"PLAYER","id":"p-1"}}]})";
    auto r1 = cli.Post("/worlds/earth-0/deltas", ok, "application/json");
    REQUIRE(r1);
    CHECK(r1->status == 200);
    CHECK(nlohmann::json::parse(r1->body).at("accepted") == 1);

    const std::string bad = R"({"deltas":[{"deltaId":"d-2","category":"BLOCK_REMOVED"}]})";
    auto r2 = cli.Post("/worlds/earth-0/deltas", bad, "application/json");
    REQUIRE(r2);
    CHECK(r2->status == 207);
    const auto j2 = nlohmann::json::parse(r2->body);
    CHECK(j2.at("rejected") == 1);
    CHECK(j2.at("accepted") == 0);

    const auto file = dir / "deltas" / "earth-0.jsonl";
    REQUIRE(std::filesystem::exists(file));
    int lines = 0;
    {
        std::ifstream in(file);
        std::string line;
        while (std::getline(in, line)) {
            ++lines;
            const auto rec = nlohmann::json::parse(line);
            CHECK(rec.at("worldId") == "earth-0");
            CHECK(rec.at("cause").at("reasonCode") == "PLAYER_PLACE");
        }
    }
    CHECK(lines == 1);
    svr.stop();
    std::filesystem::remove_all(dir);
}
