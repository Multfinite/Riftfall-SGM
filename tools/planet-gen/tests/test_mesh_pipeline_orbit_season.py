#!/usr/bin/env python3
"""E2E-тесты орбиты/сезонов для полигонального конвейера (R2a).

Запуск standalone (cwd tools/planet-gen):
    python tests/test_mesh_pipeline_orbit_season.py
"""
from __future__ import annotations

import math
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh as _mesh  # noqa: E402
from planetgen.climate import pipeline  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
SEED = 0x5EED
FREQ = 8
STEP_KW = dict(steps_moisture=5, steps_energy_balance=5, steps_ocean=2)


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
    except Exception as exc:
        check(name, False, f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не выброшен")


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


_FIELD = synthetic_field(48, 24)


def make_params(tilt=0.0, ecc=0.0, omega=0.0, period=365.25,
               c_ocean=2.0e8, c_land=5.0e6, transport_b=2.09):
    return PlanetParams(
        grid=(48, 24),
        rotation_axis_tilt_deg=tilt,
        orbit_eccentricity=ecc,
        orbit_perihelion_longitude_deg=omega,
        orbit_period_days=period,
        heat_capacity_ocean_j_m2_k=c_ocean,
        heat_capacity_land_j_m2_k=c_land,
        transport_b_w_m2_k=transport_b,
    )


def run_out(params, **kw):
    mesh = _mesh.build_mesh(
        radius_km=float(params.planet_radius_km), freq=FREQ, refine_levels=0)
    base = dict(mesh_mode="polygon", mesh=mesh, mesh_freq=None, **STEP_KW)
    base.update(kw)
    return pipeline.run_pipeline(params, _FIELD, SEED, **base)


def orbit_keys_ok(o: dict) -> bool:
    need = {"eccentricity", "obliquityDeg", "perihelionLongitudeDeg",
            "periodDays", "monthBoundariesDays", "monthWeights",
            "solarConstantWm2", "timeWeighted"}
    return need.issubset(o.keys()) and o.get("timeWeighted") is True


def main() -> int:
    t0 = time.perf_counter()

    # --- 1. tilt=0, e=0: orbit schema, seasonal amplitude ~0 ---
    params0 = make_params(tilt=0.0, ecc=0.0)
    out0 = run_out(params0)
    n = out0["mesh"].n_cells
    orbit0 = out0.get("climate", {}).get("orbit")
    check("orbit schema: climate['orbit'] присутствует",
          isinstance(orbit0, dict) and orbit_keys_ok(orbit0),
          str(orbit0.keys() if isinstance(orbit0, dict) else orbit0))
    check("orbit schema: diagnostics['orbit'] присутствует",
          isinstance(out0["diagnostics"].get("orbit"), dict)
          and orbit_keys_ok(out0["diagnostics"]["orbit"]))
    surf0 = out0["surface"]
    a0 = surf0["a_season"]
    check("tilt=0,e=0: формы surf",
          surf0["t_sfc"].shape == (n,) and surf0["t_month"].shape == (12, n)
          and a0.shape == (n,))
    check("tilt=0,e=0: сезонная амплитуда ~0",
          float(np.max(np.abs(a0))) < 1e-9,
          f"max a_season={float(np.max(np.abs(a0))):.3e}")
    # monthly all equal
    monthly_std = float(np.max(np.std(surf0["t_month"], axis=0)))
    check("tilt=0,e=0: t_month не меняется по месяцам",
          monthly_std < 1e-9, f"std={monthly_std:.3e}")

    # --- 2. tilt=23.44, e=0.0167: a_season>0 на высоких широтах ---
    params1 = make_params(tilt=23.44, ecc=0.0167, omega=283.0)
    out1 = run_out(params1)
    surf1 = out1["surface"]
    a1 = surf1["a_season"]
    lat = out1["lat"]
    high = np.abs(lat) >= 60.0
    check("tilt=23.44: a_season>0 на высоких широтах",
          bool(np.any(a1[high] > 0.1)),
          f"max high a={float(a1[high].max()) if high.any() else 0:.3f}")
    check("tilt=23.44: t_month 12 срезов",
          surf1["t_month"].shape == (12, n))

    # --- 3. меняется при смене e/ϖ ---
    params2 = make_params(tilt=23.44, ecc=0.05, omega=100.0)
    out2 = run_out(params2)
    diff_tm = float(np.max(np.abs(out1["surface"]["t_month"]
                                 - out2["surface"]["t_month"])))
    check("смена e/ϖ меняет t_month",
          diff_tm > 1e-6, f"max diff={diff_tm:.3e}")

    # --- 4. downstream ключи целы ---
    need_keys = {"insolation", "surface", "wind", "moisture", "ocean",
                 "classify", "weather", "weather_model", "flux", "flux_month",
                 "climate", "diagnostics", "mesh"}
    check("downstream: все ключи присутствуют",
          need_keys.issubset(out1.keys()),
          str(sorted(set(need_keys) - set(out1.keys()))))
    w = out1["wind"]
    shapes_ok = (w["u"].shape == (n,) and w["v"].shape == (n,)
                 and w["flux"].shape == (out1["mesh"].n_edges,)
                 and w["flux_month"].shape == (12, out1["mesh"].n_edges)
                 and out1["moisture"]["precip_mm_year"].shape == (n,)
                 and out1["classify"]["koppen"].shape == (n,)
                 and out1["weather"]["t_month"].shape == (12, n))
    check("downstream: формы (N,)/(12,N)/(E,)", shapes_ok)

    # --- 5. детерминизм ---
    out1b = run_out(params1)
    det = (np.array_equal(out1["surface"]["t_month"],
                          out1b["surface"]["t_month"])
           and np.array_equal(out1["surface"]["a_season"],
                              out1b["surface"]["a_season"])
           and np.array_equal(out1["surface"]["t_sfc"],
                              out1b["surface"]["t_sfc"])
           and np.array_equal(out1["insolation"]["monthly"],
                              out1b["insolation"]["monthly"]))
    check("детерминизм: повторный прогон побитово равен", bool(det))

    # --- 5b. D-transport (X3b): D=3 reduces seasonal amplitude vs very small D=1e-6 ---
    # Same scenario as tilt=23.44/e=0.0167 above.
    params_dhi = PlanetParams(
        grid=(48, 24), rotation_axis_tilt_deg=23.44, orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=283.0, orbit_period_days=365.25,
        heat_capacity_ocean_j_m2_k=2.0e8, heat_capacity_land_j_m2_k=5.0e6,
        transport_b_w_m2_k=2.09, transport_d_w_m2_k=3.0, sea_ice_enabled=False)
    params_dlo = PlanetParams(
        grid=(48, 24), rotation_axis_tilt_deg=23.44, orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=283.0, orbit_period_days=365.25,
        heat_capacity_ocean_j_m2_k=2.0e8, heat_capacity_land_j_m2_k=5.0e6,
        transport_b_w_m2_k=2.09, transport_d_w_m2_k=1e-6, sea_ice_enabled=False)
    out_dhi = run_out(params_dhi)
    out_dlo = run_out(params_dlo)
    a_hi = out_dhi["surface"]["a_season"]
    a_lo = out_dlo["surface"]["a_season"]
    lat_d = out_dhi["lat"]
    high_d = np.abs(lat_d) >= 60.0
    hi_high = float(np.mean(a_hi[high_d])) if np.any(high_d) else float(np.mean(a_hi))
    lo_high = float(np.mean(a_lo[high_d])) if np.any(high_d) else float(np.mean(a_lo))
    hi_max = float(np.max(a_hi))
    lo_max = float(np.max(a_lo))
    check("D-transport: a_season (D=3) < a_season (D=1e-6) at high lats",
          hi_high < lo_high,
          f"mean_high D=3:{hi_high:.4f} D=1e-6:{lo_high:.4f} max D=3:{hi_max:.4f} D=1e-6:{lo_max:.4f}")
    print(f"D-transport numbers: mean_high D=3={hi_high:.4f} D=1e-6={lo_high:.4f}; max D=3={hi_max:.4f} D=1e-6:{lo_max:.4f}")

    # --- 6. ошибки невалидных params ---
    def bad_tilt():
        run_out(make_params(tilt=100.0))
    def bad_ecc():
        run_out(make_params(ecc=0.96))
    def bad_period():
        run_out(make_params(period=0.0))
    def bad_c():
        run_out(make_params(c_ocean=0.0))
    def bad_b():
        run_out(make_params(transport_b=0.0))
    assert_value_error(bad_tilt, "ошибка: tilt вне [0,90] → ValueError")
    assert_value_error(bad_ecc, "ошибка: ecc вне [0,0.95) → ValueError")
    assert_value_error(bad_period, "ошибка: period_days <=0 → ValueError")
    assert_value_error(bad_c, "ошибка: heat_capacity <=0 → ValueError")
    assert_value_error(bad_b, "ошибка: transport_b <=0 → ValueError")

    elapsed = time.perf_counter() - t0
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    print(f"a_season tilt0 max={float(np.max(np.abs(a0))):.3e}; "
          f"tilt23.44 high max={float(a1[high].max()) if high.any() else 0:.3f}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
PY
