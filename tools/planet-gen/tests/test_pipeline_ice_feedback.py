#!/usr/bin/env python3
"""R1b: ice feedback in raster pipeline (sea ice fields + albedo/moisture/ocean coupling)."""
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
NX, NY = 16, 8
SEED = 0x5EED


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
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
    check(name, False, "ValueError не брошен")


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


def run(tilt: float = 23.44, ecc: float = 0.05, **kw) -> dict:
    params = PlanetParams(
        grid=(NX, NY),
        rotation_axis_tilt_deg=tilt,
        orbit_eccentricity=ecc,
        star_luminosity_lsun=25.0,
        star_distance_au=2.5,
        **kw,
    )
    return pipeline.run_pipeline(params, synthetic_field(NX, NY), SEED,
                                 rng_algorithm="pcg32")


def main() -> int:
    t_start = time.time()

    # 1. Enabled, cold synthetic field -> ice exists, shapes/ranges ok.
    out = run(sea_ice_enabled=True, ice_bridge_enabled=True,
              ice_albedo_passes=2, ice_ocean_passes=2)
    ice = out["climate"]["ice"]
    water = np.asarray(out["is_water"], dtype=bool)

    expected_keys = {
        "ice_fraction", "ice_thickness_m", "fast_ice_mask", "ice_bridge_mask",
        "flow_mask_month", "ice_fraction_annual", "ice_thickness_annual",
        "ice_bridge_mask_annual", "flow_mask_annual",
    }
    check("ice: ключи присутствуют",
          expected_keys.issubset(set(ice.keys())),
          f"missing={sorted(expected_keys - set(ice.keys()))}")
    shape_ok = (
        ice["ice_fraction"].shape == (12, NY, NX)
        and ice["ice_thickness_m"].shape == (12, NY, NX)
        and ice["ice_bridge_mask"].shape == (12, NY, NX)
        and ice["flow_mask_month"].shape == (12, NY, NX)
        and ice["ice_fraction_annual"].shape == (NY, NX)
        and ice["ice_thickness_annual"].shape == (NY, NX)
        and ice["ice_bridge_mask_annual"].shape == (NY, NX)
        and ice["flow_mask_annual"].shape == (NY, NX)
    )
    check("ice: формы (12,ny,nx)/(ny,nx)", shape_ok,
          f"frac={ice['ice_fraction'].shape} annual={ice['ice_fraction_annual'].shape}")

    frac = np.asarray(ice["ice_fraction"], dtype=float)
    frac_a = np.asarray(ice["ice_fraction_annual"], dtype=float)
    flow_m = np.asarray(ice["flow_mask_month"])
    flow_a = np.asarray(ice["flow_mask_annual"])
    rng_ok = (
        np.all(np.isfinite(frac)) and np.all(np.isfinite(frac_a))
        and float(frac.min()) >= -1e-9 and float(frac.max()) <= 1.0 + 1e-9
        and float(frac_a.min()) >= -1e-9 and float(frac_a.max()) <= 1.0 + 1e-9
    )
    check("ice: ice_fraction в [0,1]", bool(rng_ok),
          f"min/max month={frac.min():.4f}/{frac.max():.4f} annual={frac_a.min():.4f}/{frac_a.max():.4f}")
    check("ice: лёд присутствует (max annual > 0)", float(frac_a.max()) > 0.0,
          f"max annual fraction={float(frac_a.max()):.6f}")

    flow_ok = (
        flow_m.dtype == np.uint8 and flow_a.dtype == np.uint8
        and set(np.unique(flow_m)).issubset({0, 1})
        and set(np.unique(flow_a)).issubset({0, 1})
    )
    check("ice: flow_mask 0/1 uint8", bool(flow_ok),
          f"dtypes={flow_m.dtype}/{flow_a.dtype}")

    # 2. sea_ice_enabled=False -> ice_fraction=0, flow_mask=water, downstream как R1a.
    out_off = run(sea_ice_enabled=False, ice_albedo_passes=2, ice_ocean_passes=2)
    ice_off = out_off["climate"]["ice"]
    water_off = np.asarray(out_off["is_water"], dtype=bool)
    check("disabled: ice_fraction=0",
          np.allclose(ice_off["ice_fraction"], 0.0)
          and np.allclose(ice_off["ice_fraction_annual"], 0.0))
    check("disabled: flow_mask == water",
          np.array_equal(ice_off["flow_mask_annual"].astype(bool), water_off)
          and np.array_equal(ice_off["flow_mask_month"].astype(bool),
                            np.broadcast_to(water_off, ice_off["flow_mask_month"].shape)))

    # 3. ice_bridge_enabled=False -> bridge masks zero.
    out_nb = run(sea_ice_enabled=True, ice_bridge_enabled=False,
                 ice_albedo_passes=1, ice_ocean_passes=1)
    ice_nb = out_nb["climate"]["ice"]
    check("bridge disabled: bridge masks=0",
          int(np.count_nonzero(ice_nb["ice_bridge_mask"])) == 0
          and int(np.count_nonzero(ice_nb["ice_bridge_mask_annual"])) == 0)

    # 4. Determinism (two runs).
    out2 = run(sea_ice_enabled=True, ice_bridge_enabled=True,
               ice_albedo_passes=2, ice_ocean_passes=2)
    det_pairs = [
        ("ice_fraction", ice["ice_fraction"], out2["climate"]["ice"]["ice_fraction"]),
        ("ice_thickness_m", ice["ice_thickness_m"], out2["climate"]["ice"]["ice_thickness_m"]),
        ("flow_mask_annual", ice["flow_mask_annual"], out2["climate"]["ice"]["flow_mask_annual"]),
        ("temperature_c", out["temperature_c"], out2["temperature_c"]),
        ("precip_mm_year", out["moisture"]["precip_mm_year"], out2["moisture"]["precip_mm_year"]),
    ]
    bad = [name for name, a, b in det_pairs if not np.array_equal(a, b)]
    check("детерминизм: два прогона равны", not bad, f"расхождения: {bad}")

    # 5. passes accepted (1 and 2).
    out_p1 = run(sea_ice_enabled=True, ice_albedo_passes=1, ice_ocean_passes=1)
    check("passes: ice_albedo_passes/ice_ocean_passes=1 принимаются",
          "ice" in out_p1["climate"] and "seaIce" in out_p1["diagnostics"])
    check("diagnostics.seaIce содержит passes",
          out_p1["diagnostics"]["seaIce"]["albedoPasses"] == 1
          and out_p1["diagnostics"]["seaIce"]["oceanPasses"] == 1
          and out["diagnostics"]["seaIce"]["albedoPasses"] == 2
          and out["diagnostics"]["seaIce"]["oceanPasses"] == 2)

    # 6. Invalid params -> ValueError.
    assert_value_error(
        lambda: pipeline.run_pipeline(
            PlanetParams(grid=(NX, NY), sea_ice_enabled=True,
                        sea_ice_freeze_temp_c=1.0),
            synthetic_field(NX, NY), SEED, rng_algorithm="pcg32"),
        "invalid: freeze_temp_c >= 0 -> ValueError")
    assert_value_error(
        lambda: pipeline.run_pipeline(
            PlanetParams(grid=(NX, NY), sea_ice_enabled=True,
                        ice_bridge_fraction_threshold=2.0),
            synthetic_field(NX, NY), SEED, rng_algorithm="pcg32"),
        "invalid: bridge_fraction_threshold вне [0,1] -> ValueError")

    # 7. Downstream keys intact + monthly wiring (A5/X3a).
    for key in ("wind", "moisture", "ocean", "classify", "weather_model", "surface", "insolation"):
        check(f"downstream: key {key} present", key in out and out[key] is not None)
    check("downstream: ocean.t_ocean shape (ny,nx)",
          np.asarray(out["ocean"]["t_ocean"]).shape == (NY, NX))
    check("downstream: moisture.precip_mm_year shape (ny,nx)",
          np.asarray(out["moisture"]["precip_mm_year"]).shape == (NY, NX))
    # monthly outputs present when ice enabled
    check("monthly: ocean.sst_month shape (12,ny,nx)",
          np.asarray(out["ocean"]["sst_month"]).shape == (12, NY, NX),
          f"shape={np.asarray(out['ocean'].get('sst_month')).shape}")
    check("monthly: ocean.u_month/v_month shape (12,ny,nx)",
          np.asarray(out["ocean"]["u_month"]).shape == (12, NY, NX)
          and np.asarray(out["ocean"]["v_month"]).shape == (12, NY, NX))
    check("monthly: moisture precip/evap month present",
          np.asarray(out["moisture"]["precip_mm_year_month"]).shape == (12, NY, NX)
          and np.asarray(out["moisture"]["evap_mm_year_month"]).shape == (12, NY, NX))
    sst = np.asarray(out["ocean"]["sst_month"])
    check("monthly: sst finite", np.all(np.isfinite(sst)))
    # flow_mask_month applied: blocked (non-flow) cells have zero currents in that month
    fm = np.asarray(ice["flow_mask_month"]).astype(bool)
    u_m = np.asarray(out["ocean"]["u_month"])
    v_m = np.asarray(out["ocean"]["v_month"])
    blocked = ~fm
    check("monthly: flow_mask_month blocks currents",
          float(np.max(np.abs(u_m[blocked]))) < 1e-9 and float(np.max(np.abs(v_m[blocked]))) < 1e-9,
          f"max|u|blocked={float(np.max(np.abs(u_m[blocked]))):.3g}")
    check("disabled: annual ocean keys intact",
          all(k in out_off["ocean"] for k in ("u","v","t_ocean","current_kind")))

    elapsed = time.time() - t_start
    check("runtime < 90s", elapsed < 90.0, f"{elapsed:.2f}s")
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
