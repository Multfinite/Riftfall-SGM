#!/usr/bin/env python3
"""Тесты стадии MOISTURE на полигональной сетке Mesh (T08).

Проверяют mesh-режим `planetgen/climate/moisture.py` по приёмке T08
(`docs/plans/polygonal-climate-transition-plan.md` §2–§3, §8,
`docs/plans/polygonal-climate-transition-map.md` §3, §6, §8,
`docs/contracts/climate-mesh-contract.md` §2.2, §4.3):

(а) консервативность/баланс массы воды на шагах: `budget.transport_closure`
    и `budget.step_closure` ≤ 1e-12; перенос по рёбрам не создаёт/не теряет
    массу (`|transport_net|` ≈ 0); изменение `Σ A·W` равно сумме явных
    источников/стоков (тень, осадки, испарение, зажим `[0, W_max]`);
    нормализация §7.6.9 даёт `|ΣP−ΣE|/ΣE < 1e-3`; зажим и все стоки
    учитываются явно (включая горячий случай с `W_max`).
(б) устойчивость/конечность на freq=8/16/32 (равномерная и адаптивная
    сетка с малыми ячейками): поля конечны, `W ≥ 0`, `P ≥ 0`,
    `W ≤ W_max`; локальный CFL `cfl_max ≤ cfl_limit`; на адаптивной
    сетке дробление шага (`substeps > 1`) срабатывает для малых ячеек.
(в) детерминизм: два прогона (и после `solver.clear_cache()`) побитово
    равны; обёртка `moisture_budget_mesh` равна `moisture_budget_cells`.
(г) зональные средние (осадки/облачность по 10° поясам, взвешенные по
    площади) против растрового `moisture_budget` на тех же параметрах:
    допуск 10 % для поясов |φ| < 80° и глобального среднего, 15 % для
    полярной шапки 80–90° (обоснование — в отчёте: площадь шапки ~1,5 %,
    грубые полярные ряды растра 36×72, диффузия upwind против
    полулагранжа), облачность — абсолютный допуск 0,02.
(д) орография/тень/испарение/облачность: `orographic_rate_cells`
    (наветренный подъём > 0, спуск = 0, линейность по скорости), дождевая
    тень за хребтом 2 км, нулевые осадки над сушей без оро/конвекции,
    облачность в [0, 1], месячные поля (`*_month`) и их согласованность
    с годовым срезом.
(е) валидация входов → ValueError; растровый `moisture_budget` не изменён.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_moisture_mesh.py
"""

from __future__ import annotations

import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh, moisture, sampling, solver, wind  # noqa: E402
from planetgen.climate.surface import EARTH_RADIUS_M  # noqa: E402

FAILURES = 0

# ── допуски и константы сравнения с растровой версией ─────────────────────
MESH_FREQ = 32              # равномерная сетка ~2°, N = 10·freq² + 2
RIDGE_FREQ = 16             # сетка для сценария хребта
NY, NX = 36, 72             # растровая сверка (шаг 5°, как test_climate_*)
BAND_DEG = 10.0
N_BANDS = int(round(90.0 / BAND_DEG))   # пояса |φ|: 0–10°, …, 80–90°
P_ZONAL_TOL = 0.10          # 10 %: зональные осадки, |φ| < 80°
P_POLAR_TOL = 0.15          # 15 %: полярная шапка 80–90° (обоснование в отчёте)
GLOBAL_P_TOL = 0.10         # 10 %: глобальное среднее осадков (вес — площадь)
CLOUD_ABS_TOL = 0.02        # абсолютный допуск зональной облачности
CFL_TOL = 1.0e-9            # численная терпимость к cfl_limit
CLOSURE_TOL = 1.0e-12       # порог замыкания переноса/шага
BALANCE_TOL = 1.0e-3        # |ΣP−ΣE|/ΣE после нормировки (§10 п.2 растра)
STEPS_ZONAL = 400           # 400 × 6 ч = 100 суток (как растровый тест)

RASTER_LAT = np.linspace(90.0 - 0.5 * 180.0 / NY,
                         -90.0 + 0.5 * 180.0 / NY, NY)
RASTER_LON = np.linspace(-180.0 + 0.5 * 360.0 / NX,
                         180.0 - 0.5 * 360.0 / NX, NX)
RASTER_AREA_W = np.cos(np.radians(RASTER_LAT))[:, None] * np.ones((1, NX))

_MESH_CACHE: dict[tuple, object] = {}


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" +
          ("" if ok else f" — {detail}"))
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


