"""Mountain range landform: elongated ridge-like height amplification.

This is a geometric height modifier/classifier mask, not a tectonic engine.
It places noisy ridgelines and applies a Gaussian cross-section.

Land-only rule (LF-TD/D): candidates are cells with height > 0 (land). On an
all-ocean field there are no candidates, so activate() returns False and apply()
does nothing (no fallback to ocean cells).
"""
from __future__ import annotations

import math
import random

from .base import collapse_poles, lat_lon, wrap_dlon

NAME = "mountain_range"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 3,
    "height_m": 1800.0,
    "length_deg": 28.0,
    "width_deg": 4.0,
    "min_lat": -65.0,
    "max_lat": 65.0,
    "edge_irregularity": 0.3,
}


def _land_candidates(ctx):
    min_lat = float(ctx.params.get("min_lat", -65.0))
    max_lat = float(ctx.params.get("max_lat", 65.0))
    pts = []
    for j, row in enumerate(ctx.field):
        lat = 90.0 - 180.0 * j / ctx.ny
        if not (min_lat <= lat <= max_lat):
            continue
        for i, value in enumerate(row):
            if value > 0.0:
                pts.append((j, i))
    return pts


def activate(ctx):
    return (
        int(ctx.params.get("count", 3)) > 0
        and float(ctx.params.get("height_m", 1800.0)) != 0.0
        and bool(_land_candidates(ctx))
    )


def apply(ctx):
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    count = max(0, int(ctx.params.get("count", 3)))
    amp = float(ctx.params.get("height_m", 1800.0))
    length = max(1.0, float(ctx.params.get("length_deg", 28.0)))
    width = max(0.2, float(ctx.params.get("width_deg", 4.0)))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("edge_irregularity", 0.3))))
    rng = random.Random(3301)

    candidates = _land_candidates(ctx)
    if not candidates:
        collapse_poles(ctx)
        return

    for _ in range(count):
        j0, i0 = candidates[rng.randrange(len(candidates))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        az = rng.uniform(0.0, math.pi)  # ridge direction
        dir_lat = math.sin(az)
        dir_lon = math.cos(az)
        # perpendicular
        n_lat = -dir_lon
        n_lon = dir_lat
        harmonics = [(k, irregularity * 0.6 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (1, 2, 3)]
        local_amp = amp * rng.uniform(0.7, 1.2)
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat0))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat0
                dlon = wrap_dlon(row_lon - lon0) * cos_lat
                along = dlat * dir_lat + dlon * dir_lon
                across = dlat * n_lat + dlon * n_lon
                if abs(along) > length * 0.6:
                    continue
                t_along = along / max(length * 0.5, 1e-9)
                envelope = max(0.0, 1.0 - t_along * t_along)
                if envelope <= 0.0:
                    continue
                wiggle = 0.0
                for k, a, ph in harmonics:
                    wiggle += a * width * math.sin(k * math.pi * (along / max(length * 0.5, 1e-9)) + ph)
                dist = abs(across - wiggle)
                local_w = width * (0.7 + 0.3 * envelope)
                if dist > local_w * 2.5:
                    continue
                g = math.exp(-(dist * dist) / (2.0 * local_w * local_w))
                ctx.field[jj][ii] += local_amp * envelope * g
    collapse_poles(ctx)
