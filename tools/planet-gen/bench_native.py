#!/usr/bin/env python3
"""Minimal bench: python vs native kernel hotspots (moisture/ocean)."""
from __future__ import annotations

import argparse
import os
import time

import numpy as np

from planetgen.climate.moisture import moisture_budget
from planetgen.climate.ocean import ocean_circulation
from planetgen.native_kernels import native_available


def _bench(fn, label, repeats=1):
    best = None
    for _ in range(repeats):
        t0 = time.perf_counter()
        fn()
        dt = time.perf_counter() - t0
        best = dt if best is None else min(best, dt)
    print(f"{label}: {best:.3f}s")
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nx", type=int, default=96)
    ap.add_argument("--ny", type=int, default=48)
    ap.add_argument("--steps", type=int, default=200)
    args = ap.parse_args()
    ny, nx = args.ny, args.nx
    rng = np.random.default_rng(42)
    lat = np.linspace(-90, 90, ny)
    temp = 15 + 20 * np.cos(np.deg2rad(lat))[:, None] * np.ones((ny, nx))
    water = (rng.random((ny, nx)) > 0.3).astype(np.float64)
    height = (1 - water) * rng.random((ny, nx)) * 2000
    wind_u = np.full((ny, nx), 5.0)
    wind_v = np.full((ny, nx), 0.5)
    p0 = 101325.0

    print(f"native_available={native_available()} nx={nx} ny={ny} steps={args.steps}")

    def py_moist():
        os.environ["PLANETGEN_MOISTURE_BACKEND"] = "python"
        moisture_budget(wind_u, wind_v, temp, height, water, lat, pressure_pa=p0, radius=6_371_000, steps=args.steps)

    def native_moist():
        os.environ["PLANETGEN_MOISTURE_BACKEND"] = "native"
        moisture_budget(wind_u, wind_v, temp, height, water, lat, pressure_pa=p0, radius=6_371_000, steps=args.steps)

    _bench(py_moist, "moisture python")
    if native_available():
        _bench(native_moist, "moisture native")
    else:
        print("moisture native: SKIP (no dll)")

    t_ocean = 10 + 10 * np.cos(np.deg2rad(lat))[:, None] * np.ones((ny, nx))

    def py_ocean():
        os.environ["PLANETGEN_OCEAN_BACKEND"] = "python"
        ocean_circulation(t_ocean.copy(), wind_u, wind_v, water, lat, radius=6_371_000, steps=args.steps)

    def native_ocean():
        os.environ["PLANETGEN_OCEAN_BACKEND"] = "native"
        ocean_circulation(t_ocean.copy(), wind_u, wind_v, water, lat, radius=6_371_000, steps=args.steps)

    _bench(py_ocean, "ocean python")
    if native_available():
        _bench(native_ocean, "ocean native")
    else:
        print("ocean native: SKIP (no dll)")


if __name__ == "__main__":
    main()