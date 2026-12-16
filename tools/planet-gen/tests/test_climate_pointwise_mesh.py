#!/usr/bin/env python3
"""Тесты точечных стадий климата на полигональных ячейках Mesh (T04).

Покрывает ячеечный/mesh-режим модулей `planetgen/climate/`:
- INSOLATION: `insolation_cells`/`insolation_mesh`, `monthly/annual_flux_cells`,
  `tidal_locked_cells` — зональный месячный расчёт по широте центров и
  приливный захват по долготе; годовая средняя планеты = S0/4 ±0,1 %;
- ALBEDO: `albedo_cells`/`albedo_mesh`, `smooth_cells` — элементные формулы
  на полях `(N,)`, сглаживание по замкнутой окрестности графа соседей;
- ENERGY_BALANCE: `energy_balance_cells`/`energy_balance_mesh` — зональный
  поясной расчёт (FFT по поясам, ровно steps шагов, те же метрика/схема) с
  раздачей на ячейки по широте центров; чекпоинт `{"t_hat"}`;
- SURFACE_CORRECTIONS: `surface_corrections_cells`/`surface_corrections_mesh`,
  `coast_distance_cells`/`coast_distance_mesh` (Дейкстра по рёбрам графа),
  `monthly_temperatures_cells` (фаза по полушарию, `hemisphere_sign`).

Проверки приёмки T04:
(а) физические диапазоны и конечность всех полей (без NaN/inf);
(б) сравнение зональных сред на тех же параметрах с растровой версией
    (72×36): допуск 5 % для T (в K), альбедо, поглощённого потока/баланса
    (`ZONAL_TOL = 0.05`); для поверхностных поправок у берега — 10 %
    (`ZONAL_TOL_LOOSE = 0.10`); полосы 10°;
(в) детерминизм (два прогона побитово равны), ошибки входов — `ValueError`.

Существующий растровый путь не изменён и проверяется отдельными тестами
(`test_climate_{insolation,albedo,ebalance,surface}.py`).

Запуск standalone: `python tests/test_climate_pointwise_mesh.py` (cwd
`tools/planet-gen`).
"""

from __future__ import annotations

import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo, ebalance, insolation, mesh, surface  # noqa: E402
from planetgen.climate import sampling  # noqa: E402

FAILURES = 0

# ── зафиксированные допуски сравнения с растровой версией ─────────────────
ZONAL_TOL = 0.05          # 5 %: T (в K), альбедо, поглощённый поток/баланс
ZONAL_TOL_LOOSE = 0.10    # 10 %: поправки поверхностного слоя у берега
T_ABS_TOL_K = 2.0         # абсолютный допуск зональной средней T, K
BAND_DEG = 10.0           # ширина широтной полосы сравнения, градусы
MESH_FREQ = 32            # икосаэдрическая сетка ~1,9°, N = 10·freq²+2
MESH_REFINE_LEVELS = 0    # равномерная база (без сгущения)
NY, NX = 36, 72           # растровая сверка (шаг 5°, как в test_climate_*)
LAT_R = np.linspace(90.0 - 0.5 * 180.0 / NY, -90.0 + 0.5 * 180.0 / NY, NY)
LON_R = np.linspace(-180.0 + 0.5 * 360.0 / NX,
                    180.0 - 0.5 * 360.0 / NX, NX)
S0 = insolation.S0_DEFAULT
TILT_DEG = 23.44
LAND_ALBEDO = 0.30        # верхняя граница диапазона суши спеки §7.2
N_BANDS = int(round(180.0 / BAND_DEG))


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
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


# ── широтные полосы и зональные средние ───────────────────────────────────
def band_index(lat_deg: np.ndarray) -> np.ndarray:
    """Индекс полосы 10° (0 — северная [80°, 90°], N_BANDS−1 — южная)."""
    idx = np.floor((90.0 - np.asarray(lat_deg, dtype=float)) / BAND_DEG)
    return np.clip(idx.astype(np.int64), 0, N_BANDS - 1)


def mesh_band_means(values: np.ndarray, lat_cells: np.ndarray,
                    areas: np.ndarray) -> np.ndarray:
    """Средние по полосам на меше, взвешенные площадями ячеек."""
    idx = band_index(lat_cells)
    num = np.bincount(idx, weights=np.asarray(values, dtype=float) * areas,
                      minlength=N_BANDS)
    den = np.bincount(idx, weights=areas, minlength=N_BANDS)
    return num / den


