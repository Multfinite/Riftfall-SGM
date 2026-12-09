#!/usr/bin/env python3
import sys
from pathlib import Path
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from planetgen.climate import wind

FAILURES = 0

def check(name, ok, detail=""):
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def main():
    ny, nx = 18, 36
    lat = np.linspace(85, -85, ny)
    lon = np.linspace(-175, 175, nx)
    t = 15 - 30 * (np.sin(np.radians(lat))[:, None] ** 2)
    t = np.broadcast_to(t, (ny, nx)).copy()
    water = np.zeros((ny, nx), dtype=bool)
    flat = np.zeros((ny, nx), dtype=float)
    mountains = np.zeros((ny, nx), dtype=float)
    mountains[:, 10:14] = 4000.0  # meridional ridge
    basin = np.zeros((ny, nx), dtype=float)
    basin[7:11, 20:26] = -300.0

    base = wind.thermal_wind(t, water, lat, height_m=flat, terrain_influence=False)
    terr = wind.thermal_wind(t, water, lat, height_m=mountains, terrain_influence=True)
    basin_out = wind.thermal_wind(t, water, lat, height_m=basin, terrain_influence=True)

    base_speed = np.hypot(base["u"], base["v"])
    terr_speed = np.hypot(terr["u"], terr["v"])
    basin_speed = np.hypot(basin_out["u"], basin_out["v"])

    ridge_mask = np.zeros((ny, nx), dtype=bool); ridge_mask[:,10:14] = True
    check("terrain influence metadata present", terr.get("terrainInfluence", {}).get("applied") is True, terr.get("terrainInfluence"))
    check("mountain ridge reduces mean wind speed", terr_speed[ridge_mask].mean() < base_speed[ridge_mask].mean(),
          f"base={base_speed[ridge_mask].mean():.3f} terr={terr_speed[ridge_mask].mean():.3f}")
    check("mountain case changes flow elsewhere too (deflection/continuity proxy)", not np.allclose(terr["u"], base["u"]))
    check("depression run stays finite", np.isfinite(basin_speed).all())
    check("depression does not create stronger blocking than mountain ridge", basin_speed.mean() >= terr_speed.mean() - 1e-6,
          f"basin={basin_speed.mean():.3f} terr={terr_speed.mean():.3f}")

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1

if __name__ == '__main__':
    raise SystemExit(main())
