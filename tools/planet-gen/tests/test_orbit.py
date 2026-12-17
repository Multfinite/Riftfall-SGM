#!/usr/bin/env python3
"""Проверки орбитальной математики (дизайн orbit-seasons-sea-ice §5.1).

Что проверяется:
- валидация `OrbitConfig` (диапазоны, конечность, сообщения через ValueError);
- `from_params`: поля и S0 из звёздных параметров;
- календарь: границы и веса 12 равных по времени месяцев;
- уравнение Кеплера (Ньютон), истинная аномалия, солнечная долгота со сдвигом ϖ;
- расстояние, поток, склонение;
- суточное среднее: аналитика S0·cosφ/π при ε=0, полюс при δ=0 без NaN,
  полярный день/ночь, симметрия полушарий;
- месячное/годовое среднее: форма, детерминизм, годовой баланс
  S0/(4·√(1−e²)), асимметрия сезонов от ϖ.

Запуск (из tools/planet-gen): python tests/test_orbit.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path
from types import SimpleNamespace

import numpy as np

# Консоль Windows может быть cp1251: греческие и математические символы
# не входят в неё, поэтому stdout переводим на UTF-8 с заменой.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.orbit import (  # noqa: E402
    MONTH_COUNT,
    SOLAR_CONSTANT_WM2,
    OrbitConfig,
)

FAILURES = 0

LAT = np.linspace(-89.5, 89.5, 180)  # центры ячеек 1°, как в остальных тестах


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def make(ecc: float = 0.0, tilt: float = 23.44, peri: float = 0.0,
         period: float = 365.25,
         s0: float = SOLAR_CONSTANT_WM2) -> OrbitConfig:
    return OrbitConfig(eccentricity=ecc, obliquity_deg=tilt,
                       perihelion_longitude_deg=peri, period_days=period,
                       solar_constant_wm2=s0)


def expect_value_error(name: str, **overrides) -> None:
    kwargs = dict(eccentricity=0.1, obliquity_deg=23.44,
                  perihelion_longitude_deg=10.0, period_days=365.25,
                  solar_constant_wm2=1361.0)
    kwargs.update(overrides)
    try:
        OrbitConfig(**kwargs)
    except ValueError:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001 - тест: любой другой тип ошибки
        check(name, False, f"ожидался ValueError, получено "
                           f"{type(exc).__name__}: {exc}")
        return
    check(name, False, "ожидался ValueError, конфигурация создана")


def area_mean(field, lat_deg) -> float:
    """Среднее по площади сферы: вес cos φ."""
    weights = np.cos(np.radians(np.asarray(lat_deg, dtype=float)))
    return float((np.asarray(field, dtype=float) * weights).sum() / weights.sum())


def main() -> int:
    s0 = SOLAR_CONSTANT_WM2

    # --- 1. Валидная конфигурация: поля приводятся к float ------------------
    cfg = make()
    check("OrbitConfig: валидная конфигурация создаётся", True)
    check("OrbitConfig: поля хранятся как float",
          all(isinstance(v, float) for v in (cfg.eccentricity, cfg.obliquity_deg,
                                            cfg.perihelion_longitude_deg,
                                            cfg.period_days,
                                            cfg.solar_constant_wm2)))
    check("OrbitConfig: значения полей сохранены",
          cfg.eccentricity == 0.0 and cfg.obliquity_deg == 23.44
          and cfg.perihelion_longitude_deg == 0.0
          and cfg.period_days == 365.25 and cfg.solar_constant_wm2 == s0)

    # --- 2. Валидация: диапазоны и конечность -------------------------------
    expect_value_error("OrbitConfig: e < 0 отклоняется", eccentricity=-0.01)
    expect_value_error("OrbitConfig: e ≥ 0.95 отклоняется", eccentricity=0.95)
    expect_value_error("OrbitConfig: e = NaN отклоняется",
                       eccentricity=float("nan"))
    expect_value_error("OrbitConfig: ε > 90 отклоняется", obliquity_deg=90.5)
    expect_value_error("OrbitConfig: ε < 0 отклоняется", obliquity_deg=-0.1)
    expect_value_error("OrbitConfig: ε = inf отклоняется",
                       obliquity_deg=float("inf"))
    expect_value_error("OrbitConfig: ϖ ≥ 360 отклоняется",
                       perihelion_longitude_deg=360.0)
    expect_value_error("OrbitConfig: ϖ < 0 отклоняется",
                       perihelion_longitude_deg=-1e-9)
    expect_value_error("OrbitConfig: ϖ = NaN отклоняется",
                       perihelion_longitude_deg=float("nan"))
    expect_value_error("OrbitConfig: P ≤ 0 отклоняется", period_days=0.0)
    expect_value_error("OrbitConfig: P = NaN отклоняется",
                       period_days=float("nan"))
    expect_value_error("OrbitConfig: S0 ≤ 0 отклоняется",
                       solar_constant_wm2=0.0)
    expect_value_error("OrbitConfig: S0 = inf отклоняется",
                       solar_constant_wm2=float("inf"))
    expect_value_error("OrbitConfig: нечисловое поле отклоняется",
                       period_days="год")

    # --- 3. from_params: поля и S0 из звёздных параметров -------------------
    params = SimpleNamespace(
        rotation_axis_tilt_deg=23.44, orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=283.0, orbit_period_days=365.2422,
        star_luminosity_lsun=1.0, star_distance_au=1.0, s0_scale=1.0)
    cfg_earth = OrbitConfig.from_params(params)
    check("from_params: поля прочитаны",
          cfg_earth.eccentricity == 0.0167 and cfg_earth.obliquity_deg == 23.44
          and cfg_earth.perihelion_longitude_deg == 283.0
          and cfg_earth.period_days == 365.2422)
    check("from_params: S0 = 1361·L/a²·scale = 1361",
          abs(cfg_earth.solar_constant_wm2 - 1361.0) < 1e-12,
          f"{cfg_earth.solar_constant_wm2}")
    params2 = SimpleNamespace(
        rotation_axis_tilt_deg=0.0, orbit_eccentricity=0.0,
        orbit_perihelion_longitude_deg=0.0, orbit_period_days=365.25,
        star_luminosity_lsun=4.0, star_distance_au=2.0, s0_scale=0.5)
    check("from_params: S0 учитывает L, a и s0_scale (680,5)",
          abs(OrbitConfig.from_params(params2).solar_constant_wm2 - 680.5) < 1e-12)

    # --- 4. Календарь: 12 равных по времени месяцев --------------------------
    period = 365.25
    cfg_p = make(period=period)
    edges = cfg_p.month_boundaries_days()
    check("month_boundaries_days: 13 значений", len(edges) == 13, str(len(edges)))
    check("month_boundaries_days: от 0 до P",
          edges[0] == 0.0 and edges[-1] == period, f"{edges[0]}…{edges[-1]}")
    check("month_boundaries_days: равные интервалы P/12",
          max(abs(edges[i] - i * period / 12.0) for i in range(13)) < 1e-12)
    weights = cfg_p.month_weights()
    check("month_weights: 12 значений по 1/12",
          len(weights) == MONTH_COUNT
          and all(abs(w - 1.0 / 12.0) < 1e-15 for w in weights))
    check("month_weights: сумма 1", abs(sum(weights) - 1.0) < 1e-15)
    check("mean_anomaly_deg: M(t) = 360°·t/P",
          abs(cfg_p.mean_anomaly_deg(period / 4.0) - 90.0) < 1e-9
          and abs(cfg_p.mean_anomaly_deg(period / 2.0) - 180.0) < 1e-9)
    check("mean_anomaly_deg: по модулю 360°",
          cfg_p.mean_anomaly_deg(0.0) == 0.0
          and abs(cfg_p.mean_anomaly_deg(period) - 0.0) < 1e-9
          and abs(cfg_p.mean_anomaly_deg(-period / 4.0) - 270.0) < 1e-9)
    try:
        cfg_p.mean_anomaly_deg(float("nan"))
        check("mean_anomaly_deg: NaN отклоняется", False, "ошибки нет")
    except ValueError:
        check("mean_anomaly_deg: NaN отклоняется", True)

    # --- 5. Уравнение Кеплера ----------------------------------------------
    e = 0.3
    worst = 0.0
    for m_deg in range(0, 360, 15):
        ecc = cfg.solve_eccentric_anomaly(math.radians(m_deg), e)
        worst = max(worst, abs(ecc - e * math.sin(ecc) - math.radians(m_deg)))
    check("Кеплер e=0,3: M = E − e·sin E (невязка < 1e-12)", worst < 1e-12,
          f"max {worst:.3g}")
    worst_high = 0.0
    for m_deg in (0.0, 45.0, 90.0, 180.0):
        ecc = cfg.solve_eccentric_anomaly(math.radians(m_deg), 0.9)
        worst_high = max(worst_high,
                         abs(ecc - 0.9 * math.sin(ecc) - math.radians(m_deg)))
    check("Кеплер e=0,9: сходится (невязка < 1e-12)", worst_high < 1e-12,
          f"max {worst_high:.3g}")
    check("Кеплер e=0: E = M",
          abs(cfg.solve_eccentric_anomaly(1.234, 0.0) - 1.234) < 1e-15)
    for bad_e in (-0.1, 1.0, float("nan")):
        try:
            cfg.solve_eccentric_anomaly(0.5, bad_e)
            check(f"Кеплер: e={bad_e} отклоняется", False, "ошибки нет")
        except ValueError:
            check(f"Кеплер: e={bad_e} отклоняется", True)

    # --- 6. Истинная аномалия ----------------------------------------------
    cfg_e = make(ecc=e)
    worst = 0.0
    for m_deg in (10, 45, 90, 135, 180, 225, 270, 315, 350):
        nu = math.radians(cfg_e.true_anomaly_deg_from_mean(m_deg))
        ecc = 2.0 * math.atan(math.sqrt((1.0 - e) / (1.0 + e)) * math.tan(nu / 2.0))
        residual = ((ecc - e * math.sin(ecc) - math.radians(m_deg) + math.pi)
                    % (2.0 * math.pi) - math.pi)
        worst = max(worst, abs(residual))
    check("истинная аномалия: обратная формула даёт исходное M", worst < 1e-9,
          f"max {worst:.3g}")
    cfg0 = make(ecc=0.0)
    check("истинная аномалия e=0: ν = M",
          max(abs(((cfg0.true_anomaly_deg_from_mean(m) - m + 180.0) % 360.0)
                  - 180.0)
              for m in range(0, 360, 30)) < 1e-12)

    # --- 7. Солнечная долгота: сдвиг ϖ --------------------------------------
    check("solar_longitude: при M=0 λs = ϖ (перигелий)",
          abs(cfg.solar_longitude_deg(0.0) - 0.0) < 1e-12
          and abs(make(peri=90.0).solar_longitude_deg(0.0) - 90.0) < 1e-12)
    worst = max(abs(((make(peri=90.0).solar_longitude_deg(m)
                      - make(peri=0.0).solar_longitude_deg(m)) % 360.0) - 90.0)
                for m in range(0, 360, 15))
    check("solar_longitude: сдвиг ϖ на 90° сдвигает фазу ровно на 90°",
          worst < 1e-9, f"max {worst:.3g}")
    check("solar_longitude: заворот по модулю 360°",
          abs(make(ecc=0.0, peri=200.0).solar_longitude_deg(200.0) - 40.0) < 1e-12)

    # --- 8. Расстояние и поток ---------------------------------------------
    cfg_e = make(ecc=e, peri=0.0, s0=s0)
    check("r_over_a: перигелий 1−e, афелий 1+e",
          abs(cfg_e.r_over_a(0.0) - (1.0 - e)) < 1e-15
          and abs(cfg_e.r_over_a(math.pi) - (1.0 + e)) < 1e-15)
    check("r_over_a e=0: тождественно 1",
          abs(make(ecc=0.0).r_over_a(1.234) - 1.0) < 1e-15)
    worst = 0.0
    for m_deg in range(0, 360, 20):
        ecc = cfg_e.solve_eccentric_anomaly(math.radians(m_deg), e)
        nu = math.radians(cfg_e.true_anomaly_deg_from_mean(m_deg))
        worst = max(worst, abs(cfg_e.r_over_a(nu) - (1.0 - e * math.cos(ecc))))
    check("r_over_a: согласовано с r = a(1 − e·cos E)", worst < 1e-12,
          f"max {worst:.3g}")
    check("поток: перигелий S0/(1−e)²",
          abs(cfg_e.flux_at_solar_longitude(0.0) - s0 / (1.0 - e) ** 2) < 1e-9)
    check("поток: афелий S0/(1+e)²",
          abs(cfg_e.flux_at_solar_longitude(180.0) - s0 / (1.0 + e) ** 2) < 1e-9)
    check("поток e=0: постоянен S0",
          max(abs(make(ecc=0.0).flux_at_solar_longitude(lam) - s0)
              for lam in (0.0, 45.0, 123.0, 300.0)) < 1e-12)
    worst = 0.0
    for m_deg in range(0, 360, 20):
        ecc = cfg_e.solve_eccentric_anomaly(math.radians(m_deg), e)
        expected = s0 / (1.0 - e * math.cos(ecc)) ** 2
        got = cfg_e.flux_at_solar_longitude(cfg_e.solar_longitude_deg(m_deg))
        worst = max(worst, abs(got - expected) / expected)
    check("поток: S = S0·(1 − e·cos E)⁻² по времени", worst < 1e-12,
          f"max {worst:.3g}")

    # --- 9. Склонение ------------------------------------------------------
    cfg_t = make(ecc=0.0, tilt=23.44)
    check("склонение: λs=0 → 0", abs(cfg_t.declination_deg(0.0)) < 1e-12)
    check("склонение: λs=90 → ε",
          abs(cfg_t.declination_deg(90.0) - 23.44) < 1e-9)
    check("склонение: λs=180 → 0", abs(cfg_t.declination_deg(180.0)) < 1e-12)
    check("склонение: λs=270 → −ε",
          abs(cfg_t.declination_deg(270.0) + 23.44) < 1e-9)
    check("склонение ε=0: везде 0",
          abs(make(tilt=0.0).declination_deg(123.0)) < 1e-15)
    check("склонение ε=90: λs=90 → 90",
          abs(make(tilt=90.0).declination_deg(90.0) - 90.0) < 1e-12)
    lam = 37.0
    expected = math.degrees(math.asin(math.sin(math.radians(23.44))
                                     * math.sin(math.radians(lam))))
    check("склонение: δ = asin(sin ε·sin λs)",
          abs(cfg_t.declination_deg(lam) - expected) < 1e-12)

    # --- 10. Суточное среднее ----------------------------------------------
    cfg_flat = make(ecc=0.0, tilt=0.0, s0=s0)
    worst = 0.0
    for phi in (0.0, 30.0, -45.0, 60.0):
        expected = s0 * math.cos(math.radians(phi)) / math.pi
        worst = max(worst, abs(cfg_flat.daily_mean_flux(phi, 0.0) - expected))
    check("суточное ε=0: S̄ = S0·cosφ/π", worst < 1e-9, f"max {worst:.3g}")
    check("суточное ε=0: не зависит от λs",
          max(abs(cfg_flat.daily_mean_flux(45.0, lam)
                  - cfg_flat.daily_mean_flux(45.0, 0.0))
              for lam in (90.0, 210.0)) < 1e-12)
    check("суточное ε=0: среднее по планете = S0/4",
          abs(area_mean([cfg_flat.daily_mean_flux(phi, 0.0) for phi in LAT],
                        LAT) - s0 / 4.0) <= 1e-3 * s0 / 4.0)
    delta = math.radians(cfg_t.declination_deg(90.0))
    check("суточное: экватор S̄ = S·cosδ/π",
          abs(cfg_t.daily_mean_flux(0.0, 90.0)
              - s0 * math.cos(delta) / math.pi) < 1e-9)
    pole_equinox = cfg_flat.daily_mean_flux(90.0, 0.0)
    check("суточное: полюс при δ=0 не NaN и ≈ 0",
          math.isfinite(pole_equinox) and abs(pole_equinox) < 1e-9,
          f"{pole_equinox!r}")
    check("суточное: оба полюса при δ=0 симметричны",
          abs(pole_equinox - cfg_flat.daily_mean_flux(-90.0, 0.0)) < 1e-12)
    polar_day = cfg_t.daily_mean_flux(90.0, 90.0)
    expected = s0 * math.sin(math.radians(23.44))
    check("суточное: полярный день на полюсе S̄ = S0·sinδ",
          abs(polar_day - expected) < 1e-9,
          f"{polar_day:.4f} против {expected:.4f}")
    check("суточное: полярная ночь на полюсе S̄ = 0",
          abs(cfg_t.daily_mean_flux(90.0, 270.0)) < 1e-12)
    check("суточное: в южном полушарии день и ночь меняются местами",
          abs(cfg_t.daily_mean_flux(-90.0, 270.0) - expected) < 1e-9
          and abs(cfg_t.daily_mean_flux(-90.0, 90.0)) < 1e-12)
    check("суточное: симметрия S̄(φ, λ) = S̄(−φ, λ+180°)",
          max(abs(cfg_t.daily_mean_flux(45.0, lam)
                  - cfg_t.daily_mean_flux(-45.0, lam + 180.0))
              for lam in (0.0, 90.0, 210.0)) < 1e-12)
    try:
        cfg_t.daily_mean_flux(95.0, 0.0)
        check("суточное: широта вне [-90, 90] отклоняется", False, "ошибки нет")
    except ValueError:
        check("суточное: широта вне [-90, 90] отклоняется", True)

    # --- 11. Месячное и годовое среднее ------------------------------------
    monthly_flat = cfg_flat.monthly_mean_flux(LAT)
    check("месячное: форма (12, N)",
          monthly_flat.shape == (MONTH_COUNT, LAT.size), str(monthly_flat.shape))
    check("месячное ε=0, e=0: все месяцы равны",
          float(np.max(np.abs(monthly_flat - monthly_flat[0]))) < 1e-12)
    expected = s0 * np.cos(np.radians(LAT)) / math.pi
    check("месячное ε=0, e=0: S0·cosφ/π",
          float(np.max(np.abs(monthly_flat - expected[None, :]))) < 1e-9)
    cfg_gen = make(ecc=0.3, tilt=23.44, peri=40.0)
    monthly = cfg_gen.monthly_mean_flux(LAT)
    check("месячное e>0: нет NaN/inf",
          bool(np.all(np.isfinite(monthly))))
    check("месячное e>0: значения ≥ 0",
          float(monthly.min()) >= 0.0)
    check("месячное e>0: значения ≤ S0/(1−e)²",
          float(monthly.max()) <= s0 / (1.0 - 0.3) ** 2 + 1e-9,
          f"{monthly.max():.4f}")
    cfg30 = make(ecc=0.0, tilt=30.0)
    polar = cfg30.monthly_mean_flux(np.array([90.0, -90.0]))
    check("месячное ε=30: на полюсе есть полярная ночь (0)",
          float(polar[:, 0].min()) == 0.0 and float(polar[:, 1].min()) == 0.0,
          f"{polar[:, 0].min():.3g}")
    check("месячное ε=30: на полюсе есть полярный день (> 0)",
          float(polar[:, 0].max()) > 0.0 and float(polar[:, 1].max()) > 0.0)
    annual = cfg_gen.annual_mean_flux(LAT)
    check("годовое: форма (N,)", annual.shape == LAT.shape, str(annual.shape))

    for ecc in (0.0, 0.3):
        for tilt in (0.0, 23.44):
            cfg_b = make(ecc=ecc, tilt=tilt, peri=0.0)
            mean = area_mean(cfg_b.annual_mean_flux(LAT), LAT)
            expected = s0 / (4.0 * math.sqrt(1.0 - ecc * ecc))
            check(f"годовой баланс e={ecc}, ε={tilt}°: S0/(4√(1−e²)) ±0,1 %",
                  abs(mean - expected) <= 1e-3 * expected,
                  f"{mean:.4f} против {expected:.4f}")

    # Асимметрия сезонов от ϖ: перигелий в северное лето усиливает его.
    cfg_north_peri = make(ecc=0.3, tilt=23.44, peri=90.0)
    poles = cfg_north_peri.monthly_mean_flux(np.array([90.0, -90.0]))
    north_max = float(poles[:, 0].max())
    south_max = float(poles[:, 1].max())
    check("ϖ=90°: северное лето у полюса сильнее южного",
          north_max > 2.0 * south_max,
          f"север {north_max:.2f}, юг {south_max:.2f}")
    cfg_south_peri = make(ecc=0.3, tilt=23.44, peri=270.0)
    poles2 = cfg_south_peri.monthly_mean_flux(np.array([90.0, -90.0]))
    check("ϖ=270°: южное лето у полюса сильнее северного",
          float(poles2[:, 1].max()) > 2.0 * float(poles2[:, 0].max()),
          f"север {poles2[:, 0].max():.2f}, юг {poles2[:, 1].max():.2f}")

    check("детерминизм: два прогона побитово равны",
          np.array_equal(monthly, cfg_gen.monthly_mean_flux(LAT)))
    annual_64 = cfg_gen.annual_mean_flux(LAT, samples_per_month=64)
    check("квадратура: 8 и 64 точки расходятся < 0,1 %",
          float(np.max(np.abs(annual_64 - annual)
                       / np.maximum(annual, 1e-12))) < 1e-3)
    for name, kwargs in (
            ("samples_per_month=0", dict(samples_per_month=0)),
            ("samples_per_month=8,5", dict(samples_per_month=8.5))):
        try:
            cfg_gen.monthly_mean_flux(LAT, **kwargs)
            check(f"месячное: {name} отклоняется", False, "ошибки нет")
        except ValueError:
            check(f"месячное: {name} отклоняется", True)
    for name, lat in (("2D-широты", np.zeros((2, 2))),
                      ("широта 100°", np.array([100.0])),
                      ("NaN-широта", np.array([float("nan")]))):
        try:
            cfg_gen.monthly_mean_flux(lat)
            check(f"месячное: {name} отклоняется", False, "ошибки нет")
        except ValueError:
            check(f"месячное: {name} отклоняется", True)

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
