#include "riftfall/sgm/service_bootstrap.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

#define RF_SVC_CHECK(expr)                                                                         \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::cerr << "SMOKE CHECK FAILED at " << __FILE__ << ":" << __LINE__ << ": " << #expr  \
                      << "\n";                                                                     \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

int main() {
    using namespace riftfall::sgm;
    ServiceRuntime rt{};

    RF_SVC_CHECK(default_service_port(ServiceRuntime::kServiceId) == 19120);
    RF_SVC_CHECK(rt.build_health(100ULL).domains.size() == 5U);

    // Verify Domain/Id EntityRef generation and direct dense index extraction.
    const EntityRef ref = EntityRef::from_domain(DomainId::Mountains, 1U, 1U);
    RF_SVC_CHECK(ref.service() == ServiceRuntime::kServiceId);
    RF_SVC_CHECK(ref.index() == 1U);
    RF_SVC_CHECK(ref.generation() == 1U);
    RF_SVC_CHECK(to_short_string(ref) == "Mountains/1");

    // Verify 2-phase SaveEpoch PREPARE -> COMMIT and PREPARE -> ABORT rollback.
    SaveEpochPrepareRequest prep1{};
    prep1.epoch = 1ULL;
    prep1.previousCommittedEpoch = 0ULL;
    prep1.trigger = SaveTrigger::Autosave;
    prep1.worldId = "riftfall-stage0";
    const auto p1 = rt.prepare_epoch(prep1);
    RF_SVC_CHECK(p1.status == SaveEpochPhaseStatus::Prepared);
    RF_SVC_CHECK(rt.commit_epoch(SaveEpochCommitRequest{RIFTFALL_CONTRACTS_ABI_VERSION, 1ULL, 1000ULL, ""}));
    RF_SVC_CHECK(rt.lastCommittedEpoch == 1ULL);

    SaveEpochPrepareRequest prep2{};
    prep2.epoch = 2ULL;
    prep2.previousCommittedEpoch = 1ULL;
    prep2.trigger = SaveTrigger::Autosave;
    prep2.worldId = "riftfall-stage0";
    RF_SVC_CHECK(rt.prepare_epoch(prep2).status == SaveEpochPhaseStatus::Prepared);
    RF_SVC_CHECK(rt.abort_epoch(SaveEpochAbortRequest{RIFTFALL_CONTRACTS_ABI_VERSION, 2ULL, 1ULL, "rollback", ""}));
    RF_SVC_CHECK(rt.lastCommittedEpoch == 1ULL);
    RF_SVC_CHECK(rt.save_status().phase == SaveEpochPhaseStatus::Aborted);

    // SGM is the writer of SHM arenas for IPP (IF-18).
    ShmArenaHeader arena{};
    arena.arenaKind = static_cast<std::uint16_t>(ShmArenaKind::ClimateField);
    arena.writerServiceId = static_cast<std::uint16_t>(ServiceId::SGM);
    arena.domainId = static_cast<std::uint16_t>(DomainId::Mountains);
    arena.payloadStride = 64;
    arena.capacity = 32;
    arena.epoch = 1;
    finalize_arena_header(arena);
    RF_SVC_CHECK(validate_arena_header(arena));

    ShmPingPongHeader pp{};
    const auto nextBuf = ping_pong_inactive_buffer(pp);
    ping_pong_publish(pp, nextBuf, 1ULL, 1731400000000ULL, 1U, 0x1234ULL);
    PingPongReadView view{};
    RF_SVC_CHECK(ping_pong_try_begin_read(pp, view));
    RF_SVC_CHECK(view.epoch == 1ULL);

    std::cout << "Riftfall-SGM: SMOKE PASSED (port " << ServiceRuntime::kDefaultPort << ")\n";
    return 0;
}
