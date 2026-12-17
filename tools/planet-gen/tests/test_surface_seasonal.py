#!/usr/bin/env python3
"""Проверки сезонной поверхности без эвристики f_c/m0 (P7).

Запуск: python tests/test_surface_seasonal.py  (cwd tools/planet-gen)
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import surface  # noqa: E402
from planetgen.climate import mesh as mesh_mod  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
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


def main() -> int:
    N = 7
    rng = np.random.default_rng(42)
    t_annual = rng.normal(10.0, 5.0, size=N).astype(np.float64)

    # --- 1. Постоянная T_month -> t_month == t_sfc, a_season = 0 ---
    t_month_const = np.broadcast_to(t_annual.copy(), (12, N)).copy()
    res = surface.surface_corrections_monthly_cells(t_annual, t_month_const, 0.0)
    check("ключи выхода ровно {t_sfc,t_month,a_season}",
          set(res.keys()) == {"t_sfc", "t_month", "a_season"},
          str(list(res.keys())))
    check("t_sfc форма (N,) float64",
          res["t_sfc"].shape == (N,) and res["t_sfc"].dtype == np.float64)
    check("t_month форма (12,N) float64",
          res["t_month"].shape == (12, N) and res["t_month"].dtype == np.float64)
    check("a_season форма (N,) float64",
          res["a_season"].shape == (N,) and res["a_season"].dtype == np.float64)
    check("постоянная T_month -> t_month == t_sfc",
          bool(np.allclose(res["t_month"], res["t_sfc"][None, :])))
    check("постоянная T_month -> a_season == 0",
          bool(np.allclose(res["a_season"], 0.0)))

    # --- 2. Сезонный cos -> a_season == амплитуда, фаза сохраняется ---
    A = 3.0
    months = np.arange(12)[:, None]
    cos_wave = A * np.cos(2.0 * np.pi * months / 12.0)
    t_month_seasonal = t_annual[None, :] + cos_wave
    res2 = surface.surface_corrections_monthly_cells(t_annual, t_month_seasonal, 0.0)
    check("сезонный cos -> a_season == A",
          bool(np.allclose(res2["a_season"], A)))
    # фаза не меняется: разность t_month - t_sfc равна исходному cos
    diff = res2["t_month"] - res2["t_sfc"][None, :]
    check("сезонный cos -> фаза/форма сохранены",
          bool(np.allclose(diff, cos_wave)))

    # --- 3. Высота > 0 понижает annual и monthly на lapse*h ---
    h = np.array([0.0, 100.0, 500.0, 1000.0, 2000.0, 3000.0, -100.0])[:N]
    lapse = 6.5
    res3 = surface.surface_corrections_monthly_cells(t_annual, t_month_const, h,
                                                    lapse_k_per_km=lapse)
    corr = (lapse * 1.0e-3) * np.maximum(h, 0.0)
    check("h>0: t_sfc = t_annual - lapse*1e-3*max(0,h)",
          bool(np.allclose(res3["t_sfc"], t_annual - corr)))
    check("h>0: t_month понижен на ту же поправку",
          bool(np.allclose(res3["t_month"], t_month_const - corr[None, :])))
    # height<0/0 не поднимает
    res4 = surface.surface_corrections_monthly_cells(t_annual, t_month_const, -500.0)
    check("height<0: нет поправки (max(0,h))",
          bool(np.allclose(res4["t_sfc"], t_annual)))
    check("height=0: нет поправки",
          bool(np.allclose(
              surface.surface_corrections_monthly_cells(
                  t_annual, t_month_const, 0.0)["t_sfc"], t_annual)))

    # --- 4. Ошибки форм / NaN / inf / lapse ---
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual.reshape(1, -1), t_month_const, 0.0), "t_annual 2D -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const.T, 0.0), "t_month (N,12) -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, np.broadcast_to(t_annual, (11, N)).copy(), 0.0),
        "t_month 11 месяцев -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, np.zeros(N + 1)), "height форма -> ValueError")
    nan_arr = t_annual.copy(); nan_arr[0] = float("nan")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        nan_arr, t_month_const, 0.0), "NaN в t_annual -> ValueError")
    inf_arr = t_month_const.copy(); inf_arr[0, 0] = float("inf")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, inf_arr, 0.0), "inf в t_month -> ValueError")
    nan_h = np.zeros(N); nan_h[1] = float("nan")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, nan_h), "NaN в height -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, 0.0, lapse_k_per_km=0.0), "lapse=0 -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, 0.0, lapse_k_per_km=-1.0), "lapse<0 -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, 0.0, lapse_k_per_km=float("nan")),
        "lapse NaN -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_cells(
        t_annual, t_month_const, 0.0, lapse_k_per_km=float("inf")),
        "lapse inf -> ValueError")

    # --- 5. Mesh-обёртка: fake mesh с n_cells / cells, и build_mesh freq=4 ---
    class FakeMeshN:
        def __init__(self, n):
            self.n_cells = n

    class FakeMeshCells:
        def __init__(self, n):
            self.cells = list(range(n))

    for Fake in (FakeMeshN, FakeMeshCells):
        fm = Fake(N)
        resm = surface.surface_corrections_monthly_mesh(
            fm, t_annual, t_month_const, h, lapse_k_per_km=lapse)
        res_ref = surface.surface_corrections_monthly_cells(
            t_annual, t_month_const, h, lapse_k_per_km=lapse)
        check(f"mesh ({Fake.__name__}) == cells",
              all(np.array_equal(resm[k], res_ref[k]) for k in resm)
              and set(resm.keys()) == {"t_sfc", "t_month", "a_season"})

    m = mesh_mod.build_mesh(freq=4, refine_levels=0)
    n_m = m.n_cells
    t_a = np.broadcast_to(t_annual.mean(), (n_m,)).astype(np.float64).copy()
    t_mc = np.broadcast_to(t_a, (12, n_m)).copy()
    h_m = np.full(n_m, 100.0)
    resc = surface.surface_corrections_monthly_cells(t_a, t_mc, h_m)
    resm2 = surface.surface_corrections_monthly_mesh(m, t_a, t_mc, h_m)
    check("build_mesh freq=4: mesh == cells",
          all(np.array_equal(resc[k], resm2[k]) for k in resc))
    # len mismatch
    assert_value_error(lambda: surface.surface_corrections_monthly_mesh(
        m, t_a[:-1], t_mc, h_m), "mesh: len(t_annual) mismatch -> ValueError")
    assert_value_error(lambda: surface.surface_corrections_monthly_mesh(
        m, t_a, t_mc[:, :-1] if False else np.zeros((12, n_m - 1)),
        h_m), "mesh: t_month shape mismatch -> ValueError")
    # fake mesh no attrs
    class EmptyMesh:
        pass
    assert_value_error(lambda: surface.surface_corrections_monthly_mesh(
        EmptyMesh(), t_a, t_mc, h_m), "mesh без n_cells/cells -> ValueError")

    # --- 6. Старые функции не вызываются ---
    orig_cells = surface.surface_corrections_cells
    orig_mesh = surface.surface_corrections_mesh

    def boom(*a, **k):
        raise RuntimeError("old function called")

    surface.surface_corrections_cells = boom
    surface.surface_corrections_mesh = boom
    try:
        r = surface.surface_corrections_monthly_cells(t_annual, t_month_const, 0.0)
        r2 = surface.surface_corrections_monthly_mesh(
            FakeMeshN(N), t_annual, t_month_const, 0.0)
        check("старые функции не вызываются", True)
    except RuntimeError as exc:
        check("старые функции не вызываются", False, str(exc))
    finally:
        surface.surface_corrections_cells = orig_cells
        surface.surface_corrections_mesh = orig_mesh

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
