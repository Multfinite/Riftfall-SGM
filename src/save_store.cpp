#include "riftfall/sgm/save_store.hpp"
#include "riftfall/sgm/json_codecs.hpp"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace riftfall::sgm {

namespace {

std::string format_hex64(std::uint64_t v) {
    std::ostringstream oss;
    oss << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << v;
    return oss.str();
}

std::string read_file_text(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

bool write_file_text(const std::filesystem::path& p, const std::string& content) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return false;
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    return static_cast<bool>(ofs);
}

nlohmann::json serialize_universe(const SgmUniverse& uni, std::uint64_t epoch,
                                  const std::string& worldFilter) {
    nlohmann::json worldsJson = nlohmann::json::array();
    for (const auto& w : uni.worlds()) {
        if (!worldFilter.empty() && worldFilter != "*" && w.passport.worldId != worldFilter) {
            continue;
        }
        nlohmann::json nodesJson = nlohmann::json::array();
        for (const auto& ref : w.nodeRefs) {
            const TopoNode* n = uni.find_node(ref);
            if (!n) {
                continue;
            }
            nlohmann::json nObj{
                {"ref", entity_ref_to_json(n->ref)},
                {"level", static_cast<int>(n->level)},
                {"kind", n->kind},
                {"name", n->name},
                {"medium", static_cast<int>(n->medium)},
                {"yMin", n->yMin},
                {"yMax", n->yMax},
                {"priority", n->priority},
                {"cityStyle", n->cityStyle},
                {"centerX", n->centerX},
                {"centerZ", n->centerZ},
            };
            if (n->parentRef.is_valid()) {
                nObj["parentRef"] = entity_ref_to_json(n->parentRef);
            }
            nodesJson.push_back(std::move(nObj));
        }

        nlohmann::json edgesJson = nlohmann::json::array();
        for (const auto& e : w.edges) {
            edgesJson.push_back(nlohmann::json{
                {"fromRef", entity_ref_to_json(e.fromRef)},
                {"toRef", entity_ref_to_json(e.toRef)},
                {"medium", static_cast<int>(e.medium)},
                {"travelCost", e.travelCost},
                {"bidirectional", e.bidirectional},
                {"antipodalPole", e.antipodalPole},
                {"label", e.label},
            });
        }

        nlohmann::json polysJson = nlohmann::json::array();
        for (const auto& p : w.polygons) {
            nlohmann::json verts = nlohmann::json::array();
            for (const auto& v : p.vertices) {
                verts.push_back({v.x, v.z});
            }
            nlohmann::json pObj{
                {"ref", entity_ref_to_json(p.ref)},
                {"name", p.name},
                {"kind", static_cast<int>(p.kind)},
                {"medium", static_cast<int>(p.medium)},
                {"priority", p.priority},
                {"yMin", p.yMin},
                {"yMax", p.yMax},
                {"blendThickness", p.blendThickness},
                {"cityStyle", p.cityStyle},
                {"crossesSeam", p.crossesSeam},
                {"vertices", verts},
            };
            if (p.subterranean) {
                nlohmann::json vLinks = nlohmann::json::array();
                for (const auto& lr : p.subterranean->ventilationLinks) {
                    vLinks.push_back(entity_ref_to_json(lr));
                }
                pObj["subterranean"] = nlohmann::json{
                    {"tempDeltaDeciC", p.subterranean->tempDeltaDeciC},
                    {"geothermalFlux", p.subterranean->geothermalFlux},
                    {"humidityPct", p.subterranean->humidityPct},
                    {"gasType", p.subterranean->gasType},
                    {"ventilationLinks", vLinks},
                };
            }
            polysJson.push_back(std::move(pObj));
        }

        nlohmann::json corrJson = nlohmann::json::array();
        for (const auto& c : w.corridors) {
            nlohmann::json pts = nlohmann::json::array();
            for (const auto& pt : c.points) {
                pts.push_back({pt.x, pt.z});
            }
            corrJson.push_back(nlohmann::json{
                {"ref", entity_ref_to_json(c.ref)},
                {"name", c.name},
                {"kind", static_cast<int>(c.kind)},
                {"medium", static_cast<int>(c.medium)},
                {"halfWidth", c.halfWidth},
                {"deckY", c.deckY},
                {"points", pts},
            });
        }

        nlohmann::json excessJson = nlohmann::json::array();
        for (const auto& ex : w.excessMarkers) {
            nlohmann::json rels = nlohmann::json::array();
            for (const auto& rr : ex.relatedRefs) {
                rels.push_back(entity_ref_to_json(rr));
            }
            excessJson.push_back(nlohmann::json{
                {"excessId", ex.excessId},
                {"pattern", ex.pattern},
                {"reasonCode", ex.reasonCode},
                {"summary", ex.summary},
                {"x", ex.x},
                {"y", ex.y},
                {"z", ex.z},
                {"relatedRefs", rels},
            });
        }

        nlohmann::json anchorJson = nlohmann::json::array();
        for (const auto& a : w.networkAnchors) {
            anchorJson.push_back(nlohmann::json{
                {"anchorId", a.anchorId},
                {"networkKind", a.networkKind},
                {"x", a.x},
                {"y", a.y},
                {"z", a.z},
            });
        }

        worldsJson.push_back(nlohmann::json{
            {"passport",
             {{"worldId", w.passport.worldId},
              {"name", w.passport.name},
              {"ref", entity_ref_to_json(w.passport.ref)},
              {"widthChunks", w.passport.widthChunks},
              {"heightChunks", w.passport.heightChunks},
              {"topologyProfile", static_cast<int>(w.passport.topologyProfile)},
              {"climateModel", static_cast<int>(w.passport.climateModel)},
              {"baseSurfaceY", w.passport.baseSurfaceY},
              {"worldSeed", w.passport.worldSeed}}},
            {"clock",
             {{"worldTimeTicks", w.clock.worldTimeTicks},
              {"ticksPerDay", w.clock.ticksPerDay},
              {"daysPerYear", w.clock.daysPerYear},
              {"dayOfYear", w.clock.dayOfYear},
              {"year", w.clock.year},
              {"season", static_cast<int>(w.clock.season)}}},
            {"nodes", nodesJson},
            {"edges", edgesJson},
            {"polygons", polysJson},
            {"corridors", corrJson},
            {"excessMarkers", excessJson},
            {"networkAnchors", anchorJson},
        });
    }

    return nlohmann::json{
        {"abiVersion", RIFTFALL_CONTRACTS_ABI_VERSION},
        {"service", "sgm"},
        {"epoch", epoch},
        {"worlds", worldsJson},
    };
}

} // namespace

