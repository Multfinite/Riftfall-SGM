"""Abyssal hills landform: small ocean-floor roughness.

Geometric height modifier only. Applies only on deep ocean cells.
"""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon

NAME = "abyssal_hills"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 40,
    "amplitude_m": 180.0,
    "radius_deg": 1.2,
    "max_depth_m": -2500.0,
    "min_depth_m": -6500.0,
    "irregularity": 0.35,
}


def _candidates(ctx):
    min_d = float(ctx.params.get("min_depth_m", -6500.0))
    max_d = float(ctx.params.get("max_depth_m", -2500.0))
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    pts = []
    for j in range(rows):
        for i in range(cols):
            v = cell_value(ctx, j, i)
            if min_d <= v <= max_d:
                pts.append((j, i))
    return pts


def activate(ctx):
    return (
        int(ctx.params.get("count", 40)) > 0
        and float(ctx.params.get("amplitude_m", 180.0)) > 0.0
        and bool(_candidates(ctx))
    )


def apply(ctx):
    pts = _candidates(ctx)
    if not pts:
        collapse_poles(ctx)
        return
    count = max(0, int(ctx.params.get("count", 40)))
    amp = float(ctx.params.get("amplitude_m", 180.0))
    radius = max(0.1, float(ctx.params.get("radius_deg", 1.2)))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("irregularity", 0.35))))
    rng = random.Random(5519)
    rows = ctx.ny + 1
    cols = ctx.nx + 1

    for _ in range(count):
        j0, i0 = pts[rng.randrange(len(pts))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        local_amp = amp * rng.uniform(-1.0, 1.0)  # up or down
        harmonics = [(k, irregularity * 0.5 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (2, 3)]
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat0))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat0
                dlon = abs(row_lon - lon0)
                dlon = min(dlon, 360.0 - dlon) * cos_lat
                dist = math.hypot(dlat, dlon)
                if dist > radius * 1.4:
                    continue
                factor = 1.0
                if dist > 1e-9:
                    az = math.atan2(dlat, dlon)
                    for k, a, ph in harmonics:
                        factor += a * math.sin(k * az + ph)
                r = radius * max(0.35, factor)
                t = dist / r
                if t < 1.0:
                    ctx.field[jj][ii] += local_amp * (1.0 - t * t)
    collapse_poles(ctx)
