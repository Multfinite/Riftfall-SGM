"""Volcano landform.

Moved from legacy plugins/volcano.py; module keeps legacy NAME/PARAMETERS/apply
for compatibility.
"""
from __future__ import annotations

import math
import random

NAME = "volcano"
ENABLED = True
PARAMETERS = {
    "enabled": True,
    "count": 6,
    "height_m": 2200.0,
    "radius_deg": 3.0,
    "min_lat": -70.0,
    "max_lat": 70.0,
    "edge_irregularity": 0.25,
}


def _land_cells(ctx):
    return [(j, i) for j, row in enumerate(ctx.field)
            for i, value in enumerate(row) if value > 0.0]


def activate(ctx):
    return bool(_land_cells(ctx)) and ctx.params.get("count", 0) > 0


def apply(ctx):
    cells = _land_cells(ctx)
    if not cells:
        return
    count = int(ctx.params.get("count", 6))
    height = float(ctx.params.get("height_m", 2200.0))
    radius = float(ctx.params.get("radius_deg", 3.0))
    min_lat = float(ctx.params.get("min_lat", -70.0))
    max_lat = float(ctx.params.get("max_lat", 70.0))
    irregularity = max(0.0, min(0.9, float(ctx.params.get("edge_irregularity", 0.25))))
    rng = random.Random(1717)

    rows = ctx.ny + 1
    cols = ctx.nx + 1
    for _ in range(count):
        j, i = cells[rng.randrange(len(cells))]
        lat = 90.0 - 180.0 * j / ctx.ny
        if not min_lat <= lat <= max_lat:
            continue
        lon = 360.0 * i / ctx.nx - 180.0
        harmonics = [(index, irregularity * 0.55 / index, rng.uniform(0.0, 2.0 * math.pi))
                     for index in (2, 3, 5)]
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat
                dlon = abs(row_lon - lon)
                dlon = min(dlon, 360.0 - dlon) * math.cos(math.radians(lat))
                distance = math.hypot(dlat, dlon)
                if distance > radius:
                    continue
                factor = 1.0
                if distance > 1e-9:
                    azimuth = math.atan2(dlat, dlon)
                    for index, amplitude, phase in harmonics:
                        factor += amplitude * math.sin(index * azimuth + phase)
                local = radius * max(0.3, factor)
                d = distance / max(local, 0.1)
                if d < 1.0:
                    ctx.field[jj][ii] += height * (1.0 - d) ** 2
