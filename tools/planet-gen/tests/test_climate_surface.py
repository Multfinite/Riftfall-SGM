#!/usr/bin/env python3
"""Проверки стадии SURFACE_CORRECTIONS (Спека Г §7.4).

Ключевые проверки §10:
- п.4: средняя T убывает с высотой, наклон в пределах 4…8 K/км
  (Γ = 6,5 K/км — внутри диапазона);
- п.6: экватор теплее полюсов на 25…45 K на реалистичном синтетическом
  входе insolation → albedo → ebalance;
- п.3: непрерывность на завороте по долготе < 0,5 K;
- детерминизм: два прогона побитово равны; NaN-стражи;
- формулы §7.4: поправка Γ·max(0, h), f_c, A_season, месячные срезы
  с фазой по полушарию; расстояние до берега на торе (заворот).

Реалистичный вход [Г]: эталонная проба «суша без океана» (§10), альбедо
первой итерации конвейера (§7.2/§7.10: лёд-связь замыкается на втором
проходе, для проверки поясов берётся первый), land_albedo = 0,30 —
верхняя граница допустимого диапазона §7.2 «0,10…0,30 по биому».
На этой конфигурации контраст экватор—полюс ≈ 40,6 K — внутри 25…45 K
(на смешанном океан/суша входе лёд-связь на грубой сетке даёт 56…64 K).

Запуск: python tests/test_climate_surface.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

# Консоль Windows может быть cp1251: математические символы не входят в неё.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo, ebalance, insolation, surface  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


# Сетка 72×36 (шаг 5°, отношение 2:1, §2.6), центры ячеек с севера на юг.
NY, NX = 36, 72
LAT = np.linspace(90.0 - 0.5 * 180.0 / NY, -90.0 + 0.5 * 180.0 / NY, NY)
LON = np.linspace(-180.0 + 0.5 * 360.0 / NX, 180.0 - 0.5 * 360.0 / NX, NX)
R_EARTH = ebalance.EARTH_RADIUS_M


def p2_of_sin_lat() -> np.ndarray:
    x = np.sin(np.radians(LAT))
    return 0.5 * (3.0 * x * x - 1.0)


def zonal_mean(field: np.ndarray) -> np.ndarray:
    return np.asarray(field, dtype=float).mean(axis=1)


def realistic_temperature_all_land() -> np.ndarray:
    """Годовая T стадии ENERGY_BALANCE на реалистичном входе (§7.1–7.3).

    См. докстринг модуля: проба «суша без океана», альбедо первой
    итерации, land_albedo = 0,30 [Г].
    """
    flux = np.broadcast_to(
        insolation.annual_mean_flux(LAT, 23.44)[:, None], (NY, NX)).copy()
    land = np.zeros((NY, NX), dtype=bool)
    seed = (25.0 - 20.0 * p2_of_sin_lat())[:, None] + np.zeros((NY, NX))
    alpha = albedo.albedo_grid(seed, land, land_albedo=0.30)
    return ebalance.energy_balance(flux, alpha, land, LAT)


def smooth_mountains_m(height_m: float) -> np.ndarray:
    """Гладкое периодическое по долготе поле высот (гауссов хребет)."""
    phi = np.radians(LAT)[:, None]
    lam = np.radians(LON)[None, :]
    dlam = (lam - np.radians(90.0) + np.pi) % (2.0 * np.pi) - np.pi
    bump = np.exp(-(np.degrees(dlam) ** 2 + np.degrees(phi) ** 2)
                  / (2.0 * 15.0 ** 2))
    return height_m * bump


def main() -> int:
    t_real = realistic_temperature_all_land()

    # --- 0. Формула §7.4: T_sfc = T − Γ·max(0, h), Γ = 6,5 K/км ---
    h = smooth_mountains_m(3000.0)
    res = surface.surface_corrections(t_real, h, np.zeros((NY, NX), bool), LAT)
    t_sfc = res["t_sfc"]
    expect = t_real - 6.5e-3 * np.maximum(h, 0.0)
    err = float(np.max(np.abs(t_sfc - expect)))
    check("формула: T_sfc = T − 6,5·max(0,h)/1000 (max|Δ| < 1e-12)",
          err < 1e-12, f"max |Δ| = {err:.3g}")
    check("форма выхода t_sfc (ny, nx)", t_sfc.shape == (NY, NX), str(t_sfc.shape))
    check("без NaN/inf", bool(np.all(np.isfinite(t_sfc))))

    # --- 1. Проверка 4: наклон средней T по высоте в пределах 4…8 K/км ---
    res0 = surface.surface_corrections(
        t_real, np.zeros((NY, NX)), np.zeros((NY, NX), bool), LAT)
    d_mean = float(res["t_sfc"].mean() - res0["t_sfc"].mean())
    h_mean_km = float(np.maximum(h, 0.0).mean()) / 1000.0
    slope = d_mean / h_mean_km  # K/км, ожидание −6,5
    check("проверка 4: средняя T убывает с h (наклон < 0)",
          slope < 0.0, f"наклон {slope:.2f} K/км")
    check("проверка 4: наклон в пределах 4…8 K/км",
          4.0 <= abs(slope) <= 8.0, f"|наклон| = {abs(slope):.2f} K/км")
    # Точечная регрессия на приподнятых ячейках: наклон ровно Γ.
    mask_up = h > 500.0
    dh = float(h[mask_up].mean()) / 1000.0
    slope_cells = (float(res["t_sfc"][mask_up].mean())
                   - float(res0["t_sfc"][mask_up].mean())) / dh
    check("проверка 4: наклон на приподнятых ячейках = −6,5 ± 0,05 K/км",
          abs(slope_cells + 6.5) < 0.05, f"наклон {slope_cells:.3f} K/км")

    # --- 2. Проверка 6: экватор теплее полюсов на 25…45 K ---
    zm = zonal_mean(res0["t_sfc"])
    d_ep = float(zm[NY // 2] - 0.5 * (zm[0] + zm[-1]))
    check("проверка 6: экватор теплее полюсов на 25…45 K",
          25.0 <= d_ep <= 45.0, f"Δ = {d_ep:.2f} K")

    # --- 3. f_c и A_season: формулы §7.4 ---
    # Океан везде: d_coast = 0 → f_c = 0,25 → A = 1,5 + 16,5·0,25 = 5,625.
    ocean = np.ones((NY, NX), dtype=bool)
    res_ocean = surface.surface_corrections(t_real, h, ocean, LAT)
    a_exp = surface.A_OCEAN_K + (surface.A_LAND_K - surface.A_OCEAN_K) * 0.25
    check("океан везде: f_c = 0,25, A_season = 5,625",
          abs(float(res_ocean["a_season"][0, 0]) - a_exp) < 1e-12,
          f"A = {res_ocean['a_season'][0, 0]:.4f}")
    # Суша без воды: d_coast → ∞ (обрезается на 1500 км) → f_c = 1 → A = 18.
    res_land = surface.surface_corrections(
        t_real, h, np.zeros((NY, NX), bool), LAT)
    check("суша везде (воды нет): f_c = 1, A_season = A_land = 18",
          abs(float(res_land["a_season"].mean()) - surface.A_LAND_K) < 1e-12,
          f"A = {res_land['a_season'].mean():.4f}")
    # Монотонность f_c по расстоянию и насыщение на 1500 км: маска с берегом
    # (океан |lon| < 90°, суша вне), берега на столбцах 53/54 и 71/0.
    water_band = np.broadcast_to((np.abs(LON) < 90.0)[None, :], (NY, NX)).copy()
    res_band = surface.surface_corrections(t_real, h, water_band, LAT)
    f_c = res_band["f_c"]
    inland = f_c[NY // 2, 54:63]  # от восточного берега вглубь континента
    check("f_c монотонно растет с удалением от воды",
          bool(np.all(np.diff(inland) >= -1e-12)),
          f"f_c = {np.round(inland, 3)}")
    check("f_c у берега = 0,25, в глубине континента = 1",
          abs(float(f_c[NY // 2, 35]) - 0.25) < 1e-12
          and abs(float(f_c[NY // 2, 8]) - 1.0) < 1e-12,
          f"f_c(океан) = {f_c[NY // 2, 35]:.4f}, f_c(глубь) = {f_c[NY // 2, 8]:.4f}")
    check("f_c в границах [0,25; 1]",
          float(f_c.min()) >= 0.25 - 1e-12 and float(f_c.max()) <= 1.0 + 1e-12,
          f"[{f_c.min():.4f}, {f_c.max():.4f}]")
    a = res["a_season"]
    check("A_season в границах [A_ocean; A_land]",
          float(a.min()) >= surface.A_OCEAN_K - 1e-12
          and float(a.max()) <= surface.A_LAND_K + 1e-12,
          f"[{a.min():.3f}, {a.max():.3f}]")

    # --- 4. Расстояние до берега на торе: точные соседние ячейки, заворот ---
    # dx ≠ dy (на сетке 2:1 они равны, поэтому для различения осей заданы
    # явно: шаг по долготе 100 км, по широте 250 км).
    water_one = np.zeros((NY, NX), dtype=bool)
    water_one[NY // 2, NX // 2] = True
    dx_km, dy_km = 100.0, 250.0
    d = surface.coast_distance_km(
        water_one, dx_km, dy_km, max_km=surface.COAST_SCALE_KM)
    i, j = NY // 2, NX // 2
    check("берег: сосед по широте = dy", abs(d[i - 1, j] - dy_km) < 1e-9,
          f"{d[i - 1, j]:.3f} против {dy_km:.3f} км")
    check("берег: сосед по долготе = dx", abs(d[i, j + 1] - dx_km) < 1e-9,
          f"{d[i, j + 1]:.3f} против {dx_km:.3f} км")
    diag = math.hypot(dx_km, dy_km)
    check("берег: диагональный сосед = sqrt(dx²+dy²)",
          abs(d[i - 1, j + 1] - diag) < 1e-9, f"{d[i - 1, j + 1]:.3f} км")
    far = d[0, 0]
    check("берег: далёкая ячейка дальше 1500 км → f_c = 1",
          far >= surface.COAST_SCALE_KM
          and surface.seasonality_fraction(np.array([far]))[0] >= 1.0,
          f"d = {far:.0f} км")
    # Заворот по долготе: вода в последнем столбце, суша в первом.
    water_edge = np.zeros((NY, NX), dtype=bool)
    water_edge[:, NX - 1] = True
    d_edge = surface.coast_distance_km(
        water_edge, dx_km, dy_km, max_km=surface.COAST_SCALE_KM)
    check("берег: заворот по долготе (столбец 0 рядом с водой)",
          abs(d_edge[NY // 2, 0] - dx_km) < 1e-9,
          f"{d_edge[NY // 2, 0]:.3f} против {dx_km:.3f} км")

    # --- 5. Месячные срезы: 12 значений, фаза по полушарию, амплитуда ---
    t_month = res["t_month"]
    check("месячные срезы: форма (12, ny, nx)",
          t_month.shape == (12, NY, NX), str(t_month.shape))
    # Северная строка: максимум в месяце m0_north, южная — в m0_south.
    m_north = int(np.argmax(t_month[:, 4, :].mean(axis=1)))
    m_south = int(np.argmax(t_month[:, NY - 5, :].mean(axis=1)))
    check("фаза: северный максимум в месяце m0_north",
          m_north == int(surface.MONTH0_NORTH), f"m = {m_north}")
    check("фаза: южный максимум в месяце m0_south",
          m_south == int(surface.MONTH0_SOUTH), f"m = {m_south}")
    # Полуамплитуда хода = A_season ((max−min)/2 косинусного хода);
    # сравнение в одном столбце — пространственный разброс не смешивается.
    row = 10
    half_amp = float((t_month[:, row, 0].max()
                      - t_month[:, row, 0].min()) / 2.0)
    check("амплитуда месячного хода = A_season",
          abs(half_amp - float(a[row, 0])) < 1e-9,
          f"{half_amp:.3f} против {a[row, 0]:.3f} K")
    # Среднее по 12 месяцам = T_sfc (косинусный ход симметричен).
    dev = float(np.max(np.abs(t_month.mean(axis=0) - t_sfc)))
    check("среднее по месяцам = T_sfc", dev < 1e-9, f"max |Δ| = {dev:.3g}")

    # --- 6. Проверка 3: непрерывность на завороте по долготе < 0,5 K ---
    wrap = float(np.max(np.abs(t_sfc[:, 0] - t_sfc[:, NX - 1])))
    check("проверка 3: T_sfc непрерывна на завороте < 0,5 K",
          wrap < 0.5, f"max |Δ| = {wrap:.3g} K")

    # --- 7. Детерминизм и NaN-стражи ---
    res2 = surface.surface_corrections(t_real, h, np.zeros((NY, NX), bool), LAT)
    det = all(np.array_equal(res[k], res2[k])
              for k in ("t_sfc", "a_season", "f_c", "d_coast_km", "t_month"))
    check("детерминизм: два прогона побитово равны", det)
    finite = all(np.all(np.isfinite(res[k]))
                 for k in ("t_sfc", "a_season", "f_c", "d_coast_km", "t_month"))
    check("NaN-страж: все выходы конечны", finite)
    # Высоты ниже нуля (впадины) не охлаждаются: max(0, h).
    h_deeps = smooth_mountains_m(3000.0) - 4000.0
    res_deep = surface.surface_corrections(
        t_real, h_deeps, np.zeros((NY, NX), bool), LAT)
    diff_deep = float(np.max(np.abs(res_deep["t_sfc"] - res0["t_sfc"])))
    check("отрицательные h не дают поправки (max(0, h))",
          diff_deep < 1e-12, f"max |Δ| = {diff_deep:.3g}")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
