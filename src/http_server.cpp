#include "riftfall/sgm/http_server.hpp"
#include "riftfall/sgm/json_codecs.hpp"
#include "riftfall/sgm/observatory_ui.hpp"
#include "riftfall/sgm/projection_router.hpp"
#include "riftfall/sgm/world_ui.hpp"

#include <httplib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

namespace riftfall::sgm {

struct SgmHttpServer::Impl {
    httplib::Server svr;
    std::thread worker;
};

namespace {

std::optional<std::int32_t> parse_int_param(const httplib::Request& req, const char* key) {
    if (!req.has_param(key)) {
        return std::nullopt;
    }
    try {
        return std::stoi(req.get_param_value(key));
    } catch (...) {
        return std::nullopt;
    }
}

void set_json(httplib::Response& res, int status, const nlohmann::json& j) {
    res.status = status;
    res.set_content(j.dump(), "application/json; charset=utf-8");
}

void set_error(httplib::Response& res, int status, std::string code, std::string msg,
               bool retryable = false) {
    set_json(res, status,
             nlohmann::json{
                 {"code", std::move(code)},
                 {"message", std::move(msg)},
                 {"service", "sgm"},
                 {"retryable", retryable},
             });
}

} // namespace

SgmHttpServer::SgmHttpServer(std::string dataDir, std::string shmFilePath)
    : impl_(new Impl{}),
      saveStore_(dataDir),
      dataDir_(std::move(dataDir)),
      shmFilePath_(std::move(shmFilePath)),
      startedAt_(std::chrono::steady_clock::now()) {
    bootstrap_state();
    std::string projectionError;
    const bool projectionLoaded = load_projection_from_disk(projectionError);
    projectionValidation_ = projection_.validate();
    const ProjectionValidation graph = projection_.validate_graph();
    for (const auto& error : graph.errors) {
        projectionValidation_.fail(error);
    }
    register_routes();

    log("info", "СГМ (S20) запущен: миры L1 " + std::to_string(universe_.worlds().size()) +
                    ", data-dir " + dataDir_);
    if (!projectionLoaded) {
        log("error", "L3 не загружен: " + projectionError);
    } else if (projection_.tables().empty()) {
        log("warn", "L3 пуст: нет projection.json в каталоге данных");
    } else if (!projectionValidation_.ok) {
        log("error", "инварианты L3 не сходятся: " + projectionValidation_.errors.front());
    } else {
        log("info", "L3 загружен: миров " + std::to_string(projection_.tables().size()) +
                        ", привязок " + std::to_string(projection_.binding_count()) +
                        ", порталов " + std::to_string(projection_.portal_count()));
    }
}

bool SgmHttpServer::persist_projection(std::string& outError) const {
    if (dataDir_.empty()) {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(dataDir_, ec);
    const std::filesystem::path finalPath = std::filesystem::path(dataDir_) / "projection.json";
    const std::filesystem::path tmpPath = std::filesystem::path(dataDir_) / "projection.json.tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            outError = "cannot write " + tmpPath.string();
            return false;
        }
        out << projection_.dump_json();
    }
    std::filesystem::rename(tmpPath, finalPath, ec);
    if (ec) {
        // На Windows rename поверх существующего файла может не сработать.
        std::filesystem::remove(finalPath, ec);
        std::filesystem::rename(tmpPath, finalPath, ec);
        if (ec) {
            outError = "cannot replace " + finalPath.string();
            return false;
        }
    }
    return true;
}

bool SgmHttpServer::reload_projection(std::string& outError) {
    ProjectionStore fresh;
    const std::filesystem::path path = std::filesystem::path(dataDir_) / "projection.json";
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            outError = "cannot open " + path.string();
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!fresh.load_json(text, outError)) {
            return false;
        }
    }
    ProjectionValidation validation = fresh.validate();
    const ProjectionValidation graph = fresh.validate_graph();
    for (const auto& error : graph.errors) {
        validation.fail(error);
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        projection_ = std::move(fresh);
        projectionValidation_ = validation;
    }
    return true;
}

void SgmHttpServer::log(std::string level, std::string text) {
    LogLine line;
    {
        std::lock_guard<std::mutex> lk(logMu_);
        line.seq = ++logSeq_;
        line.tsMs = now_epoch_ms();
        line.level = std::move(level);
        line.text = std::move(text);
        logRing_.push_back(line);
        while (logRing_.size() > 2000) {
            logRing_.pop_front();
        }
    }
    std::cerr << '[' << line.level << "] " << line.text << '\n';
    publish_sse("LogLine",
                nlohmann::json{{"seq", line.seq},
                               {"tsMs", line.tsMs},
                               {"level", line.level},
                               {"text", line.text}}
                    .dump());
}

std::vector<LogLine> SgmHttpServer::recent_logs(std::size_t limit) const {
    std::lock_guard<std::mutex> lk(logMu_);
    std::vector<LogLine> out;
    const std::size_t count = std::min(limit, logRing_.size());
    out.reserve(count);
    for (auto it = logRing_.end() - static_cast<std::ptrdiff_t>(count); it != logRing_.end(); ++it) {
        out.push_back(*it);
    }
    return out;
}

