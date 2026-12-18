#!/usr/bin/env python3
"""T-LF-05/T-LF-06 (Mesh): landform class/mask transfer + mesh terrain influence.

Приёмка W-LF4 (LF-0 design §4.1, §6 п.3; контракт `planet.climate-mesh/1`):

(а) перенос landform-полей на ячейки Mesh `(N,)`: `height_m` — bilinear,
    `landform_class`/`landform_id` — nearest (категориальные коды точные),
    маски `is_<class>` — bool `(N,)` и разбиение ячеек (ровно одна маска на
    ячейку), детерминизм, валидация кодов;
(б) class/mask на Mesh из штатного классификатора W-LF2 (cell `[ny][nx]`)
    через `mesh_pipeline._landform_fields_for_mesh` — форма/длина совпадают
    с grid-слоем, каждая mesh-ячейка равна nearest-значению grid-класса;
(в) terrain influence для mesh wind: те же drag/blocking/GWD коэффициенты,
    что на растре, по cell height/slope/class; ограничение |V|; диагностика
    `dragMean`/`blockedFraction`/`maxDragFraction`/дивергенция до/после;
    без `height_m` mesh wind побитово прежний (нет регрессии);
(г) паритет растрового и клеточного циклов плагинов (общий `_apply_plugin_loop`):
    плоское представление 2D-поля даёт тот же результат поэлементно;
(д) валидация входов и детерминизм месячного режима.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_mesh_landforms.py
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import (  # noqa: E402
    mesh as mesh_mod,
    mesh_pipeline,
    sampling,
    terrain_flow,
    wind,
)
from planetgen.landforms.schema import (  # noqa: E402
    IS_MASKS,
    LANDFORM_CLASS_BY_NAME,
    LandformClass,
)

FAILURES = 0
MESH_FREQ = 8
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


# ── фикстуры ──────────────────────────────────────────────────────────────
def build_mesh():
    return mesh_mod.build_mesh(freq=MESH_FREQ, refine_levels=0)


def temperature(lat: np.ndarray, lon: np.ndarray) -> np.ndarray:
    return (15.0 - 30.0 * np.sin(np.radians(lat)) ** 2
            + 3.0 * np.cos(np.radians(lon)))


def water_mask(lon: np.ndarray) -> np.ndarray:
    return np.cos(np.radians(lon)) > 0.0


def mountain_ridge(lat: np.ndarray, lon: np.ndarray) -> np.ndarray:
    return 3500.0 * np.exp(-((lon - 20.0) ** 2) / 300.0) * (np.abs(lat) < 60.0)


def small_rasters(ny: int = 18, nx: int = 36):
    """Детерминированные растры: height (гладкий), slope, class, id, water."""
    lat = np.linspace(85.0, -85.0, ny)
    lon = np.linspace(-175.0, 175.0, nx)
    lat2, lon2 = np.meshgrid(lat, lon, indexing="ij")
    height = (1000.0 * np.cos(np.radians(lat2)) ** 2
              + 500.0 * np.sin(np.radians(2.0 * lon2)))
    slope = np.abs(np.cos(np.radians(lat2))) * 0.01
    class_grid = np.zeros((ny, nx), dtype=np.int64)
    class_grid[:, : nx // 3] = LandformClass.SHELF
    class_grid[:, nx // 3: 2 * nx // 3] = LandformClass.HILL
    class_grid[:, 2 * nx // 3:] = LandformClass.MOUNTAIN
    class_grid[0, 0] = LandformClass.NONE
    id_grid = np.arange(ny * nx, dtype=np.int64).reshape(ny, nx)
    water = (lon2 > 0.0).astype(np.uint8)
    return height, slope, class_grid, id_grid, water


# ── (а) перенос class/mask/height/slope на Mesh ───────────────────────────
def test_sampling(m) -> None:
    lat, lon = sampling.mesh_center_latlon(m)
    n = m.n_cells
    height, slope, class_grid, id_grid, water = small_rasters()
    lat_c = sampling.default_lat_centers(height.shape[0])
    lon_c = sampling.default_lon_centers(height.shape[1])

    fields = mesh_pipeline.sample_landform_fields_mesh(
        m, height, water=water, slope=slope, landform_class=class_grid,
        landform_id=id_grid, lat_centers=lat_c, lon_centers=lon_c)

    check("(а) n_cells совпадает с Mesh", fields["n_cells"] == n,
          f"{fields['n_cells']} vs {n}")
    for key, expected in (
            ("height_m", (n,)), ("slope", (n,)), ("is_water", (n,)),
            ("landform_class", (n,)), ("landform_id", (n,))):
        arr = np.asarray(fields[key])
        check(f"(а) {key}: форма ({n},)", arr.shape == expected,
              str(arr.shape))
    check("(а) height_m конечен и float",
          fields["height_m"].dtype == np.float64
          and bool(np.all(np.isfinite(fields["height_m"]))))
    check("(а) is_water {0,1} uint8",
          fields["is_water"].dtype == np.uint8
          and set(np.unique(fields["is_water"]).tolist()) <= {0, 1})

    height_ref = sampling.raster_values_at(
        height, lat, lon, method="bilinear",
        lat_centers=lat_c, lon_centers=lon_c)
    check("(а) height_m = bilinear на центрах ячеек",
          np.array_equal(fields["height_m"], height_ref))
    slope_ref = sampling.raster_values_at(
        slope, lat, lon, method="bilinear",
        lat_centers=lat_c, lon_centers=lon_c)
    check("(а) slope = bilinear на центрах ячеек",
          np.array_equal(fields["slope"], slope_ref))

    class_ref = sampling.raster_values_at(
        class_grid, lat, lon, method="nearest",
        lat_centers=lat_c, lon_centers=lon_c)
    id_ref = sampling.raster_values_at(
        id_grid, lat, lon, method="nearest",
        lat_centers=lat_c, lon_centers=lon_c)
    check("(а) landform_class: nearest, коды точные, int64",
          fields["landform_class"].dtype == np.int64
          and np.array_equal(fields["landform_class"],
                             class_ref.astype(np.int64)))
    check("(а) landform_id: nearest, коды точные",
          np.array_equal(fields["landform_id"], id_ref.astype(np.int64)))
    check("(а) классы только из растра",
          set(np.unique(fields["landform_class"]).tolist())
          <= set(np.unique(class_grid).tolist()),
          str(np.unique(fields["landform_class"])))

    masks = fields["masks"]
    check("(а) маски покрывают все IS_MASKS",
          set(masks) == set(IS_MASKS), str(sorted(masks)))
    partition_ok = True
    for name, mask in masks.items():
        code = LANDFORM_CLASS_BY_NAME[name]
        if mask.shape != (n,) or mask.dtype != np.bool_:
            partition_ok = False
        if not np.array_equal(mask, fields["landform_class"] == code):
            partition_ok = False
    check("(а) is_<class>: bool (N,), каждая = (class == код)",
          partition_ok)
    mask_sum = np.sum([np.asarray(mask, dtype=int) for mask in masks.values()],
                      axis=0)
    check("(а) маски разбивают ячейки: ровно одна на ячейку",
          bool(np.all(mask_sum == 1)), str(np.unique(mask_sum)))

    again = mesh_pipeline.sample_landform_fields_mesh(
        m, height, water=water, slope=slope, landform_class=class_grid,
        landform_id=id_grid, lat_centers=lat_c, lon_centers=lon_c)
    check("(а) детерминизм: повторный перенос побитово равен",
          all(np.array_equal(np.asarray(fields[k]), np.asarray(again[k]))
              for k in ("height_m", "slope", "is_water", "landform_class",
                        "landform_id"))
          and all(np.array_equal(masks[name], again["masks"][name])
                  for name in masks))

    for name, bad in (
            ("нецелые коды", class_grid.astype(float) + 0.5),
            ("отрицательные коды", -class_grid - 1),
            ("bool", class_grid.astype(bool))):
        assert_value_error(
            lambda bad=bad: mesh_pipeline.sample_landform_fields_mesh(
                m, height, landform_class=bad, lat_centers=lat_c,
                lon_centers=lon_c),
            f"(а) landform_class: {name} → ValueError")


# ── (б) class/mask из классификатора W-LF2 на Mesh ───────────────────────
def test_classifier_to_mesh(m) -> None:
    ny, nx = 18, 36
    lat = np.linspace(85.0, -85.0, ny)
    lon = np.linspace(-175.0, 175.0, nx)
    lat2, lon2 = np.meshgrid(lat, lon, indexing="ij")
    height = np.where(
        np.abs(lat2) < 45.0, -3500.0,
        1200.0 + 2500.0 * np.exp(-((lon2 - 20.0) ** 2) / 300.0))
    water = (height < 0.0).astype(np.uint8)
    radius_m = 6_371_000.0
    lat_c = sampling.default_lat_centers(ny)
    lon_c = sampling.default_lon_centers(nx)

    fields = mesh_pipeline._landform_fields_for_mesh(
        m, height, water, lat_centers=lat_c, lon_centers=lon_c,
        radius_m=radius_m)
    n = m.n_cells
    check("(б) class из классификатора: (N,) int64",
          fields["landform_class"].shape == (n,)
          and fields["landform_class"].dtype == np.int64)
    check("(б) masks: (N,) bool на каждую ячейку",
          all(mask.shape == (n,) and mask.dtype == np.bool_
              for mask in fields["masks"].values()))
    check("(б) классификатор дал не только NONE",
          bool(np.any(fields["landform_class"] != LandformClass.NONE)),
          str(np.unique(fields["landform_class"])))

    # Grid-слой (W-LF2) и Mesh-слой согласованы nearest-переносом.
    from planetgen.landforms.classifier import classify_landforms

    grid_out = classify_landforms(height.tolist(), width=360.0, height=180.0,
                                  radius_m=radius_m)
    class_ref = sampling.raster_values_at(
        np.asarray(grid_out["landform_class"], dtype=np.int64),
        *sampling.mesh_center_latlon(m), method="nearest",
        lat_centers=lat_c, lon_centers=lon_c)
    check("(б) Mesh-класс = nearest(grid-класс) (T-LF-05 grid+Mesh)",
          np.array_equal(fields["landform_class"], class_ref.astype(np.int64)))

    # Готовая сетка класса передаётся без повторного классификатора.
    given = mesh_pipeline._landform_fields_for_mesh(
        m, height, water, landform_class_grid=grid_out["landform_class"],
        lat_centers=lat_c, lon_centers=lon_c, radius_m=radius_m)
    check("(б) готовая class-сетка: результат тот же",
          np.array_equal(fields["landform_class"],
                         given["landform_class"]))


# ── (в) terrain influence для mesh wind ───────────────────────────────────
def test_mesh_terrain_influence(m) -> None:
    lat, lon = sampling.mesh_center_latlon(m)
    n = m.n_cells
    t = temperature(lat, lon)
    water = water_mask(lon)
    height = mountain_ridge(lat, lon)
    ridge = height > 1000.0
    cls = np.where(ridge, LandformClass.MOUNTAIN, LandformClass.NONE)

    base = wind.thermal_wind_mesh(m, t, water)
    no_height = wind.thermal_wind_mesh(m, t, water, height_m=None)
    check("(в) нет регрессии: height_m=None = прежний mesh wind",
          all(np.array_equal(base[k], no_height[k])
              for k in ("u", "v", "flux", "phi", "velocity", "wind_kind",
                        "clipped_cells")))

    res = wind.thermal_wind_mesh(m, t, water, height_m=height,
                                landform_class=cls)
    speed_base = np.hypot(base["u"], base["v"])
    speed = np.hypot(res["u"], res["v"])
    check("(в) |V| ≤ 25 м/с после terrain influence и клипа",
          float(speed.max()) <= wind.SPEED_LIMIT_MS + 1e-9,
          f"max={speed.max():.3f}")
    check("(в) формы: u/v (N,), velocity (N,3), flux (E,)",
          res["u"].shape == (n,) and res["v"].shape == (n,)
          and res["velocity"].shape == (n, 3)
          and res["flux"].shape == (m.n_edges,))
    check("(в) поля конечны",
          all(bool(np.all(np.isfinite(res[k])))
              for k in ("u", "v", "velocity", "flux")))
    check("(в) горный хребет тормозит ветер",
          speed[ridge].mean() < speed_base[ridge].mean(),
          f"base={speed_base[ridge].mean():.3f} "
          f"terrain={speed[ridge].mean():.3f}")
    check("(в) вне класса u/v не меняются (gate)",
          np.array_equal(res["u"][~ridge], base["u"][~ridge])
          and np.array_equal(res["v"][~ridge], base["v"][~ridge]))

    diag = res["terrainInfluence"]
    check("(в) диагностика: applied/pluginCount/landformClassApplied",
          diag.get("applied") is True and diag.get("pluginCount") == 5
          and diag.get("landformClassApplied") is True, str(diag))
    check("(в) диагностика: dragMean в (0, 1]",
          0.0 < float(diag["dragMean"]) <= 1.0, repr(diag.get("dragMean")))
    check("(в) диагностика: blockedFraction/maxDragFraction >= 0",
          float(diag["blockedFraction"]) >= 0.0
          and float(diag["maxDragFraction"]) >= 0.0,
          f"{diag.get('blockedFraction')}, {diag.get('maxDragFraction')}")
    check("(в) диагностика: дивергенция зафиксирована до/после",
          np.isfinite(diag["divergenceProjectedMax"])
          and np.isfinite(diag["divergenceAfterTerrainMax"])
          and np.isfinite(diag["divergenceRatio"])
          and diag["divergenceAfterTerrainMax"]
          >= diag["divergenceProjectedMax"],
          f"proj={diag['divergenceProjectedMax']:.3e} "
          f"after={diag['divergenceAfterTerrainMax']:.3e}")
    by_id = {d["id"]: d for d in diag["plugins"]}
    check("(в) per-plugin диагностика drag/block/GWD",
          "dragMean" in by_id["terrain.mountain_barrier"]
          and "blockedFraction" in by_id["terrain.low_level_blocking"]
          and "maxDragFraction" in by_id["terrain.orographic_gwd"],
          str({k: sorted(v) for k, v in by_id.items()}))

    vel = wind.cells_velocity(lon, lat, res["u"], res["v"])
    check("(в) velocity согласована с u/v",
          np.allclose(vel, res["velocity"], atol=1e-12),
          f"max|Δ|={np.max(np.abs(vel - res['velocity'])):.3e}")

    res2 = wind.thermal_wind_mesh(m, t, water, height_m=height,
                                 landform_class=cls)
    check("(в) детерминизм: два прогона побитово равны",
          all(np.array_equal(res[k], res2[k])
              for k in ("u", "v", "flux", "velocity"))
          and res["terrainInfluence"] == res2["terrainInfluence"])

    scalar = wind.thermal_wind_mesh(
        m, t, water, height_m=height,
        landform_class=int(LandformClass.MOUNTAIN))
    full = wind.thermal_wind_mesh(
        m, t, water, height_m=height,
        landform_class=np.full(n, int(LandformClass.MOUNTAIN)))
    check("(в) скалярный класс транслируется на (N,)",
          np.array_equal(scalar["u"], full["u"])
          and np.array_equal(scalar["v"], full["v"]))

    none_cls = wind.thermal_wind_mesh(
        m, t, water, height_m=height,
        landform_class=np.zeros(n, dtype=np.int64))
    check("(в) класс NONE = без terrain-эффектов (u/v побитово base)",
          np.array_equal(none_cls["u"], base["u"])
          and np.array_equal(none_cls["v"], base["v"]))

    disabled = wind.thermal_wind_mesh(
        m, t, water, height_m=height, landform_class=cls,
        terrain_params={"terrain_flow_enabled": False})
    check("(в) terrain_flow_enabled=False = без влияния",
          np.array_equal(disabled["u"], base["u"])
          and np.array_equal(disabled["v"], base["v"]))
    height_only = wind.thermal_wind_mesh(m, t, water, height_m=height)
    binding_off = wind.thermal_wind_mesh(
        m, t, water, height_m=height, landform_class=cls,
        terrain_params={"terrain_flow_class_binding": False})
    check("(в) class_binding=False игнорирует класс",
          np.array_equal(binding_off["u"], height_only["u"])
          and np.array_equal(binding_off["v"], height_only["v"]))

    # Прямой вызов apply_terrain_flow_mesh: |V|-предел срабатывает.
    u_strong = np.full(n, 100.0)
    v_zero = np.zeros(n)
    u_lim, v_lim, lim_diag = wind.apply_terrain_flow_mesh(
        m, u_strong, v_zero, np.zeros(n), speed_limit=25.0)
    sp_lim = np.hypot(u_lim, v_lim)
    check("(в) apply_terrain_flow_mesh: |V| ≤ speed_limit, клип учтён",
          float(sp_lim.max()) <= 25.0 + 1e-9
          and int(lim_diag["clippedCells"]) > 0,
          f"max={sp_lim.max():.3f}, clipped={lim_diag['clippedCells']}")

    # Месячный режим: агрегаты (12,) только при включённом terrain.
    t_month = np.stack([
        t + 2.0 * np.cos(2.0 * np.pi * (k - 4) / MONTHS)
        for k in range(MONTHS)])
    res_m = wind.thermal_wind_mesh(m, t, water, t_month=t_month,
                                  height_m=height, landform_class=cls)
    for key in ("terrainDragMean_month", "terrainBlockedFraction_month",
                "terrainMaxDragFraction_month"):
        arr = np.asarray(res_m.get(key))
        check(f"(в) месяц: {key} (12,) конечен",
              arr.shape == (MONTHS,) and bool(np.all(np.isfinite(arr))),
              str(arr.shape))
    check("(в) месяц: dragMean в (0,1]",
          bool(np.all(res_m["terrainDragMean_month"] > 0.0))
          and bool(np.all(res_m["terrainDragMean_month"] <= 1.0)))
    res_m0 = wind.thermal_wind_mesh(m, t, water, t_month=t_month)
    check("(в) месяц без height: нет terrain-ключей",
          not any(k in res_m0 for k in (
              "terrainDragMean_month", "terrainBlockedFraction_month",
              "terrainMaxDragFraction_month")))

    # Валидация прямого вызова.
    assert_value_error(
        lambda: wind.apply_terrain_flow_mesh(
            m, np.zeros(n - 1), np.zeros(n - 1), np.zeros(n)),
        "(в) apply_terrain_flow_mesh: форма u/v → ValueError")
    assert_value_error(
        lambda: wind.apply_terrain_flow_mesh(
            m, np.zeros(n), np.zeros(n), np.zeros(n - 1)),
        "(в) apply_terrain_flow_mesh: форма height → ValueError")
    bad = np.zeros(n)
    bad[0] = np.nan
    assert_value_error(
        lambda: wind.apply_terrain_flow_mesh(m, np.zeros(n), np.zeros(n), bad),
        "(в) apply_terrain_flow_mesh: NaN height → ValueError")


# ── (г) паритет растрового и клеточного циклов плагинов ───────────────────
def test_grid_cells_parity() -> None:
    ny, nx = 18, 36
    lat = np.linspace(85.0, -85.0, ny)
    h = np.zeros((ny, nx))
    h[:, 10:14] = 4000.0
    u = np.full((ny, nx), 5.0)
    v = np.zeros((ny, nx))
    radius = wind.EARTH_RADIUS_M
    dx_m = 2.0 * np.pi * radius / nx
    dy_m = np.pi * radius / ny
    dh_dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) / (2.0 * dx_m)
    dh_dy = -((np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) / (2.0 * dy_m))
    slope = np.hypot(dh_dx, dh_dy)
    cls2d = np.where(h > 1000.0, LandformClass.MOUNTAIN, LandformClass.NONE)
    lat2d = np.repeat(lat[:, None], nx, axis=1)

    u2, v2, info2 = terrain_flow.apply_terrain_flow_plugins(
        u, v, height_m=h, lat_deg=lat, radius=radius, landform_class=cls2d)
    u1, v1, info1 = terrain_flow.apply_terrain_flow_cells(
        u.ravel(), v.ravel(), height_m=h.ravel(), slope=slope.ravel(),
        dh_dx=dh_dx.ravel(), dh_dy=dh_dy.ravel(), lat_deg=lat2d.ravel(),
        landform_class=cls2d.ravel())
    check("(г) cells-цикл = raster-цикл поэлементно (u/v)",
          np.array_equal(u1, u2.ravel()) and np.array_equal(v1, v2.ravel()),
          f"max|Δu|={np.max(np.abs(u1 - u2.ravel())):.3e}")
    check("(г) сводная диагностика совпадает",
          info1["pluginCount"] == info2["pluginCount"] == 5
          and info1["landformClassHistogram"]
          == info2["landformClassHistogram"]
          and [d["id"] for d in info1["plugins"]]
          == [d["id"] for d in info2["plugins"]])

    # Сетка без terrain-класса: cells-цикл воспроизводит прежний реестр.
    legacy = [
        terrain_flow.MountainBarrierPlugin(),
        terrain_flow.HillSlopeDragPlugin(),
        terrain_flow.DepressionBasinChannelPlugin(),
        terrain_flow.LowLevelBlockingPlugin(),
        terrain_flow.OrographicGravityWaveDragPlugin(),
    ]
    u_leg = u.copy()
    v_leg = v.copy()
    for plugin in legacy:
        plugin.apply(u_leg, v_leg, height_m=h, slope=slope, dh_dx=dh_dx,
                     dh_dy=dh_dy, lat_deg=lat)
    u_agn, v_agn, _ = terrain_flow.apply_terrain_flow_plugins(
        u, v, height_m=h, lat_deg=lat, radius=radius)
    check("(г) растровый путь без класса = прежние плагины",
          np.array_equal(u_agn, u_leg) and np.array_equal(v_agn, v_leg))


# ── (д) уклон mesh из градиента ───────────────────────────────────────────
def test_mesh_slope(m) -> None:
    lat, lon = sampling.mesh_center_latlon(m)
    dh_dx0, dh_dy0, slope0 = wind._mesh_surface_gradient(
        m, np.full(m.n_cells, 1234.0), lat, lon)
    check("(д) постоянная высота: slope ≈ 0",
          float(np.max(np.abs(slope0))) < 1e-9,
          f"max={np.max(np.abs(slope0)):.3e}")

    amplitude = 1000.0
    height = amplitude * np.sin(np.radians(lat))
    dh_dx, dh_dy, slope = wind._mesh_surface_gradient(m, height, lat, lon)
    # h = a·sinφ: |∇_S h| = a·cosφ / R (безразмерный уклон м/м).
    analytic = np.abs(amplitude * np.cos(np.radians(lat))) / m.radius_m
    rel = np.abs(slope - analytic) / np.maximum(analytic, 1.0e-12)
    check("(д) h=a·sin φ: |∇h| ≈ a·cos φ / R (≤ 10 %)",
          float(np.max(rel)) <= 0.10,
          f"max rel={np.max(rel):.3f}")
    check("(д) slope (N,), dh_dx/dh_dy (N,)",
          slope.shape == (m.n_cells,) and dh_dx.shape == (m.n_cells,)
          and dh_dy.shape == (m.n_cells,))


# ── (е) e2e-обвязка mesh_pipeline: class/mask в выходе и диагностике ──────
def test_pipeline_wiring() -> None:
    from planetgen.params import PlanetParams

    params = PlanetParams(grid=(24, 12))
    nx, ny = params.grid
    lats = np.linspace(90.0, -90.0, ny + 1)
    lons = np.linspace(-180.0, 180.0, nx + 1)
    nodes = np.where(np.abs(lats)[:, None] < 50.0, -4000.0, 800.0)
    nodes = nodes + 2500.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    field = np.asarray(nodes, dtype=float).tolist()
    m = mesh_mod.build_mesh(radius_km=params.planet_radius_km,
                            freq=8, refine_levels=0)
    steps = {"moisture": 1, "energy_balance": 1, "ocean": 1}

    out = mesh_pipeline.run_pipeline_mesh(
        params, field, 1234, mesh=m, steps=steps)
    n = int(out["n_cells"])
    cls = np.asarray(out.get("landform_class"))
    check("(е) выход: landform_class (N,) int64",
          cls.shape == (n,) and cls.dtype == np.int64, str(cls.shape))
    masks = out.get("landform_masks") or {}
    check("(е) выход: landform_masks на все классы",
          set(masks) == set(IS_MASKS)
          and all(np.asarray(mask).shape == (n,) for mask in masks.values()),
          str(sorted(masks)))
    counts = out["diagnostics"]["landforms"]["meshClassCounts"]
    check("(е) диагностика: счётчики классов покрывают все ячейки",
          sum(counts.values()) == n, f"{sum(counts.values())} vs {n}")
    terrain_diag = out["diagnostics"]["wind"]["terrain"]
    check("(е) диагностика: terrain influence применён",
          terrain_diag["applied"] is True
          and terrain_diag["landformClassApplied"] is True
          and np.isfinite(terrain_diag["dragMean"]),
          str(terrain_diag))
    check("(е) wind.terrainInfluence в выходе",
          bool((out["wind"].get("terrainInfluence") or {}).get("applied")))

    off = mesh_pipeline.run_pipeline_mesh(
        params, field, 1234, mesh=m, steps=steps, terrain_influence=False)
    check("(е) terrain_influence=False: ветер без рельефного прохода",
          off["diagnostics"]["wind"]["terrain"]["applied"] is False
          and not bool((off["wind"].get("terrainInfluence") or {}).get(
              "applied")))
    check("(е) terrain_influence=False: class/mask всё равно перенесены",
          np.asarray(off.get("landform_class")).shape == (n,))


def main() -> int:
    m = build_mesh()
    test_sampling(m)
    test_classifier_to_mesh(m)
    test_mesh_terrain_influence(m)
    test_grid_cells_parity()
    test_mesh_slope(m)
    test_pipeline_wiring()
    print(f"\nT-LF-05/06 (Mesh) результат: "
          f"{'ALL OK' if FAILURES == 0 else str(FAILURES) + ' FAILURE(S)'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
