#!/usr/bin/env python3
"""Проверки орбитального пути INSOLATION (дизайн orbit-seasons-sea-ice §5.1).

Покрытие: OrbitConfig e=0/ε=0, e=0/ε=23.44, e>0/ϖ (фаза/асимметрия),
tidal_lock (12 одинаковых срезов), формы/валидация, mesh-обёртка,
регресс старых функций.

Запуск: python tests/test_climate_insolation_orbit.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path
from types import SimpleNamespace

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import insolation  # noqa: E402
from planetgen.orbit import OrbitConfig  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def make_fake_mesh(lat, lon):
    cells = [SimpleNamespace(id=i, center_lat=float(lat[i]), center_lon=float(lon[i]))
             for i in range(len(lat))]
    return SimpleNamespace(cells=cells)


def area_mean_cells(values, lat_deg):
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    weights = np.cos(lat)
    total = float(weights.sum())
    return float((np.asarray(values, dtype=float) * weights).sum() / total)


def main() -> int:
    s0 = 1361.0
    lat = np.linspace(89.5, -89.5, 180)
    lon = np.linspace(-179.0, 179.0, 180)  # те же N, что и lat (поля по ячейкам)

    # --- 1. e=0, ε=0: месяцы одинаковы, зонально S0*cosφ/pi, годовой mean = S0/4 ---
    orbit0 = OrbitConfig(eccentricity=0.0, obliquity_deg=0.0,
                         perihelion_longitude_deg=0.0, period_days=365.25,
                         solar_constant_wm2=s0)
    out0 = insolation.insolation_cells_orbit(lat, lon, orbit0, samples_per_month=8)
    monthly0 = out0["monthly"]
    annual0 = out0["annual"]
    check("e=0/ε=0: форма monthly (12, N)", monthly0.shape == (12, lat.size),
          str(monthly0.shape))
    check("e=0/ε=0: month_boundaries_days len=13", len(out0["month_boundaries_days"]) == 13,
          str(len(out0["month_boundaries_days"])))
    check("e=0/ε=0: month_weights (12,) сумма=1",
          np.asarray(out0["month_weights"]).shape == (12,)
          and abs(float(np.sum(out0["month_weights"])) - 1.0) < 1e-12,
          f"shape={np.asarray(out0['month_weights']).shape} sum={np.sum(out0['month_weights'])}")
    expected0 = s0 * np.cos(np.radians(lat)) / math.pi
    check("e=0/ε=0: monthly одинаков по месяцам",
          np.max(np.abs(monthly0 - monthly0[0:1])) < 1e-9,
          f"max delta={np.max(np.abs(monthly0 - monthly0[0:1])):.3g}")
    check("e=0/ε=0: monthly = S0*cosφ/pi",
          np.max(np.abs(monthly0[0] - expected0)) < 1e-6 * s0,
          f"max |Δ|={np.max(np.abs(monthly0[0] - expected0)):.3g}")
    mean0 = area_mean_cells(annual0, lat)
    check("e=0/ε=0: годовой area mean = S0/4 ±0.1%",
          abs(mean0 - s0 / 4.0) <= 0.001 * s0 / 4.0,
          f"{mean0:.6f} vs {s0/4.0:.6f}")

    # --- 2. e=0, ε=23.44: сезонный ход, полушария противофазны, 12xN ---
    orbit23 = OrbitConfig(eccentricity=0.0, obliquity_deg=23.44,
                          perihelion_longitude_deg=0.0, period_days=365.25,
                          solar_constant_wm2=s0)
    out23 = insolation.insolation_cells_orbit(lat, lon, orbit23, samples_per_month=8)
    m23 = out23["monthly"]
    check("e=0/ε=23.44: форма (12,N)", m23.shape == (12, lat.size), str(m23.shape))
    north = lat > 30.0
    south = lat < -30.0
    # северное лето (месяц ~6, индекс 5 = июньский сектор 150-180°? в нашей модели m=0 -> M~15deg)
    # при ϖ=0, λs=M, m=0 это около равноденствия (0-30deg), m=3 около 90-120deg (северное лето)
    north_summer = float(np.mean(m23[3, north]))
    north_winter = float(np.mean(m23[9, north]))
    south_summer = float(np.mean(m23[9, south]))
    south_winter = float(np.mean(m23[3, south]))
    check("e=0/ε=23.44: север летом больше зимы", north_summer > north_winter,
          f"summer={north_summer:.3f} winter={north_winter:.3f}")
    check("e=0/ε=23.44: юг летом (m=9) больше зимы (m=3)", south_summer > south_winter,
          f"summer={south_summer:.3f} winter={south_winter:.3f}")
    check("e=0/ε=23.44: полушария противофазны (m=3 north>south, m=9 south>north)",
          float(np.mean(m23[3, north])) > float(np.mean(m23[3, south]))
          and float(np.mean(m23[9, south])) > float(np.mean(m23[9, north])))
    # сезонный ход присутствует
    amp = np.max(m23, axis=0) - np.min(m23, axis=0)
    check("e=0/ε=23.44: есть сезонная амплитуда", float(np.max(amp)) > 50.0,
          f"max amp={float(np.max(amp)):.3f}")

    # --- 3. e>0/ϖ сдвигает фазу/асимметрию ---
    orbit_e1 = OrbitConfig(eccentricity=0.1, obliquity_deg=23.44,
                           perihelion_longitude_deg=0.0, period_days=365.25,
                           solar_constant_wm2=s0)
    orbit_e2 = OrbitConfig(eccentricity=0.1, obliquity_deg=23.44,
                           perihelion_longitude_deg=180.0, period_days=365.25,
                           solar_constant_wm2=s0)
    m_e1 = insolation.monthly_flux_cells_orbit(lat, lon, orbit_e1, samples_per_month=8)
    m_e2 = insolation.monthly_flux_cells_orbit(lat, lon, orbit_e2, samples_per_month=8)
    # перигелий в разной долготе меняет распределение по месяцам
    check("e>0/ϖ: смена ϖ меняет месячное распределение",
          np.max(np.abs(m_e1 - m_e2)) > 1.0,
          f"max |Δ|={np.max(np.abs(m_e1 - m_e2)):.3g}")
    # асимметрия: при e>0 годовая не равна круговой точно по месяцам, но планетарное среднее ~S0/(4*sqrt(1-e^2))
    annual_e1 = m_e1.mean(axis=0)
    mean_e1 = area_mean_cells(annual_e1, lat)
    expected_e1 = (s0 / 4.0) / math.sqrt(1.0 - 0.1 * 0.1)
    check("e>0: годовой area mean ≈ S0/(4*sqrt(1-e^2)) ±1%",
          abs(mean_e1 - expected_e1) <= 0.01 * expected_e1,
          f"{mean_e1:.6f} vs {expected_e1:.6f}")
    # фазовая асимметрия: пик месяца для северного пояса смещается
    peak1 = int(np.argmax(np.mean(m_e1[:, north], axis=1)))
    peak2 = int(np.argmax(np.mean(m_e2[:, north], axis=1)))
    check("e>0/ϖ: смена ϖ сдвигает фазу (пик месяца отличается или форма отличается)",
          peak1 != peak2 or np.max(np.abs(np.mean(m_e1[:, north], axis=1) - np.mean(m_e2[:, north], axis=1))) > 1.0,
          f"peak1={peak1} peak2={peak2}")

    # --- 4. tidal_lock даёт 12 одинаковых срезов ---
    out_tl = insolation.insolation_cells_orbit(lat, lon, orbit23, tidal_lock=True,
                                               phi0_deg=15.0, lam0_deg=30.0)
    m_tl = out_tl["monthly"]
    check("tidal_lock: форма (12,N)", m_tl.shape == (12, lat.size), str(m_tl.shape))
    check("tidal_lock: 12 одинаковых срезов",
          np.max(np.abs(m_tl - m_tl[0:1])) < 1e-12,
          f"max delta={np.max(np.abs(m_tl - m_tl[0:1])):.3g}")
    # соответствует tidal_locked_cells с s0 из orbit
    ref_tl = insolation.tidal_locked_cells(lat, lon, phi0_deg=15.0, lam0_deg=30.0, s0=s0)
    check("tidal_lock: совпадает с tidal_locked_cells",
          np.max(np.abs(m_tl[0] - ref_tl)) < 1e-12,
          f"max |Δ|={np.max(np.abs(m_tl[0] - ref_tl)):.3g}")

    # --- 5. Формы/валидация ---
    try:
        insolation.monthly_flux_cells_orbit(lat[:10], lon[:9], orbit0)
        check("валидация: разная длина lat/lon -> ошибка", False, "ошибка не брошена")
    except ValueError:
        check("валидация: разная длина lat/lon -> ошибка", True)
    bad_lat = lat.copy()
    bad_lat[0] = np.nan
    try:
        insolation.monthly_flux_cells_orbit(bad_lat, lon, orbit0)
        check("валидация: NaN lat -> ошибка", False, "ошибка не брошена")
    except ValueError:
        check("валидация: NaN lat -> ошибка", True)
    bad_lon = lon.copy()
    bad_lon[5] = np.inf
    try:
        insolation.monthly_flux_cells_orbit(lat, bad_lon, orbit0)
        check("валидация: inf lon -> ошибка", False, "ошибка не брошена")
    except ValueError:
        check("валидация: inf lon -> ошибка", True)
    # annual shape
    ann = insolation.annual_flux_cells_orbit(lat, lon, orbit0)
    check("annual_flux_cells_orbit: форма (N,)", ann.shape == (lat.size,), str(ann.shape))

    # --- 6. mesh-обёртка (fake mesh) даёт те же значения ---
    mesh = make_fake_mesh(lat[:20], lon[:20])
    out_mesh = insolation.insolation_mesh_orbit(mesh, orbit23, samples_per_month=8)
    out_cells = insolation.insolation_cells_orbit(lat[:20], lon[:20], orbit23, samples_per_month=8)
    check("mesh-обёртка: annual совпадает",
          np.allclose(out_mesh["annual"], out_cells["annual"], atol=0.0, rtol=0.0),
          f"max |Δ|={np.max(np.abs(out_mesh['annual']-out_cells['annual'])):.3g}")
    check("mesh-обёртка: monthly совпадает",
          np.allclose(out_mesh["monthly"], out_cells["monthly"], atol=0.0, rtol=0.0),
          f"max |Δ|={np.max(np.abs(out_mesh['monthly']-out_cells['monthly'])):.3g}")
    check("mesh-обёртка: boundaries совпадают",
          out_mesh["month_boundaries_days"] == out_cells["month_boundaries_days"])
    check("mesh-обёртка: weights совпадают",
          np.allclose(out_mesh["month_weights"], out_cells["month_weights"], atol=0.0))

    # --- 7. Регресс/смоук старых функций ---
    # старый monthly_mean_flux vs orbit.monthly_mean_flux при e=0 (равные 30° сектора = равные временные месяцы)
    old = insolation.monthly_mean_flux(lat, tilt_deg=23.44, s0=s0, ecc=0.0, samples_per_month=8)
    new = orbit23.monthly_mean_flux(lat, samples_per_month=8)
    check("регресс e=0: старый monthly_mean_flux == orbit.monthly_mean_flux (tol 1e-9)",
          np.max(np.abs(old - new)) < 1e-9,
          f"max |Δ|={np.max(np.abs(old - new)):.3g}")
    # старые функции smoke
    old_cells = insolation.insolation_cells(lat, lon, 23.44, s0=s0, ecc=0.0, samples_per_month=8)
    check("smoke: старый insolation_cells форма",
          old_cells["annual"].shape == (lat.size,) and old_cells["monthly"].shape == (12, lat.size))
    old_mesh = insolation.insolation_mesh(mesh, 23.44, s0=s0, ecc=0.0, samples_per_month=8)
    check("smoke: старый insolation_mesh работает",
          old_mesh["annual"].shape == (20,) and old_mesh["monthly"].shape == (12, 20))
    # tidal_lock старый путь
    old_tl = insolation.insolation_cells(lat[:10], lon[:10], 23.44, s0=s0, tidal_lock=True)
    check("smoke: старый tidal_lock 12 одинаковых срезов",
          np.max(np.abs(old_tl["monthly"] - old_tl["monthly"][0:1])) < 1e-12)

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