nlohmann::json SgmHttpServer::state_json() const {
    std::lock_guard<std::mutex> lk(mu_);

    nlohmann::json worlds = nlohmann::json::array();
    nlohmann::json clock = nlohmann::json::array();
    nlohmann::json nodes = nlohmann::json::array();
    nlohmann::json edges = nlohmann::json::array();

    for (const auto& w : universe_.worlds()) {
        worlds.push_back(nlohmann::json{{"worldId", w.passport.worldId},
                                        {"name", w.passport.name},
                                        {"widthChunks", w.passport.widthChunks},
                                        {"heightChunks", w.passport.heightChunks},
                                        {"topologyProfile", static_cast<int>(w.passport.topologyProfile)},
                                        {"polygons", w.polygons.size()},
                                        {"corridors", w.corridors.size()}});
        clock.push_back(nlohmann::json{{"worldId", w.passport.worldId},
                                       {"dayOfYear", w.clock.dayOfYear},
                                       {"season", std::string(season_name(w.clock.season))},
                                       {"worldTimeTicks", w.clock.worldTimeTicks}});
        const auto graph = topology_graph_to_json(universe_, w);
        for (const auto& n : graph["nodes"]) {
            nodes.push_back(n);
        }
        for (const auto& e : graph["edges"]) {
            edges.push_back(e);
        }
    }

    nlohmann::json tables = nlohmann::json::array();
    nlohmann::json seams = nlohmann::json::array();
    nlohmann::json caps = nlohmann::json::array();
    nlohmann::json bindings = nlohmann::json::array();

    for (const auto* table : projection_.tables()) {
        tables.push_back(nlohmann::json{{"world", table->world},
                                        {"projectionVersion", table->projectionVersion},
                                        {"profile", projection_profile_name(table->profile)},
                                        {"widthChunks", table->widthChunks},
                                        {"heightChunks", table->heightChunks},
                                        {"planetRadiusBlocks", table->planetRadiusBlocks}});
        for (const auto& seam : table->seams) {
            seams.push_back(nlohmann::json{{"world", table->world},
                                           {"seamId", seam.seamId},
                                           {"kind", seam_kind_name(seam.kind)},
                                           {"axis", std::string(1, seam.axis)},
                                           {"at", seam.at},
                                           {"yaw", seam.yaw},
                                           {"targetWorld", seam.targetWorld}});
        }
        for (const auto& cap : table->caps) {
            caps.push_back(nlohmann::json{{"world", table->world},
                                          {"capId", cap.capId},
                                          {"pole", cap.pole},
                                          {"capHalfSideChunks", cap.capHalfSideChunks},
                                          {"anchorCx", cap.anchorCx},
                                          {"anchorCz", cap.anchorCz},
                                          {"ringsPerHemisphere", cap.ringsPerHemisphere}});
        }
    }
    for (const auto& binding : projection_.bindings()) {
        bindings.push_back(nlohmann::json{
            {"bindingId", binding.bindingId},
            {"world", binding.world},
            {"rect", nlohmann::json{{"cx0", binding.rect.cx0},
                                    {"cz0", binding.rect.cz0},
                                    {"cx1", binding.rect.cx1},
                                    {"cz1", binding.rect.cz1}}},
            {"band", binding.band},
            {"onSeam", !binding.seamId.empty()},
            {"seamId", binding.seamId},
            {"yaw", binding.yaw}});
    }

    nlohmann::json logs = nlohmann::json::array();
    for (const auto& line : recent_logs(300)) {
        logs.push_back(nlohmann::json{
            {"seq", line.seq}, {"tsMs", line.tsMs}, {"level", line.level}, {"text", line.text}});
    }

    return nlohmann::json{
        {"abiVersion", 1},
        {"worlds", worlds},
        {"clock", clock},
        {"nodes", nodes},
        {"edges", edges},
        {"projection",
         nlohmann::json{{"ready", projectionValidation_.ok},
                        {"tables", tables},
                        {"bindings", bindings},
                        {"seams", seams},
                        {"caps", caps},
                        {"portals", projection_.portal_count()}}},
        {"logs", logs}};
}

bool SgmHttpServer::load_projection_from_disk(std::string& outError) {
    if (dataDir_.empty()) {
        return true;
    }
    const std::filesystem::path path = std::filesystem::path(dataDir_) / "projection.json";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return true; // проекция не заведена — сервис работает на L1
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        outError = "cannot open " + path.string();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return projection_.load_json(text, outError);
}

SgmHttpServer::~SgmHttpServer() {
    stop();
    delete impl_;
    impl_ = nullptr;
}

