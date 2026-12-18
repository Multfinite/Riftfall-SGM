"""Mid-ocean ridge landform: elongated underwater rise (no spreading mechanics).

Geometric height modifier only.
"""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon, wrap_dlon

NAME = "mid_ocean_ridge"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 2,
    "height_m": 1200.0,
    "length_deg": 50.0,
    "width_deg": 5.0,
    "max_depth_m": -1200.0,
    "min_depth_m": -5500.0,
    "axial_valley_depth_m": 200.0,
    "edge_irregularity": 0.25,
}


def _ocean_candidates(ctx):
    min_d = float(ctx.params.get("min_depth_m", -5500.0))
    max_d = float(ctx.params.get("max_depth_m", -1200.0))
    pts = []
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    for j in range(rows):
        for i in range(cols):
            v = cell_value(ctx, j, i)
            if min_d <= v <= max_d:
                pts.append((j, i))
    return pts


def activate(ctx):
    return (
        int(ctx.params.get("count", 2)) > 0
        and float(ctx.params.get("height_m", 1200.0)) != 0.0
        and bool(_ocean_candidates(ctx))
    )


def apply(ctx):
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    count = max(0, int(ctx.params.get("count", 2)))
    amp = float(ctx.params.get("height_m", 1200.0))
    length = max(1.0, float(ctx.params.get("length_deg", 50.0)))
    width = max(0.2, float(ctx.params.get("width_deg", 5.0)))
    axial = float(ctx.params.get("axial_valley_depth_m", 200.0))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("edge_irregularity", 0.25))))
    rng = random.Random(6611)
    candidates = _ocean_candidates(ctx)
    if not candidates:
        collapse_poles(ctx)
        return
    for _ in range(count):
        j0, i0 = candidates[rng.randrange(len(candidates))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        az = rng.uniform(0.0, math.pi)
        dir_lat = math.sin(az)
        dir_lon = math.cos(az)
        n_lat = -dir_lon
        n_lon = dir_lat
        harmonics = [(k, irregularity * 0.5 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (1, 2, 4)]
        local_amp = amp * rng.uniform(0.8, 1.2)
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
                    wiggle += a * width * math.sin(k * math.pi * t_along + ph)
                dist = abs(across - wiggle)
                local_w = width * (0.7 + 0.3 * envelope)
                if dist > local_w * 3.0:
                    continue
                g = math.exp(-(dist * dist) / (2.0 * local_w * local_w))
                # small axial valley near crest
                crest = math.exp(-(dist * dist) / (2.0 * (local_w * 0.2) ** 2))
                ctx.field[jj][ii] += local_amp * envelope * g - axial * envelope * crest * 0.3
    collapse_poles(ctx)
