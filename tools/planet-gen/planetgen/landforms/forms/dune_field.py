"""Dune field landform: aeolian micro-relief proxy.

Geometric proxy only (no wind simulation, no tectonics). Applies small,
repeatable dune-like height undulations over a local patch.
"""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon, wrap_dlon

NAME = "dune_field"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 4,
    "height_m": 80.0,
    "radius_deg": 5.0,
    "spacing_deg": 1.2,
    "min_height_m": -200.0,
    "max_height_m": 2000.0,
    "irregularity": 0.25,
}


def _candidates(ctx):
    lo = float(ctx.params.get("min_height_m", -200.0))
    hi = float(ctx.params.get("max_height_m", 2000.0))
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
        int(ctx.params.get("count", 4)) > 0
        and float(ctx.params.get("height_m", 80.0)) != 0.0
        and float(ctx.params.get("radius_deg", 5.0)) > 0.0
        and bool(_candidates(ctx))
    )


def apply(ctx):
    pts = _candidates(ctx)
    if not pts:
        collapse_poles(ctx)
        return
    count = max(0, int(ctx.params.get("count", 4)))
    amp = float(ctx.params.get("height_m", 80.0))
    radius = max(0.2, float(ctx.params.get("radius_deg", 5.0)))
    spacing = max(0.1, float(ctx.params.get("spacing_deg", 1.2)))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("irregularity", 0.25))))
    rng = random.Random(10037)
    rows = ctx.ny + 1
    cols = ctx.nx + 1

    for _ in range(count):
        j0, i0 = pts[rng.randrange(len(pts))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        az = rng.uniform(0.0, math.pi)
        dir_lat = math.sin(az)
        dir_lon = math.cos(az)
        n_lat = -dir_lon
        n_lon = dir_lat
        phase = rng.uniform(0.0, 2.0 * math.pi)
        local_amp = amp * rng.uniform(0.7, 1.2)
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat0))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat0
                dlon = wrap_dlon(row_lon - lon0) * cos_lat
                dist = math.hypot(dlat, dlon)
                if dist > radius:
                    continue
                along = dlat * dir_lat + dlon * dir_lon
                across = dlat * n_lat + dlon * n_lon
                # Smooth patch envelope.
                t = dist / radius
                envelope = (1.0 - t * t) ** 2
                # Dune ridges: periodic across-wind, slightly modulated along-wind.
                wave = math.sin((2.0 * math.pi * across / spacing) + phase)
                wave += 0.35 * irregularity * math.sin((4.0 * math.pi * across / spacing) - phase * 0.7)
                mod = 1.0 + 0.25 * irregularity * math.sin((2.0 * math.pi * along / max(radius, 1e-9)) + phase * 0.3)
                # Keep as gentle micro-relief (both ridges and troughs).
                ctx.field[jj][ii] += local_amp * envelope * wave * mod
    collapse_poles(ctx)
