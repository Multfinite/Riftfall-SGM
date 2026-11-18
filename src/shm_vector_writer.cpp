#include "riftfall/sgm/shm_vector_writer.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace riftfall::sgm {

namespace {

// Одно и то же отображение файла в память на обеих платформах: на POSIX это mmap,
// на Windows CreateFileMapping + MapViewOfFile. Раскладка арены от платформы не зависит.
struct FileMapping {
    std::uint8_t* base{nullptr};
    std::size_t size{0};
#ifdef _WIN32
    HANDLE file{INVALID_HANDLE_VALUE};
    HANDLE mapping{nullptr};
#else
    int fd{-1};
#endif
};

#ifdef _WIN32

bool map_file(const std::string& path, std::size_t bytes, bool writable, bool truncate,
              FileMapping& out, std::string& outError) {
    const DWORD access = writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
    HANDLE file = ::CreateFileA(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                truncate ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        outError = "Failed to open SHM file: " + path;
        return false;
    }
    if (truncate) {
        LARGE_INTEGER end{};
        end.QuadPart = static_cast<LONGLONG>(bytes);
        if (!::SetFilePointerEx(file, end, nullptr, FILE_BEGIN) || !::SetEndOfFile(file)) {
            ::CloseHandle(file);
            outError = "Failed to resize SHM file";
            return false;
        }
    } else {
        LARGE_INTEGER fileSize{};
        if (!::GetFileSizeEx(file, &fileSize) ||
            static_cast<std::size_t>(fileSize.QuadPart) <
                sizeof(ShmArenaHeader) + sizeof(ShmVectorArenaDescriptor)) {
            ::CloseHandle(file);
            outError = "SHM file too small";
            return false;
        }
        bytes = static_cast<std::size_t>(fileSize.QuadPart);
    }
    const DWORD sizeHigh = static_cast<DWORD>(static_cast<unsigned long long>(bytes) >> 32U);
    const DWORD sizeLow = static_cast<DWORD>(bytes & 0xFFFFFFFFULL);
    HANDLE mapping = ::CreateFileMappingA(file, nullptr, writable ? PAGE_READWRITE : PAGE_READONLY,
                                          sizeHigh, sizeLow, nullptr);
    if (mapping == nullptr) {
        ::CloseHandle(file);
        outError = "CreateFileMapping failed for SHM file: " + path;
        return false;
    }
    void* view = ::MapViewOfFile(mapping, writable ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0,
                                 bytes);
    if (view == nullptr) {
        ::CloseHandle(mapping);
        ::CloseHandle(file);
        outError = "MapViewOfFile failed for SHM file: " + path;
        return false;
    }
    out.base = static_cast<std::uint8_t*>(view);
    out.size = bytes;
    out.file = file;
    out.mapping = mapping;
    return true;
}

void unmap_file(FileMapping& mapping, bool sync) {
    if (mapping.base != nullptr) {
        if (sync) {
            ::FlushViewOfFile(mapping.base, mapping.size);
        }
        ::UnmapViewOfFile(mapping.base);
    }
    if (mapping.mapping != nullptr) {
        ::CloseHandle(mapping.mapping);
    }
    if (mapping.file != INVALID_HANDLE_VALUE) {
        if (sync) {
            ::FlushFileBuffers(mapping.file);
        }
        ::CloseHandle(mapping.file);
    }
    mapping = FileMapping{};
}

#else

bool map_file(const std::string& path, std::size_t bytes, bool writable, bool truncate,
              FileMapping& out, std::string& outError) {
    const int flags = truncate ? (O_CREAT | O_RDWR | O_TRUNC) : O_RDONLY;
    const int fd = ::open(path.c_str(), flags, 0644);
    if (fd < 0) {
        outError = "Failed to open SHM file: " + path;
        return false;
    }
    if (truncate) {
        if (::ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
            ::close(fd);
            outError = "Failed to resize SHM file";
            return false;
        }
    } else {
        struct stat st{};
        if (::fstat(fd, &st) != 0 ||
            static_cast<std::size_t>(st.st_size) <
                sizeof(ShmArenaHeader) + sizeof(ShmVectorArenaDescriptor)) {
            ::close(fd);
            outError = "SHM file too small";
            return false;
        }
        bytes = static_cast<std::size_t>(st.st_size);
    }
    void* mapped = ::mmap(nullptr, bytes, writable ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED,
                          fd, 0);
    if (mapped == MAP_FAILED) {
        ::close(fd);
        outError = "mmap failed for SHM file: " + path;
        return false;
    }
    out.base = static_cast<std::uint8_t*>(mapped);
    out.size = bytes;
    out.fd = fd;
    return true;
}

void unmap_file(FileMapping& mapping, bool sync) {
    if (mapping.base != nullptr) {
        if (sync) {
            ::msync(mapping.base, mapping.size, MS_SYNC);
        }
        ::munmap(mapping.base, mapping.size);
    }
    if (mapping.fd >= 0) {
        ::close(mapping.fd);
    }
    mapping = FileMapping{};
}

#endif

constexpr std::uint32_t align_up(std::uint32_t val, std::uint32_t align) noexcept {
    return (val + align - 1U) & ~(align - 1U);
}

std::uint32_t bucket_index_for(std::int32_t fx, std::int32_t z, std::uint32_t widthBlocks,
                               std::int32_t halfH, std::uint16_t gx, std::uint16_t gz) noexcept {
    const std::int32_t w = std::max<std::int32_t>(1, static_cast<std::int32_t>(widthBlocks));
    const std::int32_t h = std::max<std::int32_t>(1, halfH * 2);
    const std::int32_t clampedX = std::clamp(fx, 0, w - 1);
    const std::int32_t clampedZ = std::clamp(z + halfH, 0, h - 1);
    const std::uint32_t bx = static_cast<std::uint32_t>(
        (static_cast<std::int64_t>(clampedX) * gx) / static_cast<std::int64_t>(w));
    const std::uint32_t bz = static_cast<std::uint32_t>(
        (static_cast<std::int64_t>(clampedZ) * gz) / static_cast<std::int64_t>(h));
    const std::uint32_t cbx = std::min<std::uint32_t>(bx, gx - 1U);
    const std::uint32_t cbz = std::min<std::uint32_t>(bz, gz - 1U);
    return cbz * gx + cbx;
}

} // namespace

