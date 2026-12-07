#!/usr/bin/env python3
"""Проверки стадии ALBEDO (Спека Г §7.2): диапазоны, сигмоида льда, облачность.

Ключевые проверки:
- диапазон α ∈ [α_ocean, α_ice] = [0.06, 0.62];
- переход льда — сигмоида шириной 2,5 K вокруг порога, НЕ ступенька:
  соседние ячейки в зоне перехода отличаются слабо, α монотонна по T;
- пороги: морской лёд при −2 °C, континентальный при 0 °C;
- α_eff = α_sfc·(1 − c) + 0,50·c;
- сглаживание 3×3 с заворотом по долготе;
- детерминизм.

Запуск: python tests/test_climate_albedo.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

# Консоль Windows может быть cp1251: греческие и математические символы
# сообщений не входят в неё, поэтому stdout переводим на UTF-8.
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


def main() -> int:
    # --- 1. Диапазон α ∈ [0.06, 0.62], без NaN (включая α_eff с облачностью) ---
    temps = np.linspace(-40.0, 40.0, 81).reshape(9, 9)
    water = np.zeros((9, 9), dtype=bool)
    water[:, ::2] = True
    alpha = albedo.surface_albedo(temps, water)
    check("α_sfc: нет NaN", not np.isnan(alpha).any())
    check("α_sfc: диапазон [0.06, 0.62]",
          float(alpha.min()) >= 0.06 - 1e-12 and float(alpha.max()) <= 0.62 + 1e-12,
          f"[{alpha.min():.4f}, {alpha.max():.4f}]")
    for cloud in (0.0, 0.25, 0.5, 0.75, 1.0):
        alpha_eff = albedo.effective_albedo(alpha, cloud)
        check(f"α_eff (c={cloud}): диапазон [0.06, 0.62], без NaN",
              not np.isnan(alpha_eff).any()
              and float(alpha_eff.min()) >= 0.06 - 1e-12
              and float(alpha_eff.max()) <= 0.62 + 1e-12,
              f"[{alpha_eff.min():.4f}, {alpha_eff.max():.4f}]")

    # --- 2. Пороги и середина сигмоиды ---
    t_sea = np.array([[6.0, 2.0, -2.0, -6.0]])
    w_sea = np.ones_like(t_sea, dtype=bool)
    a_sea = albedo.surface_albedo(t_sea, w_sea)
    mid_sea = (albedo.ALBEDO_OCEAN + albedo.ALBEDO_ICE) / 2.0
    check("море: T = −2 °C → середина перехода (α_ocean+α_ice)/2",
          abs(a_sea[0, 2] - mid_sea) < 1e-9, f"{a_sea[0, 2]:.4f}")
    check("море: T > −2 °C → ниже середины, T < −2 °C → выше",
          a_sea[0, 1] < mid_sea and a_sea[0, 3] > mid_sea)
    # Хвосты сигмоиды (σ = 2,5 K): на ±12 K (4,8σ) от порога отклонение от
    # крайних значений < 0,005 — переход локализован вокруг T_f.
    t_tail = np.array([[10.0, -14.0]])
    a_tail = albedo.surface_albedo(t_tail, np.ones_like(t_tail, dtype=bool))
    check("море: T = +10 °C (4,8σ) → почти чистый океан 0.06",
          abs(a_tail[0, 0] - albedo.ALBEDO_OCEAN) < 0.005, f"{a_tail[0, 0]:.4f}")
    check("море: T = −14 °C (4,8σ) → почти чистый лёд 0.62",
          abs(a_tail[0, 1] - albedo.ALBEDO_ICE) < 0.005, f"{a_tail[0, 1]:.4f}")

    t_land = np.array([[6.0, 2.0, 0.0, -6.0]])
    w_land = np.zeros_like(t_land, dtype=bool)
    a_land = albedo.surface_albedo(t_land, w_land)
    mid_land = (albedo.ALBEDO_LAND_DEFAULT + albedo.ALBEDO_ICE) / 2.0
    check("суша: T = 0 °C → середина перехода (α_land+α_ice)/2",
          abs(a_land[0, 2] - mid_land) < 1e-9, f"{a_land[0, 2]:.4f}")
    check("суша: порог льда 0 °C, не −2 °C (суша тёплая того же T остаётся без льда)",
          a_land[0, 1] < mid_land and abs(a_land[0, 1] - albedo.ALBEDO_LAND_DEFAULT) > 1e-3)

    # --- 3. Сигмоида, а не ступенька: монотонность и малые соседние скачки ---
    ramp = np.arange(-6.0, 4.0 + 0.05, 0.1)  # шаг 0,1 K через зону перехода
    a_ramp = albedo.surface_albedo(ramp.reshape(1, -1), np.ones((1, ramp.size), bool))
    diffs = np.diff(a_ramp[0])
    check("сигмоида: α монотонно не растёт с T",
          bool((diffs <= 1e-12).all()), f"max роста {diffs.max():.3g}")
    max_jump = float(np.max(np.abs(diffs)))
    # Теоретический предел: (α_ice−α_ocean)/(4·σ)·ΔT ≈ 0.56/10·0.1 ≈ 0.0014.
    check("сигмоида: соседний скачок в зоне перехода мал (< 0.02)",
          max_jump < 0.02, f"max |Δα| = {max_jump:.4f}")
    width = albedo.ICE_SIGMA_K
    # Ширина: α(T_f + 2.5σ_width) почти чистая поверхность, α(T_f − …) почти лёд.
    a_edge = albedo.surface_albedo(
        np.array([[-2.0 + width, -2.0 - width]]), np.array([[True, True]]))
    check("сигмоида: на краях зоны (±σ) отклонение от крайних значений ≤ e⁻¹-доля",
          a_edge[0, 0] < albedo.ALBEDO_OCEAN + (mid_sea - albedo.ALBEDO_OCEAN)
          * math.exp(-1.0) / 0.5 + 1e-6
          and a_edge[0, 1] > albedo.ALBEDO_ICE - (albedo.ALBEDO_ICE - mid_sea)
          * math.exp(-1.0) / 0.5 - 1e-6,
          f"[{a_edge[0, 0]:.4f}, {a_edge[0, 1]:.4f}]")

    # --- 4. α_eff: формула α_sfc·(1 − c) + 0,50·c ---
    alpha_fixed = np.full((2, 2), 0.30)
    for cloud in (0.0, 0.5, 1.0):
        expected = 0.30 * (1.0 - cloud) + 0.50 * cloud
        got = albedo.effective_albedo(alpha_fixed, cloud)
        check(f"α_eff формула при c={cloud}",
              float(np.max(np.abs(got - expected))) < 1e-12, f"{got[0, 0]:.4f}")
    # Облачность по умолчанию — 0,5 (первая итерация конвейера, §7.2).
    check("α_eff: облачность по умолчанию c = 0,5",
          float(np.max(np.abs(albedo.effective_albedo(alpha_fixed)
                              - (0.30 * 0.5 + 0.50 * 0.5)))) < 1e-12)
    # Облачность может быть полем той же формы.
    cloud_grid = np.full((2, 2), 0.25)
    got = albedo.effective_albedo(alpha_fixed, cloud_grid)
    check("α_eff: облачность-поле той же формы",
          float(np.max(np.abs(got - (0.30 * 0.75 + 0.5 * 0.25)))) < 1e-12)

    # --- 5. Сглаживание 3×3: константа не меняется, пик гасится, заворот по x ---
    flat = np.full((5, 8), 0.4)
    check("3×3: константное поле не меняется",
          float(np.max(np.abs(albedo.smooth3x3(flat) - flat))) < 1e-12)
    spike = np.full((5, 8), 0.4)
    spike[2, 2] = 0.9
    smoothed = albedo.smooth3x3(spike)
    check("3×3: одиночный пик ослаблен, центр ниже пика",
          smoothed[2, 2] < 0.9 and smoothed[2, 2] > 0.4,
          f"центр {smoothed[2, 2]:.4f}")
    check("3×3: центр = среднее 3×3 соседей",
          abs(smoothed[2, 2] - (0.9 + 8 * 0.4) / 9.0) < 1e-12, f"{smoothed[2, 2]:.4f}")
    wrap = np.full((5, 8), 0.4)
    wrap[2, 0] = 0.9
    smoothed_wrap = albedo.smooth3x3(wrap)
    check("3×3: заворот по долготе — пик у x=0 сглаживает x=nx−1",
          abs(smoothed_wrap[2, -1] - (0.9 + 0.4 * 2 + 0.4) / 4.0 + 1e-12) > 0
          and smoothed_wrap[2, -1] > 0.4, f"x=nx−1: {smoothed_wrap[2, -1]:.4f}")

    # --- 6. Собранная стадия albedo_grid: без NaN, диапазон, детерминизм ---
    rng_temps = np.linspace(30.0, -30.0, 9).reshape(9, 1) * np.ones((1, 9))
    grid_a = albedo.albedo_grid(rng_temps, water)
    check("albedo_grid: нет NaN", not np.isnan(grid_a).any())
    check("albedo_grid: диапазон [0.06, 0.62]",
          float(grid_a.min()) >= 0.06 - 1e-12 and float(grid_a.max()) <= 0.62 + 1e-12)
    check("albedo_grid: два прогона побитово равны",
          np.array_equal(grid_a, albedo.albedo_grid(rng_temps, water)))

    # --- 7. Альбедо суши по биому: скаляр и поле ---
    # T = 40 °C — 16σ от порога льда: вклад сигмоиды < 1e-7.
    a_custom = albedo.surface_albedo(np.full((2, 2), 40.0), np.zeros((2, 2), bool),
                                     land_albedo=0.25)
    check("суши: land_albedo=0.25 по биому (диапазон спеки 0.10…0.30)",
          abs(a_custom[0, 0] - 0.25) < 1e-6, f"{a_custom[0, 0]:.4f}")
    check("константы спеки: α_ocean=0.06, α_ice=0.62, α_land=0.16, σ=2.5 K",
          albedo.ALBEDO_OCEAN == 0.06 and albedo.ALBEDO_ICE == 0.62
          and albedo.ALBEDO_LAND_DEFAULT == 0.16 and albedo.ICE_SIGMA_K == 2.5)

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
