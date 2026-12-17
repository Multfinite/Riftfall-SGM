#!/usr/bin/env python3
"""Проверки учёта доли морского льда в стадии MOISTURE.

Задача P5 (task_mxreaw7q_009d_7gb9ow): необязательный keyword-only
параметр `ice_fraction` в `moisture_budget`, `moisture_budget_cells`
и `moisture_budget_mesh` (+ `ice_fraction_month` (12, N) для месячного
режима); в локальном испарении поток умножается на (1 - ice).
Спека: docs/design/orbit-seasons-sea-ice/README.md §5.3 (лёд→влага).

Запуск: python tests/test_moisture_ice.py (из tools/planet-gen).
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh as mesh_mod  # noqa: E402
from planetgen.climate import moisture, sampling  # noqa: E402

FAILURES = 0

OUTPUT_KEYS = ("w", "precip_mm_year", "evap_mm_year", "p_ls_mm_year",
               "p_conv_mm_year", "p_oro_mm_year", "evap_scale",
               "balance_ratio", "w_sat", "q_sat", "e_s", "rh",
               "cloudiness")

MONTHLY_KEYS = ("w_month", "precip_mm_year_month", "evap_mm_year_month",
                 "p_ls_mm_year_month", "p_conv_mm_year_month",
                 "p_oro_mm_year_month")


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok' if ok else 'FAIL'}] {name}"
          + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def expect_value_error(fn, name: str) -> None:
    try:
        fn()
    except ValueError:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001
        check(name, False,
              f"не ValueError: {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не было")


def same_results(a: dict, b: dict,
                 keys=OUTPUT_KEYS) -> bool:
    return all(np.array_equal(np.asarray(a[k]), np.asarray(b[k]))
               for k in keys)


# ── Растровая сетка 4×4, steps=3, T = 20 °C, вся вода ──────────────────
NY, NX = 4, 4
LAT = np.linspace(80.0, -80.0, NY)
T_SFC = np.full((NY, NX), 20.0)
U0 = np.zeros((NY, NX))
V0 = np.zeros((NY, NX))
WATER_ALL = np.ones((NY, NX), dtype=bool)


def run_raster(**kw):
    return moisture.moisture_budget(U0, V0, T_SFC, 0.0, WATER_ALL, LAT,
                                     steps=3, **kw)


def run_raster_land(**kw):
    land = np.zeros((NY, NX), dtype=bool)
    land[:, 0] = True
    water = ~land
    return moisture.moisture_budget(U0, V0, T_SFC, 0.0, water, LAT,
                                    steps=3, **kw)


def main() -> int:
    # Растровая сетка: default None == baseline; ice=0 == baseline;
    # ice=1 подавляет испарение над водой; лёд на сушах не влияет.
    base = run_raster()
    none_res = run_raster(ice_fraction=None)
    check("default None == baseline (bitwise)", same_results(none_res, base))

    ice0 = run_raster(ice_fraction=0.0)
    check("ice=0 (скаляр) == baseline (bitwise)", same_results(ice0, base))

    ice0_arr = run_raster(ice_fraction=np.zeros((NY, NX)))
    check("ice=0 (массив) == baseline (bitwise)", same_results(ice0_arr, base))

    check("baseline: испарение над водой > 0",
          bool(np.any(base["evap_mm_year"] > 0.0)))

    ice1 = run_raster(ice_fraction=1.0)
    check("ice=1: evap_mm_year == 0 над водой",
          bool(np.all(ice1["evap_mm_year"] == 0.0)))
    check("ice=1: w отличается от baseline",
          not np.array_equal(ice1["w"], base["w"]))

    # Лёд на сушах не влияет.
    base_l = run_raster_land()
    ice_land = np.zeros((NY, NX))
    ice_land[:, 0] = 1.0
    r_ice_land = run_raster_land(ice_fraction=ice_land)
    check("ice=1 на сушах: результат == baseline (bitwise)",
          same_results(r_ice_land, base_l))
    check("baseline (с сушой): испарение над водой > 0",
          bool(np.any(base_l["evap_mm_year"] > 0.0)))

    # Валидация ice_fraction.
    expect_value_error(
        lambda: run_raster(ice_fraction=np.zeros((NY, NX + 1))),
        "ice_fraction: неверная форма (ny, nx+1) → ValueError")
    expect_value_error(
        lambda: run_raster(ice_fraction=np.zeros(NX)),
        "ice_fraction: неверная форма (nx,) → ValueError")
    expect_value_error(
        lambda: run_raster(ice_fraction=np.full((NY, NX), np.nan)),
        "ice_fraction: NaN → ValueError")
    expect_value_error(
        lambda: run_raster(ice_fraction=np.full((NY, NX), np.inf)),
        "ice_fraction: inf → ValueError")

    r_neg = run_raster(ice_fraction=-1.0)
    check("ice_fraction=-1 clip → 0 == baseline", same_results(r_neg, base))
    r_big = run_raster(ice_fraction=2.0)
    check("ice_fraction=2 clip → 1 == ice=1", same_results(r_big, ice1))

    arr = np.full((NY, NX), 0.5)
    arr_copy = arr.copy()
    run_raster(ice_fraction=arr)
    check("ice_fraction (массив) не мутируется",
          np.array_equal(arr, arr_copy))

    ice_half = np.full((NY, NX), 0.5)
    r_half = run_raster(ice_fraction=ice_half)
    check("partial ice: evap <= baseline",
          bool(np.all(r_half["evap_mm_year"] <= base["evap_mm_year"] + 1e-9)))

    # ── Mesh: moisture_budget_cells / moisture_budget_mesh ──────────
    m = mesh_mod.build_mesh(freq=4)
    lat_m, lon_m = sampling.mesh_center_latlon(m)
    n = len(m.cells)
    u_m = np.zeros(n)
    v_m = np.zeros(n)
    t_m = np.full(n, 20.0)
    water_m = np.ones(n, dtype=bool)

    def run_cells(**kw):
        return moisture.moisture_budget_cells(
            m, u_m, v_m, t_m, 0.0, water_m, lat_m, lon_m,
            steps=3, **kw)

    def run_mesh(**kw):
        return moisture.moisture_budget_mesh(
            m, u_m, v_m, t_m, 0.0, water_m, steps=3, **kw)

    base_cells = run_cells()
    base_mesh = run_mesh()
    check("mesh: default == cells (OUTPUT_KEYS)",
          same_results(base_mesh, base_cells))

    check("cells: default None == baseline (bitwise)",
          same_results(run_cells(ice_fraction=None), base_cells))
    ice0_cells = run_cells(ice_fraction=0.0)
    check("cells: ice=0 == baseline (bitwise)",
          same_results(ice0_cells, base_cells))
    ice1_cells = run_cells(ice_fraction=1.0)
    check("cells: ice=1: evap_mm_year == 0",
          bool(np.all(ice1_cells["evap_mm_year"] == 0.0)))

    ice0_mesh = run_mesh(ice_fraction=0.0)
    check("mesh: ice=0 == baseline (bitwise)",
          same_results(ice0_mesh, base_mesh))
    ice1_mesh = run_mesh(ice_fraction=1.0)
    check("mesh: ice=1: evap_mm_year == 0",
          bool(np.all(ice1_mesh["evap_mm_year"] == 0.0)))

    expect_value_error(
        lambda: run_cells(ice_fraction=np.zeros(n + 1)),
        "cells: ice_fraction форма (n+1,) → ValueError")
    expect_value_error(
        lambda: run_mesh(ice_fraction=np.zeros(n + 1)),
        "mesh: ice_fraction форма (n+1,) → ValueError")
    expect_value_error(
        lambda: run_cells(ice_fraction=np.zeros((NY, NX))),
        "cells: ice_fraction форма (ny,nx) → ValueError")
    expect_value_error(
        lambda: run_cells(ice_fraction=np.full(n, np.inf)),
        "cells: ice_fraction inf → ValueError")
    expect_value_error(
        lambda: run_mesh(ice_fraction=np.full(n, np.inf)),
        "mesh: ice_fraction inf → ValueError")

    # ── Месячный режим: ice_fraction_month (12, N) ─────────────────
    n_months = moisture.MESH_MONTHS
    t_month = np.broadcast_to(t_m, (n_months, n)).copy()
    u_month = np.zeros_like(t_month)
    v_month = np.zeros_like(t_month)

    def run_mesh_month(**kw):
        return moisture.moisture_budget_mesh(
            m, u_m, v_m, t_m, 0.0, water_m,
            t_month=t_month, u_month=u_month, v_month=v_month,
            steps=3, **kw)

    mm_base = run_mesh_month()
    check("monthly: evap_mm_year_month shape (12, N)",
          mm_base["evap_mm_year_month"].shape == (n_months, n))

    ice_month_one = np.zeros((n_months, n))
    ice_month_one[0] = 1.0
    mm_one = run_mesh_month(ice_fraction_month=ice_month_one)
    check("monthly: месяц 0 ice=1 → evap месяца 0 == 0",
          bool(np.all(mm_one["evap_mm_year_month"][0] == 0.0)))
    ok_rest = all(
        np.array_equal(mm_one["evap_mm_year_month"][mm],
                       mm_base["evap_mm_year_month"][mm])
        for mm in range(1, n_months))
    check("monthly: остальные месяцы == baseline", ok_rest)

    ice_month_all = np.ones((n_months, n))
    mm_all = run_mesh_month(ice_fraction_month=ice_month_all)
    check("monthly: ice_fraction_month=1 → все месяцы evap == 0",
          bool(np.all(mm_all["evap_mm_year_month"] == 0.0)))

    ice_month_zero = np.zeros((n_months, n))
    mm_zero = run_mesh_month(ice_fraction_month=ice_month_zero)
    check("monthly: ice_fraction_month=0 == baseline (bitwise)",
          all(np.array_equal(mm_zero[k], mm_base[k]) for k in MONTHLY_KEYS))

    expect_value_error(
        lambda: run_mesh_month(
            ice_fraction_month=np.zeros((n_months, n + 1))),
        "ice_fraction_month: неверная форма (12, n+1) → ValueError")
    expect_value_error(
        lambda: run_mesh_month(
            ice_fraction_month=np.full((n_months, n), np.nan)),
        "ice_fraction_month: NaN → ValueError")
    expect_value_error(
        lambda: moisture.moisture_budget_mesh(
            m, u_m, v_m, t_m, 0.0, water_m,
            ice_fraction_month=np.zeros((n_months, n))),
        "ice_fraction_month без t_month → ValueError")

    mm_scalar = run_mesh_month(ice_fraction=1.0)
    check("monthly: ice_fraction=1 (скаляр) → все месяцы evap == 0",
          bool(np.all(mm_scalar["evap_mm_year_month"] == 0.0)))

    # V06/M4: очень низкая T не должна давать overflow в Magnus.
    try:
        cold_t = np.full((NY, NX), -260.0)
        cold = moisture.moisture_budget(U0, V0, cold_t, 0.0, WATER_ALL, LAT, steps=1)
        check("M4: cold T (-260C) no overflow, evap finite",
              bool(np.all(np.isfinite(cold["evap_mm_year"]))))
        check("M4: cold T gives near-zero saturation",
              bool(np.all(np.asarray(cold["e_s"]) >= 0.0)))
    except Exception as exc:
        check("M4: cold T (-260C) no overflow", False, repr(exc))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
