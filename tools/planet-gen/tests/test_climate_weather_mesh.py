#!/usr/bin/env python3
"""Тесты стадии WEATHER на полигональной сетке Mesh (T09).

Проверяют mesh-режим `planetgen/climate/weather.py` по приёмке T09
(`docs/plans/polygonal-climate-transition-plan.md` §2–§3, §8,
`docs/plans/polygonal-climate-transition-map.md` §3, §6, §8,
`docs/contracts/climate-mesh-contract.md` §2.2, §4.3):

(а) месячные/годовые поля погоды на `Mesh` по выходам SURFACE/MOISTURE/WIND:
    формы `(12,N)`/`(N,)`, конечность, физические диапазоны, детерминизм;
    `WeatherModel(mesh=...)`: `sample(lat,lon,t)` конечен и в диапазонах §10
    п.8, побитово детерминирован, месячная интерполяция по месяцам и
    суточный ход; `classify_monsoon_cells` / `wind_kind()` — `(N,)` uint8.
(б) зональное сравнение с растровым `WeatherModel` (36×72, шаг 5°):
    (б1) на одной климатологии ветра (меш-поля и ветер сэмплированы с
    растра на центры ячеек): зональные средние 10° пояса T (год/июль),
    P (год), облачности, u/v — допуск 10 % (замер ≤ 6,7 %);
    (б2) с нативным `wind.thermal_wind_mesh`: T/P/облачность ≤ 10 %,
    u — обоснованное отклонение ≤ 15 % или |Δ| ≤ 0,5 м/с (замер ~11,9 %
    в слабом поясе при |Δ| ~ 0,43 м/с — дискретизация проекции WIND T07).
(в) кэш 1° `cache_climate_fields_mesh` (360×180, как `pipeline.CACHE_GRID`):
    ключи/формы/dtype/семантика как `pipeline.cache_climate_fields`;
    проекция nearest-center совпадает с `Mesh.nearest_center_index`;
    round-trip: `weather_model_from_cache` даёт растровый `WeatherModel`,
    поля кэша равны проекции mesh-полей (float32), годовая сумма P сходится;
    совместимость с artifacts: `mesh_artifacts_grid` = канон 72×37 (5°),
    `project_mesh_field_to_grid` даёт `(37,72)` по ближайшему центру.
(г) растровый путь `weather.py` не изменён по смыслу — проверяется
    отдельно `tests/test_climate_weather.py`.
(д) валидация входов (формы, NaN, параметры, пустой меш, коды) → ValueError.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_weather_mesh.py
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

from planetgen.climate import mesh, sampling, surface  # noqa: E402
from planetgen.climate.polygons import _sample_points as _polygon_sample_points
from planetgen import temperature as _temp
from planetgen.climate import weather, wind  # noqa: E402

FAILURES = 0

SEED = 0x5EED
NY, NX = 36, 72              # растровая сверка (шаг 5°, как в test_climate_*)
BAND_DEG = 10.0
N_BANDS = int(round(180.0 / BAND_DEG))
ZONAL_TOL = 0.10             # 10 %: зональные средние T/P/облачность/u
ZONAL_U_NATIVE_TOL = 0.15    # 15 %: u с нативным wind-мешем (см. докстринг)
ZONAL_U_NATIVE_ABS = 0.50    # м/с, абсолютный допуск u native
CLOUD_ABS_TOL = 0.02
V_ABS_TOL = 0.10             # м/с
MONTHS = 12
RASTER_KINDS = {1, 2, 3, 4, 5}

_CACHE: dict = {}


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


# ── синтетическая планета: одни и те же поля на растре и меше ──────────────

def uniform_mesh(freq: int):
    key = ("mesh", freq)
    if key not in _CACHE:
        _CACHE[key] = mesh.build_mesh(freq=freq, refine_levels=0)
    return _CACHE[key]


def raster_world() -> dict:
    """Растровый эталон: тёплый влажный экватор, сухие полюса (как в weather)."""
    if "raster" in _CACHE:
        return _CACHE["raster"]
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
    surf_out = {"t_month": t_month, "f_c": f_c, "a_season": a_season}
    moist_out = {"precip_mm_year": p_year, "cloudiness": cloud, "w": w}
    model = weather.WeatherModel.from_stages(
        lat, water, surf_out, moist_out, SEED)
    world = {"lat": lat, "lon": lon, "water": water, "surf": surf_out,
             "moist": moist_out, "model": model}
    _CACHE["raster"] = world
    return world


def sample_inputs_on_mesh(m, rw: dict) -> tuple[bool, dict, dict]:
    """Растровые поля → ячейки меша (T03): вода nearest, поля bilinear."""
    lat_r, lon_r = rw["lat"], rw["lon"]
    water = sampling.sample_nearest(
        m, rw["water"].astype(np.uint8),
        lat_centers=lat_r, lon_centers=lon_r).astype(bool)
    t_month = np.stack([
        sampling.sample_bilinear(m, rw["surf"]["t_month"][k],
                                 lat_centers=lat_r, lon_centers=lon_r)
        for k in range(MONTHS)])
    f_c = sampling.sample_bilinear(
        m, rw["surf"]["f_c"], lat_centers=lat_r, lon_centers=lon_r)
    cloud = sampling.sample_bilinear(
        m, rw["moist"]["cloudiness"], lat_centers=lat_r, lon_centers=lon_r)
    w = sampling.sample_bilinear(
        m, rw["moist"]["w"], lat_centers=lat_r, lon_centers=lon_r)
    p_year = sampling.sample_bilinear(
        m, rw["moist"]["precip_mm_year"],
        lat_centers=lat_r, lon_centers=lon_r)
    surf_out = {"t_month": t_month, "f_c": f_c}
    moist_out = {"precip_mm_year": p_year, "cloudiness": cloud, "w": w}
    return water, surf_out, moist_out


def mesh_world(freq: int = 16) -> dict:
    """Меш + его поля погоды с нативным ветром `wind.thermal_wind_mesh`."""
    key = ("world", freq)
    if key in _CACHE:
        return _CACHE[key]
    rw = raster_world()
    m = uniform_mesh(freq)
    lat, lon = sampling.mesh_center_latlon(m)
    areas = np.array([float(c.area_m2) for c in m.cells], dtype=float)
    water, surf_out, moist_out = sample_inputs_on_mesh(m, rw)
    t_annual = surf_out["t_month"].mean(axis=0)
    wind_res = wind.thermal_wind_mesh(
        m, t_annual, water, t_month=surf_out["t_month"])
    wind_month = (wind_res["u_month"], wind_res["v_month"])
    fields = weather.weather_fields_mesh(
        m, water, surf_out, moist_out, SEED, wind_month=wind_month)
    world = {"mesh": m, "lat": lat, "lon": lon, "areas": areas,
             "water": water, "surf": surf_out, "moist": moist_out,
             "wind_month": wind_month, "wind_res": wind_res,
             "fields": fields}
    _CACHE[key] = world
    return world


def zonal_band_index(lat_deg: np.ndarray) -> np.ndarray:
    idx = np.floor((90.0 - np.asarray(lat_deg, dtype=float)) / BAND_DEG)
    return np.clip(idx.astype(np.int64), 0, N_BANDS - 1)


def mesh_band_means(values: np.ndarray, lat_cells: np.ndarray,
                    areas: np.ndarray) -> np.ndarray:
    idx = zonal_band_index(lat_cells)
    num = np.bincount(idx, weights=np.asarray(values, dtype=float) * areas,
                      minlength=N_BANDS)
    den = np.bincount(idx, weights=areas, minlength=N_BANDS)
    return num / den


def raster_band_means(values2d: np.ndarray, lat_rows: np.ndarray) -> np.ndarray:
    vals = np.asarray(values2d, dtype=float)
    edges = 90.0 - np.arange(len(lat_rows) + 1) * (180.0 / len(lat_rows))
    w_row = np.sin(np.radians(edges[:-1])) - np.sin(np.radians(edges[1:]))
    idx = zonal_band_index(lat_rows)
    row_vals = vals.mean(axis=1)
    num = np.bincount(idx, weights=row_vals * w_row, minlength=N_BANDS)
    den = np.bincount(idx, weights=w_row, minlength=N_BANDS)
    return num / den


# ── (0) API, константы, вспомогательные функции ────────────────────────────

def test_api_and_helpers() -> None:
    check("константы: MESH_MONTHS=12, CACHE_GRID_DEFAULT=(360,180), "
          "MESH_CACHE_PROJECTION='nearest-center'",
          weather.MESH_MONTHS == 12
          and weather.CACHE_GRID_DEFAULT == (360, 180)
          and weather.MESH_CACHE_PROJECTION == "nearest-center",
          f"{weather.MESH_MONTHS}, {weather.CACHE_GRID_DEFAULT}, "
          f"{weather.MESH_CACHE_PROJECTION}")
    for fn in ("build_weather_model_mesh", "weather_fields_mesh",
               "classify_monsoon_cells", "mesh_cache_grid",
               "mesh_artifacts_grid", "project_mesh_field_to_grid",
               "cache_climate_fields_mesh", "weather_model_from_cache"):
        check(f"API: weather.{fn} существует",
              callable(getattr(weather, fn, None)))
    src = (ROOT / "planetgen" / "climate" / "weather.py").read_text(
        encoding="utf-8")
    check("weather.py не импортирует scipy",
          "import scipy" not in src and "from scipy" not in src)

    # classify_monsoon_cells: токены широт как в растровом test_climate_weather.
    lat_cells = np.repeat(np.linspace(80.0, -80.0, 18), 4)
    n = lat_cells.size
    u = np.zeros((MONTHS, n), dtype=float)
    for i, la in enumerate(lat_cells):
        if abs(la) < 30.0:
            m0 = 4.0 if la > 0 else 10.0
            summer = np.abs((np.arange(MONTHS) - m0 + 6.0) % 12.0
                            - 6.0) < 3.0
            u[:, i] = np.where(summer, 8.0, -8.0)
        elif abs(la) < 60.0:
            u[:, i] = 5.0
        else:
            u[:, i] = -5.0
    kind = weather.classify_monsoon_cells(u, lat_cells)
    tropical = {int(kind[i]) for i, la in enumerate(lat_cells)
                if abs(la) < 30.0}
    mid = {int(kind[i]) for i, la in enumerate(lat_cells)
           if 30.0 <= abs(la) < 60.0}
    polar = {int(kind[i]) for i, la in enumerate(lat_cells)
             if abs(la) >= 60.0}
    check("classify_monsoon_cells: (N,) uint8, тропики → 4",
          kind.shape == (n,) and kind.dtype == np.uint8
          and tropical == {4}, f"{kind.shape} {kind.dtype} trop={tropical}")
    check("classify_monsoon_cells: 30..60 → 2, полярные → 3",
          mid == {2} and polar == {3}, f"mid={mid} polar={polar}")

    # Сетка кэша 1° (конвенция pipeline) и канон artifacts 72×37.
    lat, lon = weather.mesh_cache_grid()
    check("mesh_cache_grid: 360×180, широты север→юг 89.5..-89.5, "
          "долготы -179.5..179.5",
          lat.shape == (180,) and lon.shape == (360,)
          and abs(lat[0] - 89.5) < 1e-12
          and abs(lat[-1] + 89.5) < 1e-12
          and abs(lon[0] + 179.5) < 1e-12
          and abs(lon[-1] - 179.5) < 1e-12
          and bool(np.all(np.diff(lat) < 0))
          and bool(np.all(np.diff(lon) > 0)),
          f"{lat.shape}/{lon.shape} {lat[0]}/{lat[-1]} {lon[0]}/{lon[-1]}")
    lat_s, lon_s = weather.mesh_cache_grid(72, 36)
    check("mesh_cache_grid(72,36): формы (36,)/(72,)",
          lat_s.shape == (36,) and lon_s.shape == (72,))
    assert_value_error(lambda: weather.mesh_cache_grid(0, 180),
                       "mesh_cache_grid: cnx=0 → ValueError")
    assert_value_error(lambda: weather.mesh_cache_grid(360, 1.5),
                       "mesh_cache_grid: дробный cny → ValueError")

    lat_a, lon_a = weather.mesh_artifacts_grid()
    check("mesh_artifacts_grid = artifacts._canonical_lats/lons (72×37, 5°)",
          np.array_equal(lat_a, _temp.LAT_MIN + np.arange(_temp.LAT_COUNT, dtype=float) * _temp.LAT_STEP)
          and np.array_equal(lon_a, _temp.LON_MIN + np.arange(_temp.LON_COUNT, dtype=float) * _temp.LON_STEP)
          and lat_a.shape == (37,) and lon_a.shape == (72,),
          f"{lat_a.shape}/{lon_a.shape}")
    from planetgen import temperature as temp_mod
    check("mesh_artifacts_grid = контракт planet.temperature/1 "
          "(LON_COUNT/LAT_COUNT/шаги)",
          temp_mod.LON_COUNT == 72 and temp_mod.LAT_COUNT == 37
          and temp_mod.LON_STEP == 5.0 and temp_mod.LAT_STEP == 5.0
          and lat_a[0] == -90.0 and lat_a[-1] == 90.0
          and lon_a[0] == -180.0 and lon_a[-1] == 175.0)


# ── (а) поля на Mesh: формы, диапазоны, детерминизм ────────────────────────

def test_fields_mesh(w16: dict) -> None:
    m = w16["mesh"]
    n = m.n_cells
    fields = w16["fields"]
    f_arr = {
        "t_month": (MONTHS, n), "p_month": (MONTHS, n),
        "u_month": (MONTHS, n), "v_month": (MONTHS, n),
        "t_annual": (n,), "p_annual": (n,), "u_annual": (n,),
        "v_annual": (n,), "precip_mm_year": (n,), "f_c": (n,),
        "cloudiness": (n,), "w_mm": (n,), "is_water": (n,),
        "grad_t_month": (MONTHS, n), "grad_t": (n,),
        "wind_kind": (n,), "lat_deg": (n,), "lon_deg": (n,),
        "area_m2": (n,),
    }
    shapes_ok = all(np.asarray(fields.get(k)).shape == sh
                    for k, sh in f_arr.items())
    check("поля: формы (12,N)/(N,) для всех ключей", shapes_ok,
          str({k: np.asarray(fields.get(k)).shape for k, sh in f_arr.items()
               if np.asarray(fields.get(k)).shape != sh}))
    check("fields: model — WeatherModel в mesh-режиме",
          isinstance(fields["model"], weather.WeatherModel)
          and fields["model"].is_mesh is True)
    check("is_water: bool (N,)", fields["is_water"].dtype == bool)
    check("wind_kind: uint8 (N,), значения из {1..5}",
          fields["wind_kind"].dtype == np.uint8
          and set(np.unique(fields["wind_kind"]).tolist())
          <= RASTER_KINDS,
          str(np.unique(fields["wind_kind"])))

    numeric = ("t_month", "p_month", "u_month", "v_month", "t_annual",
               "p_annual", "u_annual", "v_annual", "precip_mm_year",
               "f_c", "cloudiness", "w_mm", "grad_t_month", "grad_t",
               "lat_deg", "lon_deg", "area_m2")
    finite_ok = all(bool(np.all(np.isfinite(fields[k]))) for k in numeric)
    check("поля конечны (нет NaN/inf)", finite_ok)
    ranges_ok = (
        float(fields["t_month"].min()) >= -120.0
        and float(fields["t_month"].max()) <= 120.0
        and float(fields["p_month"].min()) >= 0.0
        and float(fields["p_annual"].min()) >= 0.0
        and float(fields["f_c"].min()) >= 0.0
        and float(fields["f_c"].max()) <= 1.0
        and float(fields["cloudiness"].min()) >= 0.0
        and float(fields["cloudiness"].max()) <= 1.0
        and float(fields["grad_t_month"].min()) >= 0.0
        and float(np.abs(fields["u_month"]).max()) <= weather.WIND_LIMIT_MS
        and float(np.abs(fields["v_month"]).max()) <= weather.WIND_LIMIT_MS)
    check("диапазоны: T∈[-120,120], P≥0, f_c/cloud∈[0,1], "
          "grad_t≥0, |u|,|v|≤100 м/с", ranges_ok,
          f"T [{fields['t_month'].min():.1f},{fields['t_month'].max():.1f}], "
          f"Pmin={fields['p_month'].min():.3g}")

    check("годовые = агрегаты месяцев: t_annual=mean, p_annual=sum, "
          "u/v_annual=mean",
          np.allclose(fields["t_annual"], fields["t_month"].mean(axis=0),
                      rtol=0, atol=1e-12)
          and np.allclose(fields["p_annual"], fields["p_month"].sum(axis=0),
                          rtol=0, atol=1e-9)
          and np.allclose(fields["u_annual"], fields["u_month"].mean(axis=0),
                          rtol=0, atol=1e-12)
          and np.allclose(fields["v_annual"], fields["v_month"].mean(axis=0),
                          rtol=0, atol=1e-12))
    p_err = float(np.max(np.abs(
        fields["p_month"].sum(axis=0) - fields["precip_mm_year"])
        / np.maximum(fields["precip_mm_year"], 1.0)))
    check("сумма месячных осадков = precip_mm_year (≤ 1e-9)",
          p_err <= 1.0e-9, f"max отн {p_err:.3e}")
    check("wind_kind = classify_monsoon_cells(u_month, lat_deg)",
          np.array_equal(fields["wind_kind"],
                         weather.classify_monsoon_cells(
                             fields["u_month"], fields["lat_deg"])))
    check("grad_t = mean(grad_t_month)",
          np.allclose(fields["grad_t"], fields["grad_t_month"].mean(axis=0),
                      rtol=0, atol=1e-12))

    # Детерминизм: два вызова → побитово равные поля и модель.
    fields2 = weather.weather_fields_mesh(
        m, w16["water"], w16["surf"], w16["moist"], SEED,
        wind_month=w16["wind_month"])
    keys = ("t_month", "p_month", "u_month", "v_month", "t_annual",
            "p_annual", "u_annual", "v_annual", "precip_mm_year", "f_c",
            "cloudiness", "w_mm", "is_water", "grad_t_month", "grad_t",
            "wind_kind", "lat_deg", "lon_deg", "area_m2")
    det = all(np.array_equal(fields[k], fields2[k]) for k in keys)
    check("детерминизм: два прогона weather_fields_mesh побитово равны", det)

    model2 = weather.build_weather_model_mesh(
        m, w16["water"], w16["surf"], w16["moist"], SEED,
        wind_month=w16["wind_month"])
    pt = (12.5, 30.0, 5.0e6)
    check("build_weather_model_mesh == weather_fields_mesh()['model']",
          model2.centers == fields["model"].centers
          and all(model2.sample(*pt)[k] == fields["model"].sample(*pt)[k]
                  for k in model2.sample(*pt)))

    # Месячный fallback ветра: wind_month=None вызывает thermal_wind_mesh.
    m8 = uniform_mesh(8)
    w8 = mesh_world(8)
    f8_auto = weather.weather_fields_mesh(
        m8, w8["water"], w8["surf"], w8["moist"], SEED)
    check("wind_month=None: ветер считается wind.thermal_wind_mesh "
          "(совпадает с явным)",
          np.allclose(f8_auto["u_month"], w8["fields"]["u_month"],
                      rtol=0, atol=1e-10)
          and np.allclose(f8_auto["v_month"], w8["fields"]["v_month"],
                          rtol=0, atol=1e-10))


# ── (а) sample(lat, lon, t) в mesh-режиме ──────────────────────────────────

def test_model_mesh_sample(w16: dict) -> None:
    m = w16["mesh"]
    model = w16["fields"]["model"]
    keys = ("temperatureC", "precipitationMmPerHour", "windU", "windV",
            "cloudPercent", "pressureHpa")

    r1 = model.sample(12.5, 30.0, 3600.0 * 24 * 3 + 7200.0)
    r_other = model.sample(-40.0, 100.0, 1.0)
    r3 = model.sample(12.5, 30.0, 3600.0 * 24 * 3 + 7200.0)
    check("sample: ключи ответа §7.9",
          set(r1.keys()) == set(keys), str(sorted(r1.keys())))
    check("sample: детерминизм (повторный вызов побитово равен)",
          all(r1[k] == r3[k] for k in keys))
    check("sample: чистота (другой вызов между ними не меняет результат)",
          all(math.isfinite(float(r_other[k])) for k in keys))

    rng = np.random.default_rng(7)
    ok_range = True
    worst = ""
    for _ in range(40):
        la = float(rng.uniform(-90.0, 90.0))
        lo = float(rng.uniform(-180.0, 180.0))
        tt = float(rng.uniform(0.0, 4.0e7))
        r = model.sample(la, lo, tt)
        v = math.hypot(r["windU"], r["windV"])
        if (not all(math.isfinite(float(x)) for x in r.values())
                or not (-120.0 <= r["temperatureC"] <= 120.0)
                or not (0.0 <= r["precipitationMmPerHour"] <= 200.0)
                or not (0.0 <= r["cloudPercent"] <= 100.0)
                or not (300.0 < r["pressureHpa"] < 1500.0)
                or v > weather.WIND_LIMIT_MS + 1e-9):
            ok_range = False
            worst = f"lat={la:.1f} lon={lo:.1f} t={tt:.1f} r={r}"
            break
    check("sample: конечность и диапазоны §10 п.8 "
          "(T, P≤200, cloud 0..100, p, |V|≤100)", ok_range, worst[:200])

    # Полюса и шов ±180°.
    r_np = model.sample(90.0, 0.0, 1.0e6)
    r_sp = model.sample(-90.0, 123.0, 1.0e6)
    r_p180 = model.sample(10.0, 180.0, 1.0e6)
    r_m180 = model.sample(10.0, -180.0, 1.0e6)
    check("sample: полюса и шов ±180° дают равные ответы",
          all(math.isfinite(float(r_np[k])) for k in keys)
          and all(math.isfinite(float(r_sp[k])) for k in keys)
          and all(r_p180[k] == r_m180[k] for k in keys))

    # Месячная интерполяция: 360-дневный год (месяц = 30 суток).
    mod360 = weather.build_weather_model_mesh(
        m, w16["water"], w16["surf"], w16["moist"], SEED,
        wind_month=w16["wind_month"], year_seconds=360.0 * 86400.0)
    # Ячейка, чей центр принадлежит самому себе (cell_index(center) == id).
    cell = None
    for cand in range(m.n_cells):
        la = float(w16["lat"][cand])
        lo = float(w16["lon"][cand])
        if m.cell_index(la, lo) == cand:
            cell = cand
            break
    if cell is None:  # pragma: no cover - контракт Mesh: центр внутри ячейки
        cell = 0
    la = float(w16["lat"][cell])
    lo = float(w16["lon"][cell])
    day = 86400.0
    m0 = 2
    t1 = m0 * 30.0 * day
    t2 = (m0 + 1) * 30.0 * day
    dT = (mod360.sample(la, lo, t2)["temperatureC"]
          - mod360.sample(la, lo, t1)["temperatureC"])
    expected = float(w16["fields"]["t_month"][m0 + 1, cell]
                     - w16["fields"]["t_month"][m0, cell])
    check("sample: месячная интерполяция (T(m+1)−T(m) = t_month[±1])",
          abs(dT - expected) <= 1.0e-5,
          f"dT={dT:.6f} expected={expected:.6f}")

    # Суточный ход: локальный пик ~15:00, ночь ~03:00 на суше.
    land_cell = None
    for cand in range(m.n_cells):
        if (not bool(w16["water"][cand])
                and float(w16["surf"]["f_c"][cand]) > 0.9
                and float(w16["moist"]["cloudiness"][cand]) < 0.8):
            la_c = float(w16["lat"][cand])
            lo_c = float(w16["lon"][cand])
            if m.cell_index(la_c, lo_c) == cand:
                land_cell = cand
                break
    if land_cell is not None:
        la_c = float(w16["lat"][land_cell])
        lo_c = float(w16["lon"][land_cell])
        t_base = 10.0 * day - lo_c / 360.0 * day  # локальная полночь
        T15 = model.sample(la_c, lo_c, t_base + 15.0 / 24.0 * day)[
            "temperatureC"]
        T03 = model.sample(la_c, lo_c, t_base + 3.0 / 24.0 * day)[
            "temperatureC"]
        T12 = model.sample(la_c, lo_c, t_base + 12.0 / 24.0 * day)[
            "temperatureC"]
        T18 = model.sample(la_c, lo_c, t_base + 18.0 / 24.0 * day)[
            "temperatureC"]
        check("sample: суточный ход (T15 − T03 > 5 K, 15:00 — пик)",
              T15 - T03 > 5.0 and T15 > T12 and T15 > T18,
              f"T15={T15:.2f} T03={T03:.2f} T12={T12:.2f} T18={T18:.2f}")
    else:  # pragma: no cover
        check("sample: суточный ход (найдена суша)", False,
              "нет сушевой ячейки с cell_index(center)==id")

    check("wind_kind() модели = wind_kind полей",
          np.array_equal(model.wind_kind(), w16["fields"]["wind_kind"])
          and model.wind_kind().shape == (m.n_cells,))


# ── (б) зональное сравнение с растровым weather ────────────────────────────

def _zonal_report(name: str, mesh_vals: np.ndarray, raster_vals: np.ndarray,
                  lat: np.ndarray, areas: np.ndarray,
                  rlat: np.ndarray, floor: float, tol: float,
                  abs_tol: float | None = None) -> bool:
    mb = mesh_band_means(mesh_vals, lat, areas)
    rb = raster_band_means(raster_vals, rlat)
    rel = float(np.max(np.abs(mb - rb) / np.maximum(np.abs(rb), floor)))
    ab = float(np.max(np.abs(mb - rb)))
    ok = rel <= tol and (abs_tol is None or ab <= abs_tol)
    print(f"  (б) {name}: max отн {rel * 100:.2f} % (доп {tol:.0%}), "
          f"max |Δ| {ab:.4g}" + ("" if abs_tol is None
                                 else f" (доп {abs_tol})"))
    return ok


def test_zonal_parity() -> None:
    rw = raster_world()
    rmodel = rw["model"]
    rlat = rw["lat"]
    m = uniform_mesh(32)
    lat, lon = sampling.mesh_center_latlon(m)
    areas = np.array([float(c.area_m2) for c in m.cells], dtype=float)
    water, surf_out, moist_out = sample_inputs_on_mesh(m, rw)
    rlat_c, rlon_c = rw["lat"], rw["lon"]

    # (б1) одна климатология ветра: ветер растрового weather сэмплирован
    # на центры ячеек — изолируем перенос полей WEATHER на меш.
    u_s = np.stack([
        sampling.sample_bilinear(m, rmodel.u_month[k],
                                 lat_centers=rlat_c, lon_centers=rlon_c)
        for k in range(MONTHS)])
    v_s = np.stack([
        sampling.sample_bilinear(m, rmodel.v_month[k],
                                 lat_centers=rlat_c, lon_centers=rlon_c)
        for k in range(MONTHS)])
    f_same = weather.weather_fields_mesh(
        m, water, surf_out, moist_out, SEED, wind_month=(u_s, v_s))
    print("(б1) та же климатология ветра (сэмплирована с растра):")
    ok = True
    ok &= _zonal_report(
        "t_annual", f_same["t_annual"], rmodel.t_month.mean(axis=0),
        lat, areas, rlat, floor=1.0, tol=ZONAL_TOL)
    ok &= _zonal_report(
        "t_month[6] (июль)", f_same["t_month"][6], rmodel.t_month[6],
        lat, areas, rlat, floor=1.0, tol=ZONAL_TOL)
    ok &= _zonal_report(
        "p_annual", f_same["p_annual"], rmodel.p_month.sum(axis=0),
        lat, areas, rlat, floor=50.0, tol=ZONAL_TOL)
    ok &= _zonal_report(
        "cloudiness", f_same["cloudiness"], rmodel.cloudiness,
        lat, areas, rlat, floor=0.1, tol=ZONAL_TOL,
        abs_tol=CLOUD_ABS_TOL)
    ok &= _zonal_report(
        "u_annual", f_same["u_annual"], rmodel.u_month.mean(axis=0),
        lat, areas, rlat, floor=1.0, tol=ZONAL_TOL)
    ok &= _zonal_report(
        "v_annual", f_same["v_annual"], rmodel.v_month.mean(axis=0),
        lat, areas, rlat, floor=1.0, tol=ZONAL_TOL, abs_tol=V_ABS_TOL)
    check("(б1) зональные средние vs растровый weather: допуск "
          f"{ZONAL_TOL:.0%} (облачность |Δ|≤{CLOUD_ABS_TOL}, "
          f"v |Δ|≤{V_ABS_TOL} м/с)", bool(ok))

    # (б2) нативный ветер T07 `wind.thermal_wind_mesh`.
    t0 = time.perf_counter()
    t_annual = surf_out["t_month"].mean(axis=0)
    wind_res = wind.thermal_wind_mesh(
        m, t_annual, water, t_month=surf_out["t_month"])
    t_wind = time.perf_counter() - t0
    f_native = weather.weather_fields_mesh(
        m, water, surf_out, moist_out, SEED,
        wind_month=(wind_res["u_month"], wind_res["v_month"]))
    print(f"(б2) нативный wind.thermal_wind_mesh: {t_wind:.2f} с "
          f"(12 месяцев); weather: {f_native['t_month'].shape}")
    ok2 = True
    ok2 &= _zonal_report(
        "t_annual", f_native["t_annual"], rmodel.t_month.mean(axis=0),
        lat, areas, rlat, floor=1.0, tol=ZONAL_TOL)
    ok2 &= _zonal_report(
        "p_annual", f_native["p_annual"], rmodel.p_month.sum(axis=0),
        lat, areas, rlat, floor=50.0, tol=ZONAL_TOL)
    ok2 &= _zonal_report(
        "cloudiness", f_native["cloudiness"], rmodel.cloudiness,
        lat, areas, rlat, floor=0.1, tol=ZONAL_TOL,
        abs_tol=CLOUD_ABS_TOL)
    check("(б2) T/P/облачность с нативным ветром: допуск "
          f"{ZONAL_TOL:.0%}", bool(ok2))
    ok_u = _zonal_report(
        "u_annual (нативный ветер)", f_native["u_annual"],
        rmodel.u_month.mean(axis=0), lat, areas, rlat,
        floor=1.0, tol=ZONAL_U_NATIVE_TOL, abs_tol=ZONAL_U_NATIVE_ABS)
    check("(б2) u_annual с нативным ветром: обоснованное отклонение "
          f"≤ {ZONAL_U_NATIVE_TOL:.0%} или |Δ|≤{ZONAL_U_NATIVE_ABS} м/с",
          bool(ok_u))
    ok_v = _zonal_report(
        "v_annual (нативный ветер)", f_native["v_annual"],
        rmodel.v_month.mean(axis=0), lat, areas, rlat,
        floor=1.0, tol=ZONAL_TOL, abs_tol=V_ABS_TOL)
    check(f"(б2) v_annual с нативным ветром: |Δ|≤{V_ABS_TOL} м/с",
          bool(ok_v))


# ── (в) кэш 1°, round-trip, совместимость с artifacts ──────────────────────

def _out_for_cache(w16: dict, *, precip_month: bool = True) -> dict:
    m = w16["mesh"]
    n = m.n_cells
    fields = w16["fields"]
    idx = np.arange(n, dtype=np.int64)
    classify_out = {
        "koppen": (33 + idx % 7).astype(np.uint8),
        "biome_id": (1 + idx % 11).astype(np.uint8),
        "aridity": ((idx * 13) % 256).astype(np.uint8),
    }
    out = {
        "version": 1,
        "config": {"periodSeconds": 86400.0, "radiusKm": 6371.0,
                   "pressurePa": 101325.0, "gravityMs2": 9.81},
        "is_water": w16["water"],
        "surface": w16["surf"],
        "moisture": w16["moist"],
        "wind_month": w16["wind_month"],
        "classify": classify_out,
    }
    if precip_month:
        out["precip_month"] = fields["p_month"]
    return out


def test_cache_and_projection(w16: dict) -> None:
    m = w16["mesh"]
    n = m.n_cells
    fields = w16["fields"]
    out = _out_for_cache(w16)
    t0 = time.perf_counter()
    cache = weather.cache_climate_fields_mesh(m, out, SEED, "pcg32")
    t_cache = time.perf_counter() - t0

    need_keys = ("version", "grid", "cacheGrid", "lat", "periodSeconds",
                 "radiusM", "pressurePa", "gravityMs2", "seed", "rng",
                 "isWater", "fC", "cloudiness", "wMm", "tMonth", "pMonthMm",
                 "uMonth", "vMonth", "koppen", "biomeId", "aridity")
    check("кэш 1°: ключи совместимы с pipeline.cache_climate_fields",
          all(k in cache for k in need_keys)
          and cache.get("mesh", {}).get("projection") == "nearest-center",
          str(sorted(k for k in need_keys if k not in cache)))
    cny, cnx = 180, 360
    check("кэш 1°: cacheGrid=[360,180], формы (12,180,360)/(180,360)",
          cache["cacheGrid"] == [cnx, cny]
          and cache["tMonth"].shape == (12, cny, cnx)
          and cache["pMonthMm"].shape == (12, cny, cnx)
          and cache["uMonth"].shape == (12, cny, cnx)
          and cache["vMonth"].shape == (12, cny, cnx)
          and cache["fC"].shape == (cny, cnx)
          and cache["cloudiness"].shape == (cny, cnx)
          and cache["wMm"].shape == (cny, cnx)
          and cache["isWater"].shape == (cny, cnx)
          and cache["koppen"].shape == (cny, cnx)
          and cache["biomeId"].shape == (cny, cnx)
          and cache["aridity"].shape == (cny, cnx)
          and cache["lat"].shape == (cny,),
          f"{cache['tMonth'].shape}, {cache['cacheGrid']}")
    check("кэш 1°: dtype float32/u8/bool как в pipeline (tMonth float32, "
          "uMonth float32, pMonthMm float32, koppen uint8, isWater bool)",
          cache["tMonth"].dtype == np.float32
          and cache["pMonthMm"].dtype == np.float32
          and cache["uMonth"].dtype == np.float32
          and cache["vMonth"].dtype == np.float32
          and cache["fC"].dtype == np.float32
          and cache["cloudiness"].dtype == np.float32
          and cache["wMm"].dtype == np.float32
          and cache["lat"].dtype == np.float32
          and cache["koppen"].dtype == np.uint8
          and cache["biomeId"].dtype == np.uint8
          and cache["aridity"].dtype == np.uint8
          and cache["isWater"].dtype == bool)
    check("кэш 1°: seed/rng/метаданные конфига",
          cache["seed"] == SEED and cache["rng"] == "pcg32"
          and cache["periodSeconds"] == 86400.0
          and cache["radiusM"] == 6371000.0
          and cache["pressurePa"] == 101325.0
          and cache["gravityMs2"] == 9.81
          and cache["lat"][0] > cache["lat"][-1])
    cache_num = ("tMonth", "pMonthMm", "uMonth", "vMonth", "fC",
                 "cloudiness", "wMm", "lat")
    check("кэш 1°: значения конечны",
          all(bool(np.all(np.isfinite(cache[k]))) for k in cache_num))

    # Семантика nearest-center = Mesh.nearest_center_index на узлах сетки.
    lats, lons = weather.mesh_cache_grid()
    ids = weather.project_mesh_field_to_grid(
        m, np.arange(n, dtype=np.int64), lats, lons)
    pts = ((0, 0), (17, 95), (90, 180), (179, 359), (45, 271), (120, 44))
    for j, i in pts:
        cell = m.nearest_center_index(float(lats[j]), float(lons[i]))
        if int(ids[j, i]) != cell:  # pragma: no cover
            check("проекция: nearest-center = nearest_center_index", False,
                  f"({j},{i}) ids={ids[j, i]} ref={cell}")
            break
        if any(cache["tMonth"][k, j, i] != np.float32(fields["t_month"][k, cell])
               for k in range(MONTHS)):
            check("проекция: tMonth[j,i] = t_month[k, nearest_cell]", False,
                  f"({j},{i}) cell={cell}")
            break
    else:
        check("проекция: nearest-center = nearest_center_index, "
              "tMonth = значения ячейки", True)
    for key, src_key, dtype in (("fC", "f_c", np.float32),
                                ("cloudiness", "cloudiness", np.float32),
                                ("koppen", None, np.uint8)):
        j, i = 90, 180
        cell = int(ids[j, i])
        exp = (out["classify"]["koppen"][cell] if key == "koppen"
               else fields[src_key][cell])
        ok = cache[key][j, i] == dtype(exp)
        check(f"кэш: {key}[j,i] = значение ячейки {cell}", bool(ok),
              f"cache={cache[key][j, i]} exp={dtype(exp)}")

    # Проекция: константа, dtype, форма, ошибки.
    const = weather.project_mesh_field_to_grid(
        m, np.full(n, 7.25), lats, lons)
    check("project_mesh_field_to_grid: константа → константа, форма (180,360)",
          const.shape == (180, 360)
          and bool(np.all(const == 7.25)))
    arr32 = fields["t_annual"].astype(np.float32)
    proj_m0 = weather.project_mesh_field_to_grid(m, arr32, lats, lons)
    proj_m12 = weather.project_mesh_field_to_grid(m, arr32, lats, lons)
    check("project_mesh_field_to_grid: сохраняет dtype, детерминизм",
          proj_m0.dtype == np.float32
          and np.array_equal(proj_m0, proj_m12)
          and np.array_equal(proj_m0, arr32[ids]))
    check("кэш tMonth = проекция t_month (float32, месяцы 0 и 6)",
          np.array_equal(
              cache["tMonth"][0],
              weather.project_mesh_field_to_grid(
                  m, fields["t_month"][0], lats, lons).astype(np.float32))
          and np.array_equal(
              cache["tMonth"][6],
              weather.project_mesh_field_to_grid(
                  m, fields["t_month"][6], lats, lons).astype(np.float32)))
    p_proj = weather.project_mesh_field_to_grid(
        m, fields["p_annual"], lats, lons)
    p_sum = np.sum(cache["pMonthMm"].astype(np.float64), axis=0)
    check("кэш: Σ pMonthMm = проекция p_annual (float32)",
          np.allclose(p_sum, p_proj, rtol=1e-5, atol=1e-3),
          f"max |Δ|={np.max(np.abs(p_sum - p_proj)):.4g}")

    # Детерминизм и альтернативный источник precip_month.
    cache_again = weather.cache_climate_fields_mesh(m, out, SEED, "pcg32")
    check("кэш 1°: два вызова побитово равны",
          all(np.array_equal(cache[k], cache_again[k])
              for k in cache if hasattr(cache[k], "shape")))
    out_no_p = _out_for_cache(w16, precip_month=False)
    c_small_a = weather.cache_climate_fields_mesh(
        m, out, SEED, "pcg32", cache_grid=(72, 36))
    c_small_b = weather.cache_climate_fields_mesh(
        m, out_no_p, SEED, "pcg32", cache_grid=(72, 36))
    check("кэш (72,36): precip_month или moisture.precip_mm_year → "
          "одинаковый pMonthMm",
          c_small_a["tMonth"].shape == (12, 36, 72)
          and np.array_equal(c_small_a["pMonthMm"], c_small_b["pMonthMm"]))
    print(f"  (в) кэш 360×180: {t_cache:.3f} с (mesh freq=16, N={n})")

    # Round-trip: кэш → растровый WeatherModel (архивное превью).
    cm = weather.weather_model_from_cache(cache)
    check("round-trip: weather_model_from_cache → растровый WeatherModel "
          "(ny=180, nx=360, is_mesh=False)",
          cm.is_mesh is False and cm.ny == 180 and cm.nx == 360)
    check("round-trip: поля модели = кэш (tMonth, lat)",
          np.array_equal(cm.t_month, cache["tMonth"].astype(float))
          and np.array_equal(cm.lat_deg, cache["lat"].astype(float)))
    r1 = cm.sample(12.5, 30.0, 5.0e6)
    r2 = cm.sample(12.5, 30.0, 5.0e6)
    finite_cm = all(math.isfinite(float(x)) for x in r1.values())
    check("round-trip: sample() из кэша конечен, детерминирован, в диапазонах",
          finite_cm and all(r1[k] == r2[k] for k in r1)
          and -120.0 <= r1["temperatureC"] <= 120.0
          and 0.0 <= r1["precipitationMmPerHour"] <= 200.0
          and 0.0 <= r1["cloudPercent"] <= 100.0
          and 300.0 < r1["pressureHpa"] < 1500.0
          and math.hypot(r1["windU"], r1["windV"]) <= 100.0 + 1e-9)

    # Совместимость с artifacts: канон 72×37 (5°), nearest-center.
    lat_a, lon_a = weather.mesh_artifacts_grid()
    proj_t = weather.project_mesh_field_to_grid(
        m, fields["t_annual"], lat_a, lon_a)
    check("artifacts 72×37: проекция t_annual → (37,72), конечна, в "
          "диапазоне поля",
          proj_t.shape == (37, 72)
          and bool(np.all(np.isfinite(proj_t)))
          and float(proj_t.min()) >= float(fields["t_annual"].min())
          and float(proj_t.max()) <= float(fields["t_annual"].max()))
    const_a = weather.project_mesh_field_to_grid(
        m, np.full(n, -3.5), lat_a, lon_a)
    check("artifacts 72×37: константное поле → константа",
          bool(np.all(const_a == -3.5)))
    art_ok = True
    for iy, ix in ((0, 0), (18, 20), (36, 71), (25, 40)):
        cell = m.nearest_center_index(float(lat_a[iy]), float(lon_a[ix]))
        if proj_t[iy, ix] != fields["t_annual"][cell]:
            art_ok = False
            break
    check("artifacts 72×37: значение узла = ближайшая ячейка Mesh", art_ok)
    # Зональное сравнение с растровым каноном artifacts._sample_points.
    rw = raster_world()
    raster_t = rw["model"].t_month.mean(axis=0)
    art_raster = _polygon_sample_points(raster_t, lat_a, lon_a)
    diff = float(np.max(np.abs(proj_t - art_raster)))
    mean_diff = abs(float(proj_t.mean()) - float(art_raster.mean()))
    print(f"  (в) artifacts 72×37: max |Δ| mesh−raster = {diff:.2f} K, "
          f"|Δ mean| = {mean_diff:.3f} K")
    check("artifacts 72×37: глобальное среднее T mesh vs raster ≤ 10 %",
          mean_diff <= 0.10 * max(abs(float(art_raster.mean())), 1.0),
          f"mesh={proj_t.mean():.2f}, raster={art_raster.mean():.2f}")


# ── (д) валидация входов ───────────────────────────────────────────────────

def test_validation() -> None:
    w8 = mesh_world(8)
    m8 = w8["mesh"]
    n8 = m8.n_cells
    water = w8["water"]
    surf = w8["surf"]
    moist = w8["moist"]
    wm = w8["wind_month"]

    bad_t = {k: v.copy() for k, v in surf.items()}
    bad_t["t_month"] = surf["t_month"][:-1]
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, bad_t, moist, SEED, wind_month=wm),
        "валидация: t_month неверной формы → ValueError")
    bad_fc = {"t_month": surf["t_month"], "f_c": surf["f_c"][:-1]}
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, bad_fc, moist, SEED, wind_month=wm),
        "валидация: f_c неверной формы → ValueError")
    nan_t = {"t_month": surf["t_month"].copy(), "f_c": surf["f_c"]}
    nan_t["t_month"][0, 0] = float("nan")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, nan_t, moist, SEED, wind_month=wm),
        "валидация: NaN в t_month → ValueError")
    bad_moist = {k: v for k, v in moist.items() if k != "w"}
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, bad_moist, SEED, wind_month=wm),
        "валидация: нет moisture.w → ValueError")
    nan_cloud = dict(moist)
    nan_cloud["cloudiness"] = moist["cloudiness"].copy()
    nan_cloud["cloudiness"][0] = float("inf")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, nan_cloud, SEED, wind_month=wm),
        "валидация: inf в cloudiness → ValueError")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, moist, SEED,
            wind_month=(wm[0], wm[1][:-1])),
        "валидация: wind_month неверной формы → ValueError")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, moist, SEED, wind_month=(wm[0],)),
        "валидация: wind_month не пара → ValueError")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water[: n8 - 1], surf, moist, SEED, wind_month=wm),
        "валидация: is_water неверной формы → ValueError")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, moist, SEED, wind_month=wm,
            period_seconds=0.0),
        "валидация: period_seconds=0 → ValueError")
    assert_value_error(
        lambda: weather.weather_fields_mesh(
            m8, water, surf, moist, SEED, wind_month=wm, radius=-1.0),
        "валидация: radius<0 → ValueError")

    class _EmptyMesh:
        cells: list = []

    assert_value_error(
        lambda: weather.weather_fields_mesh(
            _EmptyMesh(), water, surf, moist, SEED, wind_month=wm),
        "валидация: пустой меш → ValueError")

    assert_value_error(
        lambda: weather.classify_monsoon_cells(wm[0][:-1], w8["lat"]),
        "валидация: classify_monsoon_cells форма → ValueError")
    assert_value_error(
        lambda: weather.classify_monsoon_cells(wm[0], w8["lat"][:-1]),
        "валидация: classify_monsoon_cells lat → ValueError")

    out = _out_for_cache(w8)
    assert_value_error(
        lambda: weather.cache_climate_fields_mesh(
            m8, out, SEED, "pcg32", cache_grid=(0, 180)),
        "валидация кэша: cache_grid (0,180) → ValueError")
    assert_value_error(
        lambda: weather.cache_climate_fields_mesh(
            m8, out, SEED, "pcg32", cache_grid=(360,)),
        "валидация кэша: cache_grid не пара → ValueError")
    out_no_wind = {k: v for k, v in out.items() if k != "wind_month"}
    assert_value_error(
        lambda: weather.cache_climate_fields_mesh(m8, out_no_wind, SEED,
                                                  "pcg32"),
        "валидация кэша: нет wind_month → ValueError")
    out_bad_k = _out_for_cache(w8)
    out_bad_k["classify"] = dict(out["classify"])
    out_bad_k["classify"]["koppen"] = np.full(n8, 300, dtype=np.uint16)
    assert_value_error(
        lambda: weather.cache_climate_fields_mesh(m8, out_bad_k, SEED,
                                                  "pcg32"),
        "валидация кэша: koppen > 255 → ValueError")
    out_float_k = _out_for_cache(w8)
    out_float_k["classify"] = dict(out["classify"])
    out_float_k["classify"]["koppen"] = np.full(n8, 1.5)
    assert_value_error(
        lambda: weather.cache_climate_fields_mesh(m8, out_float_k, SEED,
                                                  "pcg32"),
        "валидация кэша: дробные коды → ValueError")
    assert_value_error(
        lambda: weather.project_mesh_field_to_grid(
            m8, w8["fields"]["t_annual"][:-1],
            np.array([0.0]), np.array([0.0])),
        "валидация проекции: values не (N,) → ValueError")
    assert_value_error(
        lambda: weather.project_mesh_field_to_grid(
            m8, w8["fields"]["t_annual"], np.array([91.0]), np.array([0.0])),
        "валидация проекции: lat вне [-90,90] → ValueError")
    assert_value_error(
        lambda: weather.weather_model_from_cache({"lat": np.zeros(2)}),
        "валидация round-trip: неполный кэш → ValueError")


def main() -> int:
    t_start = time.perf_counter()
    print("== (0) API и вспомогательные функции ==")
    test_api_and_helpers()
    print("== (а) поля и sample на Mesh ==")
    test_fields_mesh(mesh_world(16))
    test_model_mesh_sample(mesh_world(16))
    print("== (б) зональное сравнение с растровым weather ==")
    test_zonal_parity()
    print("== (в) кэш 1°, round-trip, artifacts ==")
    test_cache_and_projection(mesh_world(16))
    print("== (д) валидация ==")
    test_validation()
    elapsed = time.perf_counter() - t_start
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