# ── геометрия и поля ячеек ─────────────────────────────────────────────────
def uniform_mesh(freq: int):
    key = ("uniform", freq)
    if key not in _MESH_CACHE:
        _MESH_CACHE[key] = mesh.build_mesh(freq=freq, refine_levels=0)
    return _MESH_CACHE[key]


def adaptive_mesh(freq: int, levels: int = 1):
    key = ("adaptive", freq, levels)
    if key not in _MESH_CACHE:
        pole = np.array([1.0, 0.0, 0.0])

        def _blob(xyz: np.ndarray) -> np.ndarray:
            d = np.arccos(np.clip(xyz @ pole, -1.0, 1.0))
            return np.clip(1.0 - d / 0.6, 0.0, 1.0)

        _MESH_CACHE[key] = mesh.build_mesh(
            freq=freq, refine_levels=levels, refine_threshold=0.8,
            refine_field=_blob)
    return _MESH_CACHE[key]


def mesh_fields(m):
    lat, lon = sampling.mesh_center_latlon(m)
    areas = np.array([float(c.area_m2) for c in m.cells], dtype=float)
    return lat, lon, areas


def projected_flux(m, lat, lon, u, v):
    """Бездивергентный поток на рёбрах из касательной скорости центров."""
    vel = wind.cells_velocity(lon, lat, u, v)
    proj = solver.project_flux(m, solver.velocity_to_flux(m, vel))
    return proj["flux"]


def earth_fields(m):
    lat, lon, areas = mesh_fields(m)
    u = wind.zonal_u_profile(lat)
    v = np.zeros_like(u)
    t = 25.0 - 0.25 * np.abs(lat)
    water = np.ones(m.n_cells, dtype=bool)
    return lat, lon, areas, u, v, t, water


def raster_earth_fields():
    z = lambda row: np.broadcast_to(
        np.asarray(row)[:, None], (NY, NX)).copy()
    t = z(25.0 - 0.25 * np.abs(RASTER_LAT))
    u = z(wind.zonal_u_profile(RASTER_LAT))
    return u, np.zeros((NY, NX)), t, np.ones((NY, NX), dtype=bool)


# ── зональные средние (вес — площадь) ──────────────────────────────────────
def band_index(lat_deg: np.ndarray) -> np.ndarray:
    """Номер пояса |φ|: 0 — 0–10°, …, N_BANDS−1 — 80–90°."""
    idx = np.floor(np.abs(np.asarray(lat_deg, dtype=float))
                   / BAND_DEG).astype(np.int64)
    return np.clip(idx, 0, N_BANDS - 1)


def mesh_band_mean(values: np.ndarray, lat: np.ndarray,
                   areas: np.ndarray, band: int) -> float:
    mask = band_index(lat) == band
    if not np.any(mask):
        return float("nan")
    return float((values[mask] * areas[mask]).sum() / areas[mask].sum())


def raster_band_mean(values: np.ndarray, band: int) -> float:
    vals = np.asarray(values, dtype=float)
    lat_grid = np.broadcast_to(RASTER_LAT[:, None], vals.shape)
    mask = band_index(lat_grid) == band
    w = RASTER_AREA_W
    return float((vals[mask] * w[mask]).sum() / w[mask].sum())


# ── (д) API, орография, месячные поля ─────────────────────────────────────
def test_api_orography() -> None:
    m = uniform_mesh(16)
    lat, lon, areas = mesh_fields(m)
    n = m.n_cells
    q = np.full(n, 0.0145)
    height_north = 2000.0 * np.sin(np.radians(lat))
    rate5 = moisture.orographic_rate_cells(
        m, np.zeros(n), np.full(n, 5.0), height_north, q)
    rate10 = moisture.orographic_rate_cells(
        m, np.zeros(n), np.full(n, 10.0), height_north, q)
    rate_down = moisture.orographic_rate_cells(
        m, np.zeros(n), np.full(n, -5.0), height_north, q)
    check("orographic_rate_cells: форма (N,), конечность, ≥ 0",
          rate5.shape == (n,) and np.all(np.isfinite(rate5))
          and float(rate5.min()) >= 0.0, f"shape={rate5.shape}")
    check("orography: подъём на север даёт P_oro > 0",
          float(rate5.max()) > 0.0, f"max={float(rate5.max()):.3e} мм/с")
    check("orography: спуск (v < 0) даёт P_oro = 0",
          float(np.abs(rate_down).max()) == 0.0)
    check("orography: линейность по скорости (v ×2 → P_oro ×2)",
          np.allclose(rate10, 2.0 * rate5, rtol=1e-12, atol=0.0))
    check("orography: h = const → P_oro = 0",
          float(np.abs(moisture.orographic_rate_cells(
              m, np.zeros(n), np.full(n, 5.0), 0.0, q)).max()) == 0.0)
    # Обратная совместимость: явные lat/lon дают тот же результат.
    rate_explicit = moisture.orographic_rate_cells(
        m, np.zeros(n), np.full(n, 5.0), height_north, q,
        lat_deg=lat, lon_deg=lon)
    check("orography: явные lat/lon совпадают с чтением из Mesh",
          np.array_equal(rate_explicit, rate5))


