#include "riftfall/sgm/http_server.hpp"
#include "riftfall/sgm/service_bootstrap.hpp"

#include <csignal>
#include <cstdint>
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

} // namespace

int main(int argc, char** argv) {
    using namespace riftfall::sgm;

    std::string host = "127.0.0.1";
    std::uint16_t port = default_service_port(ServiceId::SGM);
    std::string dataDir = ".sgm-data";
    std::string shmFile = "/tmp/riftfall_sgm_vector_arena.shm";
    bool selfCheck = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--self-check") {
            selfCheck = true;
        } else if (arg == "--host" && i + 1 < argc) {
            host = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            port = static_cast<std::uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--data-dir" && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (arg == "--shm-file" && i + 1 < argc) {
            shmFile = argv[++i];
        }
    }

    if (selfCheck) {
        SgmUniverse uni;
        auto& w = uni.create_default_planet_world();
        const auto rep = uni.validate_world(w.passport.worldId);
        if (!rep.ok) {
            for (const auto& e : rep.errors) {
                std::cerr << "VALIDATION ERROR: " << e << "\n";
            }
            return 1;
        }
        std::cout << "riftfall-sgm (S20) Stage 1 ABI v" << RIFTFALL_CONTRACTS_ABI_VERSION
                  << " entities=" << uni.flecs_entity_count()
                  << " polygons=" << w.polygons.size()
                  << " corridors=" << w.corridors.size()
                  << " listening-config=" << host << ":" << port << "\nSELF_CHECK_OK\n";
        return 0;
    }

    SgmHttpServer server(dataDir, shmFile);
    g_server = &server;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::cout << "riftfall-sgm (S20) Stage 1 listening on http://" << host << ":" << port
              << " (data-dir=" << dataDir << ", shm=" << shmFile << ")\n";
    server.run_blocking(host, port);
    g_server = nullptr;
    return 0;
}
