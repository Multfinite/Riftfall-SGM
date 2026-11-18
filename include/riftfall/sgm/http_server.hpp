#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/projection.hpp"
#include "riftfall/sgm/save_store.hpp"
#include "riftfall/sgm/shm_vector_writer.hpp"
#include "riftfall/sgm/topology.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace riftfall::sgm {

struct SseQueuedEvent {
    SseEventId id{};
    std::string eventType;
    std::string jsonData;
};

class SgmHttpServer {
public:
    SgmHttpServer(std::string dataDir, std::string shmFilePath);
    ~SgmHttpServer();

    bool start_async(const std::string& host, std::uint16_t port);
    void run_blocking(const std::string& host, std::uint16_t port);
    void stop();

    std::uint16_t bound_port() const noexcept { return boundPort_.load(); }
    void publish_sse(std::string eventType, const std::string& jsonData);
    bool sync_shm_world(std::string_view worldId, std::string& outError);

    SgmUniverse& universe() noexcept { return universe_; }
    const SaveEpochStore& save_store() const noexcept { return saveStore_; }
    ProjectionStore& projection() noexcept { return projection_; }
    const ProjectionStore& projection() const noexcept { return projection_; }

    // Загружает таблицы проекции из `<dataDir>/projection.json`, если файл есть.
    // Возвращает false только при наличии файла и ошибке разбора.
    bool load_projection_from_disk(std::string& outError);
    // Атомарно записывает текущую проекцию в `<dataDir>/projection.json`.
    bool persist_projection(std::string& outError) const;

private:
    struct Impl;
    Impl* impl_{nullptr};

    mutable std::mutex mu_;
    SgmUniverse universe_;
    SaveEpochStore saveStore_;
    ProjectionStore projection_;
    ProjectionValidation projectionValidation_{};
    std::string dataDir_;
    std::string shmFilePath_;
    std::chrono::steady_clock::time_point startedAt_;
    std::atomic<std::uint16_t> boundPort_{0};
    std::atomic<bool> stopping_{false};

    std::mutex sseMu_;
    std::condition_variable sseCv_;
    std::uint64_t sseSeq_{0};
    std::deque<SseQueuedEvent> sseHistory_;

    void bootstrap_state();
    void register_routes();
    std::uint64_t uptime_ms() const noexcept;
    std::uint64_t now_epoch_ms() const noexcept;
};

} // namespace riftfall::sgm
