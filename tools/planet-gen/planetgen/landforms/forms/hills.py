"""Hills landform: small rounded local elevations."""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon

NAME = "hills"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 18,
    "height_m": 260.0,
    "radius_deg": 1.8,
    "min_height_m": 0.0,
    "max_height_m": 1500.0,
    "irregularity": 0.25,
}


def _candidates(ctx):
    lo = float(ctx.params.get("min_height_m", 0.0))
    hi = float(ctx.params.get("max_height_m", 1500.0))
    pts = []
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    for j in range(rows):
        for i in range(cols):
            v = cell_value(ctx, j, i)
            if lo <= v <= hi:
                pts.append((j, i))
    return pts


def activate(ctx):
    return int(ctx.params.get("count", 18)) > 0 and float(ctx.params.get("height_m", 260.0)) != 0.0 and bool(_candidates(ctx))


def apply(ctx):
    pts = _candidates(ctx)
    if not pts:
        collapse_poles(ctx)
        return
    count = max(0, int(ctx.params.get("count", 18)))
    amp = float(ctx.params.get("height_m", 260.0))
    radius = max(0.1, float(ctx.params.get("radius_deg", 1.8)))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("irregularity", 0.25))))
    rng = random.Random(2203)
    rows = ctx.ny + 1
    cols = ctx.nx + 1

    for _ in range(count):
        j, i = pts[rng.randrange(len(pts))]
        lat, lon = lat_lon(ctx, j, i)
        harmonics = [(k, irregularity * 0.5 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (2, 3, 5)]
        local_amp = amp * rng.uniform(0.6, 1.2)
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat
                dlon = abs(row_lon - lon)
                dlon = min(dlon, 360.0 - dlon) * cos_lat
                dist = math.hypot(dlat, dlon)
                if dist > radius * 1.5:
                    continue
                factor = 1.0
                if dist > 1e-9:
                    az = math.atan2(dlat, dlon)
                    for k, a, ph in harmonics:
                        factor += a * math.sin(k * az + ph)
                local_r = radius * max(0.35, factor)
                t = dist / local_r
                if t < 1.0:
                    ctx.field[jj][ii] += local_amp * (1.0 - t * t) ** 2
    collapse_poles(ctx)