def test_monthly_fields() -> None:
    m = uniform_mesh(8)
    lat, lon, areas, u, v, t, water = earth_fields(m)
    flux = projected_flux(m, lat, lon, u, v)
    steps = 20
    annual = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, steps=steps, flux=flux)
    tm = np.broadcast_to(t, (moisture.MESH_MONTHS, m.n_cells)).copy()
    um = np.broadcast_to(u, (moisture.MESH_MONTHS, m.n_cells)).copy()
    vm = np.zeros_like(um)
    fm = np.broadcast_to(flux, (moisture.MESH_MONTHS, m.n_edges)).copy()
    monthly = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, t_month=tm, u_month=um, v_month=vm,
        flux=flux, flux_month=fm, steps=steps)
    check("monthly: число месяцев = 12",
          monthly["precip_mm_year_month"].shape == (12, m.n_cells))
    keys = ("w", "precip_mm_year", "evap_mm_year", "p_ls_mm_year",
            "p_conv_mm_year", "p_oro_mm_year", "w_sat", "q_sat", "rh",
            "cloudiness")
    check("monthly: формы *_month = (12, N)",
          all(monthly[k + "_month"].shape == (12, m.n_cells) for k in keys))
    check("monthly: скалярные *_month формы (12,)",
          all(monthly[k].shape == (12,) for k in
              ("evap_scale_month", "balance_ratio_month", "cfl_max_month",
               "substeps_month", "substeps_total_month")))
    check("monthly: budget_month — список из 12 словарей",
          isinstance(monthly["budget_month"], list)
          and len(monthly["budget_month"]) == 12
          and all(isinstance(b, dict) for b in monthly["budget_month"]))
    same = all(np.array_equal(monthly[k + "_month"][5], annual[k])
               for k in keys)
    check("monthly: одинаковые месяцы воспроизводят годовой срез побитово",
          same)
    # Сезонный ход температуры: месяцы различаются, поля конечны.
    months = np.arange(moisture.MESH_MONTHS, dtype=float)
    tm_season = np.stack([
        t - 8.0 * np.cos(2.0 * np.pi * (months[k] - 4.0) / 12.0)
        for k in range(moisture.MESH_MONTHS)])
    seasonal = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, t_month=tm_season, u_month=um, v_month=vm,
        steps=steps)
    pm = seasonal["precip_mm_year_month"].mean(axis=1)
    check("monthly: сезонный ход осадков конечен и различается по месяцам",
          np.all(np.isfinite(pm)) and float(pm.max() - pm.min()) > 1.0,
          f"P_mean по месяцам: {pm.min():.0f}…{pm.max():.0f}")
    check("monthly: все месячные поля конечны",
          all(np.all(np.isfinite(seasonal[k + "_month"])) for k in keys))
    check("monthly: flux_month необязателен (поток из u/v)",
          np.all(np.isfinite(seasonal["precip_mm_year_month"])))


# ── (в) детерминизм ────────────────────────────────────────────────────────
def _result_arrays(res: dict) -> dict:
    return {k: v for k, v in res.items()
            if isinstance(v, np.ndarray)}


