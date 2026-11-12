#pragma once

#include "riftfall/contracts/contracts.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace riftfall::sgm {

using namespace riftfall::contracts;

struct ServiceRuntime {
    static constexpr ServiceId kServiceId = ServiceId::SGM;
    static constexpr std::string_view kServiceCode = "S20";
    static constexpr std::string_view kServiceSlug = "sgm";
    static constexpr std::uint16_t kDefaultPort = 19120;
    static constexpr bool kSaveEpochRequired = true;
    static constexpr std::array<DomainId, 5> kDomains{{DomainId::Topo, DomainId::Planet, DomainId::Mountains, DomainId::Settlement, DomainId::Climate}};

    std::uint64_t lastCommittedEpoch{0};
    std::uint64_t stagingEpoch{0};
    SaveEpochPhaseStatus phase{SaveEpochPhaseStatus::Idle};
    std::string stagingWorldId;

    HealthResponse build_health(std::uint64_t uptimeMs) const {
        HealthResponse hr{};
        hr.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
        hr.service = kServiceId;
        hr.status = ServiceHealthStatus::Ok;
        hr.uptimeMs = uptimeMs;
        hr.lastCommittedEpoch = lastCommittedEpoch;
        for (DomainId d : kDomains) {
            hr.domains.emplace_back(domain_slug(d));
        }
        return hr;
    }

    SaveEpochPrepareResponse prepare_epoch(const SaveEpochPrepareRequest& req) {
        SaveEpochPrepareResponse resp{};
        resp.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
        resp.service = kServiceId;
        resp.epoch = req.epoch;

        if (req.abiVersion != RIFTFALL_CONTRACTS_ABI_VERSION || req.epoch <= lastCommittedEpoch ||
            req.worldId.empty()) {
            resp.status = SaveEpochPhaseStatus::Failed;
            resp.errorCode = "INVALID_PREPARE_EPOCH";
            resp.errorMessage = "Epoch must advance strictly past lastCommittedEpoch with valid worldId";
            phase = SaveEpochPhaseStatus::Failed;
            return resp;
        }

        stagingEpoch = req.epoch;
        stagingWorldId = req.worldId;
        phase = SaveEpochPhaseStatus::Prepared;
        resp.status = SaveEpochPhaseStatus::Prepared;
        resp.stagingPath = ".staging/epoch-" + std::to_string(req.epoch);
        resp.checksum = "fnv1a64:" + std::to_string(fnv1a64(req.worldId, req.epoch));
        resp.durationMs = 1;
        return resp;
    }

    bool commit_epoch(const SaveEpochCommitRequest& req) {
        if (phase != SaveEpochPhaseStatus::Prepared || req.epoch != stagingEpoch) {
            return false;
        }
        lastCommittedEpoch = req.epoch;
        stagingEpoch = 0;
        phase = SaveEpochPhaseStatus::Committed;
        return true;
    }

    bool abort_epoch(const SaveEpochAbortRequest& req) {
        stagingEpoch = 0;
        stagingWorldId.clear();
        lastCommittedEpoch = req.rollbackToEpoch;
        phase = SaveEpochPhaseStatus::Aborted;
        return true;
    }

    SaveEpochStatusResponse save_status() const {
        SaveEpochStatusResponse st{};
        st.abiVersion = RIFTFALL_CONTRACTS_ABI_VERSION;
        st.service = kServiceId;
        st.lastCommittedEpoch = lastCommittedEpoch;
        st.stagingEpoch = stagingEpoch;
        st.phase = phase;
        return st;
    }
};

} // namespace riftfall::sgm