SaveEpochStore::SaveEpochStore(std::filesystem::path dataDir) : dataDir_(std::move(dataDir)) {
    std::error_code ec;
    std::filesystem::create_directories(dataDir_, ec);
    read_current_epoch_marker();
}

std::filesystem::path SaveEpochStore::staging_dir(std::uint64_t epoch) const {
    return dataDir_ / ".staging" / ("epoch-" + std::to_string(epoch));
}

std::filesystem::path SaveEpochStore::committed_dir(std::uint64_t epoch) const {
    return dataDir_ / "epochs" / ("epoch-" + std::to_string(epoch));
}

void SaveEpochStore::read_current_epoch_marker() {
    const auto marker = dataDir_ / "CURRENT_EPOCH";
    const std::string raw = read_file_text(marker);
    if (raw.empty()) {
        return;
    }
    try {
        const auto parsed = std::stoull(raw);
        if (std::filesystem::exists(committed_dir(parsed) / "snapshot.json")) {
            lastCommittedEpoch_ = parsed;
            phase_ = SaveEpochPhaseStatus::Committed;
        }
    } catch (...) {
        lastError_ = "Corrupt CURRENT_EPOCH marker";
    }
}

SaveEpochStatusResponse SaveEpochStore::status() const {
    SaveEpochStatusResponse st{};
    st.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
    st.service = ServiceId::SGM;
    st.lastCommittedEpoch = lastCommittedEpoch_;
    st.stagingEpoch = stagingEpoch_;
    st.phase = phase_;
    st.lastError = lastError_;
    return st;
}

