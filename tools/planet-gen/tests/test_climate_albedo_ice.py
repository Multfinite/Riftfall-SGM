#!/usr/bin/env python3
"""Тесты ice_fraction в ALBEDO (P4, orbit-seasons-sea-ice).

Проверяет необязательный ice_fraction:
- None == прежнее поведение (1:1);
- вода: ice_fraction=0 -> ocean_albedo, =1 -> ice_albedo, промежуточное между;
- суша игнорирует ice_fraction (остается T-сигмоида);
- валидация: несовпадение формы / NaN / inf -> ValueError;
  значения вне [0,1] клипаются к [0,1] (по решению P4);
- albedo_mesh/albedo_cells/albedo_grid пробрасывают ice_fraction;
- детерминизм.

Запуск: python tests/test_climate_albedo_ice.py
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def expect_raises(name: str, exc_type: type[Exception], fn, *args, **kwargs) -> None:
    try:
        fn(*args, **kwargs)
    except Exception as exc:  # noqa: BLE001
        check(name, isinstance(exc, exc_type), f"{type(exc).__name__}: {exc}")
        return
    check(name, False, "исключение не выброшено")


def main() -> int:
    # --- 1. ice_fraction=None совпадает с прежним результатом (1:1) ---
    rng = np.linspace(-30.0, 30.0, 12).reshape(3, 4)
    water = np.array([[True, False, True, False],
                      [False, True, False, True],
                      [True, True, False, False]])
    land = 0.2
    for cloud in (0.0, 0.5, 1.0):
        old = albedo.albedo_grid(rng, water, land_albedo=land, cloudiness=cloud)
        new = albedo.albedo_grid(rng, water, land_albedo=land, cloudiness=cloud,
                                 ice_fraction=None)
        check(f"None == прежнее (cloud={cloud})", np.array_equal(old, new))

    old_s = albedo.surface_albedo(rng, water, land)
    new_s = albedo.surface_albedo(rng, water, land, ice_fraction=None)
    check("surface_albedo None == прежнее", np.array_equal(old_s, new_s))

    # --- 2. Вода: ice_fraction=0 -> ocean_albedo, =1 -> ice_albedo ---
    temps = np.array([[10.0, 10.0, 10.0, 10.0]])  # тёплая вода, без T-льда
    wmask = np.ones_like(temps, dtype=bool)
    a0 = albedo.surface_albedo(temps, wmask, ice_fraction=np.zeros_like(temps))
    a1 = albedo.surface_albedo(temps, wmask, ice_fraction=np.ones_like(temps))
    check("вода ice_fraction=0 -> ocean_albedo",
          np.allclose(a0, albedo.ALBEDO_OCEAN), f"{a0}")
    check("вода ice_fraction=1 -> ice_albedo",
          np.allclose(a1, albedo.ALBEDO_ICE), f"{a1}")

    # холодная вода: без ice_fraction была бы почти ледяной, но ice_fraction=0 принудительно открытая
    cold = np.full((2, 3), -20.0)
    wmask2 = np.ones_like(cold, dtype=bool)
    a_cold_default = albedo.surface_albedo(cold, wmask2)
    a_cold_open = albedo.surface_albedo(cold, wmask2, ice_fraction=np.zeros_like(cold))
    check("холодная вода default -> почти лёд",
          float(a_cold_default.min()) > albedo.ALBEDO_OCEAN + 0.4,
          f"min={a_cold_default.min():.4f}")
    check("холодная вода ice_fraction=0 -> ocean_albedo (переопределяет T)",
          np.allclose(a_cold_open, albedo.ALBEDO_OCEAN), f"{a_cold_open}")

    # --- 3. Промежуточное значение между ocean и ice ---
    mid = np.full((1, 5), 0.4)
    a_mid = albedo.surface_albedo(np.full((1, 5), 5.0), np.ones((1, 5), bool),
                                  ice_fraction=mid)
    expected = albedo.ALBEDO_OCEAN + (albedo.ALBEDO_ICE - albedo.ALBEDO_OCEAN) * 0.4
    check("вода ice_fraction=0.4 -> линейная смесь",
          np.allclose(a_mid, expected), f"got={a_mid[0,0]:.6f} expected={expected:.6f}")
    check("промежуточное между ocean и ice",
          float(a_mid.min()) > albedo.ALBEDO_OCEAN and float(a_mid.max()) < albedo.ALBEDO_ICE,
          f"{a_mid[0,0]:.6f}")

    # --- 4. Суша игнорирует ice_fraction (как раньше) ---
    t_land = np.array([[20.0, 0.0, -10.0, 5.0]])
    land_mask = np.zeros_like(t_land, dtype=bool)
    a_land_old = albedo.surface_albedo(t_land, land_mask, land_albedo=0.2)
    for frac in (0.0, 0.5, 1.0):
        a_land_new = albedo.surface_albedo(t_land, land_mask, land_albedo=0.2,
                                           ice_fraction=np.full_like(t_land, frac))
        check(f"суша игнорирует ice_fraction={frac}",
              np.allclose(a_land_old, a_land_new),
              f"maxdiff={float(np.max(np.abs(a_land_old-a_land_new))):.3g}")

    # --- 5. Смешанная вода/суша: только вода использует ice_fraction ---
    t_mix = np.array([[5.0, 5.0]])
    mask_mix = np.array([[True, False]])  # вода, суша
    ice_mix = np.array([[1.0, 1.0]])
    a_mix = albedo.surface_albedo(t_mix, mask_mix, land_albedo=0.16, ice_fraction=ice_mix)
    # вода -> ice_albedo, суша -> land T-сигмоида (тёплая, почти land_albedo)
    check("смешанная: вода по ice_fraction=1",
          abs(float(a_mix[0, 0]) - albedo.ALBEDO_ICE) < 1e-9,
          f"{a_mix[0,0]:.6f}")
    land_ref = albedo.surface_albedo(t_mix[:, 1:], mask_mix[:, 1:], land_albedo=0.16)
    check("смешанная: суша не по ice_fraction, а по T",
          abs(float(a_mix[0, 1]) - float(land_ref[0, 0])) < 1e-9,
          f"{a_mix[0,1]:.6f} ref={land_ref[0,0]:.6f}")

    # --- 6. Валидация: форма, NaN, inf ---
    expect_raises("несовпадение формы -> ValueError", ValueError,
                  albedo.surface_albedo, np.zeros((2, 3)), np.zeros((2, 3), bool),
                  ice_fraction=np.zeros((2, 2)))
    bad_nan = np.zeros((2, 3))
    bad_nan[0, 1] = np.nan
    expect_raises("NaN в ice_fraction -> ValueError", ValueError,
                  albedo.surface_albedo, np.zeros((2, 3)), np.zeros((2, 3), bool),
                  ice_fraction=bad_nan)
    bad_inf = np.zeros((2, 3))
    bad_inf[1, 2] = np.inf
    expect_raises("inf в ice_fraction -> ValueError", ValueError,
                  albedo.surface_albedo, np.zeros((2, 3)), np.zeros((2, 3), bool),
                  ice_fraction=bad_inf)

    # --- 7. Отрицательные/ >1 значения: клип к [0,1] (зафиксированное решение P4) ---
    temps_w = np.array([[5.0, 5.0, 5.0]])
    water_w = np.ones_like(temps_w, dtype=bool)
    ice_out = np.array([[-0.5, 0.3, 2.0]])
    a_out = albedo.surface_albedo(temps_w, water_w, ice_fraction=ice_out)
    a_ref = albedo.surface_albedo(temps_w, water_w, ice_fraction=np.array([[0.0, 0.3, 1.0]]))
    check("вне [0,1] клипается (отриц/ >1)", np.allclose(a_out, a_ref),
          f"got={a_out} ref={a_ref}")

    # --- 8. albedo_cells пробрасывает ice_fraction ---
    # мини-граф: 4 ячейки в кольце
    neighbors = [[1, 3], [0, 2], [1, 3], [2, 0]]
    t_cells = np.array([10.0, 10.0, 10.0, 10.0])
    w_cells = np.array([True, True, False, True])
    ice_cells = np.array([1.0, 0.0, 0.0, 0.5])
    a_cells = albedo.albedo_cells(t_cells, w_cells, cloudiness=0.0, smooth=False,
                                  neighbors=neighbors, ice_fraction=ice_cells)
    # без сглаживания и облачности = surface_albedo
    a_ref_cells = albedo.surface_albedo(t_cells, w_cells, ice_fraction=ice_cells)
    check("albedo_cells пробрасывает ice_fraction (smooth=False, c=0)",
          np.allclose(a_cells, a_ref_cells), f"maxdiff={float(np.max(np.abs(a_cells-a_ref_cells))):.3g}")
    # с сглаживанием тоже работает и детерминирован
    a_cells_sm = albedo.albedo_cells(t_cells, w_cells, cloudiness=0.5, smooth=True,
                                     neighbors=neighbors, ice_fraction=ice_cells)
    a_cells_sm2 = albedo.albedo_cells(t_cells, w_cells, cloudiness=0.5, smooth=True,
                                      neighbors=neighbors, ice_fraction=ice_cells)
    check("albedo_cells с ice_fraction детерминирован", np.array_equal(a_cells_sm, a_cells_sm2))
    check("albedo_cells результат конечный и в диапазоне",
          np.all(np.isfinite(a_cells_sm)) and float(a_cells_sm.min()) >= 0.06 - 1e-9
          and float(a_cells_sm.max()) <= 0.62 + 1e-9,
          f"[{a_cells_sm.min():.4f}, {a_cells_sm.max():.4f}]")

    # --- 9. albedo_mesh пробрасывает ice_fraction ---
    class _Cell:
        def __init__(self, neighbors):
            self.neighbors = neighbors

    class _Mesh:
        def __init__(self, neighbors):
            self.cells = [_Cell(n) for n in neighbors]

    mesh = _Mesh(neighbors)
    a_mesh = albedo.albedo_mesh(mesh, t_cells, w_cells, cloudiness=0.0, smooth=False,
                                ice_fraction=ice_cells)
    check("albedo_mesh пробрасывает ice_fraction",
          np.allclose(a_mesh, a_ref_cells),
          f"maxdiff={float(np.max(np.abs(a_mesh-a_ref_cells))):.3g}")
    # None == прежнее
    a_mesh_none = albedo.albedo_mesh(mesh, t_cells, w_cells, cloudiness=0.5, smooth=True,
                                     ice_fraction=None)
    a_mesh_old = albedo.albedo_mesh(mesh, t_cells, w_cells, cloudiness=0.5, smooth=True)
    check("albedo_mesh ice_fraction=None == прежнее", np.array_equal(a_mesh_none, a_mesh_old))

    # --- 10. albedo_grid пробрасывает ice_fraction ---
    g_t = np.full((4, 6), 8.0)
    g_w = np.ones((4, 6), dtype=bool)
    g_ice = np.zeros((4, 6))
    g_ice[:, :3] = 1.0
    a_grid = albedo.albedo_grid(g_t, g_w, cloudiness=0.0, smooth=False, ice_fraction=g_ice)
    a_grid_ref = albedo.surface_albedo(g_t, g_w, ice_fraction=g_ice)
    check("albedo_grid пробрасывает ice_fraction (smooth=False,c=0)",
          np.allclose(a_grid, a_grid_ref),
          f"maxdiff={float(np.max(np.abs(a_grid-a_grid_ref))):.3g}")
    # детерминизм
    a_grid2 = albedo.albedo_grid(g_t, g_w, cloudiness=0.3, smooth=True, ice_fraction=g_ice)
    a_grid3 = albedo.albedo_grid(g_t, g_w, cloudiness=0.3, smooth=True, ice_fraction=g_ice)
    check("albedo_grid детерминизм с ice_fraction", np.array_equal(a_grid2, a_grid3))
    # None == прежнее
    check("albedo_grid ice_fraction=None == прежнее",
          np.array_equal(albedo.albedo_grid(g_t, g_w, cloudiness=0.3, smooth=True, ice_fraction=None),
                         albedo.albedo_grid(g_t, g_w, cloudiness=0.3, smooth=True)))

    # --- 11. Форма ice_fraction проверяется и в обёртках (через surface_albedo) ---
    expect_raises("albedo_cells: плохая форма ice_fraction -> ValueError", ValueError,
                  albedo.albedo_cells, t_cells, w_cells, smooth=False,
                  neighbors=neighbors, ice_fraction=np.zeros((2, 2)))
    bad_nan_grid = np.zeros_like(g_t)
    bad_nan_grid[1, 1] = np.nan
    expect_raises("albedo_grid: NaN ice_fraction -> ValueError", ValueError,
                  albedo.albedo_grid, g_t, g_w, ice_fraction=bad_nan_grid)
    bad_inf_grid = np.zeros_like(g_t)
    bad_inf_grid[0, 0] = np.inf
    expect_raises("albedo_grid: inf ice_fraction -> ValueError", ValueError,
                  albedo.albedo_grid, g_t, g_w, ice_fraction=bad_inf_grid)

    # --- 12. Детерминизм surface_albedo с ice_fraction ---
    a_det1 = albedo.surface_albedo(t_mix, mask_mix, land_albedo=0.16, ice_fraction=ice_mix)
    a_det2 = albedo.surface_albedo(t_mix, mask_mix, land_albedo=0.16, ice_fraction=ice_mix)
    check("surface_albedo детерминизм с ice_fraction", np.array_equal(a_det1, a_det2))

    print()
    print(f"FAILURES={FAILURES}")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())