void SgmHttpServer::bootstrap_state() {
    std::lock_guard<std::mutex> lk(mu_);
    std::uint64_t restoredEpoch = 0;
    std::string err;
    if (!saveStore_.load_latest_committed(universe_, restoredEpoch, err) ||
        universe_.worlds().empty()) {
        universe_.create_default_planet_world("earth-0", "Terra Nova");
    }
    if (!shmFilePath_.empty()) {
        if (!universe_.worlds().empty()) {
            const auto& w = universe_.worlds().front();
            ShmVectorArenaWriter writer;
            writer.publish_world(w, shmFilePath_,
                                 std::max<std::uint64_t>(1ULL, saveStore_.status().lastCommittedEpoch),
                                 now_epoch_ms(), err);
        }
    }
}

std::uint64_t SgmHttpServer::uptime_ms() const noexcept {
    const auto now = std::chrono::steady_clock::now();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - startedAt_).count());
}

std::uint64_t SgmHttpServer::now_epoch_ms() const noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

void SgmHttpServer::publish_sse(std::string eventType, const std::string& jsonData) {
    std::uint64_t epoch = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        epoch = saveStore_.status().lastCommittedEpoch;
    }
    {
        std::lock_guard<std::mutex> lk(sseMu_);
        ++sseSeq_;
        sseHistory_.push_back(SseQueuedEvent{SseEventId{epoch, sseSeq_}, std::move(eventType), jsonData});
        if (sseHistory_.size() > 256U) {
            sseHistory_.pop_front();
        }
    }
    sseCv_.notify_all();
}

bool SgmHttpServer::sync_shm_world(std::string_view worldId, std::string& outError) {
    std::lock_guard<std::mutex> lk(mu_);
    const WorldRecord* w = universe_.find_world(worldId);
    if (!w) {
        outError = "World not found";
        return false;
    }
    if (shmFilePath_.empty()) {
        outError = "No SHM file path configured";
        return false;
    }
    ShmVectorArenaWriter writer;
    return writer.publish_world(*w, shmFilePath_,
                                std::max<std::uint64_t>(1ULL, saveStore_.status().lastCommittedEpoch),
                                now_epoch_ms(), outError);
}

