#pragma once

// Plate tectonics data types for Stage 0 (spec v2.0 4.3 / 5 "Стадия 0",
// Appendix B4/B5/B6). std-only, header-only, no flecs / yaml / SHM.
//
// Namespace: riftfall::sgm::plate.
//
// Layout mirrors the SHM PLATE / PLATE_BOUNDARY schema (spec 4.3):
//   PLATE          { uint32 id; double seedLon, seedLat;
//                    float motionX, motionY, baseElev }
//   PLATE_BOUNDARY { uint32 plateA, plateB; ...; uint8 convergence }
// SHM packing (offset+len polyline, SoA) is a later stage (W11) and is NOT
// done here: PlateBoundary stores the polyline as std::vector<core::CylCoord>.
//
// Decisions [G] (documented, not spec verbatim):
// - Convergence numeric codes are fixed at 0/1/2 because SHM stores them as
//   uint8. Physical sign convention (spec 5, line 247: "Конвергенция/
//   дивергенция - знак проекции dm на нормаль границы"):
//     normal n points from plateA to plateB (unit vector on the universal
//     cover, evaluated at the boundary polyline midpoint);
//     dm = motion_A - motion_B;
//     proj = dot(dm, n).
//   proj > +eps  => plates approach  => Convergence::Convergent (1)
//   proj < -eps  => plates separate => Convergence::Divergent  (0)
//   |proj| <= eps => relative motion is tangential => Convergence::Transform (2)
//   Synthetic check: A=(+1,0), B=(-1,0), n=(+1,0) => dm=(2,0), proj=+2>0
//   => Convergent (plates move toward each other).
// - Polyline continuity (B6 / spec 5 "Шов"): consecutive points satisfy
//   |lon[k+1] - lon[k]| < pi. Point 0 is canonical (lon in [0, 2*pi)), later
//   points may lie slightly outside [0, 2*pi) so that a boundary crossing the
//   seam stays continuous; renderers apply core::wrapLon() at display time.
// - Boundary polyline coordinates live on the universal cover: lon is the
//   unwrapped continuous value; lat lies in [-pi/2, pi/2] because bisector
//   segments are clipped to the physical cylinder strip at the poles
//   (cylinder_voronoi.hpp). Queries wrap lon modulo 2*pi.
// - Boundary records are PER COMPONENT [G]: one PlateBoundaryGeometry /
//   PlateBoundary per Voronoi edge arc. A pair of plates near antipodal
//   longitudes can own two arcs (one per relative lift); both are emitted
//   with plateA < plateB and their own polyline, so boundaries().size() may
//   exceed the number of unique Delaunay pairs in edges(). Each component is
//   classified independently (its own midpoint normal and convergence), and
//   h_tect takes the MAX over all incident CONVERGENT components [G].
// - h_tect amplitude [G]: |motion| lies in [0.5, 1] * motionScale, so
//   |dm| = |motionA - motionB| <= 2 * motionScale (<= 2 for the default
//   motionScale = 1). With the default baseElev range [-0.5, 0.5] a ridge
//   peak adds up to 2 * kTect, so elevation can reach 0.5 + 2*kTect; this
//   balance is accepted for W10 and must be revisited before h1_bake.
// - Spec line 248 names dist_to_convergent_boundary (singular); this
//   implementation generalizes to the minimum distance over all CONVERGENT
//   boundary components incident to the plate and takes the tallest ridge
//   (MAX, not sum) [G].
// - Warp and boundary geometry [G] (W23, errata #8 CLOSED): the query
//   model is plateAt(p) = Voronoi(warp(p)). Therefore the REAL boundary
//   between plates A and B in p-space is the preimage
//   warp^{-1}(VoronoiEdge_AB), not warp(VoronoiEdge). PlateBoundary.polyline
//   stored in PlateMap is this PREIMAGE in p-space whenever a warp is active
//   (warp hook non-empty): every Voronoi edge sample q is mapped back with a
//   deterministic fixed-point inverse warp p_{k+1} = wrap(p_k + (q - warp(p_k)))
//   (wrap-aware lon, lat clamp, up to 64 iterations, |residual| <= 1e-11;
//   fallback = best iterate if a pathological warp does not contract); a
//   warped boundary is resampled to max(boundarySamples, 17) samples [G] for
//   curve accuracy. Point 0 is canonical [0, 2*pi); following points are
//   lifted continuously to the nearest periodic image (|dlon| < pi, B6);
//   lat stays in [-pi/2, pi/2]. With NO warp (empty hook, identity) the
//   stored polylines are the unwarped Voronoi edges and all behaviour is
//   bit-identical to W10/W22. Warp can be supplied explicitly through
//   PlateTectonicsConfig::warp (build-time) or via setWarp()/clearWarp()
//   (post-build recompute).
// - Convergence normal [G] W23: with a warp active the A->B normal used for
//   convergence is the geometric normal of the WARPED boundary at its
//   midpoint (perpendicular to the local tangent of the warped polyline),
//   oriented deterministically so that an offset toward B makes siteB closer
//   (plateAt == B); without a warp it remains the lifted site-vector
//   (B - A) normal documented below.
// - distance/h_tect/PlateNoiseContext [G] W23: distanceToBoundary(p, b)
//   measures from canonical p to the stored polyline (no warpPoint(p)); hTect
//   uses plateAt(p) (query warp) and p-space distance to incident CONVERGENT
//   warped components; PlateNoiseContext::distanceToBoundary and orientation
//   "boundary" use the same p-space distances. With identity/no warp this is
//   identical to the previous behaviour. hTect(p) is therefore NOT
//   base.hTect(warp(p)) for a non-trivial warp: the ridge is evaluated in
//   p-space against the warped contours, consistent with plateAt.
// - Configuration defaults [G]:
//     plateCount          = 12   (valid 3..24)
//     structureSeed       = 0    (any uint64; explicit plate-structure seed)
//     dMax                = 0.5  rad (cylindrical distance, ridge half-width)
//     kTect               = 1.0
//     baseElevMin/Max     = -0.5f / 0.5f
//     motionScale         = 1.0f
//     convergenceEps      = 1e-3
//     boundarySamples     = 9    (valid 5..129)
//     minSeparationFactor = 0.25 (fraction of mean site spacing)
//     warp                = {}   (empty => identity; explicit W23 hook)
//   The warp callback is explicit in PlateTectonicsConfig::warp [G] W23;
//   PlateTectonics::setWarp()/clearWarp() remain as post-build mutators and
//   recompute the warped boundaries/convergence.
// - Plate site distribution [G] (W25, closes aud-dept-full F7, spec Stage 0
//   line 244 "распределение с кластеризацией (крупные континентальные +
//   мелкие)"): PlateTectonicsConfig::distribution defaults to the legacy
//   Uniform layout (jitterStrength 0.35, distributionSalt 0), which stays
//   BIT-IDENTICAL to W10/W22/W23. Mode::Hierarchical splits the N sites into
//   majorCount = clamp(round(N * majorFraction), 1, N) globally sparse major
//   sites (stratified coarse lattice + minSep = majorMinSeparationFactor *
//   sqrt(band_area / majorCount), rejection from SplitMix64 streams keyed by
//   (structureSeed + distributionSalt * golden, major tier)) and minorCount =
//   N - majorCount sites clustered in seeded microplate regions (microRegions
//   hash-placed centers, radius microRegionRadius; wrap-aware rejection with
//   minorSep = minorSeparationFactor * sqrt(band_area / N)); sites are ordered
//   [majors..., minors...]. If a tier exhausts kMaxSiteAttempts the best
//   candidate of its deterministic attempt stream is used (fallback [G]).
//   Presets: PlateDistribution::uniformLegacy() and ::realistic();
//   PlateTectonicsConfig::uniform(seed, count) / ::realistic(seed, count).
// - Seeding [G] (W22, explicit structure seed; spec §8 / §9.2):
//   `structureSeed` is the ONLY seed for the plate structure: it drives the
//   Voronoi site layout (CylinderVoronoi::generateSites), plate motions,
//   baseElev, boundary geometry and boundary convergence classes, hence the
//   derived plate masks (plate_id / plate_type / boundary distances) too.
//   It is NOT related to the noise stack's `generator_seed` (CompiledPlan /
//   NOISE_STACK_HASH): changing generator_seed changes h1 but leaves the
//   plate structure (plates, boundaries, masks) intact (spec §9.2), while
//   changing structureSeed changes the plate geometry.
//   All inputs are explicit (no global state / random / time / pointers used
//   as entropy): same explicit PlateTectonicsConfig => bitwise identical
//   PlateMap (sites, boundaries, motions, baseElev, convergence).

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <optional>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"