SaveEpochPrepareResponse SaveEpochStore::prepare(const SgmUniverse& uni,
                                                 const SaveEpochPrepareRequest& req) {
    const auto t0 = std::chrono::steady_clock::now();
    SaveEpochPrepareResponse resp{};
    resp.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
    resp.service = ServiceId::SGM;
    resp.epoch = req.epoch;

    if (req.abiVersion != RIFTFALL_CONTRACTS_ABI_VERSION || req.epoch <= lastCommittedEpoch_ ||
        req.worldId.empty()) {
        resp.status = SaveEpochPhaseStatus::Failed;
        resp.errorCode = "INVALID_PREPARE_ARGS";
        resp.errorMessage = "Epoch must be strictly greater than lastCommittedEpoch and worldId non-empty";
        lastError_ = resp.errorMessage;
        phase_ = SaveEpochPhaseStatus::Failed;
        return resp;
    }

    const auto stDir = staging_dir(req.epoch);
    std::error_code ec;
    std::filesystem::remove_all(stDir, ec);
    std::filesystem::create_directories(stDir, ec);
    if (ec) {
        resp.status = SaveEpochPhaseStatus::Failed;
        resp.errorCode = "STAGING_DIR_ERROR";
        resp.errorMessage = ec.message();
        lastError_ = resp.errorMessage;
        phase_ = SaveEpochPhaseStatus::Failed;
        return resp;
    }

    const nlohmann::json snap = serialize_universe(uni, req.epoch, req.worldId);
    const std::string payload = snap.dump(2);
    const std::string checksum = format_hex64(fnv1a64(payload));

    if (!write_file_text(stDir / "snapshot.json", payload) ||
        !write_file_text(stDir / "CHECKSUM", checksum + "\n")) {
        resp.status = SaveEpochPhaseStatus::Failed;
        resp.errorCode = "STAGING_WRITE_ERROR";
        resp.errorMessage = "Failed writing staging snapshot";
        lastError_ = resp.errorMessage;
        phase_ = SaveEpochPhaseStatus::Failed;
        return resp;
    }

    stagingEpoch_ = req.epoch;
    phase_ = SaveEpochPhaseStatus::Prepared;
    lastError_.clear();

    const auto t1 = std::chrono::steady_clock::now();
    resp.status = SaveEpochPhaseStatus::Prepared;
    resp.checksum = checksum;
    resp.stagingPath = stDir.string();
    resp.durationMs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
    return resp;
}

bool SaveEpochStore::commit(const SaveEpochCommitRequest& req, std::string& outError) {
    if (req.abiVersion != RIFTFALL_CONTRACTS_ABI_VERSION ||
        phase_ != SaveEpochPhaseStatus::Prepared || req.epoch != stagingEpoch_) {
        outError = "Commit rejected: epoch is not currently prepared";
        lastError_ = outError;
        return false;
    }

    const auto stDir = staging_dir(req.epoch);
    const auto dstDir = committed_dir(req.epoch);
    std::error_code ec;
    std::filesystem::create_directories(dstDir.parent_path(), ec);
    std::filesystem::remove_all(dstDir, ec);
    std::filesystem::rename(stDir, dstDir, ec);
    if (ec) {
        outError = "Failed moving staging snapshot to committed epoch: " + ec.message();
        lastError_ = outError;
        return false;
    }

    const auto tmpMarker = dataDir_ / "CURRENT_EPOCH.tmp";
    if (!write_file_text(tmpMarker, std::to_string(req.epoch) + "\n")) {
        outError = "Failed writing CURRENT_EPOCH.tmp";
        lastError_ = outError;
        return false;
    }
    std::filesystem::rename(tmpMarker, dataDir_ / "CURRENT_EPOCH", ec);
    if (ec) {
        outError = "Failed renaming CURRENT_EPOCH: " + ec.message();
        lastError_ = outError;
        return false;
    }

    lastCommittedEpoch_ = req.epoch;
    stagingEpoch_ = 0;
    phase_ = SaveEpochPhaseStatus::Committed;
    lastError_.clear();
    return true;
}

bool SaveEpochStore::abort(const SaveEpochAbortRequest& req) {
    std::error_code ec;
    if (req.epoch > 0) {
        std::filesystem::remove_all(staging_dir(req.epoch), ec);
    }
    if (stagingEpoch_ > 0) {
        std::filesystem::remove_all(staging_dir(stagingEpoch_), ec);
    }
    stagingEpoch_ = 0;
    lastCommittedEpoch_ = req.rollbackToEpoch;
    phase_ = SaveEpochPhaseStatus::Aborted;
    lastError_ = req.reason;
    return true;
}