def test_determinism() -> None:
    m = uniform_mesh(16)
    lat, lon, areas, u, v, t, water = earth_fields(m)
    flux = projected_flux(m, lat, lon, u, v)
    kw = dict(steps=40)
    r1 = moisture.moisture_budget_mesh(m, u, v, t, 0.0, water, flux=flux,
                                       **kw)
    r2 = moisture.moisture_budget_mesh(m, u, v, t, 0.0, water, flux=flux,
                                       **kw)
    check("детерминизм: два прогона побитово равны (с flux)",
          all(np.array_equal(r1[k], r2[k])
              for k in _result_arrays(r1)))
    r3 = moisture.moisture_budget_mesh(m, u, v, t, 0.0, water, **kw)
    r4 = moisture.moisture_budget_mesh(m, u, v, t, 0.0, water, **kw)
    check("детерминизм: два прогона побитово равны (без flux)",
          all(np.array_equal(r3[k], r4[k])
              for k in _result_arrays(r3)))
    solver.clear_cache()
    r5 = moisture.moisture_budget_mesh(m, u, v, t, 0.0, water, flux=flux,
                                       **kw)
    check("детерминизм: после solver.clear_cache() результат тот же",
          all(np.array_equal(r1[k], r5[k])
              for k in _result_arrays(r1)))
    rc = moisture.moisture_budget_cells(
        m, u, v, t, 0.0, water, lat, lon, flux=flux, **kw)
    check("moisture_budget_mesh == moisture_budget_cells побитово",
          all(np.array_equal(r1[k], rc[k])
              for k in set(_result_arrays(r1)) & set(_result_arrays(rc))))
    check("бюджет: словарь budget присутствует и содержит замыкания",
          "budget" in r1
          and {"transport_closure", "step_closure", "residual_mm"}
          <= set(r1["budget"]))


# ── (а) консервативность и бюджет массы воды ──────────────────────────────
def test_conservation() -> None:
    m = uniform_mesh(16)
    lat, lon, areas, u, v, t, water = earth_fields(m)
    flux = projected_flux(m, lat, lon, u, v)
    res = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, steps=200, flux=flux)
    b = res["budget"]
    check("баланс: замыкание переноса ≤ 1e-12",
          b["transport_closure"] <= CLOSURE_TOL,
          f"transport_closure = {b['transport_closure']:.3e}")
    check("баланс: замыкание шага ≤ 1e-12",
          b["step_closure"] <= CLOSURE_TOL,
          f"step_closure = {b['step_closure']:.3e}")
    check("баланс: перенос по рёбрам не меняет ΣA·W",
          abs(b["transport_net_mm"]) <= 1e-9 * max(1.0, abs(b["initial_w_mm"])),
          f"transport_net = {b['transport_net_mm']:.3e} мм")
    expected = (b["initial_w_mm"] + b["transport_net_mm"] + b["shadow_net_mm"]
                + b["evap_raw_mm"] - b["p_ls_mm"] - b["p_conv_mm"]
                - b["p_oro_mm"] + b["clip_net_mm"])
    check("баланс: final = initial + тень + E − P_ls − P_conv − P_oro + зажим",
          abs(b["final_w_mm"] - expected) <= 1e-9 * max(1.0, abs(expected)),
          f"final={b['final_w_mm']:.6f}, expected={expected:.6f}")
    check("баланс: residual_mm ≈ 0",
          abs(b["residual_mm"]) <= 1e-9 * max(1.0, abs(b["final_w_mm"])),
          f"residual = {b['residual_mm']:.3e} мм")
    check("баланс: нормировка §7.6.9 |ΣP−ΣE|/ΣE < 1e-3",
          res["balance_ratio"] < BALANCE_TOL,
          f"balance_ratio = {res['balance_ratio']:.3e}")
    sum_p = float((res["precip_mm_year"] * areas).sum())
    sum_e = float((res["evap_mm_year"] * areas).sum())
    check("баланс: ΣP·A = ΣE·A после нормировки",
          abs(sum_p - sum_e) / sum_e < 1e-9,
          f"|ΣP−ΣE|/ΣE = {abs(sum_p - sum_e) / sum_e:.3e}")
    check("баланс: W ≥ 0 и W ≤ W_max",
          float(res["w"].min()) >= 0.0
          and float(res["w"].max()) <= moisture.W_MAX_MM)
    check("баланс: осадки/испарение неотрицательны",
          all(float(res[k].min()) >= 0.0 for k in
              ("precip_mm_year", "evap_mm_year", "p_ls_mm_year",
               "p_conv_mm_year", "p_oro_mm_year")))

    # Зажим [0, W_max] — явный сток/источник: горячая вода (W_sat > W_max).
    m8 = uniform_mesh(8)
    n8 = m8.n_cells
    hot = moisture.moisture_budget_mesh(
        m8, np.zeros(n8), np.zeros(n8), np.full(n8, 60.0), 0.0, True,
        steps=20)
    bh = hot["budget"]
    check("зажим: горячий случай реально упирается в W_max",
          float(hot["w"].max()) == moisture.W_MAX_MM
          and bh["clip_net_mm"] < -100.0,
          f"clip_net = {bh['clip_net_mm']:.1f} мм")
    exp_h = (bh["initial_w_mm"] + bh["transport_net_mm"]
             + bh["shadow_net_mm"] + bh["evap_raw_mm"] - bh["p_ls_mm"]
             - bh["p_conv_mm"] - bh["p_oro_mm"] + bh["clip_net_mm"])
    check("зажим: бюджет сходится с учётом явного зажима",
          abs(bh["final_w_mm"] - exp_h) <= 1e-9 * max(1.0, abs(bh["final_w_mm"]))
          and abs(bh["residual_mm"]) <= 1e-9 * max(1.0, abs(bh["final_w_mm"])),
          f"residual = {bh['residual_mm']:.3e}")
    check("зажим: W = W_max, поля конечны",
          np.all(np.isfinite(hot["precip_mm_year"])))

    # Суша без воды и ветра: нет ни испарения, ни осадков (источники явны).
    dry = moisture.moisture_budget_mesh(
        m8, np.zeros(n8), np.zeros(n8), np.full(n8, 25.0), 0.0, False,
        steps=20)
    check("суша без ветра: E = 0, P = 0, состояние не меняется",
          float(np.abs(dry["precip_mm_year"]).max()) == 0.0
          and float(np.abs(dry["evap_mm_year"]).max()) == 0.0
          and dry["evap_scale"] == 1.0
          and abs(dry["budget"]["final_w_mm"]
                  - dry["budget"]["initial_w_mm"]) <= 1e-12)