_R_LAT_EDGES = 90.0 - np.arange(NY + 1) * (180.0 / NY)
_ROW_WEIGHTS = (np.sin(np.radians(_R_LAT_EDGES[:-1]))
                - np.sin(np.radians(_R_LAT_EDGES[1:])))


def raster_band_means(row_values: np.ndarray) -> np.ndarray:
    """Средние по полосам на растре 72×36 (вес ряда — площадь пояса)."""
    vals = np.asarray(row_values, dtype=float)
    if vals.ndim == 2:
        vals = vals.mean(axis=1)
    idx = band_index(LAT_R)
    num = np.bincount(idx, weights=vals * _ROW_WEIGHTS, minlength=N_BANDS)
    den = np.bincount(idx, weights=_ROW_WEIGHTS, minlength=N_BANDS)
    return num / den


def rel_errors(mesh_vals: np.ndarray, raster_vals: np.ndarray,
               offset: float = 0.0) -> np.ndarray:
    """Относительные ошибки полос к растровому значению (+offset)."""
    ref = np.abs(raster_vals + offset)
    return np.abs(mesh_vals - raster_vals) / np.maximum(ref, 1e-12)


def p2_of_sin_lat(lat_deg: np.ndarray) -> np.ndarray:
    x = np.sin(np.radians(np.asarray(lat_deg, dtype=float)))
    return 0.5 * (3.0 * x * x - 1.0)


