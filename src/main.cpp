#include "riftfall/sgm/cli.hpp"
#include "riftfall/sgm/http_server.hpp"
#include "riftfall/sgm/service_bootstrap.hpp"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

namespace {

riftfall::sgm::SgmHttpServer* g_server = nullptr;

void handle_signal(int) {
    if (g_server != nullptr) {
        g_server->stop();
    }
}

std::string resolve_shm(const std::string& dataDir, std::string shmFile) {
    std::filesystem::path shmPath(shmFile);
    if (shmPath.is_relative()) {
        shmPath = std::filesystem::path(dataDir) / shmPath;
    }
    std::error_code ec;
    if (!shmPath.parent_path().empty()) {
        std::filesystem::create_directories(shmPath.parent_path(), ec);
    }
    return shmPath.string();
}

} // namespace

int main(int argc, char** argv) {
    using namespace riftfall::sgm;
    using namespace riftfall::sgm::cli;

    Options options;
    options.port = default_service_port(ServiceId::SGM);
#ifdef _WIN32
    options.shmFile = "shm/vector_arena.shm"; // относительно data-dir: /tmp на Windows нет
#else
    options.shmFile = "/tmp/riftfall_sgm_vector_arena.shm";
#endif

    std::string command = "--help";

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        const auto next = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "[!]    USAGE: " << name << " requires a value\n";
                std::exit(kUsage);
            }
            return argv[++i];
        };

        if (arg == "--up" || arg == "--status" || arg == "--doctor" || arg == "--commands" ||
            arg == "--help" || arg == "--self-check") {
            command = std::string(arg);
        } else if (arg == "--json") {
            options.json = true;
        } else if (arg == "--host") {
            options.host = next("--host");
        } else if (arg == "--port") {
            const auto value = next("--port");
            try {
                options.port = static_cast<std::uint16_t>(std::stoi(value));
            } catch (...) {
                std::cerr << "[!]    USAGE: --port expects an integer\n";
                return kUsage;
            }
        } else if (arg == "--data-dir") {
            options.dataDir = next("--data-dir");
        } else if (arg == "--shm-file") {
            options.shmFile = next("--shm-file");
        } else if (arg == "--lang") {
            options.lang = next("--lang");
        } else {
            std::cerr << "[!]    USAGE: unknown flag " << arg << "\n";
            return kUsage;
        }
    }

    if (command == "--help") {
        std::cout << help_text();
        return kOk;
    }
    if (command == "--commands") {
        std::cout << commands_json() << "\n";
        return kOk;
    }
    if (command == "--status") {
        const auto result = run_status(options);
        emit(result, options);
        return result.code;
    }
    if (command == "--doctor") {
        const auto result = run_doctor(options);
        emit(result, options);
        return result.code;
    }

    const std::string shmFile = resolve_shm(options.dataDir, options.shmFile);

    if (command == "--self-check") {
        SgmUniverse uni;
        auto& w = uni.create_default_planet_world();
        const auto rep = uni.validate_world(w.passport.worldId);
        if (!rep.ok) {
            for (const auto& e : rep.errors) {
                std::cerr << "VALIDATION ERROR: " << e << "\n";
            }
            return kCheckFailed;
        }
        std::cout << "riftfall-sgm (S20) ABI v" << RIFTFALL_CONTRACTS_ABI_VERSION
                  << " entities=" << uni.flecs_entity_count() << " polygons=" << w.polygons.size()
                  << " corridors=" << w.corridors.size() << " listening-config=" << options.host
                  << ":" << options.port << "\nSELF_CHECK_OK\n";
        return kOk;
    }

    // --up: сервис в переднем плане, консоль блокируется до Ctrl+C.
    SgmHttpServer server(options.dataDir, shmFile);
    g_server = &server;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    if (options.json) {
        std::cout << "{\"ok\": true, \"command\": \"up\", \"version\": \"0.3.0\", \"lang\": \""
                  << options.lang << "\", \"data\": {\"host\": \"" << options.host
                  << "\", \"port\": " << options.port << "}}\n";
    } else {
        std::cout << "riftfall-sgm (S20) listening on http://" << options.host << ":"
                  << options.port << " (data-dir=" << options.dataDir << ", shm=" << shmFile
                  << ")\n";
    }
    server.run_blocking(options.host, options.port);
    g_server = nullptr;
    return kOk;
}