# ── (б) устойчивость, локальный CFL, масштабирование freq ─────────────────
def test_stability_and_local_cfl() -> None:
    for freq in (8, 16, 32):
        m = uniform_mesh(freq)
        lat, lon, areas, u, v, t, water = earth_fields(m)
        flux = projected_flux(m, lat, lon, u, v)
        t0 = time.time()
        res = moisture.moisture_budget_mesh(
            m, u, v, t, 0.0, water, steps=80, flux=flux)
        dt = time.time() - t0
        keys = ("w", "precip_mm_year", "evap_mm_year", "p_ls_mm_year",
                "p_conv_mm_year", "p_oro_mm_year", "w_sat", "q_sat",
                "e_s", "rh", "cloudiness")
        finite = all(np.all(np.isfinite(res[k])) for k in keys)
        check(f"freq={freq}: поля конечны, W ≥ 0, P ≥ 0, W ≤ W_max",
              finite and float(res["w"].min()) >= 0.0
              and float(res["precip_mm_year"].min()) >= 0.0
              and float(res["w"].max()) <= moisture.W_MAX_MM,
              f"Wmin={float(res['w'].min()):.3g}, "
              f"Pmin={float(res['precip_mm_year'].min()):.3g}")
        check(f"freq={freq}: RH/облачность в [0, 1]",
              float(res["rh"].min()) >= 0.0
              and float(res["rh"].max()) <= 1.0 + 1e-12
              and float(res["cloudiness"].min()) >= 0.0
              and float(res["cloudiness"].max()) <= 1.0)
        check(f"freq={freq}: локальный CFL cfl_max ≤ cfl_limit",
              res["cfl_max"] <= res["cfl_limit"] * (1.0 + CFL_TOL),
              f"cfl_max={res['cfl_max']:.4f} > {res['cfl_limit']}")
        check(f"freq={freq}: substeps_total = substeps × steps",
              res["substeps"] >= 1
              and res["substeps_total"] == res["substeps"] * 80)
        print(f"[замер] freq={freq}: N={m.n_cells}, E={m.n_edges}, "
              f"substeps={res['substeps']}, cfl_max={res['cfl_max']:.3f}, "
              f"время 80 шагов = {dt:.3f} с")

    # Адаптивная сетка: малые ячейки → локальный CFL требует подшагов.
    for freq in (16, 32):
        m = adaptive_mesh(freq)
        lat, lon, areas, _u, _v, t, water = earth_fields(m)
        u = wind.zonal_u_profile(lat) + 8.0
        v = np.zeros_like(u)
        flux = projected_flux(m, lat, lon, u, v)
        res = moisture.moisture_budget_mesh(
            m, u, v, t, 0.0, water, steps=80, flux=flux)
        check(f"адаптивная freq={freq}: сетка неоднородна "
              "(min A < max A)",
              float(areas.min()) < float(areas.max()))
        check(f"адаптивная freq={freq}: локальный CFL дробит шаг "
              "(substeps ≥ 2)",
              res["substeps"] >= 2,
              f"substeps={res['substeps']}")
        check(f"адаптивная freq={freq}: cfl_max ≤ cfl_limit, поля конечны,"
              " W ≥ 0",
              res["cfl_max"] <= res["cfl_limit"] * (1.0 + CFL_TOL)
              and np.all(np.isfinite(res["w"]))
              and np.all(np.isfinite(res["precip_mm_year"]))
              and float(res["w"].min()) >= 0.0,
              f"cfl_max={res['cfl_max']:.3f}")

    # Более строгий cfl_limit увеличивает число подшагов.
    m = adaptive_mesh(16)
    lat, lon, _areas, _u, _v, t, water = earth_fields(m)
    u = wind.zonal_u_profile(lat) + 8.0
    v = np.zeros_like(u)
    flux = projected_flux(m, lat, lon, u, v)
    strict = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, steps=20, flux=flux, cfl_limit=0.25)
    base = moisture.moisture_budget_mesh(
        m, u, v, t, 0.0, water, steps=20, flux=flux)
    check("CFL: cfl_limit=0.25 → больше подшагов и cfl_max ≤ 0.25",
          strict["substeps"] > base["substeps"]
          and strict["cfl_max"] <= 0.25 * (1.0 + CFL_TOL),
          f"strict={strict['substeps']}, base={base['substeps']}, "
          f"cfl={strict['cfl_max']:.3f}")
    check("CFL: при строгом cfl_limit поля конечны и W ≥ 0",
          np.all(np.isfinite(strict["precip_mm_year"]))
          and float(strict["w"].min()) >= 0.0)


