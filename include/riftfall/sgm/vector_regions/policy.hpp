#pragma once

// vector_regions/policy.hpp
// PORT of planetgen/vector_regions/policy.py (CoveragePolicy / DissolvePolicy).
// Header-only, std-only.
//
// Python __post_init__ aliasing is reproduced by normalized(): callers may set
// either the short or the *_m2 / *_deg / *_m2 alias and get the same value on
// both fields. dissolve/coverage helpers always work on a normalized copy.

namespace riftfall::sgm::vector_regions {

struct CoveragePolicy {
    double min_area = 0.0;
    double min_area_m2 = 0.0;
    double snap_tolerance = 1e-9;
    double snap_tolerance_deg = 1e-9;
    bool oriented = false;
    bool check_overlaps = false;
    bool antimeridian_safe = true;
    double overlap_tolerance = 1.0;
    double overlap_tolerance_m2 = 1.0;

    // Mirrors CoveragePolicy.__post_init__ alias resolution (policy.py:24-36).
    CoveragePolicy normalized() const {
        CoveragePolicy p = *this;
        if (p.min_area_m2 == 0.0 && p.min_area != 0.0) p.min_area_m2 = p.min_area;
        if (p.min_area == 0.0 && p.min_area_m2 != 0.0) p.min_area = p.min_area_m2;
        if (p.snap_tolerance_deg == 1e-9 && p.snap_tolerance != 1e-9)
            p.snap_tolerance_deg = p.snap_tolerance;
        if (p.snap_tolerance == 1e-9 && p.snap_tolerance_deg != 1e-9)
            p.snap_tolerance = p.snap_tolerance_deg;
        if (p.overlap_tolerance == 1.0 && p.overlap_tolerance_m2 != 1.0)
            p.overlap_tolerance = p.overlap_tolerance_m2;
        if (p.overlap_tolerance_m2 == 1.0 && p.overlap_tolerance != 1.0)
            p.overlap_tolerance_m2 = p.overlap_tolerance;
        return p;
    }
};

// Python: class DissolvePolicy(CoveragePolicy): pass
struct DissolvePolicy : CoveragePolicy {};

// Common aliases for discoverability (policy.py:46-48).
using DissolvePolicyDefaults = DissolvePolicy;
using VectorCoveragePolicy = CoveragePolicy;
using CoverageDefaults = CoveragePolicy;

} // namespace riftfall::sgm::vector_regions
