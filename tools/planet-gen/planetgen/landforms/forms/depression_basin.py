"""Depression/basin landform: broad local lowering with gentle rim.

Geometric height modifier only (no tectonic engine).
"""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon

NAME = "depression_basin"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 3,
    "depth_m": 900.0,
    "radius_deg": 6.0,
    "min_height_m": -200.0,
    "max_height_m": 2500.0,
    "rim_uplift_m": 120.0,
    "irregularity": 0.25,
}


def _candidates(ctx):
    lo = float(ctx.params.get("min_height_m", -200.0))
    hi = float(ctx.params.get("max_height_m", 2500.0))
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    pts = []
    for j in range(rows):
        for i in range(cols):
            v = cell_value(ctx, j, i)
            if lo <= v <= hi:
                pts.append((j, i))
    return pts


def activate(ctx):
    return (
        int(ctx.params.get("count", 3)) > 0
        and float(ctx.params.get("depth_m", 900.0)) > 0.0
        and bool(_candidates(ctx))
    )


def apply(ctx):
    pts = _candidates(ctx)
    if not pts:
        collapse_poles(ctx)
        return
    count = max(0, int(ctx.params.get("count", 3)))
    depth = float(ctx.params.get("depth_m", 900.0))
    radius = max(0.2, float(ctx.params.get("radius_deg", 6.0)))
    rim = float(ctx.params.get("rim_uplift_m", 120.0))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("irregularity", 0.25))))
    rng = random.Random(4407)
    rows = ctx.ny + 1
    cols = ctx.nx + 1

    for _ in range(count):
        j0, i0 = pts[rng.randrange(len(pts))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        harmonics = [(k, irregularity * 0.5 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (2, 3, 5)]
        local_depth = depth * rng.uniform(0.7, 1.2)
        local_r = radius * rng.uniform(0.75, 1.25)
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat0))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat0
                dlon = abs(row_lon - lon0)
                dlon = min(dlon, 360.0 - dlon) * cos_lat
                dist = math.hypot(dlat, dlon)
                if dist > local_r * 1.4:
                    continue
                factor = 1.0
                if dist > 1e-9:
                    az = math.atan2(dlat, dlon)
                    for k, a, ph in harmonics:
                        factor += a * math.sin(k * az + ph)
                r = local_r * max(0.35, factor)
                t = dist / r
                if t >= 1.2:
                    continue
                # bowl: deepest at center, slight rim near edge
                bowl = -(1.0 - min(1.0, t) ** 2) ** 2
                rim_term = 0.0
                if 0.75 <= t <= 1.2:
                    # smooth rim bump
                    x = (t - 0.75) / 0.45
                    rim_term = math.sin(math.pi * min(1.0, max(0.0, x))) ** 2
                ctx.field[jj][ii] += local_depth * bowl + rim * rim_term
    collapse_poles(ctx)