bool ShmVectorArenaWriter::publish_world(const WorldRecord& world, const std::string& shmFilePath,
                                         std::uint64_t epoch, std::uint64_t nowMs,
                                         std::string& outError) {
    const std::uint32_t widthBlocks = static_cast<std::uint32_t>(world.passport.width_blocks());
    const std::uint32_t heightBlocks = static_cast<std::uint32_t>(world.passport.height_blocks());
    const std::int32_t halfH = static_cast<std::int32_t>(heightBlocks / 2U);
    const bool cyclicX =
        (world.passport.topologyProfile == WorldTopologyProfile::CylinderAntipodal1B ||
         world.passport.topologyProfile == WorldTopologyProfile::Torus);

    constexpr std::uint16_t kGridX = 32U;
    constexpr std::uint16_t kGridZ = 16U;
    constexpr std::uint32_t kBucketCount = static_cast<std::uint32_t>(kGridX) * kGridZ;

    std::vector<ShmPolygonRecord> records;
    std::vector<ShmVertex2i> vertices;
    records.reserve(world.polygons.size());

    for (const auto& poly : world.polygons) {
        if (poly.vertices.size() < 3 || poly.vertices.size() > 65535U) {
            continue;
        }
        ShmPolygonRecord rec{};
        rec.ref = poly.ref;
        rec.slot = ShmSlotHeader{poly.ref.generation(), 1U, 0U, 0U};
        rec.vertOffset = static_cast<std::uint32_t>(vertices.size());
        rec.vertCount = static_cast<std::uint16_t>(poly.vertices.size());
        rec.kind = static_cast<std::uint16_t>(poly.kind);
        rec.priority = poly.priority;
        rec.medium = static_cast<std::uint8_t>(poly.medium);
        rec.flags = static_cast<std::uint8_t>((poly.crossesSeam ? 1U : 0U) |
                                              (poly.subterranean.has_value() ? 2U : 0U));
        rec.yMin = poly.yMin;
        rec.yMax = poly.yMax;
        rec.blendThickness = poly.blendThickness;
        rec.tempBiasDeciC = poly.subterranean ? poly.subterranean->tempDeltaDeciC : 0;

        std::int32_t minX = std::numeric_limits<std::int32_t>::max();
        std::int32_t minZ = std::numeric_limits<std::int32_t>::max();
        std::int32_t maxX = std::numeric_limits<std::int32_t>::min();
        std::int32_t maxZ = std::numeric_limits<std::int32_t>::min();
        for (const auto& v : poly.vertices) {
            minX = std::min(minX, v.x);
            minZ = std::min(minZ, v.z);
            maxX = std::max(maxX, v.x);
            maxZ = std::max(maxZ, v.z);
            vertices.push_back(v);
        }
        rec.minX = minX;
        rec.minZ = minZ;
        rec.maxX = maxX;
        rec.maxZ = maxZ;
        records.push_back(rec);
    }

    // Populate SpatialHashBuckets by sampling bucket cells against polygon AABBs (including seam shifts).
    std::vector<std::vector<std::uint32_t>> bucketLists(kBucketCount);
    const std::int32_t wInt = std::max<std::int32_t>(1, static_cast<std::int32_t>(widthBlocks));
    const std::int32_t hInt = std::max<std::int32_t>(1, static_cast<std::int32_t>(heightBlocks));

    for (std::uint32_t bz = 0; bz < kGridZ; ++bz) {
        const std::int32_t cellZ0 = -halfH + static_cast<std::int32_t>((bz * hInt) / kGridZ);
        const std::int32_t cellZ1 =
            -halfH + static_cast<std::int32_t>(((bz + 1U) * hInt) / kGridZ);
        for (std::uint32_t bx = 0; bx < kGridX; ++bx) {
            const std::int32_t cellX0 = static_cast<std::int32_t>((bx * wInt) / kGridX);
            const std::int32_t cellX1 = static_cast<std::int32_t>(((bx + 1U) * wInt) / kGridX);
            const std::uint32_t bIdx = bz * kGridX + bx;

            for (std::uint32_t pi = 0; pi < records.size(); ++pi) {
                const auto& r = records[pi];
                if (cellZ1 < r.minZ || cellZ0 > r.maxZ) {
                    continue;
                }
                bool xHits = false;
                const std::array<std::int32_t, 3> shifts{0, -wInt, wInt};
                const std::size_t sc = cyclicX ? 3U : 1U;
                for (std::size_t si = 0; si < sc; ++si) {
                    const std::int32_t s = shifts[si];
                    if (!(cellX1 + s < r.minX || cellX0 + s > r.maxX)) {
                        xHits = true;
                        break;
                    }
                }
                if (xHits) {
                    bucketLists[bIdx].push_back(pi);
                }
            }
        }
    }

    std::vector<ShmSpatialBucket> buckets(kBucketCount);
    std::vector<std::uint32_t> bucketEntries;
    for (std::uint32_t b = 0; b < kBucketCount; ++b) {
        buckets[b].firstEntry = static_cast<std::uint32_t>(bucketEntries.size());
        buckets[b].entryCount = static_cast<std::uint32_t>(bucketLists[b].size());
        bucketEntries.insert(bucketEntries.end(), bucketLists[b].begin(), bucketLists[b].end());
    }

    // Compute section offsets (64-byte aligned).
    const std::uint32_t hdrBytes = sizeof(ShmArenaHeader);
    const std::uint32_t descOffset = hdrBytes;
    const std::uint32_t polyOffset = align_up(descOffset + sizeof(ShmVectorArenaDescriptor), 64U);
    const std::uint32_t polyBytes =
        static_cast<std::uint32_t>(records.size() * sizeof(ShmPolygonRecord));
    const std::uint32_t vertOffset = align_up(polyOffset + polyBytes, 64U);
    const std::uint32_t vertBytes =
        static_cast<std::uint32_t>(vertices.size() * sizeof(ShmVertex2i));
    const std::uint32_t bucketOffset = align_up(vertOffset + vertBytes, 64U);
    const std::uint32_t bucketBytes =
        static_cast<std::uint32_t>(buckets.size() * sizeof(ShmSpatialBucket));
    const std::uint32_t entryOffset = align_up(bucketOffset + bucketBytes, 64U);
    const std::uint32_t entryBytes =
        static_cast<std::uint32_t>(bucketEntries.size() * sizeof(std::uint32_t));
    const std::uint32_t totalBytes = align_up(entryOffset + entryBytes, 64U);

    FileMapping region;
    if (!map_file(shmFilePath, totalBytes, true, true, region, outError)) {
        return false;
    }

    auto* base = region.base;
    std::memset(base, 0, totalBytes);

    ShmArenaHeader hdr{};
    hdr.arenaKind = static_cast<std::uint16_t>(ShmArenaKind::VectorArena);
    hdr.writerServiceId = static_cast<std::uint16_t>(ServiceId::SGM);
    hdr.domainId = static_cast<std::uint16_t>(DomainId::Topo);
    hdr.payloadStride = sizeof(ShmPolygonRecord);
    hdr.capacity = std::max<std::uint32_t>(1U, static_cast<std::uint32_t>(records.size()));
    hdr.writeSeq = 1ULL; // odd while populating
    hdr.epoch = epoch;
    hdr.highWatermark = static_cast<std::uint32_t>(records.size());
    hdr.createdAtMs = nowMs;
    finalize_arena_header(hdr);
    std::memcpy(base, &hdr, sizeof(hdr));

    ShmVectorArenaDescriptor desc{};
    desc.worldWidthBlocks = widthBlocks;
    desc.worldHeightBlocks = heightBlocks;
    desc.topologyProfile = static_cast<std::uint8_t>(world.passport.topologyProfile);
    desc.bucketGridX = kGridX;
    desc.bucketGridZ = kGridZ;
    desc.polygonCount = static_cast<std::uint32_t>(records.size());
    desc.polygonTableOffset = polyOffset;
    desc.vertexCount = static_cast<std::uint32_t>(vertices.size());
    desc.vertexArrayOffset = vertOffset;
    desc.bucketCount = kBucketCount;
    desc.bucketTableOffset = bucketOffset;
    desc.bucketEntryCount = static_cast<std::uint32_t>(bucketEntries.size());
    desc.bucketEntriesOffset = entryOffset;
    desc.worldSeed = world.passport.worldSeed;
    std::memcpy(base + descOffset, &desc, sizeof(desc));

    if (!records.empty()) {
        std::memcpy(base + polyOffset, records.data(), polyBytes);
    }
    if (!vertices.empty()) {
        std::memcpy(base + vertOffset, vertices.data(), vertBytes);
    }
    if (!buckets.empty()) {
        std::memcpy(base + bucketOffset, buckets.data(), bucketBytes);
    }
    if (!bucketEntries.empty()) {
        std::memcpy(base + entryOffset, bucketEntries.data(), entryBytes);
    }

    // Complete SeqLock write & recompute headerChecksum cleanly.
    auto* liveHdr = reinterpret_cast<ShmArenaHeader*>(base);
    liveHdr->writeSeq = 2ULL;
    finalize_arena_header(*liveHdr);

    unmap_file(region, true);
    return true;
}

