"""Shelf landform: shallow coastal/ocean margin flattening.

Geometric height modifier only (no tectonics). Pulls near-coast depths toward
a shallow shelf profile.
"""
from __future__ import annotations

from .base import collapse_poles

NAME = "shelf"
ENABLED = False
PARAMETERS = {
    "enabled": False,
    "target_depth_m": -120.0,
    "min_depth_m": -1500.0,
    "max_depth_m": 0.0,
    "strength": 0.35,
    "coast_window_cells": 2,
}


def activate(ctx):
    return float(ctx.params.get("strength", 0.35)) > 0.0


def apply(ctx):
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    target = float(ctx.params.get("target_depth_m", -120.0))
    min_depth = float(ctx.params.get("min_depth_m", -1500.0))
    max_depth = float(ctx.params.get("max_depth_m", 0.0))
    strength = max(0.0, min(1.0, float(ctx.params.get("strength", 0.35))))
    window = max(1, int(ctx.params.get("coast_window_cells", 2)))

    # Snapshot depths so neighborhood checks are stable.
    original = [row[:] for row in ctx.field]
    for j in range(rows):
        for i in range(cols):
            z = original[j][i]
            if not (min_depth <= z <= max_depth):
                continue
            # check near-land on original
            near = False
            for dj in range(-window, window + 1):
                jj = j + dj
                if jj < 0 or jj >= rows:
                    continue
                for di in range(-window, window + 1):
                    ii = (i + di) % cols
                    if original[jj][ii] > 0.0:
                        near = True
                        break
                if near:
                    break
            if not near:
                continue
            # stronger when closer to coast (approx by shallow depth)
            t = 0.0
            span = abs(min_depth)
            if span > 1e-9:
                t = 1.0 - min(1.0, abs(z) / span)
            w = strength * (0.4 + 0.6 * t)
            ctx.field[j][i] = z + (target - z) * w
    collapse_poles(ctx)