# ── (г) сравнение зональных сред с растровой версией ──────────────────────
def test_zonal_parity() -> None:
    u_r, v_r, t_r, water_r = raster_earth_fields()
    t0 = time.time()
    rast = moisture.moisture_budget(
        u_r, v_r, t_r, 0.0, water_r, RASTER_LAT, steps=STEPS_ZONAL)
    t_rast = time.time() - t0

    m = uniform_mesh(MESH_FREQ)
    lat, lon, areas, u_m, v_m, t_m, water_m = earth_fields(m)
    flux = projected_flux(m, lat, lon, u_m, v_m)
    t0 = time.time()
    mesh_res = moisture.moisture_budget_mesh(
        m, u_m, v_m, t_m, 0.0, water_m, steps=STEPS_ZONAL, flux=flux)
    t_mesh = time.time() - t0
    print(f"[замер] сравнение: raster {t_rast:.2f} с, mesh(freq={MESH_FREQ}) "
          f"{t_mesh:.2f} с, substeps={mesh_res['substeps']}, "
          f"cfl_max={mesh_res['cfl_max']:.3f}")

    g_rast = float((rast["precip_mm_year"] * RASTER_AREA_W).sum()
                   / RASTER_AREA_W.sum())
    g_mesh = float((mesh_res["precip_mm_year"] * areas).sum()
                   / areas.sum())
    rel_g = abs(g_mesh - g_rast) / g_rast
    print(f"[замер] глобальное среднее P (вес — площадь): raster="
          f"{g_rast:.1f}, mesh={g_mesh:.1f}, отклонение={g_mesh / g_rast - 1:+.1%}")
    check(f"зонально: глобальное среднее осадков в пределах "
          f"{GLOBAL_P_TOL:.0%}",
          rel_g <= GLOBAL_P_TOL,
          f"raster={g_rast:.1f}, mesh={g_mesh:.1f}, "
          f"отклонение={rel_g:.2%}")

    worst_p = 0.0
    worst_cloud = 0.0
    for band in range(N_BANDS):
        lo = band * BAND_DEG
        hi = lo + BAND_DEG
        p_r = raster_band_mean(rast["precip_mm_year"], band)
        p_m = mesh_band_mean(mesh_res["precip_mm_year"], lat, areas, band)
        c_r = raster_band_mean(rast["cloudiness"], band)
        c_m = mesh_band_mean(mesh_res["cloudiness"], lat, areas, band)
        rel_p = abs(p_m - p_r) / p_r
        dc = abs(c_m - c_r)
        worst_p = max(worst_p, rel_p)
        worst_cloud = max(worst_cloud, dc)
        tol = P_POLAR_TOL if lo >= 80.0 else P_ZONAL_TOL
        check(f"зонально {lo:.0f}–{hi:.0f}°: осадки в пределах допуска "
              f"{tol:.0%}",
              rel_p <= tol,
              f"raster={p_r:.1f}, mesh={p_m:.1f}, отклонение={rel_p:.2%} "
              f"(допуск {tol:.0%})")
        check(f"зонально {lo:.0f}–{hi:.0f}°: облачность |Δ| ≤ "
              f"{CLOUD_ABS_TOL}",
              dc <= CLOUD_ABS_TOL,
              f"raster={c_r:.4f}, mesh={c_m:.4f}, |Δ|={dc:.4f}")
        print(f"[замер] {lo:2.0f}–{hi:3.0f}°: P raster={p_r:7.1f} "
              f"mesh={p_m:7.1f} ({(p_m - p_r) / p_r:+.1%}); "
              f"cloud raster={c_r:.4f} mesh={c_m:.4f} (Δ={c_m - c_r:+.4f})")
    print(f"[замер] худшее зональное отклонение P = {worst_p:.2%}, "
          f"облачности |Δ| = {worst_cloud:.4f}")