ShmVectorArenaReader::~ShmVectorArenaReader() {
    close();
}

bool ShmVectorArenaReader::open(const std::string& shmFilePath, std::string& outError) {
    close();
    FileMapping region;
    if (!map_file(shmFilePath, 0, false, false, region, outError)) {
        return false;
    }
#ifdef _WIN32
    fileHandle_ = region.file;
    mapHandle_ = region.mapping;
#else
    fd_ = region.fd;
#endif
    map_ = region.base;
    size_ = region.size;
    if (!is_valid()) {
        close();
        outError = "SHM arena header checksum or ABI version invalid";
        return false;
    }
    return true;
}

void ShmVectorArenaReader::close() noexcept {
    if (map_ != nullptr) {
        FileMapping region;
        region.base = const_cast<std::uint8_t*>(map_);
        region.size = size_;
#ifdef _WIN32
        region.file = static_cast<HANDLE>(fileHandle_);
        region.mapping = static_cast<HANDLE>(mapHandle_);
        fileHandle_ = nullptr;
        mapHandle_ = nullptr;
#else
        region.fd = fd_;
        fd_ = -1;
#endif
        unmap_file(region, false);
    }
    map_ = nullptr;
    size_ = 0;
}

const ShmArenaHeader* ShmVectorArenaReader::header() const noexcept {
    if (map_ == nullptr || size_ < sizeof(ShmArenaHeader)) {
        return nullptr;
    }
    return reinterpret_cast<const ShmArenaHeader*>(map_);
}

