#!/usr/bin/env python3
"""R2b: ice feedback in mesh_pipeline (sea ice fields + albedo/moisture/ocean coupling)."""
from __future__ import annotations

import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import pipeline  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
SEED = 0x1CE
FREQ = 8
STEP_KW = dict(steps_moisture=3, steps_energy_balance=3, steps_ocean=2)


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def assert_value_error(fn, name: str) -> None:
    try:
        fn()
    except ValueError:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001
        check(name, False, f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не выброшен")


def water_world(nx: int = 48, ny: int = 24) -> list[list[float]]:
    # All-ocean world (deep water) so sea ice can form.
    return [[-4000.0 for _ in range(nx + 1)] for _ in range(ny + 1)]


def run_case(**param_kw):
    params = PlanetParams(grid=(48, 24), **param_kw)
    return pipeline.run_pipeline(
        params, water_world(), SEED,
        mesh_mode="polygon", mesh_freq=FREQ, **STEP_KW)


def main() -> int:
    t0 = time.perf_counter()

    # 1) Enabled, tilted/eccentric, cold synthetic field -> ice exists, shapes/ranges ok.
    out = run_case(
        sea_ice_enabled=True,
        ice_bridge_enabled=True,
        ice_albedo_passes=2,
        ice_ocean_passes=2,
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.05,
        star_luminosity_lsun=0.25,  # cold
        star_distance_au=1.0,
    )
    ice = out["climate"]["ice"]
    n = out["n_cells"]
    water = np.asarray(out["is_water"], dtype=bool)

    expected_keys = {
        "ice_fraction", "ice_thickness_m", "fast_ice_mask", "ice_bridge_mask",
        "flow_mask_month", "ice_fraction_annual", "ice_thickness_annual",
        "ice_bridge_mask_annual", "flow_mask_annual",
    }
    check("ice: ключи присутствуют", expected_keys.issubset(set(ice.keys())),
          f"missing={sorted(expected_keys - set(ice.keys()))}")
    shape_ok = (
        ice["ice_fraction"].shape == (12, n)
        and ice["ice_thickness_m"].shape == (12, n)
        and ice["ice_bridge_mask"].shape == (12, n)
        and ice["flow_mask_month"].shape == (12, n)
        and ice["ice_fraction_annual"].shape == (n,)
        and ice["ice_thickness_annual"].shape == (n,)
        and ice["ice_bridge_mask_annual"].shape == (n,)
        and ice["flow_mask_annual"].shape == (n,)
    )
    check("ice: формы (12,N)/(N,)", shape_ok,
          f"got fraction={ice['ice_fraction'].shape} annual={ice['ice_fraction_annual'].shape}")

    frac = np.asarray(ice["ice_fraction"], dtype=float)
    frac_a = np.asarray(ice["ice_fraction_annual"], dtype=float)
    flow_m = np.asarray(ice["flow_mask_month"])
    flow_a = np.asarray(ice["flow_mask_annual"])
    rng_ok = (
        np.all(np.isfinite(frac)) and np.all(np.isfinite(frac_a))
        and float(frac.min()) >= -1e-9 and float(frac.max()) <= 1.0 + 1e-9
        and float(frac_a.min()) >= -1e-9 and float(frac_a.max()) <= 1.0 + 1e-9
    )
    check("ice: ice_fraction в [0,1] и конечен", bool(rng_ok),
          f"min/max month={frac.min():.4f}/{frac.max():.4f} annual={frac_a.min():.4f}/{frac_a.max():.4f}")
    check("ice: есть ненулевой лёд на холодном поле", float(frac_a.max()) > 0.0,
          f"max annual fraction={float(frac_a.max()):.6f}")

    flow_ok = (
        flow_m.dtype == np.uint8 and flow_a.dtype == np.uint8
        and set(np.unique(flow_m)).issubset({0, 1})
        and set(np.unique(flow_a)).issubset({0, 1})
    )
    check("ice: flow_mask 0/1 uint8", bool(flow_ok),
          f"dtypes={flow_m.dtype}/{flow_a.dtype} uniq={np.unique(flow_m)[:5].tolist()}")

    # 2) sea_ice_enabled=False -> like R2a (no ice, flow mask == water).
    out_off = run_case(
        sea_ice_enabled=False,
        ice_albedo_passes=2,
        ice_ocean_passes=2,
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.05,
        star_luminosity_lsun=0.25,
        star_distance_au=1.0,
    )
    ice_off = out_off["climate"]["ice"]
    water_off = np.asarray(out_off["is_water"], dtype=bool)
    check("disabled: ice_fraction нулевой",
          np.allclose(ice_off["ice_fraction"], 0.0) and np.allclose(ice_off["ice_fraction_annual"], 0.0))
    check("disabled: flow_mask == water",
          np.array_equal(ice_off["flow_mask_annual"].astype(bool), water_off)
          and np.array_equal(ice_off["flow_mask_month"].astype(bool), np.broadcast_to(water_off, ice_off["flow_mask_month"].shape)))

    # 3) ice_bridge_enabled=False -> bridge masks zero.
    out_nb = run_case(
        sea_ice_enabled=True,
        ice_bridge_enabled=False,
        ice_albedo_passes=1,
        ice_ocean_passes=1,
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.05,
        star_luminosity_lsun=0.25,
        star_distance_au=1.0,
    )
    ice_nb = out_nb["climate"]["ice"]
    check("bridge disabled: bridge masks нулевые",
          int(np.count_nonzero(ice_nb["ice_bridge_mask"])) == 0
          and int(np.count_nonzero(ice_nb["ice_bridge_mask_annual"])) == 0)

    # 4) Determinism (two runs).
    out2 = run_case(
        sea_ice_enabled=True,
        ice_bridge_enabled=True,
        ice_albedo_passes=2,
        ice_ocean_passes=2,
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.05,
        star_luminosity_lsun=0.25,
        star_distance_au=1.0,
    )
    det_pairs = [
        ("ice_fraction", out["climate"]["ice"]["ice_fraction"], out2["climate"]["ice"]["ice_fraction"]),
        ("ice_thickness_m", out["climate"]["ice"]["ice_thickness_m"], out2["climate"]["ice"]["ice_thickness_m"]),
        ("flow_mask_annual", out["climate"]["ice"]["flow_mask_annual"], out2["climate"]["ice"]["flow_mask_annual"]),
        ("temperature_c", out["temperature_c"], out2["temperature_c"]),
        ("precip_mm_year", out["moisture"]["precip_mm_year"], out2["moisture"]["precip_mm_year"]),
    ]
    bad = [name for name, a, b in det_pairs if not np.array_equal(a, b)]
    check("детерминизм: два прогона побитово равны", not bad, f"различаются: {bad}")

    # 5) passes accepted (1 and 2).
    out_p1 = run_case(
        sea_ice_enabled=True,
        ice_albedo_passes=1,
        ice_ocean_passes=1,
        star_luminosity_lsun=0.25,
        star_distance_au=1.0,
    )
    check("passes: ice_albedo_passes/ice_ocean_passes=1 принимаются",
          "ice" in out_p1["climate"] and "seaIce" in out_p1["diagnostics"])
    check("diagnostics.seaIce отражает passes",
          out_p1["diagnostics"]["seaIce"]["albedoPasses"] == 1
          and out_p1["diagnostics"]["seaIce"]["oceanPasses"] == 1
          and out["diagnostics"]["seaIce"]["albedoPasses"] == 2
          and out["diagnostics"]["seaIce"]["oceanPasses"] == 2)

    # 6) Invalid params -> ValueError.
    base = dict(grid=(48, 24), sea_ice_enabled=True)
    assert_value_error(
        lambda: pipeline.run_pipeline(
            PlanetParams(**{**base, "sea_ice_freeze_temp_c": 1.0}),
            water_world(), SEED, mesh_mode="polygon", mesh_freq=FREQ, **STEP_KW),
        "invalid: freeze_temp_c >= 0 -> ValueError")
    assert_value_error(
        lambda: pipeline.run_pipeline(
            PlanetParams(**{**base, "ice_bridge_fraction_threshold": 2.0}),
            water_world(), SEED, mesh_mode="polygon", mesh_freq=FREQ, **STEP_KW),
        "invalid: bridge_fraction_threshold вне [0,1] -> ValueError")

    # 7) Downstream keys intact.
    for key in ("wind", "moisture", "ocean", "classify", "weather", "surface", "insolation"):
        check(f"downstream: ключ {key} присутствует", key in out and out[key] is not None)
    check("downstream: ocean.t_ocean shape (N,)",
          np.asarray(out["ocean"]["t_ocean"]).shape == (n,))
    check("downstream: moisture.precip_mm_year shape (N,)",
          np.asarray(out["moisture"]["precip_mm_year"]).shape == (n,))

    elapsed = time.perf_counter() - t0
    check("runtime < 90s", elapsed < 90.0, f"{elapsed:.2f}s")
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'} ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