void SgmHttpServer::register_routes() {
    auto& svr = impl_->svr;

    svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(build_observatory_html(), "text/html; charset=utf-8");
    });
    svr.Get("/observatory", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(build_observatory_html(), "text/html; charset=utf-8");
    });

    auto handleHealth = [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(mu_);
        const auto st = saveStore_.status();
        nlohmann::json domains = nlohmann::json::array();
        for (const auto& d : kDomainsRegistry) {
            if (d.owner == ServiceId::SGM) {
                domains.push_back(d.slug);
            }
        }
        set_json(res, 200,
                 nlohmann::json{
                     {"abiVersion", RIFTFALL_CONTRACTS_ABI_VERSION},
                     {"service", "sgm"},
                     {"code", "S20"},
                     {"status", "OK"},
                     {"uptimeMs", uptime_ms()},
                     {"lastCommittedEpoch", st.lastCommittedEpoch},
                     {"domains", domains},
                 });
    };
    svr.Get("/healthz", handleHealth);
    svr.Get("/readyz", handleHealth);

    svr.Get("/internal/save-epoch/status", [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(mu_);
        const auto st = saveStore_.status();
        nlohmann::json j{
            {"abiVersion", st.abiVersion},
            {"service", service_slug(st.service)},
            {"lastCommittedEpoch", st.lastCommittedEpoch},
            {"stagingEpoch", st.stagingEpoch},
            {"phase", save_phase_name(st.phase)},
        };
        if (!st.lastError.empty()) {
            j["lastError"] = st.lastError;
        }
        set_json(res, 200, j);
    });

    svr.Post("/internal/save-epoch/prepare", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            SaveEpochPrepareRequest prep{};
            prep.abiVersion = body.at("abiVersion").get<std::uint16_t>();
            prep.epoch = body.at("epoch").get<std::uint64_t>();
            prep.previousCommittedEpoch = body.at("previousCommittedEpoch").get<std::uint64_t>();
            prep.deadlineMs = body.at("deadlineMs").get<std::uint64_t>();
            prep.worldId = body.at("worldId").get<std::string>();
            const std::string trig = body.at("trigger").get<std::string>();
            prep.trigger = (trig == "MANUAL")
                               ? SaveTrigger::Manual
                               : (trig == "SHUTDOWN" ? SaveTrigger::Shutdown : SaveTrigger::Autosave);

            SaveEpochPrepareResponse r{};
            {
                std::lock_guard<std::mutex> lk(mu_);
                r = saveStore_.prepare(universe_, prep);
            }
            nlohmann::json out{
                {"abiVersion", r.abiVersion},
                {"service", "sgm"},
                {"epoch", r.epoch},
                {"status", r.status == SaveEpochPhaseStatus::Prepared ? "PREPARED" : "FAILED"},
                {"durationMs", r.durationMs},
            };
            if (!r.checksum.empty()) {
                out["checksum"] = r.checksum;
            }
            if (!r.stagingPath.empty()) {
                out["stagingPath"] = r.stagingPath;
            }
            if (!r.errorCode.empty()) {
                out["errorCode"] = r.errorCode;
                out["errorMessage"] = r.errorMessage;
            }
            set_json(res, r.status == SaveEpochPhaseStatus::Prepared ? 200 : 409, out);
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_JSON", e.what());
        }
    });

    svr.Post("/internal/save-epoch/commit", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            SaveEpochCommitRequest cm{};
            cm.abiVersion = body.at("abiVersion").get<std::uint16_t>();
            cm.epoch = body.at("epoch").get<std::uint64_t>();
            cm.committedAtMs = body.at("committedAtMs").get<std::uint64_t>();
            std::string err;
            bool ok = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                ok = saveStore_.commit(cm, err);
            }
            if (!ok) {
                set_error(res, 409, "COMMIT_FAILED", err);
                return;
            }
            // Проекция L3 входит в ту же эпоху: снимок пишется в каталог данных.
            std::string persistError;
            const bool persisted = persist_projection(persistError);
            set_json(res, 200,
                     {{"abiVersion", 1},
                      {"service", "sgm"},
                      {"epoch", cm.epoch},
                      {"status", "COMMITTED"},
                      {"projectionPersisted", persisted}});
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_JSON", e.what());
        }
    });

    svr.Post("/internal/save-epoch/abort", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            SaveEpochAbortRequest ab{};
            ab.abiVersion = body.at("abiVersion").get<std::uint16_t>();
            ab.epoch = body.at("epoch").get<std::uint64_t>();
            ab.rollbackToEpoch = body.at("rollbackToEpoch").get<std::uint64_t>();
            ab.reason = body.at("reason").get<std::string>();
            {
                std::lock_guard<std::mutex> lk(mu_);
                saveStore_.abort(ab);
            }
            set_json(res, 200,
                     {{"abiVersion", 1}, {"service", "sgm"}, {"rollbackToEpoch", ab.rollbackToEpoch}, {"status", "ABORTED"}});
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_JSON", e.what());
        }
    });

    svr.Get("/events/stream", [this](const httplib::Request& req, httplib::Response& res) {
        std::optional<SseEventId> after;
        if (req.has_header("Last-Event-ID")) {
            after = parse_last_event_id(req.get_header_value("Last-Event-ID"));
        }
        res.set_header("Cache-Control", "no-cache");
        res.set_header("Connection", "keep-alive");

        struct StreamState {
            std::uint64_t lastSentSeq{0};
            bool initialized{false};
        };
        auto st = std::make_shared<StreamState>();

        res.set_chunked_content_provider(
            "text/event-stream",
            [this, after, st](std::size_t, httplib::DataSink& sink) {
                if (stopping_.load()) {
                    return false;
                }
                std::vector<SseQueuedEvent> batch;
                bool sendHello = false;
                std::uint64_t helloSeq = 0;
                {
                    std::unique_lock<std::mutex> lk(sseMu_);
                    if (!st->initialized) {
                        st->initialized = true;
                        sendHello = true;
                        if (after) {
                            st->lastSentSeq = after->seq;
                            for (const auto& ev : sseHistory_) {
                                if (ev.id.seq > after->seq) {
                                    batch.push_back(ev);
                                }
                            }
                        } else if (!sseHistory_.empty()) {
                            st->lastSentSeq = sseHistory_.back().id.seq;
                        }
                        helloSeq = st->lastSentSeq;
                    } else {
                        sseCv_.wait_for(lk, std::chrono::seconds(5), [&]() {
                            return stopping_.load() ||
                                   (!sseHistory_.empty() && sseHistory_.back().id.seq > st->lastSentSeq);
                        });
                        if (stopping_.load()) {
                            return false;
                        }
                        for (const auto& ev : sseHistory_) {
                            if (ev.id.seq > st->lastSentSeq) {
                                batch.push_back(ev);
                            }
                        }
                        if (batch.empty()) {
                            lk.unlock();
                            const std::string ping = ": keepalive\n\n";
                            return sink.write(ping.data(), ping.size());
                        }
                    }
                }
                if (sendHello) {
                    const std::string hello = format_sse_frame(
                        SseEventId{0, helloSeq}, "SgmStreamReady",
                        "{\"service\":\"sgm\",\"code\":\"S20\",\"abiVersion\":1}");
                    if (!sink.write(hello.data(), hello.size())) {
                        return false;
                    }
                }
                for (const auto& ev : batch) {
                    const std::string frame = format_sse_frame(ev.id, ev.eventType, ev.jsonData);
                    if (!sink.write(frame.data(), frame.size())) {
                        return false;
                    }
                    st->lastSentSeq = ev.id.seq;
                }
                return true;
            });
    });

    svr.Get("/world", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(build_world_ui_html(), "text/html; charset=utf-8");
    });

    svr.Get("/api/state", [this](const httplib::Request&, httplib::Response& res) {
        set_json(res, 200, state_json());
    });

    svr.Get("/api/logs", [this](const httplib::Request& req, httplib::Response& res) {
        const auto limit = parse_int_param(req, "limit").value_or(200);
        nlohmann::json lines = nlohmann::json::array();
        for (const auto& line : recent_logs(static_cast<std::size_t>(std::clamp(limit, 1, 2000)))) {
            lines.push_back(nlohmann::json{
                {"seq", line.seq}, {"tsMs", line.tsMs}, {"level", line.level}, {"text", line.text}});
        }
        set_json(res, 200, nlohmann::json{{"lines", lines}});
    });

    svr.Post("/internal/projection/reload", [this](const httplib::Request&, httplib::Response& res) {
        std::string error;
        const bool ok = reload_projection(error);
        if (!ok) {
            log("warn", "перечитывание L3 отклонено: " + error);
            set_error(res, 409, "PROJECTION_RELOAD_FAILED", error);
            return;
        }
        const std::size_t worlds = projection_.tables().size();
        const std::size_t bindings = projection_.binding_count();
        log("info", "L3 перечитан: миров " + std::to_string(worlds) + ", привязок " +
                        std::to_string(bindings));
        publish_sse("ProjectionChanged",
                    nlohmann::json{{"worlds", worlds}, {"bindings", bindings}}.dump());
        set_json(res, 200,
                 nlohmann::json{{"reloaded", true},
                                {"worlds", worlds},
                                {"bindings", bindings},
                                {"ready", projectionValidation_.ok}});
    });

    svr.Get("/worlds", [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(mu_);
        nlohmann::json list = nlohmann::json::array();
        for (const auto& w : universe_.worlds()) {
            list.push_back(world_summary_to_json(w));
        }
        set_json(res, 200, nlohmann::json{{"abiVersion", 1}, {"worlds", list}});
    });

    svr.Post("/worlds", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            const std::string worldId = body.at("worldId").get<std::string>();
            const std::string name = body.value("name", worldId);
            const std::uint32_t wChunks = body.value("widthChunks", 128U);
            const std::uint32_t hChunks = body.value("heightChunks", 64U);
            const std::string profStr = body.value("topologyProfile", "CYLINDER_ANTIPODAL_1B");
            const std::uint64_t seed = body.value("worldSeed", 20261112ULL);

            nlohmann::json summary;
            {
                std::lock_guard<std::mutex> lk(mu_);
                const auto& w = universe_.create_default_planet_world(
                    worldId, name, wChunks, hChunks, parse_topology_profile(profStr), seed);
                summary = world_summary_to_json(w);
                if (!shmFilePath_.empty()) {
                    std::string err;
                    ShmVectorArenaWriter writer;
                    writer.publish_world(
                        w, shmFilePath_,
                        std::max<std::uint64_t>(1ULL, saveStore_.status().lastCommittedEpoch),
                        now_epoch_ms(), err);
                }
            }
            publish_sse("TopologyChanged",
                        nlohmann::json{{"worldId", worldId}, {"action", "WORLD_CREATED"}}.dump());
            set_json(res, 201, nlohmann::json{{"world", summary}});
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_WORLD_SPEC", e.what());
        }
    });

    svr.Get("/projection/state", [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(mu_);
        nlohmann::json errors = nlohmann::json::array();
        for (const auto& error : projectionValidation_.errors) {
            errors.push_back(error);
        }
        set_json(res, projectionValidation_.ok ? 200 : 503,
                 nlohmann::json{{"abiVersion", 1},
                                {"ready", projectionValidation_.ok},
                                {"worlds", projection_.tables().size()},
                                {"bindings", projection_.binding_count()},
                                {"portals", projection_.portal_count()},
                                {"errors", errors}});
    });

    svr.Get("/projection/worlds", [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(mu_);
        nlohmann::json list = nlohmann::json::array();
        for (const auto* table : projection_.tables()) {
            list.push_back(nlohmann::json{{"world", table->world},
                                          {"projectionVersion", table->projectionVersion},
                                          {"profile", projection_profile_name(table->profile)},
                                          {"widthChunks", table->widthChunks},
                                          {"heightChunks", table->heightChunks},
                                          {"seams", table->seams.size()},
                                          {"caps", table->caps.size()}});
        }
        set_json(res, 200, nlohmann::json{{"abiVersion", 1}, {"worlds", list}});
    });

    svr.Get(R"(/projection/worlds/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        std::lock_guard<std::mutex> lk(mu_);
        if (projection_.find_table(wid) == nullptr) {
            set_error(res, 404, "PROJECTION_WORLD_NOT_FOUND", "Unknown projection world: " + wid);
            return;
        }
        // Таблица целиком: берём из общего дампа и оставляем нужный мир.
        const auto doc = nlohmann::json::parse(projection_.dump_json());
        for (const auto& table : doc["tables"]) {
            if (table["world"] == wid) {
                set_json(res, 200, table);
                return;
            }
        }
        set_error(res, 404, "PROJECTION_WORLD_NOT_FOUND", "Unknown projection world: " + wid);
    });

    svr.Get(R"(/projection/worlds/([^/]+)/seams)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        std::lock_guard<std::mutex> lk(mu_);
        const ProjectionTable* table = projection_.find_table(wid);
        if (table == nullptr) {
            set_error(res, 404, "PROJECTION_WORLD_NOT_FOUND", "Unknown projection world: " + wid);
            return;
        }
        nlohmann::json seams = nlohmann::json::array();
        for (const auto& seam : table->seams) {
            seams.push_back(nlohmann::json{{"seamId", seam.seamId},
                                           {"kind", seam_kind_name(seam.kind)},
                                           {"axis", std::string(1, seam.axis)},
                                           {"at", seam.at},
                                           {"shift", nlohmann::json::array({seam.shiftU, seam.shiftV})},
                                           {"yaw", seam.yaw},
                                           {"targetWorld", seam.targetWorld}});
        }
        set_json(res, 200, nlohmann::json{{"world", wid}, {"seams", seams}});
    });

    svr.Get(R"(/projection/worlds/([^/]+)/region)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto cx = parse_int_param(req, "cx");
        const auto cz = parse_int_param(req, "cz");
        if (!cx || !cz) {
            set_error(res, 400, "INVALID_QUERY", "cx and cz are required integers");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        const ProjectionBinding* binding = projection_.find_binding_at(wid, *cx, *cz);
        if (binding == nullptr) {
            set_error(res, 404, "BINDING_NOT_FOUND",
                      "No binding for " + wid + " at " + std::to_string(*cx) + "," +
                          std::to_string(*cz));
            return;
        }
        set_json(res, 200,
                 nlohmann::json{{"world", wid},
                                {"cx", *cx},
                                {"cz", *cz},
                                {"bindingId", binding->bindingId},
                                {"band", binding->band},
                                {"seamId", binding->seamId},
                                {"regionRef",
                                 nlohmann::json{{"serviceId", binding->regionRef.serviceId},
                                                {"domainId", binding->regionRef.domainId},
                                                {"flags", binding->regionRef.flags},
                                                {"ecsId", binding->regionRef.ecsId}}},
                                {"transform",
                                 nlohmann::json{{"yaw", binding->yaw}, {"du", binding->du}, {"dv", binding->dv}}}});
    });

    svr.Get(R"(/projection/worlds/([^/]+)/bindings)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto cx0 = parse_int_param(req, "cx0");
        const auto cz0 = parse_int_param(req, "cz0");
        const auto cx1 = parse_int_param(req, "cx1");
        const auto cz1 = parse_int_param(req, "cz1");
        if (!cx0 || !cz0 || !cx1 || !cz1) {
            set_error(res, 400, "INVALID_QUERY", "cx0, cz0, cx1, cz1 are required integers");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        if (projection_.find_table(wid) == nullptr) {
            set_error(res, 404, "PROJECTION_WORLD_NOT_FOUND", "Unknown projection world: " + wid);
            return;
        }
        const ChunkRect rect{*cx0, *cz0, *cx1, *cz1};
        nlohmann::json list = nlohmann::json::array();
        for (const auto* binding : projection_.bindings_in_rect(wid, rect)) {
            list.push_back(nlohmann::json{{"bindingId", binding->bindingId},
                                          {"rect", nlohmann::json{{"cx0", binding->rect.cx0},
                                                                   {"cz0", binding->rect.cz0},
                                                                   {"cx1", binding->rect.cx1},
                                                                   {"cz1", binding->rect.cz1}}},
                                          {"regionIndex", binding->regionRef.index()},
                                          {"band", binding->band}});
        }
        set_json(res, 200, nlohmann::json{{"world", wid}, {"bindings", list}});
    });

    svr.Get(R"(/projection/worlds/([^/]+)/build-plan)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto cx = parse_int_param(req, "cx");
        const auto cz = parse_int_param(req, "cz");
        if (!cx || !cz) {
            set_error(res, 400, "INVALID_QUERY", "cx and cz are required integers");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        const auto plan = projection_.plan_chunk(wid, *cx, *cz);
        if (!plan.has_value()) {
            set_error(res, 404, "BINDING_NOT_FOUND",
                      "No binding for " + wid + " at " + std::to_string(*cx) + "," +
                          std::to_string(*cz));
            return;
        }
        set_json(res, 200,
                 nlohmann::json{{"abiVersion", 1},
                                {"world", plan->world},
                                {"cx", plan->cx},
                                {"cz", plan->cz},
                                {"localCx", plan->localCx},
                                {"localCz", plan->localCz},
                                {"bindingId", plan->bindingId},
                                {"band", plan->band},
                                {"profile", plan->profile},
                                {"onSeam", plan->onSeam},
                                {"seamId", plan->seamId},
                                {"transform", nlohmann::json{{"yaw", plan->yaw}}},
                                {"regionRef",
                                 nlohmann::json{{"serviceId", plan->regionRef.serviceId},
                                                {"domainId", plan->regionRef.domainId},
                                                {"flags", plan->regionRef.flags},
                                                {"ecsId", plan->regionRef.ecsId}}}});
    });

    svr.Post("/projection/route", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            RouteRequest request;
            request.fromWorld = body.at("fromWorld").get<std::string>();
            request.fromCx = body.at("fromCx").get<std::int64_t>();
            request.fromCz = body.at("fromCz").get<std::int64_t>();
            request.toWorld = body.at("toWorld").get<std::string>();
            request.toCx = body.at("toCx").get<std::int64_t>();
            request.toCz = body.at("toCz").get<std::int64_t>();
            request.allowPortals = body.value("allowPortals", true);

            std::lock_guard<std::mutex> lk(mu_);
            const ProjectionRouter router(projection_);
            const RouteResult route = router.route(request);
            if (!route.ok) {
                set_error(res, 404, "ROUTE_NOT_FOUND", route.reason);
                return;
            }
            nlohmann::json path = nlohmann::json::array();
            for (const auto& point : route.path) {
                path.push_back(nlohmann::json{{"world", point.world},
                                              {"bindingId", point.bindingId},
                                              {"cx", point.cx},
                                              {"cz", point.cz},
                                              {"via", point.via}});
            }
            set_json(res, 200, nlohmann::json{{"abiVersion", 1},
                                              {"lengthChunks", route.lengthChunks},
                                              {"seamsCrossed", route.seamsCrossed},
                                              {"portalsCrossed", route.portalsCrossed},
                                              {"path", path}});
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_ROUTE_SPEC", e.what());
        }
    });

    svr.Post("/internal/projection/delta", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);

            // Применяем к копии: конфликт не должен менять состояние сервиса.
            ProjectionStore candidate = projection_;
            std::string err;
            if (body.contains("document")) {
                if (!candidate.load_json(body["document"].dump(), err)) {
                    set_json(res, 409,
                             nlohmann::json{{"code", "ProjectionRejected"},
                                            {"errors", nlohmann::json::array({err})}});
                    return;
                }
            } else {
                set_error(res, 400, "INVALID_DELTA", "document is required");
                return;
            }

            const auto validation = candidate.validate();
            const auto graph = candidate.validate_graph();
            nlohmann::json errors = nlohmann::json::array();
            for (const auto& e : validation.errors) {
                errors.push_back(e);
            }
            for (const auto& e : graph.errors) {
                errors.push_back(e);
            }
            if (!validation.ok || !graph.ok) {
                set_json(res, 409, nlohmann::json{{"code", "ProjectionRejected"}, {"errors", errors}});
                return;
            }

            {
                std::lock_guard<std::mutex> lk(mu_);
                projection_ = std::move(candidate);
                projectionValidation_ = validation;
            }
            std::string persistError;
            if (!persist_projection(persistError)) {
                set_error(res, 500, "PROJECTION_PERSIST_FAILED", persistError);
                return;
            }
            publish_sse("ProjectionChanged",
                        nlohmann::json{{"worlds", projection_.tables().size()},
                                       {"bindings", projection_.binding_count()}}
                            .dump());
            set_json(res, 200,
                     nlohmann::json{{"applied", true},
                                    {"worlds", projection_.tables().size()},
                                    {"bindings", projection_.binding_count()},
                                    {"portals", projection_.portal_count()}});
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_DELTA", e.what());
        }
    });

    svr.Get(R"(/projection/worlds/([^/]+)/locate)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto parseDouble = [&req](const char* key) -> std::optional<double> {
            if (!req.has_param(key)) {
                return std::nullopt;
            }
            try {
                return std::stod(req.get_param_value(key));
            } catch (...) {
                return std::nullopt;
            }
        };
        const auto lat = parseDouble("lat");
        const auto lon = parseDouble("lon");
        if (!lat || !lon || *lat < -90.0 || *lat > 90.0) {
            set_error(res, 400, "INVALID_QUERY", "lat in [-90,90] and lon are required");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        const auto lookup = projection_.locate_lat_lon(wid, *lat, *lon);
        if (!lookup.has_value()) {
            set_error(res, 404, "LOCATE_OUTSIDE_PROJECTION",
                      "No binding covers this point of world " + wid);
            return;
        }
        set_json(res, 200,
                 nlohmann::json{{"world", lookup->world},
                                {"lat", lookup->latDeg},
                                {"lon", lookup->lonDeg},
                                {"cx", lookup->cx},
                                {"cz", lookup->cz},
                                {"fx", lookup->fx},
                                {"fz", lookup->fz},
                                {"bindingId", lookup->bindingId},
                                {"band", lookup->band},
                                {"onSeam", lookup->onSeam},
                                {"regionRef",
                                 nlohmann::json{{"serviceId", lookup->regionRef.serviceId},
                                                {"domainId", lookup->regionRef.domainId},
                                                {"flags", lookup->regionRef.flags},
                                                {"ecsId", lookup->regionRef.ecsId}}}});
    });

    svr.Get(R"(/worlds/([^/]+)/topology)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        std::lock_guard<std::mutex> lk(mu_);
        const WorldRecord* w = universe_.find_world(wid);
        if (!w) {
            set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
            return;
        }
        set_json(res, 200, topology_graph_to_json(universe_, *w));
    });

    svr.Get(R"(/worlds/([^/]+)/polygons)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        std::lock_guard<std::mutex> lk(mu_);
        const WorldRecord* w = universe_.find_world(wid);
        if (!w) {
            set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
            return;
        }
        set_json(res, 200, polygons_to_json(*w));
    });

    svr.Get(R"(/worlds/([^/]+)/point)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto x = parse_int_param(req, "x");
        const auto y = parse_int_param(req, "y").value_or(68);
        const auto z = parse_int_param(req, "z");
        if (!x || !z) {
            set_error(res, 400, "MISSING_COORDS", "Query params x and z are required");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        if (!universe_.find_world(wid)) {
            set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
            return;
        }
        set_json(res, 200, point_query_to_json(universe_.query_point(wid, *x, y, *z)));
    });

    svr.Get(R"(/worlds/([^/]+)/antipode)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto x = parse_int_param(req, "x");
        const auto z = parse_int_param(req, "z");
        float yaw = 0.0F;
        if (req.has_param("yaw")) {
            try {
                yaw = std::stof(req.get_param_value("yaw"));
            } catch (...) {
            }
        }
        if (!x || !z) {
            set_error(res, 400, "MISSING_COORDS", "Query params x and z are required");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        if (!universe_.find_world(wid)) {
            set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
            return;
        }
        const auto a = universe_.query_antipode(wid, *x, *z, yaw);
        set_json(res, 200,
                 nlohmann::json{
                     {"worldId", a.worldId},
                     {"x", a.x},
                     {"z", a.z},
                     {"yawDeg", a.yawDeg},
                     {"exitX", a.exitX},
                     {"exitZ", a.exitZ},
                     {"exitYawDeg", a.exitYawDeg},
                     {"crossesPole", a.crossesPole},
                     {"poleSide", a.poleSide},
                 });
    });

    svr.Get(R"(/worlds/([^/]+)/build-plan)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        const auto cx = parse_int_param(req, "cx");
        const auto cz = parse_int_param(req, "cz");
        if (!cx || !cz) {
            set_error(res, 400, "MISSING_CHUNK_COORDS", "Query params cx and cz are required");
            return;
        }
        std::lock_guard<std::mutex> lk(mu_);
        const auto plan = universe_.build_chunk_plan(wid, *cx, *cz);
        if (!plan) {
            set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
            return;
        }
        set_json(res, 200, chunk_build_plan_to_json(*plan));
    });

    svr.Post(R"(/worlds/([^/]+)/clock/advance)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        try {
            const auto body = req.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(req.body);
            const std::uint64_t deltaTicks = body.value("deltaTicks", 6000ULL);
            nlohmann::json clkJson;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (!universe_.find_world(wid)) {
                    set_error(res, 404, "WORLD_NOT_FOUND", "Unknown worldId: " + wid);
                    return;
                }
                const auto clk = universe_.advance_clock(wid, deltaTicks);
                clkJson = world_clock_to_json(clk);
            }
            const nlohmann::json evPayload{{"worldId", wid}, {"clock", clkJson}};
            publish_sse("WorldClockTick", evPayload.dump());
            set_json(res, 200, evPayload);
        } catch (const std::exception& e) {
            set_error(res, 400, "INVALID_JSON", e.what());
        }
    });

    svr.Post(R"(/worlds/([^/]+)/shm/sync)", [this](const httplib::Request& req, httplib::Response& res) {
        const std::string wid = req.matches[1];
        std::string err;
        if (!sync_shm_world(wid, err)) {
            set_error(res, 400, "SHM_SYNC_FAILED", err);
            return;
        }
        set_json(res, 200, {{"status", "SYNCED"}, {"worldId", wid}, {"shmFile", shmFilePath_}});
    });
}