const ShmVectorArenaDescriptor* ShmVectorArenaReader::descriptor() const noexcept {
    if (map_ == nullptr || size_ < sizeof(ShmArenaHeader) + sizeof(ShmVectorArenaDescriptor)) {
        return nullptr;
    }
    return reinterpret_cast<const ShmVectorArenaDescriptor*>(map_ + sizeof(ShmArenaHeader));
}

bool ShmVectorArenaReader::is_valid() const noexcept {
    const auto* h = header();
    const auto* d = descriptor();
    if (h == nullptr || d == nullptr) {
        return false;
    }
    if (!validate_arena_header(*h)) {
        return false;
    }
    if (h->arenaKind != static_cast<std::uint16_t>(ShmArenaKind::VectorArena)) {
        return false;
    }
    if ((h->writeSeq & 1ULL) != 0ULL) {
        return false;
    }
    const std::uint64_t neededPoly =
        static_cast<std::uint64_t>(d->polygonTableOffset) +
        static_cast<std::uint64_t>(d->polygonCount) * sizeof(ShmPolygonRecord);
    const std::uint64_t neededVert =
        static_cast<std::uint64_t>(d->vertexArrayOffset) +
        static_cast<std::uint64_t>(d->vertexCount) * sizeof(ShmVertex2i);
    const std::uint64_t neededBucket =
        static_cast<std::uint64_t>(d->bucketTableOffset) +
        static_cast<std::uint64_t>(d->bucketCount) * sizeof(ShmSpatialBucket);
    const std::uint64_t neededEntries =
        static_cast<std::uint64_t>(d->bucketEntriesOffset) +
        static_cast<std::uint64_t>(d->bucketEntryCount) * sizeof(std::uint32_t);
    return neededPoly <= size_ && neededVert <= size_ && neededBucket <= size_ &&
           neededEntries <= size_;
}