bool SaveEpochStore::load_latest_committed(SgmUniverse& uni, std::uint64_t& outEpoch,
                                           std::string& outError) {
    read_current_epoch_marker();
    if (lastCommittedEpoch_ == 0) {
        outEpoch = 0;
        return false;
    }

    const auto snapPath = committed_dir(lastCommittedEpoch_) / "snapshot.json";
    const auto sumPath = committed_dir(lastCommittedEpoch_) / "CHECKSUM";
    const std::string payload = read_file_text(snapPath);
    if (payload.empty()) {
        outError = "Committed snapshot missing or empty";
        return false;
    }
    std::string expectedSum = read_file_text(sumPath);
    while (!expectedSum.empty() && (expectedSum.back() == '\n' || expectedSum.back() == '\r')) {
        expectedSum.pop_back();
    }
    const std::string actualSum = format_hex64(fnv1a64(payload));
    if (!expectedSum.empty() && expectedSum != actualSum) {
        outError = "Snapshot checksum mismatch (expected " + expectedSum + ", got " + actualSum + ")";
        return false;
    }

    try {
        const auto j = nlohmann::json::parse(payload);
        uni.clear();
        for (const auto& wj : j.at("worlds")) {
            const auto& pj = wj.at("passport");
            WorldPassport pass{};
            pass.worldId = pj.at("worldId").get<std::string>();
            pass.name = pj.at("name").get<std::string>();
            pass.ref = entity_ref_from_json(pj.at("ref"));
            pass.widthChunks = pj.at("widthChunks").get<std::uint32_t>();
            pass.heightChunks = pj.at("heightChunks").get<std::uint32_t>();
            pass.topologyProfile =
                static_cast<WorldTopologyProfile>(pj.at("topologyProfile").get<int>());
            pass.climateModel = static_cast<WorldClimateModel>(pj.at("climateModel").get<int>());
            pass.baseSurfaceY = pj.at("baseSurfaceY").get<std::int16_t>();
            pass.worldSeed = pj.at("worldSeed").get<std::uint64_t>();

            const auto& cj = wj.at("clock");
            WorldClockState clk{};
            clk.worldTimeTicks = cj.at("worldTimeTicks").get<std::uint64_t>();
            clk.ticksPerDay = cj.at("ticksPerDay").get<std::uint32_t>();
            clk.daysPerYear = cj.at("daysPerYear").get<std::uint32_t>();
            clk.dayOfYear = cj.at("dayOfYear").get<std::uint32_t>();
            clk.year = cj.at("year").get<std::uint32_t>();
            clk.season = static_cast<Season>(cj.at("season").get<int>());

            WorldRecord& w = uni.add_empty_world(pass, clk);

            for (const auto& nj : wj.at("nodes")) {
                TopoNode node{};
                node.ref = entity_ref_from_json(nj.at("ref"));
                if (nj.contains("parentRef")) {
                    node.parentRef = entity_ref_from_json(nj.at("parentRef"));
                }
                node.level = static_cast<TopologyLevel>(nj.at("level").get<int>());
                node.kind = nj.at("kind").get<std::string>();
                node.name = nj.at("name").get<std::string>();
                node.medium = static_cast<MediumType>(nj.at("medium").get<int>());
                node.yMin = nj.at("yMin").get<std::int16_t>();
                node.yMax = nj.at("yMax").get<std::int16_t>();
                node.priority = nj.at("priority").get<std::uint16_t>();
                node.cityStyle = nj.at("cityStyle").get<std::string>();
                node.centerX = nj.at("centerX").get<std::int32_t>();
                node.centerZ = nj.at("centerZ").get<std::int32_t>();
                uni.restore_topo_node(w, std::move(node));
            }

            for (const auto& ej : wj.at("edges")) {
                w.edges.push_back(ConnectsEdge{
                    entity_ref_from_json(ej.at("fromRef")),
                    entity_ref_from_json(ej.at("toRef")),
                    static_cast<MediumType>(ej.at("medium").get<int>()),
                    ej.at("travelCost").get<float>(),
                    ej.at("bidirectional").get<bool>(),
                    ej.at("antipodalPole").get<bool>(),
                    ej.at("label").get<std::string>(),
                });
            }

            for (const auto& plj : wj.at("polygons")) {
                PolygonVolume3D poly{};
                poly.ref = entity_ref_from_json(plj.at("ref"));
                poly.name = plj.at("name").get<std::string>();
                poly.kind = static_cast<PolygonKind>(plj.at("kind").get<int>());
                poly.medium = static_cast<MediumType>(plj.at("medium").get<int>());
                poly.priority = plj.at("priority").get<std::uint16_t>();
                poly.yMin = plj.at("yMin").get<std::int16_t>();
                poly.yMax = plj.at("yMax").get<std::int16_t>();
                poly.blendThickness = plj.at("blendThickness").get<std::uint16_t>();
                poly.cityStyle = plj.at("cityStyle").get<std::string>();
                poly.crossesSeam = plj.at("crossesSeam").get<bool>();
                for (const auto& v : plj.at("vertices")) {
                    poly.vertices.push_back(
                        ShmVertex2i{v.at(0).get<std::int32_t>(), v.at(1).get<std::int32_t>()});
                }
                if (plj.contains("subterranean")) {
                    const auto& sj = plj.at("subterranean");
                    SubterraneanClimate sc{};
                    sc.tempDeltaDeciC = sj.at("tempDeltaDeciC").get<std::int16_t>();
                    sc.geothermalFlux = sj.at("geothermalFlux").get<std::uint16_t>();
                    sc.humidityPct = sj.at("humidityPct").get<std::uint8_t>();
                    sc.gasType = sj.at("gasType").get<std::string>();
                    for (const auto& lr : sj.at("ventilationLinks")) {
                        sc.ventilationLinks.push_back(entity_ref_from_json(lr));
                    }
                    poly.subterranean = std::move(sc);
                }
                w.polygons.push_back(std::move(poly));
            }

            for (const auto& crj : wj.at("corridors")) {
                CorridorSpline c{};
                c.ref = entity_ref_from_json(crj.at("ref"));
                c.name = crj.at("name").get<std::string>();
                c.kind = static_cast<CorridorKind>(crj.at("kind").get<int>());
                c.medium = static_cast<MediumType>(crj.at("medium").get<int>());
                c.halfWidth = crj.at("halfWidth").get<std::uint16_t>();
                c.deckY = crj.at("deckY").get<std::int16_t>();
                for (const auto& pt : crj.at("points")) {
                    c.points.push_back(
                        ShmVertex2i{pt.at(0).get<std::int32_t>(), pt.at(1).get<std::int32_t>()});
                }
                w.corridors.push_back(std::move(c));
            }

            for (const auto& exj : wj.at("excessMarkers")) {
                ExcessMarker ex{};
                ex.excessId = exj.at("excessId").get<std::string>();
                ex.pattern = exj.at("pattern").get<std::string>();
                ex.reasonCode = exj.at("reasonCode").get<std::string>();
                ex.summary = exj.at("summary").get<std::string>();
                ex.x = exj.at("x").get<std::int32_t>();
                ex.y = exj.at("y").get<std::int32_t>();
                ex.z = exj.at("z").get<std::int32_t>();
                for (const auto& rr : exj.at("relatedRefs")) {
                    ex.relatedRefs.push_back(entity_ref_from_json(rr));
                }
                w.excessMarkers.push_back(std::move(ex));
            }

            for (const auto& aj : wj.at("networkAnchors")) {
                w.networkAnchors.push_back(NetworkAnchor{
                    aj.at("anchorId").get<std::string>(),
                    aj.at("networkKind").get<std::string>(),
                    aj.at("x").get<std::int32_t>(),
                    aj.at("y").get<std::int32_t>(),
                    aj.at("z").get<std::int32_t>(),
                });
            }
        }
        outEpoch = lastCommittedEpoch_;
        return true;
    } catch (const std::exception& e) {
        outError = std::string("Failed parsing committed snapshot: ") + e.what();
        return false;
    }
}

} // namespace riftfall::sgm