# ── (д) орография/тень на меше ────────────────────────────────────────────
def test_orography_shadow() -> None:
    m = uniform_mesh(RIDGE_FREQ)
    lat, lon, areas = mesh_fields(m)
    n = m.n_cells
    off = (lon - 10.0) % 360.0
    land = off < 90.0
    height = np.where(land & (off < 10.0), 2000.0, 0.0)
    u = np.full(n, 10.0)
    v = np.zeros(n)
    t = np.full(n, 25.0)
    flux = projected_flux(m, lat, lon, u, v)
    res = moisture.moisture_budget_mesh(
        m, u, v, t, height, ~land, steps=200, flux=flux)
    p = res["precip_mm_year"]
    p_oro = res["p_oro_mm_year"]
    windward = land & (off < 10.0)
    near_lee = land & (off >= 10.0) & (off < 25.0)
    far_lee = land & (off >= 25.0) & (off < 90.0)
    p_ww = float(p[windward].mean())
    p_nl = float(p[near_lee].mean())
    p_fl = float(p[far_lee].mean())
    check("тень: орографические осадки > 0 на наветренном склоне",
          float(p_oro[windward].max()) > 0.0
          and int(np.count_nonzero(p_oro > 0.0)) > 0,
          f"P_oro_max = {float(p_oro.max()):.1f} мм/год")
    check("тень: наветренные осадки существенны (> 30 мм/год)",
          p_ww > 30.0, f"наветренные = {p_ww:.2f} мм/год")
    check("тень: за хребтом (10–25°) осадки < 0,1·наветренных",
          p_nl < 0.1 * p_ww, f"наветр={p_ww:.2f}, за хребтом={p_nl:.4f}")
    check("тень: глубоко за хребтом (25–90°) осадки < 0,05·наветренных",
          p_fl < 0.05 * p_ww, f"тыл={p_fl:.5f}")
    check("тень: P_oro = 0 на плоской суше за хребтом",
          float(np.abs(p_oro[near_lee]).max()) == 0.0
          and float(np.abs(p_oro[far_lee]).max()) == 0.0)
    ocean = ~land
    check("облачность: над океаном высокая (> 0,8)",
          float(res["cloudiness"][ocean].mean()) > 0.8,
          f"cloud_ocean = {float(res['cloudiness'][ocean].mean()):.3f}")
    check("тень: бюджет и конечность",
          np.all(np.isfinite(p)) and float(res["w"].min()) >= 0.0
          and res["balance_ratio"] < BALANCE_TOL)