std::vector<ShmVectorHit> ShmVectorArenaReader::query_point(std::int32_t x, std::int32_t y,
                                                            std::int32_t z) const {
    std::vector<ShmVectorHit> out;
    if (!is_valid()) {
        return out;
    }
    const auto* d = descriptor();
    const auto* polys = reinterpret_cast<const ShmPolygonRecord*>(map_ + d->polygonTableOffset);
    const auto* verts = reinterpret_cast<const ShmVertex2i*>(map_ + d->vertexArrayOffset);
    const auto* buckets = reinterpret_cast<const ShmSpatialBucket*>(map_ + d->bucketTableOffset);
    const auto* entries = reinterpret_cast<const std::uint32_t*>(map_ + d->bucketEntriesOffset);

    const bool cyclicX =
        (d->topologyProfile == static_cast<std::uint8_t>(WorldTopologyProfile::CylinderAntipodal1B) ||
         d->topologyProfile == static_cast<std::uint8_t>(WorldTopologyProfile::Torus));
    const std::int32_t w = static_cast<std::int32_t>(d->worldWidthBlocks);
    const std::int32_t halfH = static_cast<std::int32_t>(d->worldHeightBlocks / 2U);
    const std::int32_t fx = cyclicX ? fold_coord(x, w) : x;

    if (d->bucketGridX == 0 || d->bucketGridZ == 0 || d->bucketCount == 0) {
        return out;
    }

    const std::uint32_t bIdx =
        bucket_index_for(fx, z, d->worldWidthBlocks, halfH, d->bucketGridX, d->bucketGridZ);
    if (bIdx >= d->bucketCount) {
        return out;
    }
    const ShmSpatialBucket& b = buckets[bIdx];
    std::unordered_set<std::uint32_t> visited;

    for (std::uint32_t i = 0; i < b.entryCount; ++i) {
        const std::uint64_t ePos = static_cast<std::uint64_t>(b.firstEntry) + i;
        if (ePos >= d->bucketEntryCount) {
            break;
        }
        const std::uint32_t pIdx = entries[ePos];
        if (pIdx >= d->polygonCount || !visited.insert(pIdx).second) {
            continue;
        }
        const ShmPolygonRecord& poly = polys[pIdx];
        if (!poly.slot.matches(poly.ref)) {
            continue;
        }
        if (point_in_shm_polygon_3d(fx, y, z, poly, verts, d->vertexCount, w, cyclicX)) {
            out.push_back(ShmVectorHit{
                poly.ref,
                static_cast<PolygonKind>(poly.kind),
                static_cast<MediumType>(poly.medium),
                poly.priority,
                poly.yMin,
                poly.yMax,
            });
        }
    }

    std::sort(out.begin(), out.end(), [](const ShmVectorHit& a, const ShmVectorHit& b) {
        return a.priority > b.priority;
    });
    return out;
}

} // namespace riftfall::sgm