bool SgmHttpServer::start_async(const std::string& host, std::uint16_t port) {
    if (impl_->worker.joinable()) {
        return false;
    }
    if (port == 0) {
        const int p = impl_->svr.bind_to_any_port(host);
        if (p <= 0) {
            return false;
        }
        boundPort_.store(static_cast<std::uint16_t>(p));
        impl_->worker = std::thread([this]() { impl_->svr.listen_after_bind(); });
    } else {
        if (!impl_->svr.bind_to_port(host, port)) {
            return false;
        }
        boundPort_.store(port);
        impl_->worker = std::thread([this]() { impl_->svr.listen_after_bind(); });
    }
    for (int i = 0; i < 100 && !impl_->svr.is_running(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return impl_->svr.is_running();
}

void SgmHttpServer::run_blocking(const std::string& host, std::uint16_t port) {
    if (!impl_->svr.bind_to_port(host, port)) {
        std::cerr << "Failed binding SGM HTTP server on " << host << ":" << port << "\n";
        return;
    }
    boundPort_.store(port);
    impl_->svr.listen_after_bind();
}

void SgmHttpServer::stop() {
    stopping_.store(true);
    sseCv_.notify_all();
    if (impl_ != nullptr) {
        impl_->svr.stop();
        if (impl_->worker.joinable()) {
            impl_->worker.join();
        }
    }
}

} // namespace riftfall::sgm
