#pragma once

#include "riftfall/contracts/contracts.hpp"
#include "riftfall/sgm/topology.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace riftfall::sgm {

using namespace riftfall::contracts;

struct ShmVectorHit {
    EntityRef ref{};
    PolygonKind kind{PolygonKind::Continent};
    MediumType medium{MediumType::Land};
    std::uint16_t priority{0};
    std::int16_t yMin{-64};
    std::int16_t yMax{320};
};

// Serializes a WorldRecord's 3D polygons & SpatialHashBuckets into SGM_Vector_Arena
// backed by POSIX mmap (supports /dev/shm or regular file path).
class ShmVectorArenaWriter {
public:
    bool publish_world(const WorldRecord& world, const std::string& shmFilePath,
                       std::uint64_t epoch, std::uint64_t nowMs, std::string& outError);
};

// Independent read-only consumer view (simulates IPP S21 reading SHM with zero SGM state).
class ShmVectorArenaReader {
public:
    ~ShmVectorArenaReader();
    ShmVectorArenaReader() = default;
    ShmVectorArenaReader(const ShmVectorArenaReader&) = delete;
    ShmVectorArenaReader& operator=(const ShmVectorArenaReader&) = delete;

    bool open(const std::string& shmFilePath, std::string& outError);
    void close() noexcept;

    bool is_valid() const noexcept;
    const ShmArenaHeader* header() const noexcept;
    const ShmVectorArenaDescriptor* descriptor() const noexcept;

    // Spatial bucket accelerated 3D lookup with generation guard on ShmSlotHeader.
    std::vector<ShmVectorHit> query_point(std::int32_t x, std::int32_t y, std::int32_t z) const;

private:
#ifdef _WIN32
    void* fileHandle_{nullptr};
    void* mapHandle_{nullptr};
#else
    int fd_{-1};
#endif
    const std::uint8_t* map_{nullptr};
    std::size_t size_{0};
};

} // namespace riftfall::sgm
