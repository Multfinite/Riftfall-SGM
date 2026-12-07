#!/usr/bin/env python3
"""Проверки стадии INSOLATION (Спека Г §7.1): формулы, баланс, крайние случаи.

Ключевые проверки §10:
- годовая средняя по планете равна S0/4 с точностью 0,1 %;
- наклон 0° и 90°, приливный захват, S0 = 0,4·S0: нет NaN, диапазон разумный;
- эксцентриситет модулирует S0 по формуле S0 → S0/(1 − e·cos λs)².

Запуск: python tests/test_climate_insolation.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

# Консоль Windows может быть cp1251: греческие и математические символы
# не входят в неё, поэтому stdout переводим на UTF-8 с заменой.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import insolation  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


LAT = np.linspace(89.5, -89.5, 180)  # центры ячеек 1°, с севера на юг, как в репо
LON = np.linspace(-179.0, 179.0, 360)


def main() -> int:
    s0 = insolation.S0_DEFAULT

    # --- 1. Годовая средняя по планете = S0/4 ± 0,1 % (проверка §7.1/§10) ---
    for tilt in (0.0, 23.44, 45.0, 90.0):
        annual = insolation.annual_mean_flux(LAT, tilt, s0)
        mean = insolation.area_mean_zonal(annual, LAT)
        ok = abs(mean - s0 / 4.0) <= 0.001 * s0 / 4.0
        check(f"годовая средняя планеты = S0/4 ±0,1 % (наклон {tilt}°)",
              ok, f"{mean:.4f} Вт/м², цель {s0 / 4:.4f}")

    # --- 2. Наклон 0°: зональное значение аналитично S0·cosφ/π, все месяцы равны ---
    monthly = insolation.monthly_mean_flux(LAT, 0.0, s0)
    expected = s0 * np.cos(np.radians(LAT)) / math.pi
    err = np.max(np.abs(monthly - expected[None, :]))
    check("наклон 0°: месячная инсоляция = S0·cosφ/π", err < 1e-6 * s0,
          f"max |Δ| = {err:.3g}")
    check("наклон 0°: все 12 месяцев совпадают (сезонности нет)",
          np.all(monthly == monthly[0]))

    # --- 3. Наклон 90°: без NaN, диапазон [0, S0], годовой баланс S0/4 ---
    annual90 = insolation.annual_mean_flux(LAT, 90.0, s0)
    check("наклон 90°: нет NaN", not np.isnan(annual90).any())
    check("наклон 90°: значения в [0, S0]",
          float(annual90.min()) >= -1e-9 and float(annual90.max()) <= s0 + 1e-9,
          f"[{annual90.min():.3f}, {annual90.max():.3f}]")
    mean90 = insolation.area_mean_zonal(annual90, LAT)
    check("наклон 90°: годовая средняя = S0/4 ±0,1 %",
          abs(mean90 - s0 / 4.0) <= 0.001 * s0 / 4.0, f"{mean90:.4f}")

    # --- 4. Полюс: полярный день/ночь по знаку склонения ---
    polar_day = insolation.daily_mean_flux(90.0, 90.0, 23.44, s0)   # δ>0, север
    polar_night = insolation.daily_mean_flux(90.0, 270.0, 23.44, s0)
    expect_day = s0 * math.sin(math.radians(23.44))
    check("полюс в полярный день: S̄ = S0·sin δ", abs(polar_day - expect_day) < 1e-6,
          f"{polar_day:.4f} против {expect_day:.4f}")
    check("полюс в полярную ночь: S̄ = 0", abs(polar_night) < 1e-9,
          f"{polar_night:.3g}")

    # --- 5. Приливный захват: точка светила = S0, антисветило = 0, формула ---
    # Координаты сетки включают подсветилу, антисветилу и пробные точки точно:
    # иначе проверка упирается в центры ячеек, а не в формулу.
    lat_tl = np.array([45.0, 15.0, 0.0, -15.0, -45.0])
    lon_tl = np.array([30.0, 100.0, -150.0, 0.0])
    grid = insolation.tidal_locked_grid(lat_tl, lon_tl, phi0_deg=15.0,
                                        lam0_deg=30.0, s0=s0)
    check("приливный захват: сетка без NaN", not np.isnan(grid).any())
    check("приливный захват: подсветила = S0", abs(grid[1, 0] - s0) < 1e-9,
          f"{grid[1, 0]:.6f}")
    check("приливный захват: антисветило = 0",
          abs(grid[3, 2]) < 1e-9, f"{grid[3, 2]:.3g}")
    phi, lam = 45.0, 100.0  # индексы [0, 1] — точные координаты сетки
    expected = s0 * max(0.0, math.cos(math.radians(phi - 15.0))
                        * math.cos(math.radians(lam - 30.0)))
    check("приливный захват: формула S0·max(0, cosΔφ·cosΔλ)",
          abs(grid[0, 1] - expected) < 1e-9, f"{grid[0, 1]:.4f} против {expected:.4f}")
    check("приливный захват: значения в [0, S0]",
          float(grid.min()) >= -1e-12 and float(grid.max()) <= s0 + 1e-12)

    # --- 6. S0 = 0,4·S0: нет NaN, масштаб линейный ---
    s0_small = 0.4 * s0
    annual_small = insolation.annual_mean_flux(LAT, 23.44, s0_small)
    annual_full = insolation.annual_mean_flux(LAT, 23.44, s0)
    check("S0=0,4·S0: нет NaN", not np.isnan(annual_small).any())
    check("S0=0,4·S0: масштаб линейный",
          np.max(np.abs(annual_small - 0.4 * annual_full)) < 1e-9)
    mean_small = insolation.area_mean_zonal(annual_small, LAT)
    check("S0=0,4·S0: годовая средняя = 0,4·S0/4 ±0,1 %",
          abs(mean_small - s0_small / 4.0) <= 0.001 * s0_small / 4.0, f"{mean_small:.4f}")

    # --- 7. Эксцентриситет: модуляция S0/(1 − e·cos λs)² ---
    ecc = 0.05
    annual_e = insolation.annual_mean_flux(LAT, 23.44, s0, ecc=ecc)
    check("эксцентриситет: нет NaN", not np.isnan(annual_e).any())
    # Средняя по λs модуляция = (1 − e²)^{−3/2}; проверяем годовое среднее
    # по планете с допуском 2 % (веса широтного множителя смещают оценку).
    mean_e = insolation.area_mean_zonal(annual_e, LAT)
    expected_e = (s0 / 4.0) / (1.0 - ecc * ecc) ** 1.5
    check("эксцентриситет: годовая средняя ≈ (S0/4)·(1 − e²)^{−3/2} ±2 %",
          abs(mean_e - expected_e) <= 0.02 * expected_e,
          f"{mean_e:.4f} против {expected_e:.4f}")
    # Точечная проверка формулы: перигелий (λs=0) усиливает, афелий (λs=180) ослабляет.
    daily_peri = insolation.daily_mean_flux(0.0, 0.0, 0.0, s0, ecc=ecc)
    daily_apo = insolation.daily_mean_flux(0.0, 180.0, 0.0, s0, ecc=ecc)
    factor_peri = daily_peri / (s0 / math.pi)
    factor_apo = daily_apo / (s0 / math.pi)
    check("эксцентриситет: перигелий 1/(1−e)², афелий 1/(1+e)²",
          abs(factor_peri - 1.0 / (1.0 - ecc) ** 2) < 1e-9
          and abs(factor_apo - 1.0 / (1.0 + ecc) ** 2) < 1e-9,
          f"{factor_peri:.6f} / {factor_apo:.6f}")

    # --- 8. Полная сетка по месяцам: форма, без NaN ---
    grid12 = insolation.monthly_grid(LAT, LON, 23.44, s0)
    check("monthly_grid: форма (12, ny, nx)", grid12.shape == (12, len(LAT), len(LON)),
          str(grid12.shape))
    check("monthly_grid: нет NaN", not np.isnan(grid12).any())
    check("monthly_grid: значения в [0, S0]",
          float(grid12.min()) >= -1e-9 and float(grid12.max()) <= s0 + 1e-9)

    # --- 9. Детерминизм: два вызова побитово равны ---
    check("детерминизм: два прогона побитово равны",
          np.array_equal(grid12, insolation.monthly_grid(LAT, LON, 23.44, s0)))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
