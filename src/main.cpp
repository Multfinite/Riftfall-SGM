#include "riftfall/sgm/service_bootstrap.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#if defined(RIFTFALL_HAS_FLECS)
#include <flecs.h>
#endif

#if defined(RIFTFALL_HAS_HTTPLIB) && defined(RIFTFALL_HAS_NLOHMANN_JSON)
#include <httplib.h>
#include <nlohmann/json.hpp>
#endif

namespace {

void print_banner(const riftfall::sgm::ServiceRuntime& rt, std::uint16_t port) {
    std::cout << "riftfall-" << rt.kServiceSlug << " (" << rt.kServiceCode << ") ABI v"
              << riftfall::contracts::RIFTFALL_CONTRACTS_ABI_VERSION
              << " listening-config=127.0.0.1:" << port
              << " domains=" << rt.kDomains.size() << "\n";
}

} // namespace

int main(int argc, char** argv) {
    using namespace riftfall::sgm;
    ServiceRuntime runtime{};
    std::uint16_t port = default_service_port(ServiceRuntime::kServiceId);
    bool selfCheck = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--self-check") {
            selfCheck = true;
        } else if (arg == "--port" && i + 1 < argc) {
            port = static_cast<std::uint16_t>(std::stoi(argv[++i]));
        }
    }

    const auto health = runtime.build_health(0ULL);
    if (health.service != ServiceRuntime::kServiceId ||
        health.domains.size() != ServiceRuntime::kDomains.size()) {
        std::cerr << "Self-check failed for " << ServiceRuntime::kServiceSlug << "\n";
        return 1;
    }

    if (selfCheck) {
        print_banner(runtime, port);
        std::cout << "SELF_CHECK_OK\n";
        return 0;
    }

#if defined(RIFTFALL_HAS_FLECS) && defined(RIFTFALL_HAS_HTTPLIB) && defined(RIFTFALL_HAS_NLOHMANN_JSON)
    flecs::world ecs;
    httplib::Server svr;

    auto writeHealth = [&](httplib::Response& res) {
        const auto h = runtime.build_health(0ULL);
        nlohmann::json j = {
            {"abiVersion", h.abiVersion},
            {"service", service_slug(h.service)},
            {"code", service_code(h.service)},
            {"status", health_status_name(h.status)},
            {"uptimeMs", h.uptimeMs},
            {"lastCommittedEpoch", h.lastCommittedEpoch},
            {"domains", h.domains},
            {"ecsEntities", ecs.count(flecs::Any)},
        };
        res.set_content(j.dump(), "application/json");
    };

    svr.Get("/healthz", [&](const httplib::Request&, httplib::Response& res) { writeHealth(res); });
    svr.Get("/readyz", [&](const httplib::Request&, httplib::Response& res) { writeHealth(res); });

    svr.Get("/internal/save-epoch/status", [&](const httplib::Request&, httplib::Response& res) {
        const auto st = runtime.save_status();
        nlohmann::json j = {
            {"abiVersion", st.abiVersion},
            {"service", service_slug(st.service)},
            {"lastCommittedEpoch", st.lastCommittedEpoch},
            {"stagingEpoch", st.stagingEpoch},
            {"phase", save_phase_name(st.phase)},
        };
        res.set_content(j.dump(), "application/json");
    });

    print_banner(runtime, port);
    svr.listen("127.0.0.1", port);
    return 0;
#else
    print_banner(runtime, port);
    std::cout << "Built without RIFTFALL_FETCH_DEPS=ON; run with --self-check or rebuild with "
                 "flecs + cpp-httplib + nlohmann/json.\n";
    return 0;
#endif
}