namespace riftfall::sgm::plate {

// ---------------------------------------------------------------------------
// Limits and defaults [G]
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kMinPlateCount = 3;
inline constexpr std::uint32_t kMaxPlateCount = 24;
inline constexpr std::uint32_t kDefaultPlateCount = 12;

// Sites are kept inside +/- kSiteLatBand (0.4*pi = 72 deg) so that no site
// sits on a pole and cells stay non-degenerate [G].
inline constexpr double kSiteLatBand = 0.4 * core::kPi;

inline constexpr std::uint32_t kMinBoundarySamples = 5;
inline constexpr std::uint32_t kMaxBoundarySamples = 129;
inline constexpr std::uint32_t kDefaultBoundarySamples = 9;

// Minimum sample count of a WARPED boundary polyline [G] W23: the inverse
// image of a straight Voronoi edge is curved, so a warped map resamples each
// component to max(boundarySamples, kMinWarpedBoundarySamples) points.
inline constexpr std::uint32_t kMinWarpedBoundarySamples = 17;

// Explicit warp hook type [G] W23: empty function => identity.
using PlateWarpFn = std::function<core::CylCoord(const core::CylCoord&)>;

// Minimum clipped bisector length (in rad) for an edge to count as a Delaunay
// edge / Voronoi boundary. Shorter (degenerate, e.g. cocircular diagonal)
// intervals are deterministically dropped [G].
inline constexpr double kMinBoundaryLength = 1e-9;

// Rejection attempts per site before site generation fails with Result [G].
inline constexpr std::uint32_t kMaxSiteAttempts = 1024;

// F7 [G] W25: microplate region count bounds and the legacy uniform minimum
// separation factor (used by the 3-argument generateSites overload).
inline constexpr std::uint32_t kMinMicroRegions = 1;
inline constexpr std::uint32_t kMaxMicroRegions = 64;
inline constexpr double kLegacyUniformMinSeparationFactor = 0.25;

// ---------------------------------------------------------------------------
// Hash helpers (local, std-only; does NOT include noise/**) [G]
// ---------------------------------------------------------------------------

namespace detail {

inline constexpr std::uint64_t kGolden64 = 0x9E3779B97F4A7C15ULL;

// SplitMix64 finalizer: deterministic, platform-stable 64-bit mixing.
inline constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

// Mix seed with three independent stream coordinates.
inline constexpr std::uint64_t hashMix(std::uint64_t seed, std::uint64_t a,
                                       std::uint64_t b,
                                       std::uint64_t c) noexcept {
    std::uint64_t h = splitmix64(seed + kGolden64);
    h = splitmix64(h ^ (a * 0xBF58476D1CE4E5B9ULL));
    h = splitmix64(h ^ (b * 0x94D049BB133111EBULL));
    h = splitmix64(h ^ (c * 0xD6E8FEB86659FD93ULL));
    return h;
}

// Uniform double in [0, 1) from the top 53 bits.
inline constexpr double unitDouble(std::uint64_t h) noexcept {
    return static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
}

} // namespace detail

// ---------------------------------------------------------------------------
// Convergence
// ---------------------------------------------------------------------------

// Numeric values fixed explicitly: SHM PLATE_BOUNDARY.convergence is uint8.
enum class Convergence : std::uint8_t {
    Divergent = 0,   // dot(motion_A - motion_B, normal A->B) < -eps
    Convergent = 1,  // dot(motion_A - motion_B, normal A->B) > +eps
    Transform = 2    // |dot| <= eps (sliding along the boundary)
};

constexpr std::string_view to_string(Convergence c) noexcept {
    switch (c) {
        case Convergence::Divergent:
            return "Divergent";
        case Convergence::Convergent:
            return "Convergent";
        case Convergence::Transform:
            return "Transform";
    }
    return "Unknown";
}

constexpr std::optional<Convergence> parse_convergence(std::string_view name) noexcept {
    if (name == "Divergent") return Convergence::Divergent;
    if (name == "Convergent") return Convergence::Convergent;
    if (name == "Transform") return Convergence::Transform;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Plate / site / boundary
// ---------------------------------------------------------------------------

struct PlateSite {
    std::uint32_t id = 0;
    double lon = 0.0;  // canonical [0, 2*pi)
    double lat = 0.0;  // within [-kSiteLatBand, +kSiteLatBand]

    core::CylCoord coord() const noexcept { return core::CylCoord{lon, lat, 0.0}; }
};

// Matches SHM PLATE (spec 4.3): motionX/motionY/baseElev are float.
struct Plate {
    std::uint32_t id = 0;
    double seedLon = 0.0;   // canonical [0, 2*pi)
    double seedLat = 0.0;
    float motionX = 0.0f;   // tangential motion on the cylinder (rad/unit time)
    float motionY = 0.0f;
    float baseElev = 0.0f;  // base elevation h0 of the plate
};

// Geometry of one Voronoi edge component between two Delaunay-adjacent
// plates, before tectonics classifies convergence (cylinder_voronoi.hpp).
// plateA < plateB. A near-antipodal pair emits two records (one per arc);
// each has its own polyline.
struct PlateBoundaryGeometry {
    std::uint32_t plateA = 0;
    std::uint32_t plateB = 0;
    std::vector<core::CylCoord> polyline;  // continuous through the seam
};

// Matches SHM PLATE_BOUNDARY (spec 4.3) with the polyline materialized; one
// record per boundary component (a pair may have two, both plateA < plateB).
// Invariants: plateA < plateB; polyline.size() >= 2; consecutive
// |dlon| < pi; point 0 lon in [0, 2*pi).
struct PlateBoundary {
    std::uint32_t plateA = 0;
    std::uint32_t plateB = 0;
    std::vector<core::CylCoord> polyline;
    Convergence convergence = Convergence::Transform;
};

// Stage 0 output container (spec 5 "Стадия 0": plates[], boundaries[]).
struct PlateMap {
    std::vector<Plate> plates;
    std::vector<PlateBoundary> boundaries;
};

// ---------------------------------------------------------------------------
// Plate site distribution [G] W25 (F7)
// ---------------------------------------------------------------------------

enum class PlateDistributionMode : std::uint8_t {
    Uniform = 0,       // legacy stratified layout (bit-identical when salt=0,
                       // jitterStrength=0.35, minSeparationFactor=0.25)
    Hierarchical = 1   // sparse major plates + clustered minor microplates
};

struct PlateDistribution {
    PlateDistributionMode mode = PlateDistributionMode::Uniform;
    double jitterStrength = 0.35;          // fraction of a lattice cell, [0, 1]
    double majorFraction = 0.35;           // majorCount = clamp(round(N*f),1,N)
    double majorMinSeparationFactor = 0.45;  // * major mean spacing, (0, 0.9]
    double minorSeparationFactor = 0.10;   // * global mean spacing, (0, 0.9]
    std::uint32_t microRegions = 6;        // [1, 64]
    double microRegionRadius = 0.35;       // rad, (0, pi]
    double majorAreaWeight = 0.7;          // [0, 1] (reserved realism weight [G])
    std::uint64_t distributionSalt = 0;    // mixed into structureSeed; 0 = legacy

    // Legacy uniform preset: defaults above; bit-compatible with W10/W22/W23.
    static PlateDistribution uniformLegacy() noexcept { return PlateDistribution{}; }

    // Realism preset [G]: hierarchical majors + microplates; microRegions =
    // max(3, round(plateCount * 0.5)) (clamped to kMaxMicroRegions).
    static PlateDistribution realistic(std::uint32_t plateCount) noexcept {
        PlateDistribution d;
        d.mode = PlateDistributionMode::Hierarchical;
        d.jitterStrength = 0.5;
        d.majorFraction = 0.35;
        d.majorMinSeparationFactor = 0.5;
        d.minorSeparationFactor = 0.08;
        long long regions =
            static_cast<long long>(std::lround(static_cast<double>(plateCount) * 0.5));
        if (regions < 3) regions = 3;
        if (regions > static_cast<long long>(kMaxMicroRegions)) {
            regions = static_cast<long long>(kMaxMicroRegions);
        }
        d.microRegions = static_cast<std::uint32_t>(regions);
        d.microRegionRadius = 0.35;
        d.majorAreaWeight = 0.7;
        d.distributionSalt = 0;
        return d;
    }
};

inline std::uint32_t majorCountFor(std::uint32_t plateCount,
                                   const PlateDistribution& dist) noexcept {
    long long m =
        static_cast<long long>(std::lround(static_cast<double>(plateCount) *
                                           dist.majorFraction));
    if (m < 1) m = 1;
    if (m > static_cast<long long>(plateCount)) m = static_cast<long long>(plateCount);
    return static_cast<std::uint32_t>(m);
}

inline core::Result<void> validatePlateDistribution(const PlateDistribution& d) {
    if (d.mode != PlateDistributionMode::Uniform &&
        d.mode != PlateDistributionMode::Hierarchical) {
        return core::Result<void>::failure("distribution.mode is invalid");
    }
    if (!std::isfinite(d.jitterStrength) || d.jitterStrength < 0.0 ||
        d.jitterStrength > 1.0) {
        return core::Result<void>::failure(
            "distribution.jitterStrength must be finite and in [0, 1]");
    }
    if (!std::isfinite(d.majorFraction) || !(d.majorFraction > 0.0) ||
        d.majorFraction > 1.0) {
        return core::Result<void>::failure(
            "distribution.majorFraction must be finite and in (0, 1]");
    }
    if (!std::isfinite(d.majorMinSeparationFactor) ||
        !(d.majorMinSeparationFactor > 0.0) || d.majorMinSeparationFactor > 0.9) {
        return core::Result<void>::failure(
            "distribution.majorMinSeparationFactor must be finite and in (0, 0.9]");
    }
    if (!std::isfinite(d.minorSeparationFactor) ||
        !(d.minorSeparationFactor > 0.0) || d.minorSeparationFactor > 0.9) {
        return core::Result<void>::failure(
            "distribution.minorSeparationFactor must be finite and in (0, 0.9]");
    }
    if (d.microRegions < kMinMicroRegions || d.microRegions > kMaxMicroRegions) {
        return core::Result<void>::failure(
            "distribution.microRegions out of range: expected 1..64, got " +
            std::to_string(d.microRegions));
    }
    if (!std::isfinite(d.microRegionRadius) || !(d.microRegionRadius > 0.0) ||
        d.microRegionRadius > core::kPi) {
        return core::Result<void>::failure(
            "distribution.microRegionRadius must be finite and in (0, pi]");
    }
    if (!std::isfinite(d.majorAreaWeight) || d.majorAreaWeight < 0.0 ||
        d.majorAreaWeight > 1.0) {
        return core::Result<void>::failure(
            "distribution.majorAreaWeight must be finite and in [0, 1]");
    }
    return core::Result<void>::success();
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

struct PlateTectonicsConfig {
    std::uint32_t plateCount = kDefaultPlateCount;
    // Explicit plate-structure seed (independent from the noise stack's
    // generator_seed; spec §8/§9.2). Any uint64 is valid. Seeding the same
    // explicit config twice gives a bitwise identical PlateMap.
    std::uint64_t structureSeed = 0;

    double dMax = 0.5;    // h_tect ridge half-width, cylindrical distance (rad)
    double kTect = 1.0;   // ridge amplitude coefficient

    float baseElevMin = -0.5f;
    float baseElevMax = 0.5f;
    float motionScale = 1.0f;

    double convergenceEps = 1e-3;

    std::uint32_t boundarySamples = kDefaultBoundarySamples;
    double minSeparationFactor = 0.25;

    // Explicit boundary warp hook [G] W23 (empty => identity, unwarped map).
    // When set, build() stores boundary polylines in p-space as the inverse
    // warp of the Voronoi edges (see the header comment).
    PlateWarpFn warp = {};

    // Site distribution [G] W25 (F7). Default = legacy uniform preset.
    PlateDistribution distribution = {};

    // F7 presets [G]: uniform (legacy bit-compatible) and realistic
    // (hierarchical). Argument order: (structureSeed, plateCount).
    static PlateTectonicsConfig uniform(std::uint64_t seed = 0,
                                        std::uint32_t count = kDefaultPlateCount) {
        PlateTectonicsConfig c;
        c.structureSeed = seed;
        c.plateCount = count;
        c.distribution = PlateDistribution::uniformLegacy();
        return c;
    }
    static PlateTectonicsConfig realistic(std::uint64_t seed = 0,
                                          std::uint32_t count = kDefaultPlateCount) {
        PlateTectonicsConfig c;
        c.structureSeed = seed;
        c.plateCount = count;
        c.distribution = PlateDistribution::realistic(count);
        return c;
    }
};

// Validate a PlateTectonicsConfig. Returns Result<void>::failure with a
// non-empty message on the first violated constraint.
inline core::Result<void> validatePlateTectonicsConfig(const PlateTectonicsConfig& cfg) {
    if (cfg.plateCount < kMinPlateCount || cfg.plateCount > kMaxPlateCount) {
        return core::Result<void>::failure(
            "plateCount out of range: expected 3..24, got " +
            std::to_string(cfg.plateCount));
    }
    if (!std::isfinite(cfg.dMax) || !(cfg.dMax > 0.0)) {
        return core::Result<void>::failure("dMax must be finite and > 0");
    }
    if (!std::isfinite(cfg.kTect)) {
        return core::Result<void>::failure("kTect must be finite");
    }
    if (!std::isfinite(cfg.baseElevMin) || !std::isfinite(cfg.baseElevMax)) {
        return core::Result<void>::failure("baseElev range must be finite");
    }
    if (cfg.baseElevMin > cfg.baseElevMax) {
        return core::Result<void>::failure("baseElevMin must be <= baseElevMax");
    }
    if (!std::isfinite(cfg.motionScale) || !(cfg.motionScale > 0.0f)) {
        return core::Result<void>::failure("motionScale must be finite and > 0");
    }
    if (!std::isfinite(cfg.convergenceEps) || cfg.convergenceEps < 0.0) {
        return core::Result<void>::failure("convergenceEps must be finite and >= 0");
    }
    if (cfg.boundarySamples < kMinBoundarySamples ||
        cfg.boundarySamples > kMaxBoundarySamples) {
        return core::Result<void>::failure(
            "boundarySamples out of range: expected 5..129, got " +
            std::to_string(cfg.boundarySamples));
    }
    if (!std::isfinite(cfg.minSeparationFactor) || !(cfg.minSeparationFactor > 0.0) ||
        cfg.minSeparationFactor > 0.9) {
        return core::Result<void>::failure(
            "minSeparationFactor must be finite and in (0, 0.9]");
    }
    {
        auto dr = validatePlateDistribution(cfg.distribution);
        if (!dr.ok()) return dr;
    }
    return core::Result<void>::success();
}

} // namespace riftfall::sgm::plate
