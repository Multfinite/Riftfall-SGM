#!/usr/bin/env python3
"""Проверки сезонной линейной надстройки EBM (P8, §5.2 дизайна).

Покрытие:
- постоянный по месяцам форсинг -> аномалия ~0, a_season ~0;
- сезонный sin/cos -> ненулевая амплитуда, форма (12,N), фаза;
- увеличение c_ocean в 10 раз уменьшает амплитуду водных ячеек и не меняет сушу;
- суша/вода дают разные C (разная амплитуда);
- alpha=1 -> F_abs=0, аномалия 0;
- ошибки форм/NaN/отриц. C/B/month_days/cycles;
- mesh-обёртка даёт те же значения;
- детерминизм и отсутствие мутации входов;
- старые функции energy_balance/energy_balance_cells не изменены (smoke).

D-транспорт (A5/M1/M7, `transport_d_w_m2_k`):
- постоянный форсинг -> аномалия ~0 и при D;
- реальная орбитальная инсоляция: D уменьшает сезонную амплитуду (суша/вода),
  монотонно по D; Earth-like S0 даёт разумную амплитуду;
- e=0/tilt=0 -> аномалия ~0;
- ключи/формы/a_season, детерминизм, отсутствие мутации, валидация;
- малая сетка N=8: fallback числа поясов; непокрываемые пояса -> ValueError;
- mesh с D совпадает с cells (площади/радиус) и меньше по амплитуде, чем без D.

Запуск: python tests/test_ebalance_seasonal.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import ebalance  # noqa: E402
from planetgen.climate.mesh import build_mesh  # noqa: E402
from planetgen.climate.sampling import mesh_center_latlon  # noqa: E402
from planetgen.orbit import OrbitConfig  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def expect_error(name: str, fn) -> None:
    try:
        fn()
    except (ValueError, TypeError) as exc:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001
        check(name, False, f"не тот тип исключения: {type(exc).__name__}: {exc}")
        return
    check(name, False, "ожидалось исключение, но вызов прошёл")


def main() -> int:
    n = 4
    lat = np.array([-45.0, -10.0, 10.0, 45.0], dtype=float)
    t_annual = np.array([5.0, 20.0, 20.0, 5.0], dtype=float)
    is_water = np.array([True, False, True, False], dtype=bool)
    c_ocean = 2.0e8
    c_land = 5.0e6
    b_coeff = 2.09
    month_days = 365.25 / 12.0

    # --- 1. Постоянный форсинг -> нулевая аномалия ---
    flux_const = np.full((12, n), 300.0, dtype=float)
    alpha = 0.3
    r0 = ebalance.seasonal_energy_balance_cells(
        t_annual, flux_const, alpha, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=2)
    check("const flux: ключи результата",
          set(r0.keys()) == {"t_month", "t_anomaly_month", "a_season"},
          str(sorted(r0.keys())))
    check("const flux: формы",
          r0["t_month"].shape == (12, n)
          and r0["t_anomaly_month"].shape == (12, n)
          and r0["a_season"].shape == (n,),
          f"t_month={r0['t_month'].shape} anom={r0['t_anomaly_month'].shape} a={r0['a_season'].shape}")
    check("const flux: t_anomaly_month ~ 0",
          float(np.max(np.abs(r0["t_anomaly_month"]))) < 1e-12,
          f"max|anom|={float(np.max(np.abs(r0['t_anomaly_month']))):.3e}")
    check("const flux: a_season ~ 0",
          float(np.max(np.abs(r0["a_season"]))) < 1e-12,
          f"max a_season={float(np.max(np.abs(r0['a_season']))):.3e}")
    check("const flux: t_month == t_annual",
          np.allclose(r0["t_month"], t_annual[None, :], atol=1e-12, rtol=0.0),
          f"max diff={float(np.max(np.abs(r0['t_month'] - t_annual[None, :]))):.3e}")

    # --- 2. Сезонный sin/cos -> ненулевая амплитуда, фаза ---
    months = np.arange(12, dtype=float)
    # Северное полушарие: максимум летом (месяц ~5-6, 0-based), южное - в противофазе.
    seasonal = 200.0 + 80.0 * np.sin(2.0 * np.pi * (months[:, None] - 2.0) / 12.0) * np.sign(lat)[None, :]
    # Сделаем поток неотрицательным.
    seasonal = np.maximum(0.0, seasonal)
    r1 = ebalance.seasonal_energy_balance_cells(
        t_annual, seasonal, 0.2, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    check("seasonal: ненулевая амплитуда",
          bool(np.all(r1["a_season"] > 0.1)),
          f"a_season={r1['a_season']}")
    check("seasonal: форма (12,N)", r1["t_month"].shape == (12, n),
          str(r1["t_month"].shape))
    # Средняя аномалия за год близка к 0 (линейная система; при конечном числе
    # циклов возможен остаток, особенно при большой теплоёмкости океана).
    mean_anom = np.mean(r1["t_anomaly_month"], axis=0)
    check("seasonal: средняя аномалия близка к 0 (разумный допуск)",
          float(np.max(np.abs(mean_anom))) < 0.5,
          f"max|mean_anom|={float(np.max(np.abs(mean_anom))):.3e}")
    # Фаза: максимум аномалии не в первый месяц (есть запаздывание/сдвиг от форсинга).
    peak_month = np.argmax(r1["t_anomaly_month"][:, 3])  # северная суша (lat 45)
    check("seasonal: пик северной ячейки в тёплом полугодии (индекс 3..8)",
          3 <= int(peak_month) <= 8, f"peak_month={int(peak_month)}")
    # Противофаза полушарий: знак корреляции аномалий.
    corr = float(np.corrcoef(r1["t_anomaly_month"][:, 0], r1["t_anomaly_month"][:, 3])[0, 1])
    check("seasonal: полушария в противофазе (corr < -0.5)",
          corr < -0.5, f"corr={corr:.3f}")

    # --- 3. Теплоёмкость: океан в 10 раз больше -> меньшая амплитуда ---
    water_only = np.ones(n, dtype=bool)
    land_only = np.zeros(n, dtype=bool)
    flux_one = 200.0 + 60.0 * np.sin(2.0 * np.pi * (months[:, None] - 2.0) / 12.0)
    flux_one = np.broadcast_to(flux_one, (12, n)).copy()
    r_water_small_c = ebalance.seasonal_energy_balance_cells(
        t_annual, flux_one, 0.2, water_only, lat,
        c_ocean=c_land, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    r_water_big_c = ebalance.seasonal_energy_balance_cells(
        t_annual, flux_one, 0.2, water_only, lat,
        c_ocean=10.0 * c_land, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    check("большая C океана уменьшает амплитуду",
          bool(np.all(r_water_big_c["a_season"] < r_water_small_c["a_season"])),
          f"smallC={r_water_small_c['a_season']} bigC={r_water_big_c['a_season']}")
    # Суша не меняется, когда меняем только c_ocean.
    r_land_ref = ebalance.seasonal_energy_balance_cells(
        t_annual, flux_one, 0.2, land_only, lat,
        c_ocean=c_land, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    r_land_other_ocean = ebalance.seasonal_energy_balance_cells(
        t_annual, flux_one, 0.2, land_only, lat,
        c_ocean=999.0 * c_land, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    check("изменение c_ocean не влияет на сушу",
          np.allclose(r_land_ref["t_month"], r_land_other_ocean["t_month"], atol=1e-12, rtol=0.0),
          f"max diff={float(np.max(np.abs(r_land_ref['t_month'] - r_land_other_ocean['t_month']))):.3e}")

    # --- 4. Суша/вода разные C -> разная амплитуда ---
    r_mixed = ebalance.seasonal_energy_balance_cells(
        t_annual, seasonal, 0.2, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    # water cells (idx 0,2) should have smaller amplitude than land (1,3) for same forcing magnitude
    # here forcing differs by hemisphere sign but magnitudes comparable; compare water vs land in same hemisphere pair
    check("вода имеет меньшую амплитуду чем суша (южн. полушарие)",
          float(r_mixed["a_season"][0]) < float(r_mixed["a_season"][1]),
          f"waterS={r_mixed['a_season'][0]:.4f} landS={r_mixed['a_season'][1]:.4f}")
    check("вода имеет меньшую амплитуду чем суша (сев. полушарие)",
          float(r_mixed["a_season"][2]) < float(r_mixed["a_season"][3]),
          f"waterN={r_mixed['a_season'][2]:.4f} landN={r_mixed['a_season'][3]:.4f}")

    # --- 5. alpha=1 -> F_abs=0 ---
    r_alpha1 = ebalance.seasonal_energy_balance_cells(
        t_annual, seasonal, 1.0, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=2)
    check("alpha=1: аномалия нулевая",
          float(np.max(np.abs(r_alpha1["t_anomaly_month"]))) < 1e-12,
          f"max|anom|={float(np.max(np.abs(r_alpha1['t_anomaly_month']))):.3e}")
    check("alpha=1: a_season нулевая",
          float(np.max(np.abs(r_alpha1["a_season"]))) < 1e-12,
          f"max a={float(np.max(np.abs(r_alpha1['a_season']))):.3e}")

    # --- 6. Ошибки форм/NaN/отрицательных параметров ---
    expect_error("ошибка: flux форма не (12,N)",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, np.ones((11, n)), 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))
    expect_error("ошибка: t_annual форма не (N,)",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     np.ones((2, n)), flux_const, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))
    bad_flux = flux_const.copy()
    bad_flux[0, 0] = np.nan
    expect_error("ошибка: NaN в flux_month",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, bad_flux, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))
    expect_error("ошибка: c_ocean <= 0",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, lat,
                     c_ocean=0.0, c_land=c_land, transport_b_w_m2_k=b_coeff))
    expect_error("ошибка: c_land отриц.",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=-1.0, transport_b_w_m2_k=b_coeff))
    expect_error("ошибка: transport_b_w_m2_k <= 0",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=0.0))
    expect_error("ошибка: month_days <= 0",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
                     month_days=-1.0))
    expect_error("ошибка: cycles < 1",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
                     cycles=0))
    expect_error("ошибка: alpha_month плохая форма",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, np.ones((3, n)), is_water, lat,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))
    expect_error("ошибка: lat вне диапазона",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_annual, flux_const, 0.2, is_water, np.array([0.0, 91.0, 0.0, 0.0]),
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))

    # --- 7. Детерминизм и отсутствие мутации входов ---
    t_ann_copy = t_annual.copy()
    flux_copy = seasonal.copy()
    alpha_arr = np.full((12, n), 0.2)
    alpha_copy = alpha_arr.copy()
    water_copy = is_water.copy()
    lat_copy = lat.copy()
    r_a = ebalance.seasonal_energy_balance_cells(
        t_ann_copy, flux_copy, alpha_copy, water_copy, lat_copy,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    r_b = ebalance.seasonal_energy_balance_cells(
        t_ann_copy, flux_copy, alpha_copy, water_copy, lat_copy,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=3)
    check("детерминизм: t_month побитово равен",
          np.array_equal(r_a["t_month"], r_b["t_month"]))
    check("детерминизм: a_season побитово равен",
          np.array_equal(r_a["a_season"], r_b["a_season"]))
    check("входы не мутированы: t_annual", np.array_equal(t_ann_copy, t_annual))
    check("входы не мутированы: flux_month", np.array_equal(flux_copy, seasonal))
    check("входы не мутированы: alpha", np.array_equal(alpha_copy, alpha_arr))
    check("входы не мутированы: is_water", np.array_equal(water_copy, is_water))
    check("входы не мутированы: lat", np.array_equal(lat_copy, lat))

    # --- 8. Mesh-обёртка ---
    mesh = build_mesh(freq=4)
    m_lat, _m_lon = mesh_center_latlon(mesh)
    mn = len(mesh.cells)
    t_ann_m = np.linspace(-10.0, 20.0, mn)
    rng = np.random.default_rng(42)
    flux_m = 250.0 + 50.0 * np.sin(2.0 * np.pi * (months[:, None] - 3.0) / 12.0) * np.cos(np.radians(m_lat))[None, :]
    flux_m = np.asarray(flux_m, dtype=float)
    alpha_m = 0.25
    water_m = (m_lat > 0)
    r_mesh = ebalance.seasonal_energy_balance_mesh(
        mesh, t_ann_m, flux_m, alpha_m, water_m,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=2)
    r_cells = ebalance.seasonal_energy_balance_cells(
        t_ann_m, flux_m, alpha_m, water_m, m_lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        month_days=month_days, cycles=2)
    check("mesh: формы",
          r_mesh["t_month"].shape == (12, mn) and r_mesh["a_season"].shape == (mn,),
          f"t_month={r_mesh['t_month'].shape} a_season={r_mesh['a_season'].shape}")
    check("mesh: совпадает с cells (t_month)",
          np.array_equal(r_mesh["t_month"], r_cells["t_month"]))
    check("mesh: совпадает с cells (t_anomaly_month)",
          np.array_equal(r_mesh["t_anomaly_month"], r_cells["t_anomaly_month"]))
    check("mesh: совпадает с cells (a_season)",
          np.array_equal(r_mesh["a_season"], r_cells["a_season"]))

    # mesh validation
    expect_error("mesh: плохая форма t_annual",
                 lambda: ebalance.seasonal_energy_balance_mesh(
                     mesh, t_ann_m[:-1], flux_m, alpha_m, water_m,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))
    expect_error("mesh: плохая форма flux_month",
                 lambda: ebalance.seasonal_energy_balance_mesh(
                     mesh, t_ann_m, flux_m[:, :-1], alpha_m, water_m,
                     c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff))

    # --- 9. Старые функции не изменены (smoke) ---
    check("старое API: energy_balance существует", callable(ebalance.energy_balance))
    check("старое API: energy_balance_cells существует", callable(ebalance.energy_balance_cells))
    check("старое API: energy_balance_mesh существует", callable(ebalance.energy_balance_mesh))
    # Малый smoke по старому cells API (детерминированный, быстрый).
    lat_b = ebalance.belt_centers_deg(12)
    n_b = lat_b.size
    flux_b = np.full(n_b, 300.0)
    alpha_b = np.full(n_b, 0.3)
    water_b = np.ones(n_b, dtype=bool)
    t_old = ebalance.energy_balance_cells(flux_b, alpha_b, water_b, lat_b, belts=12, steps=10)
    check("старое API: energy_balance_cells smoke форма/конечность",
          t_old.shape == (n_b,) and np.all(np.isfinite(t_old)),
          f"shape={t_old.shape} finite={bool(np.all(np.isfinite(t_old)))}")

    # --- 10. alpha (N,) и (12,N) формы принимаются ---
    alpha_vec = np.linspace(0.1, 0.4, n)
    alpha_mat = np.broadcast_to(alpha_vec[None, :], (12, n)).copy()
    r_vec = ebalance.seasonal_energy_balance_cells(
        t_annual, seasonal, alpha_vec, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff, cycles=2)
    r_mat = ebalance.seasonal_energy_balance_cells(
        t_annual, seasonal, alpha_mat, is_water, lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff, cycles=2)
    check("alpha (N,) эквивалентен (12,N) с одинаковыми значениями",
          np.allclose(r_vec["t_month"], r_mat["t_month"], atol=1e-12, rtol=0.0),
          f"max diff={float(np.max(np.abs(r_vec['t_month'] - r_mat['t_month']))):.3e}")

    # --- 11. D-транспорт в сезонной EBM (A5/M1/M7) ---
    # Сетка по широтам: 180 ячеек, 36 поясов по 5° (N >= belts).
    lat180 = np.linspace(-89.0, 89.0, 180)
    n180 = int(lat180.size)
    t_ann180 = np.zeros(n180, dtype=float)
    land180 = np.zeros(n180, dtype=bool)
    water180 = np.ones(n180, dtype=bool)

    def orbit_flux(s0: float, tilt: float = 23.44) -> np.ndarray:
        cfg = OrbitConfig(eccentricity=0.0, obliquity_deg=tilt,
                          perihelion_longitude_deg=0.0,
                          period_days=365.25, solar_constant_wm2=s0)
        return cfg.monthly_mean_flux(lat180)

    def season180(flux, water, alpha=0.2, **kwargs):
        return ebalance.seasonal_energy_balance_cells(
            t_ann180, flux, alpha, water, lat180,
            c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
            month_days=month_days, cycles=2, **kwargs)

    # Постоянный форсинг -> аномалия 0 и при D.
    flux_const180 = np.full((12, n180), 300.0, dtype=float)
    r_const_d = season180(flux_const180, water180, transport_d_w_m2_k=3.0)
    check("D: const flux -> аномалия ~0",
          float(np.max(np.abs(r_const_d["t_anomaly_month"]))) < 1e-12,
          f"max|anom|={float(np.max(np.abs(r_const_d['t_anomaly_month']))):.3e}")
    check("D: const flux -> a_season ~0",
          float(np.max(np.abs(r_const_d["a_season"]))) < 1e-12,
          f"max a={float(np.max(np.abs(r_const_d['a_season']))):.3e}")

    # Реальная орбитальная инсоляция S0=8710: D уменьшает амплитуду.
    flux_hi = orbit_flux(8710.0)
    amp_land_base = float(np.max(season180(flux_hi, land180)["a_season"]))
    amp_water_base = float(np.max(season180(flux_hi, water180)["a_season"]))
    amp_land_d3 = float(np.max(
        season180(flux_hi, land180, transport_d_w_m2_k=3.0)["a_season"]))
    amp_water_d3 = float(np.max(
        season180(flux_hi, water180, transport_d_w_m2_k=3.0)["a_season"]))
    check("D: суша S0=8710, D=3 меньше legacy-клэмпа",
          amp_land_d3 < amp_land_base,
          f"D3={amp_land_d3:.2f} base={amp_land_base:.2f}")
    check("D: вода S0=8710, D=3 меньше legacy",
          amp_water_d3 < amp_water_base,
          f"D3={amp_water_d3:.2f} base={amp_water_base:.2f}")
    check("D: суша S0=8710, D=3: a_season ~66 K (40..90)",
          40.0 <= amp_land_d3 <= 90.0, f"a={amp_land_d3:.2f}")
    check("D: вода S0=8710, D=3: a_season ~24 K (10..40)",
          10.0 <= amp_water_d3 <= 40.0, f"a={amp_water_d3:.2f}")
    check("D: вода имеет меньшую амплитуду, чем суша",
          amp_water_d3 < amp_land_d3,
          f"water={amp_water_d3:.2f} land={amp_land_d3:.2f}")

    # Монотонное уменьшение амплитуды с ростом D (D=1, 3, 6).
    amps_land = [float(np.max(
        season180(flux_hi, land180, transport_d_w_m2_k=d)["a_season"]))
        for d in (1.0, 3.0, 6.0)]
    amps_water = [float(np.max(
        season180(flux_hi, water180, transport_d_w_m2_k=d)["a_season"]))
        for d in (1.0, 3.0, 6.0)]
    check("D: монотонное уменьшение амплитуды по D (суша)",
          amps_land[0] > amps_land[1] > amps_land[2], str(amps_land))
    check("D: монотонное уменьшение амплитуды по D (вода)",
          amps_water[0] > amps_water[1] > amps_water[2], str(amps_water))

    # Earth-like S0=1361: с D амплитуда разумная, без D — прежняя.
    flux_earth = orbit_flux(1361.0)
    amp_earth_land_d3 = float(np.max(
        season180(flux_earth, land180, transport_d_w_m2_k=3.0)["a_season"]))
    amp_earth_water_d3 = float(np.max(
        season180(flux_earth, water180, transport_d_w_m2_k=3.0)["a_season"]))
    amp_earth_land_base = float(np.max(season180(flux_earth, land180)["a_season"]))
    check("D: Earth-like S0=1361, суша D=3: a_season ~10 K (5..20)",
          5.0 <= amp_earth_land_d3 <= 20.0, f"a={amp_earth_land_d3:.2f}")
    check("D: Earth-like S0=1361, вода D=3: a_season мала (< 10 K)",
          amp_earth_water_d3 < 10.0, f"a={amp_earth_water_d3:.2f}")
    check("D: Earth-like без D — прежняя (большая) амплитуда",
          amp_earth_land_base > 2.0 * amp_earth_land_d3,
          f"base={amp_earth_land_base:.2f} D3={amp_earth_land_d3:.2f}")

    # e=0/tilt=0 -> нет сезонного форсинга -> аномалия ~0 и при D.
    r_no_tilt = season180(orbit_flux(8710.0, tilt=0.0), land180,
                          transport_d_w_m2_k=3.0)
    check("D: e=0/tilt=0 -> аномалия ~0",
          float(np.max(np.abs(r_no_tilt["t_anomaly_month"]))) < 1e-9,
          f"max|anom|={float(np.max(np.abs(r_no_tilt['t_anomaly_month']))):.3e}")

    # Ключи/формы/a_season при D.
    check("D: ключи результата",
          set(r_const_d.keys()) == {"t_month", "t_anomaly_month", "a_season"},
          str(sorted(r_const_d.keys())))
    r_land_d3 = season180(flux_hi, land180, transport_d_w_m2_k=3.0)
    check("D: формы",
          r_land_d3["t_month"].shape == (12, n180)
          and r_land_d3["t_anomaly_month"].shape == (12, n180)
          and r_land_d3["a_season"].shape == (n180,),
          f"t_month={r_land_d3['t_month'].shape} a={r_land_d3['a_season'].shape}")
    a_from_t = 0.5 * (np.max(r_land_d3["t_month"], axis=0)
                     - np.min(r_land_d3["t_month"], axis=0))
    check("D: a_season = 0.5*(max-min) t_month",
          np.allclose(r_land_d3["a_season"], a_from_t, atol=1e-12, rtol=0.0),
          f"max diff={float(np.max(np.abs(r_land_d3['a_season'] - a_from_t))):.3e}")

    # Детерминизм и отсутствие мутации входов при D.
    flux_copy_d = flux_hi.copy()
    alpha_d = np.full((12, n180), 0.2)
    alpha_copy_d = alpha_d.copy()
    water_d = np.zeros(n180, dtype=bool)
    water_d[::3] = True
    water_copy_d = water_d.copy()
    lat_copy_d = lat180.copy()
    areas_d = np.ones(n180, dtype=float)
    areas_copy_d = areas_d.copy()
    r_d1 = season180(flux_copy_d, water_copy_d, alpha=alpha_copy_d,
                     transport_d_w_m2_k=3.0, areas=areas_copy_d)
    r_d2 = season180(flux_copy_d, water_copy_d, alpha=alpha_copy_d,
                     transport_d_w_m2_k=3.0, areas=areas_copy_d)
    check("D: детерминизм (t_month побитово)",
          np.array_equal(r_d1["t_month"], r_d2["t_month"]))
    check("D: входы не мутированы (flux)",
          np.array_equal(flux_copy_d, flux_hi))
    check("D: входы не мутированы (alpha)",
          np.array_equal(alpha_copy_d, alpha_d))
    check("D: входы не мутированы (water)",
          np.array_equal(water_copy_d, water_d))
    check("D: входы не мутированы (areas)",
          np.array_equal(areas_copy_d, areas_d))
    check("D: None эквивалентен отсутствию аргумента",
          np.array_equal(season180(flux_hi, land180)["t_month"],
                         season180(flux_hi, land180,
                                   transport_d_w_m2_k=None)["t_month"]))

    # Валидация D-параметров.
    expect_error("ошибка D: transport_d_w_m2_k = 0",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=0.0))
    expect_error("ошибка D: transport_d_w_m2_k < 0",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=-2.0))
    expect_error("ошибка D: transport_d_w_m2_k = NaN",
                 lambda: season180(flux_hi, land180,
                                   transport_d_w_m2_k=float("nan")))
    expect_error("ошибка D: belts < 2",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=3.0,
                                   belts=1))
    expect_error("ошибка D: пустые пояса (все широты 0)",
                 lambda: ebalance.seasonal_energy_balance_cells(
                     t_ann180, flux_hi, 0.2, land180, np.zeros(n180),
                     c_ocean=c_ocean, c_land=c_land,
                     transport_b_w_m2_k=b_coeff,
                     transport_d_w_m2_k=3.0))
    expect_error("ошибка D: areas плохая форма",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=3.0,
                                   areas=np.ones(n180 - 1)))
    expect_error("ошибка D: areas <= 0",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=3.0,
                                   areas=np.zeros(n180)))
    expect_error("ошибка D: radius <= 0",
                 lambda: season180(flux_hi, land180, transport_d_w_m2_k=3.0,
                                   radius=0.0))

    # Малая сетка N=8: fallback числа поясов до допустимого.
    lat8 = np.array([-80.0, -60.0, -40.0, -20.0, 20.0, 40.0, 60.0, 80.0])
    flux8 = np.broadcast_to(
        200.0 + 100.0 * np.sin(2.0 * np.pi * months / 12.0)[:, None], (12, 8)).copy()
    water8 = np.array([True, False] * 4)

    def season8(belts_req: int):
        return ebalance.seasonal_energy_balance_cells(
            np.zeros(8), flux8, 0.2, water8, lat8,
            c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
            transport_d_w_m2_k=3.0, belts=belts_req)

    r8_36 = season8(36)
    r8_6 = season8(6)
    check("D: N=8, belts=36 fallback -> belts=6 (те же значения)",
          np.array_equal(r8_36["t_month"], r8_6["t_month"]),
          f"max diff={float(np.max(np.abs(r8_36['t_month'] - r8_6['t_month']))):.3e}")
    check("D: N=8 формы (12,8)/(8,)",
          r8_36["t_month"].shape == (12, 8) and r8_36["a_season"].shape == (8,),
          f"t_month={r8_36['t_month'].shape}")

    # Mesh с D: совпадает с cells (площади/радиус) и слабее по амплитуде.
    r_mesh_d = ebalance.seasonal_energy_balance_mesh(
        mesh, t_ann_m, flux_m, alpha_m, water_m,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        transport_d_w_m2_k=3.0, month_days=month_days, cycles=2)
    areas_m = np.array([float(c.area_m2) for c in mesh.cells], dtype=float)
    r_cells_d = ebalance.seasonal_energy_balance_cells(
        t_ann_m, flux_m, alpha_m, water_m, m_lat,
        c_ocean=c_ocean, c_land=c_land, transport_b_w_m2_k=b_coeff,
        transport_d_w_m2_k=3.0, areas=areas_m,
        radius=float(mesh.radius_m), month_days=month_days, cycles=2)
    check("mesh с D: формы",
          r_mesh_d["t_month"].shape == (12, mn)
          and r_mesh_d["a_season"].shape == (mn,),
          f"t_month={r_mesh_d['t_month'].shape}")
    check("mesh с D: совпадает с cells (площади/радиус)",
          np.array_equal(r_mesh_d["t_month"], r_cells_d["t_month"])
          and np.array_equal(r_mesh_d["a_season"], r_cells_d["a_season"]))
    check("mesh с D: амплитуда меньше, чем без D",
          float(np.max(r_mesh_d["a_season"]))
          < float(np.max(r_mesh["a_season"])),
          f"D={float(np.max(r_mesh_d['a_season'])):.3f} "
          f"base={float(np.max(r_mesh['a_season'])):.3f}")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
