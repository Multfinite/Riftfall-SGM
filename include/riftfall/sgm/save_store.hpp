#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/topology.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace riftfall::sgm {

using namespace riftfall::contracts;

// Disk-backed 2-phase SaveEpoch persistence (.staging/epoch-<N>/ -> epochs/epoch-<N>/ + CURRENT_EPOCH).
class SaveEpochStore {
public:
    explicit SaveEpochStore(std::filesystem::path dataDir);

    SaveEpochStatusResponse status() const;
    SaveEpochPrepareResponse prepare(const SgmUniverse& uni, const SaveEpochPrepareRequest& req);
    bool commit(const SaveEpochCommitRequest& req, std::string& outError);
    bool abort(const SaveEpochAbortRequest& req);

    // Loads lastCommittedEpoch snapshot into uni if CURRENT_EPOCH > 0 exists on disk.
    bool load_latest_committed(SgmUniverse& uni, std::uint64_t& outEpoch, std::string& outError);

    const std::filesystem::path& data_dir() const noexcept { return dataDir_; }

private:
    std::filesystem::path dataDir_;
    std::uint64_t lastCommittedEpoch_{0};
    std::uint64_t stagingEpoch_{0};
    SaveEpochPhaseStatus phase_{SaveEpochPhaseStatus::Idle};
    std::string lastError_;

    std::filesystem::path staging_dir(std::uint64_t epoch) const;
    std::filesystem::path committed_dir(std::uint64_t epoch) const;
    void read_current_epoch_marker();
};

} // namespace riftfall::sgm