def main() -> int:
    t_start = time.perf_counter()

    # ── 0. API и фикстура меша ────────────────────────────────────────────
    api = [
        (insolation, ("monthly_flux_cells", "annual_flux_cells",
                      "tidal_locked_cells", "insolation_cells",
                      "insolation_mesh")),
        (albedo, ("smooth_cells", "albedo_cells", "albedo_mesh")),
        (ebalance, ("belt_index", "belt_centers_deg",
                    "energy_balance_cells", "energy_balance_mesh")),
        (surface, ("coast_distance_cells", "coast_distance_mesh",
                   "monthly_temperatures_cells", "surface_corrections_cells",
                   "surface_corrections_mesh")),
    ]
    for mod, names in api:
        missing = [nm for nm in names if not hasattr(mod, nm)]
        check(f"{mod.__name__.split('.')[-1]}: экспорт ячеечного режима",
              not missing, f"нет: {missing}")

    t0 = time.perf_counter()
    m = mesh.build_mesh(freq=MESH_FREQ, refine_levels=MESH_REFINE_LEVELS)
    n = m.n_cells
    lat_m, lon_m = sampling.mesh_center_latlon(m)
    areas = np.array([cell.area_m2 for cell in m.cells], dtype=float)
    neighbors = [list(cell.neighbors) for cell in m.cells]
    print(f"меш: N={n}, E={m.n_edges}, build {time.perf_counter() - t0:.3f} с")
    check("фикстура: меш не пуст и площади положительны",
          n > 0 and bool(np.all(areas > 0.0)))
    check("фикстура: центры — массивы (N,)",
          lat_m.shape == (n,) and lon_m.shape == (n,))

    # ── 1. INSOLATION на ячейках ──────────────────────────────────────────
    ins_mesh = insolation.insolation_mesh(m, TILT_DEG, S0)
    annual = ins_mesh["annual"]
    monthly = ins_mesh["monthly"]
    ins_cells = insolation.insolation_cells(lat_m, lon_m, TILT_DEG, S0)
    check("INSOLATION: формы annual (N,) и monthly (12, N)",
          annual.shape == (n,) and monthly.shape == (12, n),
          f"{annual.shape}, {monthly.shape}")
    check("INSOLATION: все значения конечны",
          bool(np.all(np.isfinite(annual)) and np.all(np.isfinite(monthly))))
    check("INSOLATION: диапазон [0, S0]",
          float(annual.min()) >= -1e-9 and float(annual.max()) <= S0 + 1e-9
          and float(monthly.min()) >= -1e-9
          and float(monthly.max()) <= S0 + 1e-9,
          f"annual [{annual.min():.3f}, {annual.max():.3f}]")
    check("INSOLATION: mesh-режим == ячеечный режим (побитово)",
          np.array_equal(annual, ins_cells["annual"])
          and np.array_equal(monthly, ins_cells["monthly"]))
    check("INSOLATION: monthly_flux_cells == растровая monthly_mean_flux",
          np.array_equal(monthly,
                         insolation.monthly_mean_flux(lat_m, TILT_DEG, S0)))
    mean_global = float(np.sum(annual * areas) / np.sum(areas))
    check("INSOLATION: годовая средняя планеты = S0/4 ±0,1 %",
          abs(mean_global - S0 / 4.0) <= 0.001 * S0 / 4.0,
          f"{mean_global:.4f} против {S0 / 4.0:.4f} Вт/м²")

    # (б) зональные средние vs растровая версия (72×36)
    ann_r = insolation.annual_mean_flux(LAT_R, TILT_DEG, S0)
    rel_ins = rel_errors(mesh_band_means(annual, lat_m, areas),
                         raster_band_means(ann_r))
    check(f"INSOLATION: зональные средние vs растр ≤ {ZONAL_TOL:.0%}",
          float(rel_ins.max()) <= ZONAL_TOL,
          f"max отн. ошибка {float(rel_ins.max()) * 100:.3f} %")

    # приливный захват: формула по центрам ячеек, без сезонности
    lat_tl = np.array([15.0, -15.0, 0.0, 45.0])
    lon_tl = np.array([30.0, 210.0, 60.0, 30.0])
    tl = insolation.tidal_locked_cells(lat_tl, lon_tl, 15.0, 30.0, S0)
    expect_tl = S0 * np.array([
        max(0.0, np.cos(np.radians(15.0 - 15.0))
            * np.cos(np.radians(30.0 - 30.0))),
        max(0.0, np.cos(np.radians(-15.0 - 15.0))
            * np.cos(np.radians(210.0 - 30.0))),
        max(0.0, np.cos(np.radians(0.0 - 15.0))
            * np.cos(np.radians(60.0 - 30.0))),
        max(0.0, np.cos(np.radians(45.0 - 15.0))
            * np.cos(np.radians(30.0 - 30.0))),
    ])
    check("INSOLATION (прилив): формула S0·max(0, cosΔφ·cosΔλ)",
          np.max(np.abs(tl - expect_tl)) < 1e-9, f"{tl} против {expect_tl}")
    ins_tl = insolation.insolation_cells(lat_m, lon_m, TILT_DEG, S0,
                                         tidal_lock=True, phi0_deg=0.0,
                                         lam0_deg=0.0)
    check("INSOLATION (прилив): месяцы равны годовому, диапазон [0, S0]",
          bool(np.all(ins_tl["monthly"] == ins_tl["monthly"][0]))
          and float(ins_tl["annual"].min()) >= 0.0
          and float(ins_tl["annual"].max()) <= S0 + 1e-9)

    check("INSOLATION: детерминизм (два прогона побитово равны)",
          np.array_equal(annual, insolation.insolation_mesh(m, TILT_DEG, S0)["annual"]))

    assert_value_error(
        lambda: insolation.insolation_cells(lat_m[:-1], lon_m, TILT_DEG),
        "INSOLATION: несовпадение форм lat/lon → ValueError")
    assert_value_error(
        lambda: insolation.insolation_cells(np.array([95.0]), np.array([0.0]),
                                            TILT_DEG),
        "INSOLATION: широта вне [-90, 90] → ValueError")

    # ── 2. ALBEDO на ячейках ──────────────────────────────────────────────
    seed_m = 25.0 - 20.0 * p2_of_sin_lat(lat_m)
    water_zero = np.zeros(n, dtype=bool)
    alpha_mesh = albedo.albedo_mesh(m, seed_m, water_zero,
                                    land_albedo=LAND_ALBEDO)
    check("ALBEDO: форма (N,), значения конечны",
          alpha_mesh.shape == (n,) and bool(np.all(np.isfinite(alpha_mesh))))
    check("ALBEDO: α_eff в [0.06, 0.62]",
          float(alpha_mesh.min()) >= albedo.ALBEDO_OCEAN - 1e-12
          and float(alpha_mesh.max()) <= albedo.ALBEDO_ICE + 1e-12,
          f"[{alpha_mesh.min():.4f}, {alpha_mesh.max():.4f}]")
    alpha_cells = albedo.albedo_cells(seed_m, water_zero,
                                      land_albedo=LAND_ALBEDO,
                                      neighbors=neighbors)
    check("ALBEDO: mesh-режим == ячеечный режим (побитово)",
          np.array_equal(alpha_mesh, alpha_cells))

    # Сигмоида льда на ячейках (без сглаживания): пороги море −2 °C / суша 0 °C
    t_probe = np.array([6.0, 2.0, -2.0, -6.0, 0.0])
    a_sea = albedo.albedo_cells(t_probe, np.ones(5, bool), smooth=False,
                                cloudiness=0.0)
    mid_sea = 0.5 * (albedo.ALBEDO_OCEAN + albedo.ALBEDO_ICE)
    check("ALBEDO: море T=−2 °C → середина перехода; T=+2 теплее льда",
          abs(float(a_sea[2]) - mid_sea) < 1e-12 and a_sea[1] < a_sea[2] < a_sea[3],
          f"{a_sea}")
    a_land = albedo.albedo_cells(t_probe, np.zeros(5, bool), smooth=False,
                                 cloudiness=0.0)
    mid_land = 0.5 * (albedo.ALBEDO_LAND_DEFAULT + albedo.ALBEDO_ICE)
    check("ALBEDO: суша T=0 °C → середина перехода (порог 0 °C)",
          abs(float(a_land[4]) - mid_land) < 1e-12
          and abs(float(a_land[2]) - albedo.ALBEDO_LAND_DEFAULT) > 0.05,
          f"{a_land}")

    # сглаживание по графу: константа не меняется, пик гасится, среднее замкн. окр.
    const_field = np.full(n, 0.4)
    check("ALBEDO: smooth_cells сохраняет константное поле",
          float(np.max(np.abs(albedo.smooth_cells(const_field, neighbors)
                               - const_field))) < 1e-12)
    spike = np.full(n, 0.4)
    spike[0] = 0.9
    sm = albedo.smooth_cells(spike, neighbors)
    closed = [0] + neighbors[0]
    expect_center = float(np.mean(spike[closed]))
    check("ALBEDO: smooth_cells — среднее замкнутой окрестности, пик ослаблен",
          abs(float(sm[0]) - expect_center) < 1e-12 and sm[0] < 0.9
          and 0.4 < sm[0],
          f"центр {sm[0]:.5f} против {expect_center:.5f}")

    # облачность полем (N,)
    cloud_cells = np.full(n, 0.25)
    a_cloud = albedo.albedo_cells(seed_m, water_zero, land_albedo=LAND_ALBEDO,
                                  cloudiness=cloud_cells, neighbors=neighbors)
    check("ALBEDO: облачность-поле (N,) → [0.06, 0.62], конечно",
          bool(np.all(np.isfinite(a_cloud)))
          and float(a_cloud.min()) >= albedo.ALBEDO_OCEAN - 1e-12
          and float(a_cloud.max()) <= albedo.ALBEDO_ICE + 1e-12)

    # (б) зональные средние vs растровая версия
    seed_r = (25.0 - 20.0 * p2_of_sin_lat(LAT_R))[:, None] + np.zeros((NY, NX))
    alpha_r = albedo.albedo_grid(seed_r, np.zeros((NY, NX), bool),
                                 land_albedo=LAND_ALBEDO)
    rel_alb = rel_errors(mesh_band_means(alpha_mesh, lat_m, areas),
                         raster_band_means(alpha_r.mean(axis=1)))
    check(f"ALBEDO: зональные средние vs растр ≤ {ZONAL_TOL:.0%}",
          float(rel_alb.max()) <= ZONAL_TOL,
          f"max отн. ошибка {float(rel_alb.max()) * 100:.3f} %")

    check("ALBEDO: детерминизм (два прогона побитово равны)",
          np.array_equal(alpha_mesh,
                         albedo.albedo_mesh(m, seed_m, water_zero,
                                            land_albedo=LAND_ALBEDO)))
    assert_value_error(
        lambda: albedo.albedo_cells(seed_m, water_zero),
        "ALBEDO: smooth=True без neighbors → ValueError")
    assert_value_error(
        lambda: albedo.albedo_cells(seed_m, water_zero[:-1], smooth=False),
        "ALBEDO: несовпадение формы is_water → ValueError")
    assert_value_error(
        lambda: albedo.albedo_cells(seed_m, water_zero, smooth=False,
                                    cloudiness=1.5),
        "ALBEDO: cloudiness вне [0, 1] → ValueError")

    # ── 3. ENERGY_BALANCE на ячейках (зональные пояса) ───────────────────
    check("EBM: belt_centers_deg(36) == широты растровых строк 72×36",
          np.allclose(ebalance.belt_centers_deg(36), LAT_R, atol=0, rtol=0))
    bi = ebalance.belt_index(np.array([90.0, 0.0, -90.0]), 36)
    check("EBM: belt_index границ (90°→0, 0°→18, −90°→35)",
          bi.tolist() == [0, 18, 35], str(bi.tolist()))

    flux_m = insolation.annual_flux_cells(lat_m, lon_m, TILT_DEG, S0)
    T_mesh = ebalance.energy_balance_mesh(m, flux_m, alpha_mesh, water_zero)
    check("EBM: форма (N,), без NaN/inf", T_mesh.shape == (n,)
          and bool(np.all(np.isfinite(T_mesh))))
    check("EBM: T в физическом диапазоне [-70, +50] °C",
          float(T_mesh.min()) >= -70.0 and float(T_mesh.max()) <= 50.0,
          f"[{T_mesh.min():.2f}, {T_mesh.max():.2f}]")
    t_band = mesh_band_means(T_mesh, lat_m, areas)
    t_eq_band = float(0.5 * (t_band[8] + t_band[9]))      # полосы у экватора
    t_pole_band = float(0.5 * (t_band[0] + t_band[-1]))   # полярные полосы
    check("EBM: экватор теплее полюсов на 25…60 K",
          25.0 <= t_eq_band - t_pole_band <= 60.0,
          f"Δ = {t_eq_band - t_pole_band:.2f} K")

    T_cells = ebalance.energy_balance_cells(
        flux_m, alpha_mesh, water_zero, lat_m, radius=m.radius_m,
        areas=areas)
    check("EBM: mesh-режим == ячеечный режим (побитово)",
          np.array_equal(T_mesh, T_cells))
    check("EBM: детерминизм (два прогона побитово равны)",
          np.array_equal(T_mesh, ebalance.energy_balance_mesh(
              m, flux_m, alpha_mesh, water_zero)))

    # Растровый эталон на тех же параметрах (проба «суша без океана», §7.4)
    flux_r = insolation.annual_mean_flux(LAT_R, TILT_DEG, S0)
    T_raster = ebalance.energy_balance(flux_r, alpha_r,
                                       np.zeros((NY, NX), bool), LAT_R)
    t_mesh_band = mesh_band_means(T_mesh, lat_m, areas)
    t_raster_band = raster_band_means(T_raster.mean(axis=1))
    rel_t = rel_errors(t_mesh_band, t_raster_band, offset=273.15)
    check(f"EBM: зональные средние T (K) vs растр ≤ {ZONAL_TOL:.0%}",
          float(rel_t.max()) <= ZONAL_TOL,
          f"max отн. ошибка {float(rel_t.max()) * 100:.3f} %")
    check(f"EBM: |ΔT| по полосам vs растр ≤ {T_ABS_TOL_K:.1f} K",
          float(np.max(np.abs(t_mesh_band - t_raster_band))) <= T_ABS_TOL_K,
          f"max |ΔT| = {float(np.max(np.abs(t_mesh_band - t_raster_band))):.3f} K")

    # Баланс: зонально поглощённый поток (1−α)·S̄ vs растр
    absorbed_m = (1.0 - alpha_mesh) * flux_m
    absorbed_r = (1.0 - alpha_r.mean(axis=1)) * flux_r
    rel_bal = rel_errors(mesh_band_means(absorbed_m, lat_m, areas),
                         raster_band_means(absorbed_r))
    check(f"EBM: баланс поглощённого потока vs растр ≤ {ZONAL_TOL:.0%}",
          float(rel_bal.max()) <= ZONAL_TOL,
          f"max отн. ошибка {float(rel_bal.max()) * 100:.3f} %")

    # Незональное альбедо: α(lat, lon) — тот же допуск к растру
    alpha_r_nz = (0.2 + 0.1 * np.cos(np.radians(LON_R))[None, :]
                  + 0.1 * p2_of_sin_lat(LAT_R)[:, None])
    alpha_m_nz = (0.2 + 0.1 * np.cos(np.radians(lon_m))
                  + 0.1 * p2_of_sin_lat(lat_m))
    T_r_nz = ebalance.energy_balance(flux_r, alpha_r_nz,
                                     np.zeros((NY, NX), bool), LAT_R)
    T_m_nz = ebalance.energy_balance_mesh(
        m, flux_m, alpha_m_nz, np.zeros(n, bool))
    t_m_nz_band = mesh_band_means(T_m_nz, lat_m, areas)
    t_r_nz_band = raster_band_means(T_r_nz.mean(axis=1))
    rel_nz = rel_errors(t_m_nz_band, t_r_nz_band, offset=273.15)
    check(f"EBM (незональное α): зональные средние T vs растр ≤ {ZONAL_TOL:.0%}, "
          f"|ΔT| ≤ {T_ABS_TOL_K:.1f} K",
          float(rel_nz.max()) <= ZONAL_TOL
          and float(np.max(np.abs(t_m_nz_band - t_r_nz_band))) <= T_ABS_TOL_K,
          f"max отн. {float(rel_nz.max()) * 100:.3f} %, "
          f"|ΔT| {float(np.max(np.abs(t_m_nz_band - t_r_nz_band))):.3f} K")

    # Шаги фиксированы: steps=5 даёт иной результат, чем 600 (без сх-сти)
    t_fast = ebalance.energy_balance_mesh(m, flux_m, alpha_mesh, water_zero,
                                          steps=5)
    check("EBM: steps=5 отличается от steps=600 (шаги — вход схемы)",
          not np.array_equal(t_fast, T_mesh))

    # Чекпоинт по поясам: сохранённый t_hat даёт побитовое продолжение
    saved = {}
    steps_cp = 10

    def _cb(step, steps, state=None):
        if state is not None and "t_hat" in state:
            saved["step"] = int(step)
            saved["steps"] = int(steps)
            saved["t_hat"] = np.array(state["t_hat"], copy=True)

    t_full = ebalance.energy_balance_mesh(m, flux_m, alpha_mesh, water_zero,
                                          steps=steps_cp, checkpoint_every=5,
                                          step_callback=_cb)
    check("EBM: чекпоинт вызван на шаге 10, состояние t_hat (belts//2+1,)",
          saved.get("step") == 10 and saved.get("steps") == steps_cp
          and saved.get("t_hat", np.empty(0)).shape == (ebalance.DEFAULT_BELTS // 2 + 1,))
    saved_first = {}
    ebalance.energy_balance_mesh(
        m, flux_m, alpha_mesh, water_zero, steps=5, checkpoint_every=5,
        step_callback=lambda s, st, state=None: saved_first.update(
            {"step": int(s), "t_hat": np.array(state["t_hat"], copy=True)})
        if state is not None else None)
    t_resume = ebalance.energy_balance_mesh(
        m, flux_m, alpha_mesh, water_zero, steps=steps_cp, start_step=5,
        initial_state={"t_hat": saved_first["t_hat"]})
    check("EBM: resume с шага 5 (initial_state t_hat) == полный прогон 10 шагов",
          saved_first.get("step") == 5 and np.array_equal(t_full, t_resume))

    assert_value_error(
        lambda: ebalance.energy_balance_cells(flux_m, alpha_mesh + 1.0,
                                              water_zero, lat_m),
        "EBM: alpha вне [0, 1] → ValueError")
    assert_value_error(
        lambda: ebalance.energy_balance_cells(-flux_m, alpha_mesh,
                                              water_zero, lat_m),
        "EBM: отрицательный поток → ValueError")
    assert_value_error(
        lambda: ebalance.energy_balance_cells(flux_m, alpha_mesh,
                                              water_zero, lat_m, belts=500),
        "EBM: пояс без ячеек (belts=500) → ValueError")

    # ── 4. SURFACE_CORRECTIONS на ячейках ────────────────────────────────
    h_m = np.clip(1.0 - np.abs(lat_m) / 90.0, 0.0, 1.0) * 3000.0
    water_polar_m = np.abs(lat_m) >= 70.0
    surf_mesh = surface.surface_corrections_mesh(m, T_mesh, h_m, water_polar_m)
    keys = ("t_sfc", "a_season", "f_c", "d_coast_km", "t_month")
    check("SURFACE: ключи выхода и формы",
          all(k in surf_mesh for k in keys)
          and surf_mesh["t_sfc"].shape == (n,)
          and surf_mesh["a_season"].shape == (n,)
          and surf_mesh["f_c"].shape == (n,)
          and surf_mesh["d_coast_km"].shape == (n,)
          and surf_mesh["t_month"].shape == (12, n))
    check("SURFACE: все выходы конечны",
          all(bool(np.all(np.isfinite(surf_mesh[k]))) for k in keys))
    check("SURFACE: f_c в [0.25, 1], a_season в [1.5, 18], d_coast в [0, 1500]",
          float(surf_mesh["f_c"].min()) >= 0.25 - 1e-12
          and float(surf_mesh["f_c"].max()) <= 1.0 + 1e-12
          and float(surf_mesh["a_season"].min()) >= surface.A_OCEAN_K - 1e-12
          and float(surf_mesh["a_season"].max()) <= surface.A_LAND_K + 1e-12
          and float(surf_mesh["d_coast_km"].min()) >= 0.0
          and float(surf_mesh["d_coast_km"].max()) <= surface.COAST_SCALE_KM + 1e-9)

    # Формула высотной поправки: T_sfc = T − 6,5·max(0, h)/1000, точно на ячейках
    h_signed = np.where(lat_m > 0.0, 2000.0, -500.0)
    surf_h = surface.surface_corrections_cells(
        T_mesh, h_signed, water_zero, lat_m, d_coast_km=np.zeros(n))
    expect_sfc = T_mesh - 6.5e-3 * np.maximum(h_signed, 0.0)
    err_sfc = float(np.max(np.abs(surf_h["t_sfc"] - expect_sfc)))
    check("SURFACE: T_sfc = T − 6,5·max(0,h)/1000 (max|Δ| < 1e-12)",
          err_sfc < 1e-12, f"max |Δ| = {err_sfc:.3g}")
    check("SURFACE: отрицательная высота не даёт поправки",
          float(np.max(np.abs(
              surf_h["t_sfc"][lat_m <= 0.0] - T_mesh[lat_m <= 0.0]))) < 1e-12)

    # Вся вода / вся суша: предельные значения f_c, a_season, d_coast
    surf_ocean = surface.surface_corrections_mesh(
        m, T_mesh, h_m, np.ones(n, bool))
    a_exp_ocean = surface.A_OCEAN_K + (surface.A_LAND_K - surface.A_OCEAN_K) * 0.25
    check("SURFACE: океан везде → d=0, f_c=0,25, A=5,625 K",
          float(surf_ocean["d_coast_km"].max()) == 0.0
          and abs(float(surf_ocean["f_c"].max()) - 0.25) < 1e-12
          and abs(float(surf_ocean["a_season"].max()) - a_exp_ocean) < 1e-12,
          f"A = {float(surf_ocean['a_season'].max()):.4f}")
    surf_land = surface.surface_corrections_mesh(
        m, T_mesh, h_m, np.zeros(n, bool))
    check("SURFACE: суша везде (воды нет) → d=1500, f_c=1, A=18 K",
          abs(float(surf_land["d_coast_km"].min()) - surface.COAST_SCALE_KM) < 1e-9
          and abs(float(surf_land["f_c"].min()) - 1.0) < 1e-12
          and abs(float(surf_land["a_season"].min()) - surface.A_LAND_K) < 1e-12,
          f"A = {float(surf_land['a_season'].min()):.4f}")

    # Граф расстояний: цепочка 5 узлов, рёбра 100 км, вода в узле 0
    chain_edges = np.array([[0, 1], [1, 2], [2, 3], [3, 4]], dtype=np.int64)
    chain_len = np.full(4, 100_000.0)
    chain_water = np.array([True, False, False, False, False])
    d_chain = surface.coast_distance_cells(chain_water, chain_edges, chain_len)
    check("SURFACE: Дейкстра по графу — цепочка 0,100,200,300,400 км",
          np.allclose(d_chain, [0.0, 100.0, 200.0, 300.0, 400.0], atol=1e-9),
          str(d_chain))
    d_cap = surface.coast_distance_cells(chain_water, chain_edges, chain_len,
                                         max_km=250.0)
    check("SURFACE: обрезка на max_km=250 → [0,100,200,250,250]",
          np.allclose(d_cap, [0.0, 100.0, 200.0, 250.0, 250.0], atol=1e-9),
          str(d_cap))
    d_none = surface.coast_distance_cells(np.zeros(5, bool), chain_edges,
                                          chain_len)
    check("SURFACE: нет воды → все ячейки на max_km (1500)",
          np.allclose(d_none, 1500.0, atol=0), str(d_none))
    # Несвязный граф: узлы 2..3 без воды и без пути к ней → max_km
    disc_edges = np.array([[0, 1], [2, 3]], dtype=np.int64)
    d_disc = surface.coast_distance_cells(chain_water, disc_edges,
                                          np.full(2, 100_000.0))
    check("SURFACE: недостижимые по графу суша → max_km",
          np.allclose(d_disc, [0.0, 100.0, 1500.0, 1500.0, 1500.0], atol=1e-9),
          str(d_disc))
    assert_value_error(
        lambda: surface.coast_distance_cells(chain_water, chain_edges,
                                             np.array([1.0, 0.0, 1.0, 1.0])),
        "SURFACE: неположительная длина ребра → ValueError")
    assert_value_error(
        lambda: surface.coast_distance_cells(chain_water,
                                             np.array([[0, 9]], dtype=np.int64),
                                             np.array([1000.0])),
        "SURFACE: индекс ребра вне [0, N−1] → ValueError")

    # Месячные срезы: фаза по полушарию, среднее = T_sfc, полуамплитуда = A
    t_month = surf_mesh["t_month"]
    check("SURFACE: среднее 12 месяцев = T_sfc",
          float(np.max(np.abs(t_month.mean(axis=0) - surf_mesh["t_sfc"]))) < 1e-9)
    half_amp = 0.5 * (t_month.max(axis=0) - t_month.min(axis=0))
    check("SURFACE: полуамплитуда месячного хода = A_season",
          float(np.max(np.abs(half_amp - surf_mesh["a_season"]))) < 1e-9)
    i_north = int(np.argmax(lat_m))
    i_south = int(np.argmin(lat_m))
    check("SURFACE: фаза — север max в месяце 4, юг в месяце 10",
          int(np.argmax(t_month[:, i_north])) == int(surface.MONTH0_NORTH)
          and int(np.argmax(t_month[:, i_south])) == int(surface.MONTH0_SOUTH),
          f"север {int(np.argmax(t_month[:, i_north]))}, "
          f"юг {int(np.argmax(t_month[:, i_south]))}")

    # mesh-режим == ячеечный режим с явными рёбрами меша
    ab = np.array([[int(e.a), int(e.b)] for e in m.edges], dtype=np.int64)
    elen = np.array([float(e.length_m) for e in m.edges], dtype=float)
    surf_cells = surface.surface_corrections_cells(
        T_mesh, h_m, water_polar_m, lat_m, edges_ab=ab, edge_length_m=elen)
    check("SURFACE: mesh-режим == ячеечный режим (побитово)",
          all(np.array_equal(surf_mesh[k], surf_cells[k]) for k in keys))
    check("SURFACE: детерминизм (два прогона побитово равны)",
          all(np.array_equal(
              surf_mesh[k],
              surface.surface_corrections_mesh(
                  m, T_mesh, h_m, water_polar_m)[k]) for k in keys))

    # (б) зональные средние vs растровая версия (72×36)
    h_r = (np.clip(1.0 - np.abs(LAT_R) / 90.0, 0.0, 1.0)[:, None]
           * 3000.0 * np.ones((1, NX)))
    water_polar_r = np.broadcast_to(
        (np.abs(LAT_R) >= 70.0)[:, None], (NY, NX)).copy()
    surf_r = surface.surface_corrections(T_raster, h_r, water_polar_r, LAT_R)
    ts_mesh_band = mesh_band_means(surf_mesh["t_sfc"], lat_m, areas)
    ts_raster_band = raster_band_means(surf_r["t_sfc"].mean(axis=1))
    rel_ts = rel_errors(ts_mesh_band, ts_raster_band, offset=273.15)
    check(f"SURFACE: зональные средние T_sfc (K) vs растр ≤ {ZONAL_TOL:.0%}, "
          f"|ΔT| ≤ {T_ABS_TOL_K:.1f} K",
          float(rel_ts.max()) <= ZONAL_TOL
          and float(np.max(np.abs(ts_mesh_band - ts_raster_band))) <= T_ABS_TOL_K,
          f"max отн. {float(rel_ts.max()) * 100:.3f} %, "
          f"|Δ| {float(np.max(np.abs(ts_mesh_band - ts_raster_band))):.3f} K")
    fc_rel = rel_errors(mesh_band_means(surf_mesh["f_c"], lat_m, areas),
                        raster_band_means(surf_r["f_c"].mean(axis=1)))
    as_rel = rel_errors(mesh_band_means(surf_mesh["a_season"], lat_m, areas),
                        raster_band_means(surf_r["a_season"].mean(axis=1)))
    check(f"SURFACE: зональные средние f_c/A_season vs растр ≤ "
          f"{ZONAL_TOL_LOOSE:.0%}",
          float(fc_rel.max()) <= ZONAL_TOL_LOOSE
          and float(as_rel.max()) <= ZONAL_TOL_LOOSE,
          f"f_c max {float(fc_rel.max()) * 100:.2f} %, "
          f"A_season max {float(as_rel.max()) * 100:.2f} %")

    assert_value_error(
        lambda: surface.surface_corrections_cells(T_mesh, h_m, water_zero,
                                                  lat_m),
        "SURFACE: нет d_coast_km и рёбер → ValueError")
    assert_value_error(
        lambda: surface.surface_corrections_cells(
            T_mesh, h_m[:-1], water_zero, lat_m, d_coast_km=np.zeros(n)),
        "SURFACE: несовпадение формы height_m → ValueError")

    elapsed = time.perf_counter() - t_start
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
