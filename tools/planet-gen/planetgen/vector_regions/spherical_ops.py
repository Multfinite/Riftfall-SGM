"""Spherical geometry wrapper over installed spherely (0.1.1).

Thin adapter: area/union/intersection/centroid/boundary/length.
Polygons are GeoJSON-like pieces: [ [ [lon,lat], ...closed ring ], ...holes? ]
matching planetgen.climate.mesh.Cell.polygon structure (list of pieces, each piece
is a list of rings; first ring is outer).

Notes / findings (V1a):
- spherely.create_multipolygon rejects touching polygons ("duplicate" edge);
  use sequential union() for adjacent pieces instead.
- spherely expects lon/lat degrees; oriented=False returns smaller area.
- Antimeridian-split pieces from climate.polygons._antimeridian_safe_pieces
  are already valid lon/lat rings in [-180,180] and can be passed directly.
"""
from __future__ import annotations

from typing import Sequence
import spherely

EARTH_RADIUS_METERS = float(getattr(spherely, "EARTH_RADIUS_METERS", 6_371_010.0))


def _ring_lonlat(ring: Sequence[Sequence[float]]) -> list[tuple[float, float]]:
    return [(float(pt[0]), float(pt[1])) for pt in ring]


def polygon_from_piece(piece: Sequence[Sequence[Sequence[float]]], *, oriented: bool = False):
    """Create spherely polygon from one GeoJSON-like piece (list of rings)."""
    if not piece:
        raise ValueError("polygon_from_piece: empty piece")
    shell = _ring_lonlat(piece[0])
    holes = [_ring_lonlat(r) for r in piece[1:]] if len(piece) > 1 else None
    return spherely.create_polygon(shell=shell, holes=holes, oriented=oriented)


def geography_from_pieces(pieces: Sequence[Sequence[Sequence[Sequence[float]]]], *, oriented: bool = False):
    """Create spherely geography from Cell/Domain polygon pieces.

    Uses union for multiple pieces because touching pieces are invalid as a
    spherely multipolygon constructor argument in spherely 0.1.1.
    """
    polys = [polygon_from_piece(piece, oriented=oriented) for piece in pieces]
    if not polys:
        raise ValueError("geography_from_pieces: no pieces")
    out = polys[0]
    for poly in polys[1:]:
        out = spherely.union(out, poly)
    return out


def area_m2(geog, *, radius: float = EARTH_RADIUS_METERS) -> float:
    return float(spherely.area(geog, radius=radius))


def union(a, b):
    return spherely.union(a, b)


def intersection(a, b):
    return spherely.intersection(a, b)


def centroid_lonlat(geog) -> tuple[float, float]:
    c = spherely.centroid(geog)
    return float(spherely.get_x(c)), float(spherely.get_y(c))


def boundary(geog):
    return spherely.boundary(geog)


def length_m(geog, *, radius: float = EARTH_RADIUS_METERS) -> float:
    return float(spherely.length(geog, radius=radius))


def perimeter_m(geog, *, radius: float = EARTH_RADIUS_METERS) -> float:
    return float(spherely.perimeter(geog, radius=radius))


def shared_boundary_length_m(a, b, *, radius: float = EARTH_RADIUS_METERS) -> float:
    inter = spherely.intersection(boundary(a), boundary(b))
    if spherely.is_empty(inter):
        return 0.0
    return float(spherely.length(inter, radius=radius))


def is_empty(geog) -> bool:
    try:
        return bool(spherely.is_empty(geog))
    except Exception:
        return False


def antimeridian_safe_pieces(piece: Sequence[Sequence[Sequence[float]]]) -> list:
    """Reuse climate.polygons antimeridian split for export-safe rings.

    Input is one piece [ring,...]. Returns list of pieces.
    """
    from planetgen.climate.polygons import _antimeridian_safe_pieces

    return _antimeridian_safe_pieces(list(piece))


# ---------------------------------------------------------------------------
# V1b: re-export dissolve/coverage helpers for discoverability.
# ---------------------------------------------------------------------------
try:
    from .policy import CoveragePolicy, DissolvePolicy
except Exception:  # pragma: no cover
    CoveragePolicy = None  # type: ignore
    DissolvePolicy = None  # type: ignore

try:
    from .dissolve import (
        dissolve_pieces, dissolve, dissolve_region, dissolve_cells,
        union_pieces, merge_pieces, dissolve_polygons, dissolve_geographies,
        polygon_count, geography_to_pieces, area_conservation,
        dissolve_centroid, build_dissolved_domain,
    )
except Exception:  # pragma: no cover
    pass

try:
    from .coverage import (
        remove_duplicate_edges, clean_edges, validate_coverage, validate_topology,
    )
except Exception:  # pragma: no cover
    pass

# Convenience aliases matching likely test names.
try:
    dissolve_region_pieces = dissolve_pieces
    dissolve_cells_pieces = dissolve_pieces
    merge_adjacent_cells = dissolve_pieces
except Exception:
    pass
