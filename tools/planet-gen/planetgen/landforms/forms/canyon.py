"""Canyon landform: erosion-proxy incision along local flow direction.

Geometric height modifier only (no hydrological simulation, no tectonics).
Picks a land source and carves a narrow winding channel following the local
downhill gradient direction (proxy for drainage), lowering terrain.
"""
from __future__ import annotations

import math
import random

from .base import cell_value, collapse_poles, lat_lon, wrap_dlon

NAME = "canyon"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "count": 4,
    "depth_m": 500.0,
    "length_deg": 12.0,
    "width_deg": 0.8,
    "min_height_m": 100.0,
    "max_height_m": 3500.0,
    "edge_irregularity": 0.3,
}


def _candidates(ctx):
    lo = float(ctx.params.get("min_height_m", 100.0))
    hi = float(ctx.params.get("max_height_m", 3500.0))
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    pts = []
    for j in range(rows):
        for i in range(cols):
            v = cell_value(ctx, j, i)
            if lo <= v <= hi:
                pts.append((j, i))
    return pts


def _local_downhill_dir(ctx, j: int, i: int) -> tuple[float, float]:
    """Estimate downhill direction (dlat, dlon_deg_equiv) from local gradient."""
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    jm = max(0, j - 1)
    jp = min(rows - 1, j + 1)
    im = (i - 1) % cols
    ip = (i + 1) % cols
    # gradient of height (positive = uphill toward increasing index)
    dz_dcol = (cell_value(ctx, j, ip) - cell_value(ctx, j, im)) * 0.5
    dz_drow = (cell_value(ctx, jp, i) - cell_value(ctx, jm, i)) * 0.5
    # row increases -> lat decreases, so uphill in lat is -dz_drow
    uphill_lat = -dz_drow
    uphill_lon = dz_dcol
    # downhill is opposite
    down_lat = -uphill_lat
    down_lon = -uphill_lon
    norm = math.hypot(down_lat, down_lon)
    if norm < 1e-9:
        return (0.0, 1.0)
    return (down_lat / norm, down_lon / norm)


def activate(ctx):
    return (
        int(ctx.params.get("count", 4)) > 0
        and float(ctx.params.get("depth_m", 500.0)) > 0.0
        and bool(_candidates(ctx))
    )


def apply(ctx):
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    count = max(0, int(ctx.params.get("count", 4)))
    depth = float(ctx.params.get("depth_m", 500.0))
    length = max(0.5, float(ctx.params.get("length_deg", 12.0)))
    width = max(0.05, float(ctx.params.get("width_deg", 0.8)))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("edge_irregularity", 0.3))))
    rng = random.Random(6619)

    candidates = _candidates(ctx)
    if not candidates:
        collapse_poles(ctx)
        return

    for _ in range(count):
        j0, i0 = candidates[rng.randrange(len(candidates))]
        lat0, lon0 = lat_lon(ctx, j0, i0)
        # flow direction proxy: local downhill, with slight random perturbation
        dir_lat, dir_lon = _local_downhill_dir(ctx, j0, i0)
        az_jitter = rng.uniform(-0.35, 0.35)
        ca, sa = math.cos(az_jitter), math.sin(az_jitter)
        dir_lat, dir_lon = dir_lat * ca - dir_lon * sa, dir_lat * sa + dir_lon * ca
        # normalize
        norm = math.hypot(dir_lat, dir_lon) or 1.0
        dir_lat, dir_lon = dir_lat / norm, dir_lon / norm
        n_lat = -dir_lon
        n_lon = dir_lat
        harmonics = [(k, irregularity * 0.6 / k, rng.uniform(0.0, 2.0 * math.pi)) for k in (1, 2, 3)]
        local_depth = depth * rng.uniform(0.7, 1.25)
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            cos_lat = math.cos(math.radians(lat0))
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat0
                dlon = wrap_dlon(row_lon - lon0) * cos_lat
                along = dlat * dir_lat + dlon * dir_lon
                across = dlat * n_lat + dlon * n_lon
                # canyon extends mainly downstream (along >= -small)
                if along < -length * 0.15 or along > length * 0.85:
                    continue
                t_along = (along - length * 0.35) / max(length * 0.5, 1e-9)
                envelope = max(0.0, 1.0 - t_along * t_along)
                if envelope <= 0.0:
                    continue
                wiggle = 0.0
                for k, a, ph in harmonics:
                    wiggle += a * width * math.sin(k * math.pi * (along / max(length * 0.5, 1e-9)) + ph)
                dist = abs(across - wiggle)
                local_w = width * (0.7 + 0.35 * (1.0 - envelope * 0.3))
                if dist > local_w * 2.8:
                    continue
                # V-shaped incision: sharper core than Gaussian-only
                g = math.exp(-(dist * dist) / (2.0 * local_w * local_w))
                core = math.exp(-(dist * dist) / (2.0 * (local_w * 0.35) ** 2))
                ctx.field[jj][ii] -= local_depth * envelope * (0.55 * g + 0.45 * core)
    collapse_poles(ctx)
