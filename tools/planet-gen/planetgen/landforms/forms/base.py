"""Base class/helpers for landforms."""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

import math

from ..schema import LandformManifest, default_manifest


def cell_value(ctx, j: int, i: int) -> float:
    """Safe field read (last value fallback for ragged row)."""
    row = ctx.field[j]
    return row[i] if i < len(row) else row[-1]


def lat_lon(ctx, j: int, i: int) -> tuple[float, float]:
    """Cell center in degrees (lat, lon) for the equirectangular grid."""
    lat = 90.0 - 180.0 * j / ctx.ny
    lon = 360.0 * i / ctx.nx - 180.0
    return lat, lon


def wrap_dlon(dlon: float) -> float:
    """Wrap longitude delta to [-180, 180]."""
    if dlon > 180.0:
        dlon -= 360.0
    if dlon < -180.0:
        dlon += 360.0
    return dlon


def local_xy_deg(lat_deg: float, lon_deg: float,
                 center_lat_deg: float, center_lon_deg: float) -> tuple[float, float]:
    """Local equirectangular (dlat, dlon) in degrees for a point vs center.

    dlon is wrapped to the shorter arc and scaled by cos(center_lat), matching
    the historical landform distance formula (LF-TD/C).
    """
    dlat = lat_deg - center_lat_deg
    dlon = abs(lon_deg - center_lon_deg)
    dlon = min(dlon, 360.0 - dlon) * math.cos(math.radians(center_lat_deg))
    return dlat, dlon


def great_circle_deg(lat_deg: float, lon_deg: float,
                     center_lat_deg: float, center_lon_deg: float) -> tuple[float, float]:
    """Return (distance_deg, azimuth_deg) in the historical landform convention.

    distance = hypot(dlat, dlon); azimuth = atan2(dlat, dlon) (or 0 at center).
    """
    dlat, dlon = local_xy_deg(lat_deg, lon_deg, center_lat_deg, center_lon_deg)
    distance = math.hypot(dlat, dlon)
    azimuth = math.atan2(dlat, dlon) if distance > 1e-9 else 0.0
    return distance, azimuth


def collapse_poles(ctx, reference_offsets: tuple[int, ...] = (2, 3, 4)) -> None:
    """Keep pole rows constant (pole is a point).

    Mean is taken from support rows away from the pole, not from the pole row
    itself, because the pole row may have been modified by a landform.
    Mirrors the reference-row approach of field._flatten_poles.
    """
    ny = ctx.ny
    for pole_row, step in ((0, 1), (ny, -1)):
        if pole_row < 0 or pole_row >= len(ctx.field):
            continue
        row = ctx.field[pole_row]
        if not row:
            continue
        refs = []
        for off in reference_offsets:
            jj = pole_row + step * off
            if 0 <= jj < len(ctx.field) and ctx.field[jj]:
                refs.append(ctx.field[jj])
        source_rows = refs or [row[:]]
        total = sum(sum(r) for r in source_rows)
        count = sum(len(r) for r in source_rows)
        pole_mean = (total / count) if count else 0.0
        for i in range(len(row)):
            row[i] = pole_mean


@dataclass
class BaseLandform:
    name: str
    parameters: dict[str, Any] = field(default_factory=dict)
    version: str = "1.0.0"
    source: str = ""

    def __post_init__(self) -> None:
        self.manifest: LandformManifest = default_manifest(self.name, self.parameters)
        self.manifest = LandformManifest(
            id=f"lithosphere.relief.{self.name}",
            name=self.name,
            version=self.version,
            parameters=dict(self.parameters),
        )
        self.id = self.manifest.id
        self.reads = self.manifest.reads
        self.writes = self.manifest.writes
        self.kind = "python"

    def activate(self, ctx) -> bool:  # pragma: no cover - default
        return True

    def apply(self, ctx) -> None:  # pragma: no cover - abstract
        raise NotImplementedError

    def provenance(self, *, status: str, detail: str | None = None) -> dict[str, Any]:
        rec: dict[str, Any] = {
            "id": self.id,
            "name": self.name,
            "kind": self.kind,
            "source": self.source,
            "status": status,
            "reads": list(self.reads),
            "writes": list(self.writes),
            "parameters": dict(self.parameters),
        }
        if detail:
            rec["detail"] = detail
        return rec

    def summary(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "kind": self.kind,
            "source": self.source,
            "parameters": dict(self.parameters),
            "reads": list(self.reads),
            "writes": list(self.writes),
        }