# ── (е) валидация входов и растровый путь ─────────────────────────────────
def test_validation_and_raster_path() -> None:
    m = uniform_mesh(8)
    n = m.n_cells
    lat, lon, _areas = mesh_fields(m)
    u = np.zeros(n)
    v = np.zeros(n)
    t = np.full(n, 20.0)
    water = np.ones(n, dtype=bool)
    flux = np.zeros(m.n_edges)

    def call(**over):
        kw = dict(u=u, v=v, t=t, height=0.0, water=water)
        kw.update(over)
        return moisture.moisture_budget_mesh(
            kw.pop("mesh", m), kw.pop("u"), kw.pop("v"), kw.pop("t"),
            kw.pop("height"), kw.pop("water"), **kw)

    bad_u = u.copy()
    bad_u[0] = np.nan
    assert_value_error(lambda: call(u=bad_u), "NaN в u отвергается")
    bad_t = t.copy()
    bad_t[0] = np.inf
    assert_value_error(lambda: call(t=bad_t), "inf в t_sfc отвергается")
    assert_value_error(lambda: call(t=t[:3]), "чужая форма t_sfc отвергается")
    assert_value_error(lambda: call(water=np.ones(n + 1, dtype=bool)),
                       "чужая форма is_water отвергается")
    assert_value_error(lambda: call(height=np.full(n, np.nan)),
                       "NaN в height отвергается")
    assert_value_error(lambda: call(steps=0), "steps = 0 отвергается")
    assert_value_error(lambda: call(dt_seconds=0.0),
                       "dt_seconds = 0 отвергается")
    assert_value_error(lambda: call(w_max_mm=0.0),
                       "w_max_mm = 0 отвергается")
    assert_value_error(lambda: call(pressure_pa=0.0),
                       "pressure_pa = 0 отвергается")
    assert_value_error(lambda: call(gravity=0.0),
                       "gravity = 0 отвергается")
    assert_value_error(lambda: call(convergence_k=-1.0),
                       "convergence_k < 0 отвергается")
    assert_value_error(lambda: call(cfl_limit=0.0),
                       "cfl_limit = 0 отвергается")
    assert_value_error(lambda: call(cfl_limit=1.5),
                       "cfl_limit > 1 отвергается")
    assert_value_error(lambda: call(flux=np.zeros(m.n_edges + 1)),
                       "чужая форма flux отвергается")
    assert_value_error(lambda: call(flux=np.full(m.n_edges, np.nan)),
                       "NaN в flux отвергается")
    assert_value_error(
        lambda: call(t=np.full(n, 200.0)),
        "T выше точки кипения (e_s > p/0,378) отвергается")
    assert_value_error(
        lambda: call(t_month=np.zeros((12, n)), u_month=np.zeros((12, n))),
        "t_month без v_month отвергается")
    assert_value_error(
        lambda: call(u_month=np.zeros((12, n)), v_month=np.zeros((12, n))),
        "месячный ветер без t_month отвергается")
    assert_value_error(
        lambda: call(t_month=np.zeros((12, n)), u_month=np.zeros((12, n)),
                     v_month=np.zeros((12, n)),
                     flux_month=np.zeros((12, m.n_edges + 1))),
        "чужая форма flux_month отвергается")
    assert_value_error(
        lambda: call(t_month=np.zeros((11, n)), u_month=np.zeros((11, n)),
                     v_month=np.zeros((11, n))),
        "чужая форма месячных полей отвергается")
    assert_value_error(
        lambda: moisture.moisture_budget_mesh(
            mesh.Mesh(radius_m=EARTH_RADIUS_M), u, v, t, 0.0, water),
        "пустой меш отвергается")
    assert_value_error(
        lambda: moisture.moisture_budget_cells(
            m, u, v, t, 0.0, water, np.full(n, 100.0), lon),
        "широта вне [-90, 90] отвергается")

    # Растровый путь не изменён: smoke-прогон на сетке 4×4.
    lat4 = np.linspace(60.0, -60.0, 4)
    r = moisture.moisture_budget(
        np.zeros((4, 4)), np.zeros((4, 4)), np.full((4, 4), 20.0),
        0.0, True, lat4, steps=5)
    check("растровый moisture_budget: smoke-прогон 4×4 конечен",
          np.all(np.isfinite(r["precip_mm_year"]))
          and np.all(np.isfinite(r["w"]))
          and float(r["w"].min()) >= 0.0)
    check("растровый moisture_budget: ключи выхода сохранены",
          {"w", "precip_mm_year", "evap_mm_year", "p_ls_mm_year",
           "p_conv_mm_year", "p_oro_mm_year", "evap_scale",
           "balance_ratio", "w_sat", "q_sat", "e_s", "rh",
           "cloudiness"} <= set(r))


def main() -> int:
    print("── API, орография, месячные поля ──")
    test_api_orography()
    test_monthly_fields()
    print("── (в) детерминизм ──")
    test_determinism()
    print("── (а) консервативность и бюджет ──")
    test_conservation()
    print("── (б) устойчивость и локальный CFL ──")
    test_stability_and_local_cfl()
    print("── (г) зональное сравнение с растровой версией ──")
    test_zonal_parity()
    print("── (д) орография и дождевая тень ──")
    test_orography_shadow()
    print("── (е) валидация и растровый путь ──")
    test_validation_and_raster_path()
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
