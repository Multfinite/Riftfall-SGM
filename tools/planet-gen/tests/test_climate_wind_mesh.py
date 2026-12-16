#!/usr/bin/env python3
"""Тесты стадии WIND на полигональной сетке Mesh (T07).

Проверяют mesh-режим `planetgen/climate/wind.py` по приёмке T07
(`docs/plans/polygonal-climate-transition-plan.md` §2–§3,
`docs/plans/polygonal-climate-transition-map.md` §3, §6,
`docs/contracts/climate-mesh-contract.md` §2.2, §4.3, §5, решение Q-T06-01):

(а) бездивергентная проекция: `flux` с рёбер `Mesh` после
    `solver.project_flux` (потенциал Гельмгольца `phi` вместо функции тока)
    имеет дивергенцию ≈ 0: `max|div F'| / max|div F| <= 1e-8` — порог T06;
    консервативность `|Σ A div| <= 1e-12 Σ|F|`; среднее `phi` по площади 0.
(б) зональные средние (скорость/направление по 10° широтным поясам) против
    растровой версии `wind.thermal_wind` на тех же параметрах: растровое
    поле сэмплируется на центры ячеек (`sampling.sample_bilinear`) и
    усредняется по тем же ячейкам/площадям; допуск 10 % (`ZONAL_TOL`) для
    компоненты u, модуля среднего вектора и средней мгновенной скорости,
    |Δv| <= 0,1 м/с, угол <= 2°. Дополнительно печатается «сырое» сравнение
    с построчными средними растра (широтная квадратура/ряд в 5°): факт
    ≤ 12 % (замер ~10,6 %) с обоснованием в отчёте.
(в) физические диапазоны/конечность: |V| ≤ 25 м/с (включая медленное
    вращение с активным клипом), все поля конечны; `windKind` по поясам
    (1 пассат, 2 западный, 3 полярный, 5 местный/граница); постоянная T —
    проекция дискретного зонального профиля ≈ ū(φ) (на freq=32 ошибка
    ≤ 10 %, |v| ≤ 0,2 м/с); FLAT-режим (без ū, kind=5, поле отличается);
    детерминизм (два прогона и после `solver.clear_cache()` побитово равны).
(г) масштабирование freq=8/16/32: сходимость PCG, `div_ratio <= 1e-8`,
    бюджет времени; месячный режим (12 срезов): формы, конечность, сходимость
    каждого месяца, линейность (среднее месячных = годовой ветер при
    t_mean = t_sfc), сезонная вариация, детерминизм.
(д) валидация входов (формы, NaN, параметры, пустой меш) → ValueError.

Растровый путь `wind.thermal_wind` не изменён и проверяется отдельно
(`tests/test_climate_wind.py`).

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_wind_mesh.py
"""

from __future__ import annotations

import math
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh, sampling, solver, wind  # noqa: E402

FAILURES = 0

