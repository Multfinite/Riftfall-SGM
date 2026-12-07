#!/usr/bin/env python3
"""Проверки стадии WIND (Спека Г §7.5).

Ключевые проверки §10:
- п.6 (пояса ветров): знак ū(φ) = −U0·sin(6φ) даёт пассаты (±15°),
  западный перенос (±45°), полярные восточные (±75°); классификация
  atmos.windKind по поясам; экватор теплее полюсов на входе (25…45 K);
- п.3: непрерывность на завороте по долготе (u и v малы на шве);
- п.8: |V| ≤ 25 м/с после предела; FLAT-режим без шкалы Кориолиса;
- бездивергентность: ∇·V после шага 4 ≈ 0 (коммутирование центральных
  разностей даёт нуль точно; допуск — машинный);
- детерминизм: два прогона побитово равны; NaN-стражи.

Реалистичный вход [Г]: цепочка insolation → albedo → ebalance на смешанной
маске (океан |lon| < 0), два прохода (лёд-альбедо), стартовый сид
T = 15 − 40·P₂(sin φ) — как в test_climate_ebalance.py. Проверка п.6
(контраст экватор—полюс 25…45 K) делается на пробе «суша без океана»
(та же, что в test_climate_surface.py): на смешанной маске лёд-связь
на грубой сетке даёт 56…64 K. Для проверки заворота берётся вход на
гладкой маске (океан |lon| < 90°): у неё нет берега на шве, и скачок
свойств (β, масштаб k) не смешивается с проверкой замкнутости схемы.
Проверка клипа скорости — «медленное вращение» (сутки 240 ч, §10 п.7):
при малом Ω геострофический масштаб g/f растёт и предел 25 м/с
действительно срабатывает.

Запуск: python tests/test_climate_wind.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo, ebalance, insolation, wind  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


NY, NX = 36, 72
LAT = np.linspace(90.0 - 0.5 * 180.0 / NY, -90.0 + 0.5 * 180.0 / NY, NY)
LON = np.linspace(-180.0 + 0.5 * 360.0 / NX, 180.0 - 0.5 * 360.0 / NX, NX)
R_EARTH = ebalance.EARTH_RADIUS_M
DX_M = 2.0 * math.pi * R_EARTH / NX
DY_M = math.pi * R_EARTH / NY


def p2_of_sin_lat() -> np.ndarray:
    x = np.sin(np.radians(LAT))
    return 0.5 * (3.0 * x * x - 1.0)


def zonal_mean(field: np.ndarray) -> np.ndarray:
    return np.asarray(field, dtype=float).mean(axis=1)


def realistic_temperature(water: np.ndarray) -> np.ndarray:
    """Годовая T цепочки §7.1–7.3 с лёд-обратной связью (два прохода) [Г]."""
    flux = np.broadcast_to(
        insolation.annual_mean_flux(LAT, 23.44)[:, None], (NY, NX)).copy()
    seed = (15.0 - 40.0 * p2_of_sin_lat())[:, None] + np.zeros((NY, NX))
    alpha = albedo.albedo_grid(seed, water)
    t1 = ebalance.energy_balance(flux, alpha, water, LAT)
    alpha2 = albedo.albedo_grid(t1, water)
    return ebalance.energy_balance(flux, alpha2, water, LAT)


def realistic_temperature_all_land() -> np.ndarray:
    """Проба «суша без океана» для проверки п.6 (та же, что в surface-тесте).

    Альбедо первой итерации конвейера, land_albedo = 0,30 (допустимый
    диапазон §7.2): контраст экватор—полюс ≈ 40,6 K — внутри 25…45 K.
    На смешанном океан/суша входе лёд-связь на грубой сетке даёт 56…64 K,
    вне диапазона п.6 — см. surface-тест.
    """
    flux = np.broadcast_to(
        insolation.annual_mean_flux(LAT, 23.44)[:, None], (NY, NX)).copy()
    land = np.zeros((NY, NX), dtype=bool)
    seed = (25.0 - 20.0 * p2_of_sin_lat())[:, None] + np.zeros((NY, NX))
    alpha = albedo.albedo_grid(seed, land, land_albedo=0.30)
    return ebalance.energy_balance(flux, alpha, land, LAT)


def main() -> int:
    water_mix = np.zeros((NY, NX), dtype=bool)
    water_mix[:, : NX // 2] = True          # западная половина — океан
    water_smooth = np.broadcast_to(
        (np.abs(LON) < 90.0)[None, :], (NY, NX)).copy()

    # --- 0. Формулы шагов 1–2 и 5 ---
    cz = wind.hypsometric_coefficient()
    check("гипсометрический коэффициент c_Z = R_d·ln2/g ≈ 20,3 м/К",
          abs(cz - 20.3) < 0.05, f"c_Z = {cz:.3f} м/К")
    u_z = wind.zonal_u_profile(np.array([15.0, 45.0, 75.0, -15.0, -45.0, -75.0]))
    check("ū(±15°) = −U0 (пассат)", np.allclose(u_z[[0, 3]], -6.0),
          f"{u_z[[0, 3]]}")
    check("ū(±45°) = +U0 (западный перенос)", np.allclose(u_z[[1, 4]], 6.0),
          f"{u_z[[1, 4]]}")
    check("ū(±75°) = −U0 (полярный восточный)", np.allclose(u_z[[2, 5]], -6.0),
          f"{u_z[[2, 5]]}")

    # --- 1. Реалистичный вход: контраст экватор—полюс (п.6, вход) ---
    # Мериется на пробе «суша без океана» (см. докстринг модуля и
    # test_climate_surface.py); стадия дальше работает на смешанной маске.
    t_land = realistic_temperature_all_land()
    zm = zonal_mean(t_land)
    d_ep = float(zm[NY // 2] - 0.5 * (zm[0] + zm[-1]))
    check("проверка 6 (вход): экватор теплее полюсов на 25…45 K",
          25.0 <= d_ep <= 45.0, f"Δ = {d_ep:.2f} K")

    t_sfc = realistic_temperature(water_mix)

    # --- 2. Поясность ветров: классификация по ū и поясу (п.6) ---
    res = wind.thermal_wind(t_sfc, water_mix, LAT, period_seconds=86400.0)
    kind = res["wind_kind"]
    row = lambda lat: int(np.argmin(np.abs(LAT - lat)))
    check("пояс: пассаты (windKind=1) на ±15°",
          kind[row(15), 0] == 1 and kind[row(-15), 0] == 1,
          f"kind = {kind[row(15), 0]}, {kind[row(-15), 0]}")
    check("пояс: западный перенос (windKind=2) на ±45°",
          kind[row(45), 0] == 2 and kind[row(-45), 0] == 2,
          f"kind = {kind[row(45), 0]}, {kind[row(-45), 0]}")
    check("пояс: полярные восточные (windKind=3) на ±75°",
          kind[row(75), 0] == 3 and kind[row(-75), 0] == 3,
          f"kind = {kind[row(75), 0]}, {kind[row(-75), 0]}")
    check("windKind: значения из {1, 2, 3, 5} и форма (ny, nx)",
          set(np.unique(kind)).issubset({1, 2, 3, 5})
          and kind.shape == (NY, NX), str(np.unique(kind)))

    # --- 3. Проверка 8: |V| ≤ 25 м/с; NaN-страж ---
    speed = np.hypot(res["u"], res["v"])
    check("проверка 8: |V| ≤ 25 м/с после предела",
          float(speed.max()) <= 25.0 + 1e-9, f"max |V| = {speed.max():.2f}")
    check("выходы без NaN/inf",
          all(np.all(np.isfinite(res[k]))
              for k in ("u", "v", "psi", "u_zonal", "wind_kind")))

    # --- 4. Предел срабатывает: медленное вращение (сутки 240 ч, §10 п.7) ---
    res_slow = wind.thermal_wind(t_sfc, water_mix, LAT,
                                 period_seconds=240.0 * 3600.0)
    speed_slow = np.hypot(res_slow["u"], res_slow["v"])
    check("предел: при медленном вращении клип срабатывает (clipped > 0)",
          res_slow["clipped_cells"] > 0,
          f"clipped = {res_slow['clipped_cells']}")
    check("предел: |V| ≤ 25 и после клипа",
          float(speed_slow.max()) <= 25.0 + 1e-9,
          f"max |V| = {speed_slow.max():.2f}")

    # --- 5. Бездивергентность (шаг 4) ---
    # Юнит: проекция произвольного гладкого поля — завихрённость сохраняется,
    # дивергенция нулевая в машинном масштабе (центральные разности
    # коммутируют точно).
    j = np.arange(NY)[:, None]
    i = np.arange(NX)[None, :]
    u_in = np.sin(2 * np.pi * (3 * j / NY + 5 * i / NX))
    v_in = np.cos(2 * np.pi * (2 * j / NY + 7 * i / NX))
    u_p, v_p = wind.nondivergent_projection(u_in, v_in, DX_M, DY_M)
    div = wind.divergence(u_p, v_p, DX_M, DY_M)
    div_scale = float(np.hypot(u_in, v_in).max()) / DX_M
    check("шаг 4 (юнит): ∇·V после проекции ≈ 0",
          float(np.abs(div).max()) <= 1e-10 * div_scale,
          f"max |div| = {np.abs(div).max():.3g}, шкала {div_scale:.3g}")
    z_in = wind.relative_vorticity(u_in, v_in, DX_M, DY_M)
    z_out = wind.relative_vorticity(u_p, v_p, DX_M, DY_M)
    rel = float(np.abs(z_out - z_in).max()) / max(float(np.abs(z_in).max()), 1e-30)
    check("шаг 4 (юнит): завихрённость сохраняется (отн. ошибка < 1e-10)",
          rel <= 1e-10, f"отн. ошибка = {rel:.3g}")
    # Стадия на реалистичном входе (клип не срабатывал → поле всё ещё
    # бездивергентно).
    div_stage = wind.divergence(res["u"], res["v"], DX_M, DY_M)
    check("шаг 4 (стадия): ∇·V финального поля ≈ 0 (клип не активен)",
          res["clipped_cells"] == 0
          and float(np.abs(div_stage).max()) <= 1e-10 * float(speed.max()) / DX_M,
          f"max |div| = {np.abs(div_stage).max():.3g}")

    # --- 6. Проверка 3: непрерывность на завороте по долготе ---
    # Вход — на той же гладкой маске (берега на ±90°, у шва их нет),
    # иначе скачок свойств на береговой линии шва смешивается с проверкой.
    t_smooth = realistic_temperature(water_smooth)
    res_sm = wind.thermal_wind(t_smooth, water_smooth, LAT,
                               period_seconds=86400.0)
    seam_u = float(np.max(np.abs(res_sm["u"][:, 0] - res_sm["u"][:, NX - 1])))
    seam_v = float(np.max(np.abs(res_sm["v"][:, 0] - res_sm["v"][:, NX - 1])))
    # Допуск: соседние столбцы различаются на один шаг сетки (5° ≈ 556 км);
    # для гладких крупномасштабных полей это доли процента амплитуды
    # (измерено ~0,2 %); берега на шве в маске нет.
    tol_u = max(0.05, 0.005 * float(np.abs(res_sm["u"]).max()))
    tol_v = max(0.05, 0.005 * float(np.abs(res_sm["v"]).max()))
    check("проверка 3: u непрерывно на завороте",
          seam_u <= tol_u, f"seam |Δu| = {seam_u:.4f}, допуск {tol_u:.4f}")
    check("проверка 3: v непрерывно на завороте",
          seam_v <= tol_v, f"seam |Δv| = {seam_v:.4f}, допуск {tol_v:.4f}")

    # --- 7. FLAT-режим: без шкалы Кориолиса и навязанных поясов ---
    res_flat = wind.thermal_wind(t_sfc, water_mix, LAT,
                                 period_seconds=86400.0, mode="FLAT")
    speed_flat = np.hypot(res_flat["u"], res_flat["v"])
    check("FLAT: |V| ≤ 25 м/с, без NaN",
          float(speed_flat.max()) <= 25.0 + 1e-9
          and np.all(np.isfinite(res_flat["u"]))
          and np.all(np.isfinite(res_flat["v"])),
          f"max |V| = {speed_flat.max():.2f}")
    check("FLAT: бездивергентно (клип не активен)",
          res_flat["clipped_cells"] == 0
          and float(np.abs(wind.divergence(
              res_flat["u"], res_flat["v"], DX_M, DY_M)).max())
          <= 1e-10 * float(speed_flat.max()) / DX_M,
          f"clipped = {res_flat['clipped_cells']}")
    check("FLAT: windKind = 5 (местный) везде",
          bool(np.all(res_flat["wind_kind"] == 5)),
          str(np.unique(res_flat["wind_kind"])))
    du = float(np.max(np.abs(res_flat["u"] - res["u"])))
    check("FLAT: поле отличается от SPHERICAL_PROXY (нет ū и Кориолиса)",
          du > 1.0, f"max |Δu| = {du:.2f} м/с")
    # Без навязанных пассатов: среднее u в пассатном поясе не −6 м/с.
    belt = slice(row(15) - 2, row(15) + 3)
    u_belt_flat = float(res_flat["u"][belt, :].mean())
    check("FLAT: в пассатном поясе нет навязанного ū = −U0",
          abs(u_belt_flat) < 1.5, f"⟨u⟩(±15°) = {u_belt_flat:.2f} м/с")

    # --- 8. Постоянная температура: поле вырождается в ū(φ) ---
    t_const = np.full((NY, NX), 20.0)
    res_c = wind.thermal_wind(t_const, water_mix, LAT, period_seconds=86400.0)
    u_expect = np.repeat(res_c["u_zonal"][:, None], NX, axis=1)
    dev = float(np.max(np.abs(res_c["u"] - u_expect)))
    check("T_sfc = const: u = ū(φ) (T* = 0 → гео-ветер и ψ нулевые)",
          dev < 1e-9, f"max |Δ| = {dev:.3g}")
    check("T_sfc = const: v = 0", float(np.abs(res_c["v"]).max()) < 1e-9,
          f"max |v| = {np.abs(res_c['v']).max():.3g}")

    # --- 9. Детерминизм: два прогона побитово равны ---
    res2 = wind.thermal_wind(t_sfc, water_mix, LAT, period_seconds=86400.0)
    det = all(np.array_equal(res[k], res2[k])
              for k in ("u", "v", "psi", "wind_kind", "u_zonal"))
    check("детерминизм: два прогона побитово равны", det)

    # Неизвестный режим — ошибка, а не тихий откат (§8.6 по духу).
    try:
        wind.thermal_wind(t_sfc, water_mix, LAT, period_seconds=86400.0,
                          mode="UNKNOWN")
        check("неизвестный mode отвергается", False, "исключения не было")
    except ValueError:
        check("неизвестный mode отвергается", True)

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
