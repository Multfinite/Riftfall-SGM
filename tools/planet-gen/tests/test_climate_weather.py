#!/usr/bin/env python3
"""Тесты стадии WEATHER (спека Г §7.9).

Проверки §10:
- п.8: |V| <= 100 м/с; T и P в разумных диапазонах;
- п.1/§7.9.6: детерминизм - два вызова sample() в один момент
  дают побитово равный результат (чистая функция seed/lat/lon/t);
- §7.9.1/7.9.7: билинейная выборка и линейная интерполяция
  месячных срезов по фазе года;
- §7.9.2: суточный ход с пиком ~15:00 местного времени;
- непрерывность по t и по пространству (малые шаги -> малые
  изменения);
- §7.5.6 [Г]: windKind 4 (муссон) - разворот знака месячных
  ветров (открытый вопрос CLIMATE-03 решён месячными срезами).

Запуск: python tests/test_climate_weather.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

# Консоли Windows пишут в cp1251: системные символы в выводе ломаются.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import surface, weather  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


NY, NX = 12, 24
SEED = 0x5EED


def build_model(year_seconds: float = 365.25 * 86400.0):
    """Синтетическая планета: тёплый влажный экватор, сухие полюса."""
    lat = 90.0 - (np.arange(NY) + 0.5) * 180.0 / NY
    lon = -180.0 + (np.arange(NX) + 0.5) * 360.0 / NX
    water = np.broadcast_to((lat < 0.0)[:, None], (NY, NX)).copy()
    lat_g = np.broadcast_to(lat[:, None], (NY, NX))
    t_sfc = 27.0 - 45.0 * (np.abs(lat_g) / 90.0) ** 1.5
    f_c = np.where(water, surface.F_C_BASE, 1.0)
    a_season = surface.seasonal_amplitude_k(f_c)
    t_month = surface.monthly_temperatures(t_sfc, a_season, lat)
    p_year = 2500.0 * np.cos(np.radians(lat_g)) ** 2 + 200.0
    cloud = np.clip(0.3 + 0.4 * p_year / 2700.0, 0.0, 1.0)
    w = 10.0 + 30.0 * p_year / 2700.0
    moisture_out = {"precip_mm_year": p_year, "cloudiness": cloud, "w": w}
    surf_out = {"t_month": t_month, "f_c": f_c, "a_season": a_season}
    model = weather.WeatherModel.from_stages(
        lat, water, surf_out, moisture_out, SEED, year_seconds=year_seconds)
    return model, lat, lon


def main() -> int:
    model, lat, lon = build_model()

    # --- 1. Детерминизм §7.9.6: два вызова - один результат ---
    args = (12.5, 30.0, 3600.0 * 24 * 3 + 7200.0)
    r1 = model.sample(*args)
    r2 = model.sample(0.0, 0.0, 1.0)  # чужой вызов между ними
    r3 = model.sample(*args)
    det = all(r1[k] == r3[k] for k in r1)
    check("Детерминизм: два вызова в один момент побитово равны", det)

    # --- 2. Диапазоны §10 п.8 ---
    ok = True
    worst = {}
    for la in range(-80, 81, 17):
        for lo in range(-170, 171, 40):
            for t in (0.0, 1.0e6, 3.7e7, 1.23e8):
                r = model.sample(float(la), float(lo), t)
                v = math.hypot(r["windU"], r["windV"])
                if (not (-120.0 <= r["temperatureC"] <= 120.0)
                        or not (0.0 <= r["precipitationMmPerHour"] <= 200.0)
                        or not (0.0 <= r["cloudPercent"] <= 100.0)
                        or not (300.0 < r["pressureHpa"] < 1500.0)
                        or v > 100.0 + 1e-9):
                    ok = False
                    worst = {"lat": la, "lon": lo, "t": t, "r": r}
                    break
    check("Диапазоны: |V|<=100 м/с, T, P, облачность, давление в норме", ok,
          str(worst)[:200])
    finite = all(math.isfinite(x) for x in r1.values())
    check("Диапазоны: все значения конечны", finite)

    # --- 3. Непрерывность по t ---
    t0 = 5.0e6
    ok = True
    bad = ""
    for dt, lim in ((1.0, (0.02, 0.02, 0.06, 0.2)),
                    (60.0, (0.2, 0.15, 0.6, 0.6)),
                    (3600.0, (6.0, 6.0, 8.0, 20.0))):
        a = model.sample(12.5, 30.0, t0)
        b = model.sample(12.5, 30.0, t0 + dt)
        dT = abs(b["temperatureC"] - a["temperatureC"])
        dP = abs(b["precipitationMmPerHour"] - a["precipitationMmPerHour"])
        dV = math.hypot(b["windU"] - a["windU"], b["windV"] - a["windV"])
        dC = abs(b["cloudPercent"] - a["cloudPercent"])
        if dT > lim[0] or dP > lim[1] or dV > lim[2] or dC > lim[3]:
            ok = False
            bad = f"dt={dt}: dT={dT:.3g} dP={dP:.3g} dV={dV:.3g} dC={dC:.3g}"
            break
    check("Непрерывность по t: малый шаг -> малое изменение", ok, bad)
    # шов суток (окно смешивания) тоже непрерывен
    lon_sh = 30.0
    t_sh = 10 * 86400.0 + 0.01 * 86400.0 - lon_sh / 360.0 * 86400.0
    a = model.sample(12.5, lon_sh, t_sh - 30.0)
    b = model.sample(12.5, lon_sh, t_sh + 30.0)
    dT = abs(b["temperatureC"] - a["temperatureC"])
    dP = abs(b["precipitationMmPerHour"] - a["precipitationMmPerHour"])
    check("Непрерывность по t: шов суток", dT < 0.5 and dP < 0.5,
          f"dT={dT:.3g} dP={dP:.3g}")

    # --- 4. Непрерывность по пространству ---
    ok = True
    bad = ""
    for dlat, dlon, lim in ((0.01, 0.0, (0.3, 0.1, 1.0, 2.0)),
                            (0.0, 0.01, (0.3, 0.1, 1.0, 2.0)),
                            (0.05, 0.05, (1.5, 0.8, 3.0, 8.0))):
        a = model.sample(12.5, 30.0, 5.0e6)
        b = model.sample(12.5 + dlat, 30.0 + dlon, 5.0e6)
        dT = abs(b["temperatureC"] - a["temperatureC"])
        dP = abs(b["precipitationMmPerHour"] - a["precipitationMmPerHour"])
        dV = math.hypot(b["windU"] - a["windU"], b["windV"] - a["windV"])
        dC = abs(b["cloudPercent"] - a["cloudPercent"])
        if dT > lim[0] or dP > lim[1] or dV > lim[2] or dC > lim[3]:
            ok = False
            bad = f"d=({dlat},{dlon}): dT={dT:.3g} dP={dP:.3g} dV={dV:.3g} dC={dC:.3g}"
            break
    check("Непрерывность по пространству: малый шаг -> малое изменение", ok, bad)

    # --- 5. Интерполяция месячных срезов §7.9.7 ---
    # 360-дневный календарь: месяц = ровно 30 суток, фаза месяца и
    # час суток совмещаются (365,25-дневный год даёт дрейф часа).
    model360, _, _ = build_model(year_seconds=360.0 * 86400.0)
    year = model360.year_seconds
    # полночь по фазе года: месяц = целые сутки, час суток одинаков
    ta = 2.0 / 12.0 * year
    tb = 3.0 / 12.0 * year
    tmid = (ta + tb) / 2.0
    Ta = model360.sample(45.0, 30.0, ta)["temperatureC"]
    Tb = model360.sample(45.0, 30.0, tb)["temperatureC"]
    Tm = model360.sample(45.0, 30.0, tmid)["temperatureC"]
    lin = 0.5 * (Ta + Tb)
    check("Интерполяция месяцев: T в середине месяца = среднее соседних",
          abs(Tm - lin) < 1e-6, f"Tm={Tm} lin={lin}")

    # --- 6. Суточный ход: пик ~15:00 §7.9.2 ---
    t_day = model.period_seconds
    hour15 = 15.0 / 24.0 * t_day - 30.0 / 360.0 * t_day  # локальные 15:00
    t15 = hour15 + 0.0
    t3 = t15 + 0.5 * t_day
    t12 = hour15 - 3.0 / 24.0 * t_day
    t18 = hour15 + 3.0 / 24.0 * t_day
    T15 = model.sample(45.0, 30.0, t15)["temperatureC"]
    T3 = model.sample(45.0, 30.0, t3)["temperatureC"]
    T12 = model.sample(45.0, 30.0, t12)["temperatureC"]
    T18 = model.sample(45.0, 30.0, t18)["temperatureC"]
    check("Суточный ход: T(15:00) > T(03:00) более чем на 10 K",
          T15 - T3 > 10.0, f"T15={T15:.2f} T3={T3:.2f}")
    check("Суточный ход: 15:00 - локальный пик",
          T15 > T12 and T15 > T18,
          f"T12={T12:.2f} T15={T15:.2f} T18={T18:.2f}")

    # --- 7. Муссон [Г]: разворот месячных ветров -> windKind 4 ---
    m12 = np.arange(12)[:, None, None]
    lat_m = np.linspace(80.0, -80.0, 18)
    u = np.zeros((12, 18, 4))
    for i, la in enumerate(np.abs(lat_m)):
        if la < 30.0:
            m0 = 4.0 if lat_m[i] > 0 else 10.0
            summer = np.abs((np.arange(12) - m0 + 6.0) % 12.0 - 6.0) < 3.0
            u[:, i, :] = np.where(summer, 8.0, -8.0).reshape(12, 1)
        elif la < 60.0:
            u[:, i, :] = 5.0
        else:
            u[:, i, :] = -5.0
    kind = weather.classify_monsoon(u, lat_m)
    kinds = set(int(k) for k in kind)
    tropical = {int(kind[i]) for i, la in enumerate(np.abs(lat_m)) if la < 30.0}
    mid = {int(kind[i]) for i, la in enumerate(np.abs(lat_m)) if 30.0 <= la < 60.0}
    polar = {int(kind[i]) for i, la in enumerate(np.abs(lat_m)) if la >= 60.0}
    check("Муссон: тропические строки с разворотом -> windKind 4",
          tropical == {4}, f"kinds={sorted(kinds)} trop={tropical}")
    check("Муссон: западный перенос 30..60 не тронут -> 2", mid == {2},
          f"mid={mid}")
    check("Муссон: полярные восточные -> 3", polar == {3}, f"polar={polar}")

    # --- 8. Чистота функции: модель не меняет состояние ---
    before = model.sample(0.0, 0.0, 1.0e6)
    for _ in range(5):
        model.sample(12.5, 30.0, 5.0e6)
    after = model.sample(0.0, 0.0, 1.0e6)
    check("Чистота: повторный вызов после других точек тот же",
          all(before[k] == after[k] for k in before))

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
