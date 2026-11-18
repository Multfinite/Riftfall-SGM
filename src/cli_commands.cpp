#include "riftfall/sgm/cli.hpp"

#include "riftfall/sgm/projection.hpp"
#include "riftfall/sgm/topology.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace riftfall::sgm::cli {

namespace {

constexpr const char* kVersion = "0.3.0";

std::filesystem::path projection_path(const Options& options) {
    return std::filesystem::path(options.dataDir) / "projection.json";
}

// Загружает проекцию, если файл есть. Возвращает false только при ошибке разбора.
bool load_projection(const Options& options, ProjectionStore& store, std::string& outError) {
    std::error_code ec;
    const auto path = projection_path(options);
    if (!std::filesystem::exists(path, ec)) {
        return true;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        outError = "cannot open " + path.string();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return store.load_json(text, outError);
}

bool port_busy(const Options& options) {
    httplib::Client probe(options.host, options.port);
    probe.set_connection_timeout(0, 500000); // 0.5 с
    probe.set_read_timeout(0, 500000);
    return static_cast<bool>(probe.Get("/healthz"));
}

} // namespace

CommandResult run_status(const Options& options) {
    CommandResult result;
    result.command = "status";

    SgmUniverse universe;
    const auto& world = universe.create_default_planet_world();

    ProjectionStore store;
    std::string error;
    const bool loaded = load_projection(options, store, error);
    const ProjectionValidation validation = store.validate();
    const ProjectionValidation graph = store.validate_graph();
    const bool ready = loaded && validation.ok && graph.ok;

    nlohmann::json errors = nlohmann::json::array();
    for (const auto& e : validation.errors) {
        errors.push_back(e);
    }
    for (const auto& e : graph.errors) {
        errors.push_back(e);
    }
    if (!loaded) {
        errors.push_back(error);
    }

    result.dataJson =
        nlohmann::json{{"l1Worlds", 1},
                       {"l1WorldId", world.passport.worldId},
                       {"projectionWorlds", store.tables().size()},
                       {"bindings", store.binding_count()},
                       {"portals", store.portal_count()},
                       {"ready", ready},
                       {"dataDir", options.dataDir},
                       {"shmFile", options.shmFile},
                       {"errors", errors}}
            .dump();

    result.code = ready ? kOk : kCheckFailed;
    result.message = ready ? "ready" : "projection invariants failed";
    if (!ready) {
        for (const auto& e : errors) {
            result.errors.emplace_back("PROJECTION_INVALID", e.get<std::string>());
        }
    }
    return result;
}

CommandResult run_doctor(const Options& options) {
    CommandResult result;
    result.command = "doctor";

    nlohmann::json checks = nlohmann::json::array();
    int failed = 0;
    const auto add = [&](const std::string& name, bool ok, const std::string& detail) {
        checks.push_back(nlohmann::json{{"check", name}, {"ok", ok}, {"detail", detail}});
        if (!ok) {
            ++failed;
            result.errors.emplace_back("CHECK_FAILED", name + ": " + detail);
        }
    };

    // 1. Каталог данных доступен на запись.
    std::error_code ec;
    std::filesystem::create_directories(options.dataDir, ec);
    const auto probe = std::filesystem::path(options.dataDir) / ".doctor-probe";
    {
        std::ofstream out(probe, std::ios::binary);
        out << "ok";
    }
    const bool writable = std::filesystem::exists(probe, ec);
    std::filesystem::remove(probe, ec);
    add("data-dir-writable", writable, options.dataDir);

    // 2. Проекция разбирается и проходит инварианты.
    ProjectionStore store;
    std::string error;
    const bool loaded = load_projection(options, store, error);
    add("projection-parsed", loaded, loaded ? "ok" : error);
    if (loaded) {
        const auto validation = store.validate();
        add("projection-invariants", validation.ok,
            validation.ok ? "ok" : validation.errors.front());
        const auto graph = store.validate_graph();
        add("projection-graph", graph.ok, graph.ok ? "ok" : graph.errors.front());
    }

    // 3. Порт свободен или занят этим же сервисом.
    const bool busy = port_busy(options);
    add("port-free", !busy, std::to_string(options.port));

    // 4. Модель L1 проходит собственную валидацию.
    SgmUniverse universe;
    const auto& world = universe.create_default_planet_world();
    const auto report = universe.validate_world(world.passport.worldId);
    add("l1-validate", report.ok, report.ok ? "ok" : report.errors.front());

    result.dataJson = nlohmann::json{{"checks", checks}, {"failed", failed}}.dump();
    result.code = failed == 0 ? kOk : kCheckFailed;
    result.message = failed == 0 ? "all checks passed" : std::to_string(failed) + " check(s) failed";
    return result;
}

std::string commands_json() {
    return nlohmann::json{
        {"commands",
         nlohmann::json::array(
             {nlohmann::json{{"name", "--up"}, {"purpose", "run the service in foreground"}, {"interactive", false}},
              nlohmann::json{{"name", "--status"}, {"purpose", "print L1/L3 state and readiness"}, {"interactive", false}},
              nlohmann::json{{"name", "--doctor"}, {"purpose", "check data dir, projection invariants, port"}, {"interactive", false}},
              nlohmann::json{{"name", "--commands"}, {"purpose", "machine-readable command list"}, {"interactive", false}},
              nlohmann::json{{"name", "--help"}, {"purpose", "human help"}, {"interactive", false}},
              nlohmann::json{{"name", "--self-check"}, {"purpose", "validate the world model without network"}, {"interactive", false}}})},
        {"flags",
         nlohmann::json::array({nlohmann::json{{"name", "--host"}, {"argument", true}},
                                nlohmann::json{{"name", "--port"}, {"argument", true}},
                                nlohmann::json{{"name", "--data-dir"}, {"argument", true}},
                                nlohmann::json{{"name", "--shm-file"}, {"argument", true}},
                                nlohmann::json{{"name", "--lang"}, {"argument", true}},
                                nlohmann::json{{"name", "--json"}, {"argument", false}}})}}
        .dump(2);
}

std::string help_text() {
    return "riftfall-sgm (S20) " + std::string(kVersion) + "\n"
           "\n"
           "Usage: riftfall_sgm_service <command> [flags]\n"
           "\n"
           "Commands:\n"
           "  --up             run the service in foreground (Ctrl+C stops it)\n"
           "  --status         print L1/L3 state and readiness\n"
           "  --doctor         check data dir, projection invariants and port\n"
           "  --commands       machine-readable command list\n"
           "  --help           this text\n"
           "  --self-check     validate the world model without network\n"
           "\n"
           "Flags:\n"
           "  --host <addr>    listen address (default 127.0.0.1)\n"
           "  --port <n>       service port (default 19120)\n"
           "  --data-dir <p>   data directory (default .sgm-data)\n"
           "  --shm-file <p>   SGM_Vector_Arena file\n"
           "  --json           machine mode: exactly one JSON object on stdout\n"
           "  --lang <code>    message language (en|ru)\n"
           "\n"
           "Exit codes: 0 ok, 1 check failed, 2 usage, 3 precondition, 4 external down,\n"
           "            5 forbidden, 124 timeout, 130 Ctrl+C, 143 SIGTERM\n";
}

void emit(const CommandResult& result, const Options& options) {
    if (options.json) {
        nlohmann::json out{{"ok", result.code == kOk},
                           {"command", result.command},
                           {"version", kVersion},
                           {"lang", options.lang},
                           {"data", nlohmann::json::parse(result.dataJson)}};
        if (!result.errors.empty()) {
            nlohmann::json errors = nlohmann::json::array();
            for (const auto& [code, message] : result.errors) {
                errors.push_back(nlohmann::json{{"code", code}, {"message", message}});
            }
            out["errors"] = errors;
        }
        std::cout << out.dump() << "\n";
        return;
    }

    const bool ok = result.code == kOk;
    std::cout << (ok ? "[ok]   " : "[fail] ") << result.command << ": " << result.message << "\n";
    const auto data = nlohmann::json::parse(result.dataJson);
    for (const auto& [key, value] : data.items()) {
        if (value.is_structured() && !value.empty()) {
            std::cout << "  " << key << ": " << value.dump() << "\n";
        } else {
            std::cout << "  " << key << ": " << value.dump() << "\n";
        }
    }
    for (const auto& [code, message] : result.errors) {
        std::cerr << "[!]    " << code << ": " << message << "\n";
    }
}

} // namespace riftfall::sgm::cli
