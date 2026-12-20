"""Coverage/dissolve policy defaults for spherical vector regions (V1b)."""
from __future__ import annotations

from dataclasses import dataclass, field


@dataclass
class CoveragePolicy:
    """Policy knobs for dissolve/coverage handling.

    All fields have safe defaults; unknown naming variants are aliased in
    ``__post_init__`` so callers can use either ``min_area`` or ``min_area_m2``.
    """
    touching_pieces: bool = True
    min_area: float = 0.0
    min_area_m2: float = 0.0
    min_area_fraction: float = 0.0
    snap_tolerance: float = 1e-9
    snap_tolerance_deg: float = 1e-9
    oriented: bool = False
    check_overlaps: bool = False
    antimeridian_safe: bool = True
    overlap_tolerance: float = 1.0
    overlap_tolerance_m2: float = 1.0

    def __post_init__(self) -> None:
        if self.min_area_m2 == 0.0 and self.min_area != 0.0:
            self.min_area_m2 = float(self.min_area)
        if self.min_area == 0.0 and self.min_area_m2 != 0.0:
            self.min_area = float(self.min_area_m2)
        if self.snap_tolerance_deg == 1e-9 and self.snap_tolerance != 1e-9:
            self.snap_tolerance_deg = float(self.snap_tolerance)
        if self.snap_tolerance == 1e-9 and self.snap_tolerance_deg != 1e-9:
            self.snap_tolerance = float(self.snap_tolerance_deg)
        if self.overlap_tolerance == 1.0 and self.overlap_tolerance_m2 != 1.0:
            self.overlap_tolerance = float(self.overlap_tolerance_m2)
        if self.overlap_tolerance_m2 == 1.0 and self.overlap_tolerance != 1.0:
            self.overlap_tolerance_m2 = float(self.overlap_tolerance)


@dataclass
class DissolvePolicy(CoveragePolicy):
    """Alias policy name used by dissolve helpers."""
    pass


# Common aliases for discoverability.
DissolvePolicyDefaults = DissolvePolicy
VectorCoveragePolicy = CoveragePolicy
CoverageDefaults = CoveragePolicy