# ── зафиксированные допуски сравнения с растровой версией ─────────────────
MESH_FREQ = 32             # икосаэдрическая сетка ~2°, N = 10·freq² + 2
MESH_REFINE = 0            # равномерная база (без сгущения)
NY, NX = 36, 72            # растровая сверка (шаг 5°, как в test_climate_*)
BAND_DEG = 10.0            # широтная полоса сравнения
N_BANDS = int(round(180.0 / BAND_DEG))
ZONAL_TOL = 0.10           # 10 %: компоненты/скорость/средняя скорость
RAW_ZONAL_TOL = 0.12       # 12 %: сырые построчные пояса растра (см. докстринг)
V_ABS_TOL = 0.10           # м/с, абсолютный допуск зонального среднего v
ANGLE_TOL_DEG = 2.0        # градусы, допуск направления среднего вектора
SPEED_LIMIT = wind.SPEED_LIMIT_MS
CONST_T_U_REL_TOL = 0.10   # проекция дискретного ū на freq=32 (замер ~7,9 %)
CONST_T_V_TOL = 0.20       # м/с
DIV_TOL = 1e-8             # порог бездивергентности T06 (отн. исходной div)
SOLVER_REL_TOL = 1e-8      # порог невязки PCG (замер ≤ 1e-10)
MONTHS = 12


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
        check(name, False,
              f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не выброшен")


# ── поля и геометрия ───────────────────────────────────────────────────────
def temperature_field(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """Гладкое физическое поле T, °C: зональный профиль P₂ + волны Y₂/Y₁.

    Оба незональных члена имеют множитель cos φ (гладкие на сфере: конечный
    градиент у полюсов), поэтому не создают полярного шума дискретизации.
    """
    lat_r = np.radians(np.asarray(lat_deg, dtype=float))
    lon_r = np.radians(np.asarray(lon_deg, dtype=float))
    x = np.sin(lat_r)
    p2 = 0.5 * (3.0 * x * x - 1.0)
    cl = np.cos(lat_r)
    return (15.0 - 35.0 * p2
            + 4.0 * cl * np.cos(2.0 * lon_r)
            + 2.0 * cl * np.cos(lon_r))


def water_mask(lon_deg: np.ndarray) -> np.ndarray:
    """Океан в восточном полушарии: cos(lon) > 0 (суша/океан по Экману)."""
    return np.cos(np.radians(np.asarray(lon_deg, dtype=float))) > 0.0


def band_index(lat_deg: np.ndarray) -> np.ndarray:
    idx = np.floor((90.0 - np.asarray(lat_deg, dtype=float)) / BAND_DEG)
    return np.clip(idx.astype(np.int64), 0, N_BANDS - 1)


def mesh_band_means(values: np.ndarray, lat_cells: np.ndarray,
                    areas: np.ndarray) -> np.ndarray:
    idx = band_index(lat_cells)
    num = np.bincount(idx, weights=np.asarray(values, dtype=float) * areas,
                      minlength=N_BANDS)
    den = np.bincount(idx, weights=areas, minlength=N_BANDS)
    return num / den


def raster_row_band_means(values: np.ndarray,
                          lat_rows: np.ndarray) -> np.ndarray:
    """Сырые широтные средние растра 36×72 (вес ряда — площадь пояса)."""
    vals = np.asarray(values, dtype=float)
    if vals.ndim == 2:
        vals = vals.mean(axis=1)
    edges = 90.0 - np.arange(NY + 1) * (180.0 / NY)
    w_row = np.sin(np.radians(edges[:-1])) - np.sin(np.radians(edges[1:]))
    idx = band_index(lat_rows)
    num = np.bincount(idx, weights=vals * w_row, minlength=N_BANDS)
    den = np.bincount(idx, weights=w_row, minlength=N_BANDS)
    return num / den


def direction_deg(u: np.ndarray, v: np.ndarray) -> np.ndarray:
    return np.degrees(np.arctan2(v, u))


def angle_diff_deg(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    return np.abs((a - b + 180.0) % 360.0 - 180.0)


def mesh_center_fields(m) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    lat, lon = sampling.mesh_center_latlon(m)
    areas = np.array([float(c.area_m2) for c in m.cells], dtype=float)
    return lat, lon, areas


def wind_inputs_for(m) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    lat, lon, areas = mesh_center_fields(m)
    return (temperature_field(lat, lon), water_mask(lon), lat, lon), areas


def raster_reference() -> dict:
    lat_r = sampling.default_lat_centers(NY)
    lon_r = sampling.default_lon_centers(NX)
    lat2, lon2 = np.meshgrid(lat_r, lon_r, indexing="ij")
    t_r = temperature_field(lat2, lon2)
    water_r = water_mask(lon2)
    res = wind.thermal_wind(t_r, water_r, lat_r, period_seconds=86400.0)
    return {"lat": lat_r, "lon": lon_r, "t": t_r, "water": water_r,
            "result": res}


# ── (0) API и элементарные функции ─────────────────────────────────────────
def test_api_and_helpers(m8) -> None:
    check("константы: ZONAL_BINS=36, MESH_MONTHS=12",
          wind.ZONAL_BINS == 36 and wind.MESH_MONTHS == 12,
          f"{wind.ZONAL_BINS}, {wind.MESH_MONTHS}")
    for fn in ("zonal_mean_cells", "cells_velocity", "thermal_wind_cells",
               "thermal_wind_mesh"):
        check(f"API: wind.{fn} есть", callable(getattr(wind, fn, None)))
    src = (ROOT / "planetgen" / "climate" / "wind.py").read_text(
        encoding="utf-8")
    check("wind.py не импортирует scipy",
          "import scipy" not in src and "from scipy" not in src)

    # zonal_mean_cells: bins=1 — площадь-взвешенное среднее
    lat = np.array([-60.0, -15.0, 45.0, 75.0])
    area = np.array([1.0, 2.0, 3.0, 4.0])
    field = np.array([1.0, 3.0, 5.0, 7.0])
    g = wind.zonal_mean_cells(lat, area, field, bins=1)
    check("zonal_mean_cells(bins=1) = Σ A·f / Σ A",
          np.allclose(g, 5.0, atol=1e-12), str(g))
    const = wind.zonal_mean_cells(lat, area, np.full(4, 3.5), bins=4)
    check("zonal_mean_cells(const) = const",
          np.allclose(const, 3.5, atol=1e-12), str(const))
    # число поясов = 2: значения по центрам поясов и интерполяция по широте
    two = wind.zonal_mean_cells(lat, area, field, bins=2)
    north = (3.0 * 5.0 + 4.0 * 7.0) / 7.0     # lat 45, 75
    south = (1.0 * 1.0 + 2.0 * 3.0) / 3.0     # lat −60, −15
    expect = np.interp(lat, [45.0, -45.0][::-1], [north, south][::-1])
    check("zonal_mean_cells(bins=2): интерполяция по широте",
          np.allclose(two, expect, atol=1e-12),
          f"{two} vs {expect}")

    # cells_velocity: касательность и норма
    lat_f, lon_f, _areas = mesh_center_fields(m8)
    u = 3.0 * np.sin(np.radians(lat_f))
    v = 2.0 * np.cos(2.0 * np.radians(lon_f))
    vel = wind.cells_velocity(lon_f, lat_f, u, v)
    lat_r = np.radians(lat_f)
    lon_r = np.radians(lon_f)
    x = np.column_stack([np.cos(lat_r) * np.cos(lon_r),
                         np.cos(lat_r) * np.sin(lon_r), np.sin(lat_r)])
    radial = np.abs(np.sum(vel * x, axis=1))
    check("cells_velocity: форма (N,3), касательность V·x = 0",
          vel.shape == (lat_f.size, 3)
          and float(radial.max()) <= 1e-12 * max(1.0, float(np.abs(vel).max())),
          f"max|V·x|={radial.max():.3e}")
    check("cells_velocity: норма |V| = hypot(u, v)",
          np.allclose(np.linalg.norm(vel, axis=1), np.hypot(u, v),
                      atol=1e-12))
    vel_b = wind.cells_velocity(lon_f, lat_f, 2.0, 0.0)
    check("cells_velocity: broadcast скаляров u,v",
          vel_b.shape == (lat_f.size, 3)
          and np.allclose(np.linalg.norm(vel_b, axis=1), 2.0, atol=1e-12))


# ── (а) бездивергентность проекции ─────────────────────────────────────────
def test_divergence_free(m, areas, res) -> None:
    sol = res["solver"]
    check("(а) PCG сошёлся (project_flux, tol по умолчанию)",
          bool(sol["converged"]) and 0 < sol["iterations"] <= sol["max_iter"]
          and sol["rel_residual"] <= SOLVER_REL_TOL,
          f"it={sol['iterations']} rel={sol['rel_residual']:.3e}")
    check("(а) метод — cg-jacobi, tol=1e-10",
          sol["method"] == "cg-jacobi" and abs(sol["tol"] - 1e-10) <= 1e-15,
          f"{sol['method']} tol={sol['tol']}")

    flux = res["flux"]
    phi = res["phi"]
    check("(а) flux (E,) и phi (N,) конечны",
          flux.shape == (m.n_edges,) and phi.shape == (m.n_cells,)
          and bool(np.all(np.isfinite(flux)))
          and bool(np.all(np.isfinite(phi))),
          f"{flux.shape}, {phi.shape}")

    div_after = solver.divergence(m, flux)
    max_after = float(np.max(np.abs(div_after)))
    max_before = float(sol["div_before_max"])
    ratio = max_after / max_before if max_before > 0.0 else 0.0
    check("(а) max|div F'| / max|div F| <= 1e-8 (порог T06)",
          max_before > 0.0 and ratio <= DIV_TOL,
          f"ratio={ratio:.3e} max_before={max_before:.3e} "
          f"max_after={max_after:.3e}")
    check("(а) диагностика solver.div_ratio согласована с расчётом",
          abs(ratio - float(sol["div_ratio"]))
          <= 1e-12 * max(1.0, ratio)
          and abs(max_after - float(sol["div_after_max"]))
          <= 1e-15 * max(1.0, max_after),
          f"diag={sol['div_ratio']:.3e} vs {ratio:.3e}")
    check("(а) max|div F'| ≤ 1e-8 · max|div F| (абсолютная проверка)",
          max_after <= DIV_TOL * max(max_before, 1e-300),
          f"max_after={max_after:.3e}")

    cons = abs(float(np.sum(areas * div_after)))
    scale_flux = float(np.sum(np.abs(flux)))
    check("(а) консервативность |Σ A·div F'| ≤ 1e-12·Σ|F'|",
          cons <= 1e-12 * max(scale_flux, 1e-300),
          f"|sum|={cons:.3e} sum|F|={scale_flux:.3e}")

    mean_phi = float(np.sum(areas * phi) / np.sum(areas))
    check("(а) потенциал Гельмгольца: A-среднее ≈ 0",
          abs(mean_phi) <= 1e-10 * max(1.0, float(np.max(np.abs(phi)))),
          f"mean_phi={mean_phi:.3e} max_phi={np.max(np.abs(phi)):.3e}")
    print(f"  (а) freq={MESH_FREQ}: N={m.n_cells} E={m.n_edges} "
          f"it={sol['iterations']} rel={sol['rel_residual']:.3e} "
          f"div_before={max_before:.3e} div_after={max_after:.3e} "
          f"ratio={ratio:.3e}")


# ── (б) зональные средние против растровой версии ──────────────────────────
def test_zonal_parity(m, lat, lon, areas, res, ref) -> None:
    rr = ref["result"]
    lat_r, lon_r = ref["lat"], ref["lon"]
    # Растровое поле на центрах ячеек меша (билинейно, T03) → те же пояса.
    u_ref = sampling.sample_bilinear(m, rr["u"],
                                     lat_centers=lat_r, lon_centers=lon_r)
    v_ref = sampling.sample_bilinear(m, rr["v"],
                                     lat_centers=lat_r, lon_centers=lon_r)
    mu = mesh_band_means(res["u"], lat, areas)
    mv = mesh_band_means(res["v"], lat, areas)
    ru = mesh_band_means(u_ref, lat, areas)
    rv = mesh_band_means(v_ref, lat, areas)

    u_rel = float(np.max(np.abs(mu - ru) / np.maximum(np.abs(ru), 1.0)))
    v_abs = float(np.max(np.abs(mv - rv)))
    sp_m = np.hypot(mu, mv)
    sp_r = np.hypot(ru, rv)
    vec_rel = float(np.max(np.abs(sp_m - sp_r) / np.maximum(sp_r, 1.0)))
    ang = angle_diff_deg(direction_deg(mu, mv), direction_deg(ru, rv))
    ang_max = float(ang.max())

    ms = mesh_band_means(np.hypot(res["u"], res["v"]), lat, areas)
    rs = mesh_band_means(np.hypot(u_ref, v_ref), lat, areas)
    scalar_rel = float(np.max(np.abs(ms - rs) / np.maximum(rs, 1.0)))

    check(f"(б) зональный u vs растр (на ячейках): ≤ {ZONAL_TOL:.0%}",
          u_rel <= ZONAL_TOL, f"max отн {u_rel * 100:.2f} %")
    check(f"(б) зональный v vs растр: |Δ| ≤ {V_ABS_TOL} м/с",
          v_abs <= V_ABS_TOL, f"max |Δv| = {v_abs:.3f} м/с")
    check(f"(б) модуль среднего вектора |⟨V⟩| vs растр: "
          f"≤ {ZONAL_TOL:.0%}",
          vec_rel <= ZONAL_TOL, f"max отн {vec_rel * 100:.2f} %")
    check(f"(б) направление зонального вектора vs растр: "
          f"≤ {ANGLE_TOL_DEG}°",
          ang_max <= ANGLE_TOL_DEG, f"max {ang_max:.2f}°")
    check(f"(б) средняя скорость |V| по ячейкам vs растр: "
          f"≤ {ZONAL_TOL:.0%}",
          scalar_rel <= ZONAL_TOL, f"max отн {scalar_rel * 100:.2f} %")

    # Сырое сравнение с построчными средними растра (справочно/допуск 12 %).
    r_u = raster_row_band_means(rr["u"], lat_r)
    r_v = raster_row_band_means(rr["v"], lat_r)
    raw_u = float(np.max(np.abs(mu - r_u) / np.maximum(np.abs(r_u), 1.0)))
    raw_vec = float(np.max(
        np.abs(sp_m - np.hypot(r_u, r_v))
        / np.maximum(np.hypot(r_u, r_v), 1.0)))
    r_scalar = raster_row_band_means(np.hypot(rr["u"], rr["v"]), lat_r)
    raw_scalar = float(np.max(
        np.abs(ms - r_scalar) / np.maximum(r_scalar, 1.0)))
    check(f"(б) сырые построчные пояса растра (квадратура 5°): "
          f"≤ {RAW_ZONAL_TOL:.0%}",
          raw_u <= RAW_ZONAL_TOL and raw_vec <= RAW_ZONAL_TOL
          and raw_scalar <= RAW_ZONAL_TOL,
          f"u {raw_u * 100:.2f} %, |⟨V⟩| {raw_vec * 100:.2f} %, "
          f"|V| {raw_scalar * 100:.2f} %")
    print(f"  (б) 10° пояса (18): u {u_rel * 100:.2f} %, |Δv| {v_abs:.3f} м/с, "
          f"|⟨V⟩| {vec_rel * 100:.2f} %, |V| {scalar_rel * 100:.2f} %, "
          f"угол {ang_max:.3f}°; сырые пояса растра: "
          f"u {raw_u * 100:.2f} %, |V| {raw_scalar * 100:.2f} %")
    print("  (б) зональный u: mesh " + np.array2string(
        mu, precision=2, max_line_width=120))
    print("  (б) зональный u: растр " + np.array2string(
        ru, precision=2, max_line_width=120))


# ── (в) физика, классификация, FLAT, детерминизм ───────────────────────────
def test_physical_ranges_and_determinism(m, lat, lon, areas, t_mesh,
                                         water_mesh, res) -> None:
    speed = np.hypot(res["u"], res["v"])
    check("|V| ≤ 25 м/с после финального предела",
          float(speed.max()) <= SPEED_LIMIT + 1e-9,
          f"max |V| = {speed.max():.4f}")
    check("поле ветра нетривиально (max |V| > 1 м/с)",
          float(speed.max()) > 1.0, f"max |V| = {speed.max():.4f}")
    finite_ok = all(bool(np.all(np.isfinite(res[k])))
                    for k in ("u", "v", "velocity", "flux", "phi",
                              "t_anomaly", "geopotential_m", "u_zonal"))
    check("все поля конечны (нет NaN/inf)", finite_ok)
    check("формы: u,v (N,), velocity (N,3), flux (E,), phi (N,)",
          res["u"].shape == (m.n_cells,)
          and res["v"].shape == (m.n_cells,)
          and res["velocity"].shape == (m.n_cells, 3)
          and res["flux"].shape == (m.n_edges,)
          and res["phi"].shape == (m.n_cells,))
    kind = res["wind_kind"]
    check("windKind: uint8, значения из {1,2,3,5}",
          kind.dtype == np.uint8
          and set(np.unique(kind).tolist()).issubset({1, 2, 3, 5}),
          str(np.unique(kind)))
    check("windKind = classify_wind_kind(lat, ū)",
          np.array_equal(kind, wind.classify_wind_kind(lat, res["u_zonal"])))
    abs_lat = np.abs(lat)
    belts = (
        ("пассаты (1) |φ| < 30°", (abs_lat > 1e-6) & (abs_lat < 30.0 - 1e-6), 1),
        ("западный перенос (2) 30…60°",
         (abs_lat > 30.0 + 1e-6) & (abs_lat < 60.0 - 1e-6), 2),
        ("полярные восточные (3) 60…90°",
         (abs_lat > 60.0 + 1e-6) & (abs_lat < 90.0 - 1e-6), 3),
    )
    for name, sel, exp in belts:
        frac = float(np.mean(kind[sel] == exp)) if sel.any() else 0.0
        check(f"пояс: {name}", sel.any() and frac == 1.0,
              f"доля {frac:.4f}, n={int(sel.sum())}")

    # Постоянная T: T* = 0 → ū(φ), но на меше профиль проецируется.
    res_c = wind.thermal_wind_mesh(m, np.full(m.n_cells, 20.0), water_mesh)
    du = float(np.max(np.abs(res_c["u"] - res_c["u_zonal"])))
    uz_max = float(np.max(np.abs(res_c["u_zonal"])))
    v_max = float(np.max(np.abs(res_c["v"])))
    sp_c = float(np.hypot(res_c["u"], res_c["v"]).max())
    check("T = const: u ≈ ū(φ) после проекции (≤ 10 % на freq=32)",
          du <= CONST_T_U_REL_TOL * uz_max,
          f"max|Δu|={du:.3f} м/с ({du / uz_max * 100:.1f} %)")
    check("T = const: |v| ≤ 0,2 м/с", v_max <= CONST_T_V_TOL,
          f"max|v|={v_max:.3f} м/с")
    check("T = const: |V| ≤ 25 и flux бездивергентен",
          sp_c <= SPEED_LIMIT + 1e-9
          and res_c["solver"]["div_ratio"] <= DIV_TOL,
          f"max|V|={sp_c:.2f}, div_ratio={res_c['solver']['div_ratio']:.2e}")

    # FLAT-режим: без ū и Кориолиса-шкалы, kind = 5 всюду.
    res_flat = wind.thermal_wind_mesh(m, t_mesh, water_mesh, mode="FLAT")
    sp_flat = np.hypot(res_flat["u"], res_flat["v"])
    check("FLAT: |V| ≤ 25, конечно, windKind = 5, ū = 0",
          float(sp_flat.max()) <= SPEED_LIMIT + 1e-9
          and bool(np.all(np.isfinite(res_flat["u"])))
          and bool(np.all(np.isfinite(res_flat["v"])))
          and bool(np.all(res_flat["wind_kind"] == wind.WIND_KIND_LOCAL))
          and float(np.max(np.abs(res_flat["u_zonal"]))) == 0.0,
          f"max|V|={sp_flat.max():.2f}")
    check("FLAT: flux бездивергентен (div_ratio ≤ 1e-8)",
          res_flat["solver"]["div_ratio"] <= DIV_TOL,
          f"ratio={res_flat['solver']['div_ratio']:.2e}")
    d_sphere = float(np.max(np.hypot(res["u"] - res_flat["u"],
                                     res["v"] - res_flat["v"])))
    check("FLAT отличается от SPHERICAL_PROXY (max |ΔV| > 1 м/с)",
          d_sphere > 1.0, f"max |ΔV| = {d_sphere:.2f} м/с")
    res_flat_c = wind.thermal_wind_mesh(m, np.full(m.n_cells, 20.0),
                                        water_mesh, mode="FLAT")
    check("FLAT при T = const: ветер ≈ 0",
          float(np.max(np.abs(res_flat_c["u"]))) <= 1e-9
          and float(np.max(np.abs(res_flat_c["v"]))) <= 1e-9,
          f"max|u|={np.max(np.abs(res_flat_c['u'])):.3e}, "
          f"max|v|={np.max(np.abs(res_flat_c['v'])):.3e}")

    # Клип при медленном вращении (сутки 240 ч, §10 п.7): срабатывает.
    res_slow = wind.thermal_wind_mesh(m, t_mesh, water_mesh,
                                      period_seconds=240.0 * 3600.0)
    sp_slow = np.hypot(res_slow["u"], res_slow["v"])
    check("медленное вращение: клип срабатывает (clipped_cells > 0)",
          int(res_slow["clipped_cells"]) > 0,
          f"clipped={res_slow['clipped_cells']}")
    check("медленное вращение: |V| ≤ 25 м/с после клипа",
          float(sp_slow.max()) <= SPEED_LIMIT + 1e-9,
          f"max |V| = {sp_slow.max():.4f}")
    check("медленное вращение: поля конечны",
          all(bool(np.all(np.isfinite(res_slow[k])))
              for k in ("u", "v", "flux", "phi")))

    # Детерминизм: повторный прогон и после сброса кэша решателя.
    keys = ("u", "v", "velocity", "flux", "phi", "t_anomaly",
            "geopotential_m", "u_zonal", "wind_kind")
    res_again = wind.thermal_wind_mesh(m, t_mesh, water_mesh)
    check("детерминизм: два прогона побитово равны",
          all(np.array_equal(res[k], res_again[k]) for k in keys)
          and res["solver"]["iterations"] == res_again["solver"]["iterations"]
          and res["solver"]["rel_residual"]
          == res_again["solver"]["rel_residual"])
    solver.clear_cache()
    res_cached = wind.thermal_wind_mesh(m, t_mesh, water_mesh)
    check("детерминизм: после solver.clear_cache() побитово равно",
          all(np.array_equal(res[k], res_cached[k]) for k in keys))
    res_cells = wind.thermal_wind_cells(m, t_mesh, water_mesh, lat, lon)
    check("thermal_wind_cells == thermal_wind_mesh (побитово)",
          all(np.array_equal(res[k], res_cells[k]) for k in keys))
    print(f"  (в) T=const: max|Δu|={du:.3f} м/с ({du / uz_max * 100:.1f} %), "
          f"max|v|={v_max:.3f} м/с, max|V|={sp_c:.2f}; "
          f"медленное вращение: clipped={res_slow['clipped_cells']}, "
          f"max|V|={sp_slow.max():.3f}")


# ── (г) масштабирование и месячные ветры ───────────────────────────────────
def test_scaling(meshes: dict) -> None:
    rows = []
    results = {}
    budgets = {8: 1.0, 16: 2.0, 32: 5.0}
    for freq in (8, 16, 32):
        m = meshes[freq]
        (t_mesh, water_mesh, _lat, _lon), _areas = wind_inputs_for(m)
        t0 = time.perf_counter()
        res = wind.thermal_wind_mesh(m, t_mesh, water_mesh)
        elapsed = time.perf_counter() - t0
        results[freq] = res
        sol = res["solver"]
        speed_max = float(np.hypot(res["u"], res["v"]).max())
        rows.append((freq, m.n_cells, m.n_edges, sol["iterations"],
                     elapsed))
        check(f"(г) freq={freq}: PCG сошёлся, rel ≤ {SOLVER_REL_TOL}",
              bool(sol["converged"]) and sol["rel_residual"] <= SOLVER_REL_TOL
              and 0 < sol["iterations"] <= sol["max_iter"],
              f"it={sol['iterations']} rel={sol['rel_residual']:.3e}")
        check(f"(г) freq={freq}: div_ratio ≤ 1e-8",
              sol["div_ratio"] <= DIV_TOL,
              f"ratio={sol['div_ratio']:.3e}")
        check(f"(г) freq={freq}: поля конечны, |V| ≤ 25",
              bool(np.all(np.isfinite(res["u"])))
              and bool(np.all(np.isfinite(res["v"])))
              and bool(np.all(np.isfinite(res["flux"])))
              and speed_max <= SPEED_LIMIT + 1e-9,
              f"max|V|={speed_max:.2f}")
        check(f"(г) freq={freq}: время ≤ {budgets[freq]:.0f} с",
              elapsed <= budgets[freq], f"{elapsed:.3f} с")
    print("  (г) масштабирование: "
          + "; ".join(f"freq={f} N={n} E={e} it={it} t={t:.3f}с"
                      for f, n, e, it, t in rows))
    # Месячный режим на freq=8 (12 срезов).
    m8 = meshes[8]
    (t_base, water8, lat8, lon8), _areas8 = wind_inputs_for(m8)
    lat_r = np.radians(lat8)
    lon_r = np.radians(lon8)
    months = np.arange(MONTHS)[:, None]
    season = (4.0 * np.cos(lat_r) * np.cos(lon_r))[None, :] * np.cos(
        2.0 * np.pi * (months - 4.0) / MONTHS)
    t_month = t_base[None, :] + season
    mean_diff = float(np.max(np.abs(t_month.mean(axis=0) - t_base)))
    check("(г) тестовая фикстура: среднее 12 месяцев T = t_sfc",
          mean_diff <= 1e-12, f"max|ΔT|={mean_diff:.3e}")
    t0 = time.perf_counter()
    res_m = wind.thermal_wind_mesh(m8, t_base, water8, t_month=t_month)
    elapsed_m = time.perf_counter() - t0
    n8 = m8.n_cells
    e8 = m8.n_edges
    check("(г) месячные поля: формы (12,N)/(12,E)",
          res_m["u_month"].shape == (MONTHS, n8)
          and res_m["v_month"].shape == (MONTHS, n8)
          and res_m["phi_month"].shape == (MONTHS, n8)
          and res_m["wind_kind_month"].shape == (MONTHS, n8)
          and res_m["t_anomaly_month"].shape == (MONTHS, n8)
          and res_m["flux_month"].shape == (MONTHS, e8)
          and res_m["clipped_cells_month"].shape == (MONTHS,)
          and res_m["solver_iterations_month"].shape == (MONTHS,),
          f"{res_m['u_month'].shape}, {res_m['flux_month'].shape}")
    month_keys = ("u_month", "v_month", "phi_month", "wind_kind_month",
                  "t_anomaly_month", "flux_month")
    check("(г) месячные поля конечны",
          all(bool(np.all(np.isfinite(res_m[k]))) for k in month_keys))
    sp_m = np.hypot(res_m["u_month"], res_m["v_month"])
    check("(г) месяцы: |V| ≤ 25, клип не активен (линейный тест)",
          float(sp_m.max()) <= SPEED_LIMIT + 1e-9
          and int(np.sum(res_m["clipped_cells_month"])) == 0,
          f"max|V|={sp_m.max():.2f}, clipped={res_m['clipped_cells_month']}")
    check("(г) месяцы: windKind ∈ {1,2,3,5}, одинаков по месяцам",
          set(np.unique(res_m["wind_kind_month"]).tolist()).issubset({1, 2, 3, 5})
          and bool(np.all(res_m["wind_kind_month"]
                          == res_m["wind_kind_month"][0][None, :])))
    check("(г) месяцы: PCG сошёлся в каждом месяце",
          bool(np.all(res_m["solver_converged_month"]))
          and bool(np.all(res_m["solver_iterations_month"] > 0))
          and bool(np.all(res_m["solver_iterations_month"] <= 2000))
          and bool(np.all(res_m["solver_rel_residual_month"]
                          <= SOLVER_REL_TOL)),
          f"iters={res_m['solver_iterations_month'].tolist()}")
    div_scale = max(float(res_m["solver"]["div_before_max"]), 1e-12)
    div_month = max(float(np.max(np.abs(
        solver.divergence(m8, res_m["flux_month"][k]))))
        for k in range(MONTHS))
    check("(г) месяцы: div flux ≤ 1e-8·div_before (порог T06)",
          div_month <= DIV_TOL * div_scale,
          f"max|div|={div_month:.3e}, scale={div_scale:.3e}")
    # Линейность: при T_mean = t_sfc среднее месячных ветров = годовой.
    du_lin = float(np.max(np.abs(
        res_m["u_month"].mean(axis=0) - res_m["u"])))
    dv_lin = float(np.max(np.abs(
        res_m["v_month"].mean(axis=0) - res_m["v"])))
    flux_scale = max(float(np.max(np.abs(res_m["flux"]))), 1e-30)
    df_lin = float(np.max(np.abs(
        res_m["flux_month"].mean(axis=0) - res_m["flux"])))
    check("(г) линейность: mean(u_month) = u_год, mean(v_month) = v_год",
          du_lin <= 1e-8 and dv_lin <= 1e-8,
          f"Δu={du_lin:.3e}, Δv={dv_lin:.3e}")
    check("(г) линейность: mean(flux_month) = flux_год (≤ 1e-8·max|F|)",
          df_lin <= 1e-8 * flux_scale,
          f"Δflux={df_lin:.3e}, scale={flux_scale:.3e}")
    check("(г) сезонная вариация ветра есть (std(u_month) > 0,1 м/с)",
          float(res_m["u_month"].std(axis=0).max()) > 0.1,
          f"max std={res_m['u_month'].std(axis=0).max():.3f}")
    res_m2 = wind.thermal_wind_mesh(m8, t_base, water8, t_month=t_month)
    check("(г) месячный режим детерминирован (побитово)",
          all(np.array_equal(res_m[k], res_m2[k]) for k in month_keys))
    print(f"  (г) месяцы freq=8: 12 срезов за {elapsed_m:.3f} с, "
          f"iters={res_m['solver_iterations_month'].tolist()}, "
          f"max|V|={sp_m.max():.2f}, "
          f"линейность Δu={du_lin:.2e} Δv={dv_lin:.2e} "
          f"Δflux={df_lin:.2e}, max std(u)="
          f"{float(res_m['u_month'].std(axis=0).max()):.2f} м/с, "
          f"div_month={div_month:.2e}")


# ── (д) валидация входов ───────────────────────────────────────────────────
def test_validation(m8) -> None:
    (t8, water8, lat8, lon8), _areas = wind_inputs_for(m8)
    n8 = m8.n_cells

    assert_value_error(
        lambda: wind.thermal_wind_mesh(m8, t8[:-1], water8),
        "(д) t_sfc неверной формы → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_mesh(m8, t8[:, None], water8),
        "(д) t_sfc 2D → ValueError")
    bad = t8.copy()
    bad[0] = np.nan
    assert_value_error(
        lambda: wind.thermal_wind_mesh(m8, bad, water8),
        "(д) NaN в t_sfc → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_mesh(m8, t8, water8[:-1]),
        "(д) is_water неверной формы → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_cells(m8, t8, water8, lat8[:-1], lon8),
        "(д) lat_deg неверной формы → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_cells(m8, t8, water8, lat8, lon8[:-1]),
        "(д) lon_deg неверной формы → ValueError")
    bad_lat = lat8.copy()
    bad_lat[0] = 91.0
    assert_value_error(
        lambda: wind.thermal_wind_cells(m8, t8, water8, bad_lat, lon8),
        "(д) lat_deg вне [-90,90] → ValueError")
    for name, kwargs in (
        ("mode", {"mode": "UNKNOWN"}),
        ("period_seconds", {"period_seconds": 0.0}),
        ("gravity", {"gravity": -1.0}),
        ("u0", {"u0": 0.0}),
        ("speed_limit", {"speed_limit": 0.0}),
        ("zonal_bins", {"zonal_bins": 0}),
        ("solver_tol", {"solver_tol": 0.0}),
    ):
        assert_value_error(
            lambda kw=kwargs: wind.thermal_wind_mesh(m8, t8, water8, **kw),
            f"(д) неверный {name} → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_mesh(
            m8, t8, water8, t_month=np.zeros((MONTHS - 1, n8))),
        "(д) t_month (11,N) → ValueError")
    assert_value_error(
        lambda: wind.thermal_wind_mesh(
            m8, t8, water8, t_month=np.zeros((MONTHS, n8 - 1))),
        "(д) t_month (12,N−1) → ValueError")
    t_bad_month = np.zeros((MONTHS, n8))
    t_bad_month[3, 0] = np.inf
    assert_value_error(
        lambda: wind.thermal_wind_mesh(m8, t8, water8,
                                       t_month=t_bad_month),
        "(д) NaN/inf в t_month → ValueError")
    empty = mesh.Mesh(radius_m=6.371e6, cells=[], edges=[])
    assert_value_error(
        lambda: wind.thermal_wind_mesh(empty, np.zeros(0), bool(True)),
        "(д) пустой меш → ValueError")
    # zonal_mean_cells
    assert_value_error(
        lambda: wind.zonal_mean_cells(lat8, np.ones(n8 - 1), t8),
        "(д) zonal_mean_cells: форма area → ValueError")
    assert_value_error(
        lambda: wind.zonal_mean_cells(lat8, -np.ones(n8), t8),
        "(д) zonal_mean_cells: площадь ≤ 0 → ValueError")
    assert_value_error(
        lambda: wind.zonal_mean_cells(lat8, np.ones(n8), t8, bins=0),
        "(д) zonal_mean_cells: bins=0 → ValueError")


def main() -> int:
    t_start = time.perf_counter()

    # ── фикстуры ──────────────────────────────────────────────────────────
    m = mesh.build_mesh(freq=MESH_FREQ, refine_levels=MESH_REFINE)
    check("фикстура меша: N=10·freq²+2, E=3N−6",
          m.n_cells == 10 * MESH_FREQ ** 2 + 2
          and m.n_edges == 3 * m.n_cells - 6,
          f"N={m.n_cells}, E={m.n_edges}")
    (t_mesh, water_mesh, lat, lon), areas = wind_inputs_for(m)
    ref = raster_reference()
    res = wind.thermal_wind_mesh(m, t_mesh, water_mesh)
    print(f"фикстура: mesh freq={MESH_FREQ} N={m.n_cells} E={m.n_edges}; "
          f"растр {NY}×{NX}")

    # Небольшой меш для быстрых тестов API/валидации/месяцев.
    m8 = mesh.build_mesh(freq=8, refine_levels=0)
    m16 = mesh.build_mesh(freq=16, refine_levels=0)

    test_api_and_helpers(m8)
    test_divergence_free(m, areas, res)
    test_zonal_parity(m, lat, lon, areas, res, ref)
    test_physical_ranges_and_determinism(
        m, lat, lon, areas, t_mesh, water_mesh, res)
    test_scaling({8: m8, 16: m16, 32: m})
    test_validation(m8)

    elapsed = time.perf_counter() - t_start
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
