"""Полигональный климатический конвейер (T11): оркестрация стадий на `Mesh`.

Порядок стадий тот же, что у растрового `pipeline.run_pipeline`:

```text
INSOLATION -> ALBEDO (x2) -> ENERGY_BALANCE -> SURFACE_CORRECTIONS
           -> WIND -> MOISTURE -> OCEAN -> CLASSIFY -> WEATHER
```

Носитель полей — ячейки `Mesh` контракта `planet.climate-mesh/1`:
`sampling.sample_inputs` переносит рельеф/маску воды на центры ячеек,
точечные стадии (`insolation`, `albedo`, `ebalance`, `surface`) читают поля
`(N,)`, перенос (`wind`, `moisture`, `ocean`) работает по рёбрам/графу меша
(`flux`/`flux_month` из WIND передаются в MOISTURE напрямую, Q-T08-2),
`classify` — по ячейкам, `weather` — `weather_fields_mesh` (T09) с кэшем 1°
`cache_climate_fields_mesh` (проекция nearest-center).

Чекпоинты: stage-артефакты `climate.<stage>.result` в каталоге чекпоинта
(как в растровом пути) + sub-checkpoint состояния `t_hat` ENERGY_BALANCE
(форма `(belts//2 + 1,)`; belts — эффективное число поясов, см. отчёт).
Растровый путь (`mesh_mode="grid"`) не изменяется.
"""

from __future__ import annotations

import math
import os
import time
from typing import Any, Mapping

import numpy as np

from . import albedo as _albedo
from ..orbit import OrbitConfig
from . import classify as _classify
from . import ebalance as _ebalance
from . import ice as _ice
from . import insolation as _insolation
from . import mesh as _mesh_mod
from . import moisture as _moisture
from . import ocean as _ocean
from . import sampling as _sampling
from . import surface as _surface
from . import weather as _weather
from . import wind as _wind

MESH_PIPELINE_VERSION = 1
POLYGON_MODE = "polygon"
GRID_MODE = "grid"
MESH_MODES = (POLYGON_MODE, GRID_MODE)


# ── вспомогательные функции ─────────────────────────────────────────────────


def _lat_centers(ny: int) -> np.ndarray:
    return 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny


def _lon_centers(nx: int) -> np.ndarray:
    return -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx


def auto_mesh_freq(nx: int, ny: int) -> int:
    """Авточастота геосетки под разрешение исходного растра.

    `freq` даёт ячейку ~`64.2 / freq` градусов; берём ближайшую к шагу
    растра (не выше `mesh.DEFAULT_FREQ = 64`). Для сетки 1440x720 это 64,
    для 48x24 — 9. Явный `mesh_freq` всегда сильнее авторежима.
    """
    if int(nx) < 2 or int(ny) < 2:
        raise ValueError(f"grid: ожидается nx>=2, ny>=2, получено ({nx}, {ny})")
    cell_deg = min(360.0 / float(nx), 180.0 / float(ny))
    target = int(round(64.2 / max(cell_deg, 1.0e-9)))
    return max(4, min(int(_mesh_mod.DEFAULT_FREQ), target))


def _refine_score_raster(height: np.ndarray, water: np.ndarray) -> np.ndarray:
    """Скор сгущения `[0,1]` из береговой зоны и градиента рельефа.

    Берег — размытая (3x3 без дрейфа на полюсе) маска воды, максимум
    `4·b·(1−b)` на границе вода/суша; рельеф — нормализованный модуль
    конечных разностей высоты. Детерминирован, не зависит от стадий.
    """
    h = np.asarray(height, dtype=float)
    w = np.asarray(water, dtype=float)
    if h.ndim != 2 or w.shape != h.shape:
        raise ValueError("refine score: height/water должны быть 2D одной формы")

    def _blur(a: np.ndarray) -> np.ndarray:
        left = np.roll(a, 1, axis=1)
        right = np.roll(a, -1, axis=1)
        up = np.vstack([a[:1], a[:-1]])
        down = np.vstack([a[1:], a[-1:]])
        return 0.2 * (a + left + right + up + down)

    b = _blur(w)
    coast = np.clip(4.0 * b * (1.0 - b), 0.0, 1.0)
    dlon = 0.5 * (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1))
    dlat = np.zeros_like(h)
    if h.shape[0] > 2:
        dlat[1:-1] = 0.5 * (h[2:] - h[:-2])
    dlat[0] = h[1] - h[0]
    dlat[-1] = h[-1] - h[-2]
    grad = np.hypot(dlon, dlat)
    p95 = float(np.percentile(grad, 95.0)) if grad.size else 0.0
    relief = np.clip(grad / p95, 0.0, 1.0) if p95 > 0.0 else np.zeros_like(grad)
    return np.clip(0.75 * coast + 0.5 * relief, 0.0, 1.0).astype(float)


def _make_refine_field(score: np.ndarray, ny: int, nx: int):
    lat_c = _lat_centers(ny)
    lon_c = _lon_centers(nx)

    def _field(xyz: np.ndarray) -> np.ndarray:
        pts = np.asarray(xyz, dtype=float)
        if pts.ndim != 2 or pts.shape[1] != 3:
            raise ValueError(
                f"refine_field: ожидается (M,3), получено {pts.shape}")
        lat = np.degrees(np.arcsin(np.clip(pts[:, 2], -1.0, 1.0)))
        lon = np.degrees(np.arctan2(pts[:, 1], pts[:, 0]))
        return _sampling.raster_values_at(
            score, lat, lon, method="bilinear",
            lat_centers=lat_c, lon_centers=lon_c)

    return _field


def _build_pipeline_mesh(params, height: np.ndarray, water: np.ndarray,
                         nx: int, ny: int, *,
                         mesh_freq: int | None,
                         mesh_refine_levels: int | None,
                         mesh_refine_threshold: float | None,
                         mesh=None) -> tuple[Any, dict]:
    radius_km = float(params.planet_radius_km)
    if mesh is not None:
        mesh_radius_m = float(getattr(mesh, "radius_m", radius_km * 1000.0))
        if abs(mesh_radius_m - radius_km * 1000.0) > 1.0e-6 * max(
                radius_km * 1000.0, 1.0):
            raise ValueError(
                f"mesh.radius_m={mesh_radius_m} не совпадает с радиусом "
                f"планеты params.planet_radius_km={radius_km} км")
        info = {
            "freq": int((getattr(mesh, "params", {}) or {}).get(
                "freq", 0) or 0),
            "refineLevels": int((getattr(mesh, "params", {}) or {}).get(
                "refineLevels", 0) or 0),
            "refineThreshold": float((getattr(mesh, "params", {}) or {}).get(
                "refineThreshold", 0.0) or 0.0),
            "freqSource": "provided-mesh",
            "refineLevelsSource": "provided-mesh",
            "buildSeconds": 0.0,
            "refineFromRaster": False,
        }
        return mesh, info

    if mesh_freq is None:
        freq = auto_mesh_freq(nx, ny)
        freq_source = "auto-grid"
    else:
        if isinstance(mesh_freq, bool) or int(mesh_freq) != mesh_freq:
            raise ValueError(f"mesh_freq: ожидается целое >= 1, получено {mesh_freq!r}")
        freq = int(mesh_freq)
        if freq < 1:
            raise ValueError(f"mesh_freq: ожидается целое >= 1, получено {mesh_freq!r}")
        freq_source = "explicit"

    if mesh_refine_levels is None:
        # Q-T08-1 (T11): адаптивное сгущение freq=64 (refine_levels=2,
        # refine_from_raster) даёт мелкие прибрежные ячейки и локальный CFL
        # MOISTURE ~42 подшага/шаг (замер: N≈71k, 20 шагов 6.73 с,
        # substeps_total=840 → ~1616 с на 4800 шагов). Поэтому по умолчанию
        # конвейер использует равномерную базу (refine_levels=0): freq=64 →
        # N=40962 (в бюджете 40–160k), 4800 шагов ≈ 20 с. Сгущение остаётся
        # явным (`mesh_refine_levels>0`) и фиксируется в диагностике.
        levels = 0
        levels_source = "default-uniform-budget"
    else:
        if (isinstance(mesh_refine_levels, bool)
                or int(mesh_refine_levels) != mesh_refine_levels):
            raise ValueError(
                f"mesh_refine_levels: ожидается целое >= 0, "
                f"получено {mesh_refine_levels!r}")
        levels = int(mesh_refine_levels)
        if levels < 0:
            raise ValueError(
                f"mesh_refine_levels: ожидается целое >= 0, "
                f"получено {mesh_refine_levels!r}")
        levels_source = "explicit"

    if mesh_refine_threshold is None:
        threshold = float(_mesh_mod.DEFAULT_REFINE_THRESHOLD)
    else:
        threshold = float(mesh_refine_threshold)
        if not math.isfinite(threshold) or not (0.0 < threshold <= 1.0):
            raise ValueError(
                f"mesh_refine_threshold: ожидается 0 < t <= 1, "
                f"получено {mesh_refine_threshold!r}")

    refine_field = None
    refine_from_raster = False
    if levels > 0:
        score = _refine_score_raster(height, water)
        refine_field = _make_refine_field(score, ny, nx)
        refine_from_raster = True
    t0 = time.perf_counter()
    mesh_obj = _mesh_mod.build_mesh(
        radius_km=radius_km, freq=freq, refine_levels=levels,
        refine_threshold=threshold, refine_field=refine_field)
    build_seconds = time.perf_counter() - t0
    info = {
        "freq": int(freq),
        "refineLevels": int(levels),
        "refineThreshold": float(threshold),
        "freqSource": freq_source,
        "refineLevelsSource": levels_source,
        "buildSeconds": round(float(build_seconds), 4),
        "refineFromRaster": bool(refine_from_raster),
    }
    return mesh_obj, info


def sample_landform_fields_mesh(mesh, height, *, water=None, slope=None,
                                landform_class=None, landform_id=None,
                                height_method: str = "bilinear",
                                lat_centers=None, lon_centers=None) -> dict:
    """Перенос полей landforms с растра на ячейки `Mesh` (W-LF4).

    Непрерывные поля (`height`, опционально `slope`) сэмплируются
    билинейно, категориальные (`landform_class`, `landform_id`) — только
    nearest: коды классов сохраняются точно, без интерполяции между
    соседями (как маска воды в `sampling.sample_water_mask`).

    Входы — регулярные растры `(ny, nx)` в конвенции `sampling` (строка 0 —
    север; `lat_centers`/`lon_centers` можно передать явно). Возврат —
    словарь массивов длины `N` (индекс = `cell_id`):
    `height_m` (`float64`), `slope` (`float64`, если задан),
    `is_water` (`uint8 {0,1}`, если задан `water`),
    `landform_class` (`int64` коды, если задан),
    `masks` (`dict` имя класса → `bool (N,)` по всем `schema.IS_MASKS`,
    если задан класс), `landform_id` (`int64`, если задан), `n_cells`.
    """
    from ..landforms.schema import IS_MASKS, LANDFORM_CLASS_BY_NAME

    out: dict[str, Any] = {}
    out["height_m"] = np.asarray(_sampling.sample_raster(
        mesh, height, method=height_method,
        lat_centers=lat_centers, lon_centers=lon_centers), dtype=float)
    if slope is not None:
        out["slope"] = np.asarray(_sampling.sample_raster(
            mesh, slope, method="bilinear",
            lat_centers=lat_centers, lon_centers=lon_centers), dtype=float)
    if water is not None:
        out["is_water"] = _sampling.sample_water_mask(
            mesh, water, lat_centers=lat_centers, lon_centers=lon_centers)
    if landform_class is not None:
        codes = np.asarray(_sampling.sample_raster(
            mesh, np.asarray(landform_class), method="nearest",
            lat_centers=lat_centers, lon_centers=lon_centers))
        if codes.dtype == np.bool_ or not np.issubdtype(codes.dtype, np.number):
            raise ValueError(
                f"landform_class: ожидается категориальное поле кодов, "
                f"получено dtype {codes.dtype}")
        codes64 = codes.astype(np.int64)
        if not np.array_equal(codes64, codes):
            raise ValueError(
                "landform_class: коды должны быть целыми (nearest-сэмплинг)")
        if np.any(codes64 < 0):
            raise ValueError("landform_class: отрицательные коды недопустимы")
        out["landform_class"] = codes64
        out["masks"] = {name: codes64 == LANDFORM_CLASS_BY_NAME[name]
                        for name in IS_MASKS}
    if landform_id is not None:
        ids = np.asarray(_sampling.sample_raster(
            mesh, np.asarray(landform_id), method="nearest",
            lat_centers=lat_centers, lon_centers=lon_centers))
        out["landform_id"] = ids.astype(np.int64)
    out["n_cells"] = int(mesh.n_cells)
    return out


def _landform_fields_for_mesh(mesh, height_raster, water_raster, *,
                              landform_class_grid=None,
                              lat_centers, lon_centers,
                              radius_m: float) -> dict:
    """Class/mask на Mesh (W-LF4): классификатор W-LF2 + nearest-перенос.

    Если готовая cell-сетка класса не передана, запускается единственный
    writer `topography.landform_classifier` (`classify_landforms`,
    cell `[ny][nx]`, без тектоники) по cell-рельефу. Класс и id переносятся
    на ячейки nearest-сэмплингом, рельеф/вода — обычным переносом
    `sample_landform_fields_mesh`.
    """
    class_grid = landform_class_grid
    id_grid = None
    if class_grid is None:
        from ..landforms.classifier import classify_landforms

        classified = classify_landforms(
            np.asarray(height_raster, dtype=float).tolist(),
            width=360.0, height=180.0, radius_m=float(radius_m))
        class_grid = classified["landform_class"]
        id_grid = classified["landform_id"]
    return sample_landform_fields_mesh(
        mesh, height_raster, water=water_raster,
        landform_class=class_grid, landform_id=id_grid,
        lat_centers=lat_centers, lon_centers=lon_centers)


def _effective_belts(lat: np.ndarray) -> tuple[int, str]:
    """Число широтных поясов EBM: 36 (5°) или меньше для малого меша.

    Контракт T04: belts=36 (5°) и раздача по belt_index центра. На очень
    малой сетке (freq=8, N=642) часть 5° поясов пуста — `energy_balance_cells`
    требует непустые пояса; для таких мешей берётся наибольшее из
    (24,18,12,6,4), при котором все пояса заняты. Выбор фиксируется в
    диагностике (`ebalance.beltsSource`), молчаливым не является.
    """
    candidates = (int(_ebalance.DEFAULT_BELTS), 24, 18, 12, 6, 4)
    for b in candidates:
        if b < 2:
            continue
        idx = _ebalance.belt_index(lat, b)
        if bool(np.all(np.bincount(idx, minlength=b) > 0)):
            src = "default" if b == int(_ebalance.DEFAULT_BELTS) else (
                "mesh-coverage-fallback")
            return int(b), src
    raise ValueError(
        "не удалось подобрать широтные пояса EBM: сетка не покрывает "
        "широтные пояса")


def _config_block(params, *, radius_m: float, tilt: float, period_s: float,
                  gravity: float, p0_pa: float, ocean_albedo: float,
                  land_albedo: float, ice_albedo: float,
                  cloudiness_default: float, moisture_prepass_mode: str,
                  transport_d: float, transport_b: float,
                  greenhouse_forcing: float, s0_wm2: float, s0_scale: float,
                  s0_source: str) -> dict:
    return {
        "s0Wm2": float(s0_wm2),
        "s0Scale": float(s0_scale),
        "s0Source": s0_source,
        "starLuminosityLSun": float(params.star_luminosity_lsun),
        "starDistanceAU": float(params.star_distance_au),
        "tiltDeg": tilt,
        "periodSeconds": period_s,
        "eccentricity": float(params.orbit_eccentricity),
        "greenhouseForcingWm2": float(greenhouse_forcing),
        "pressurePa": float(p0_pa),
        "gravityMs2": float(gravity),
        "salinityPpt": float(_pipeline_const("SALINITY_DEFAULT_PPT")),
        "landAlbedo": float(land_albedo),
        "oceanAlbedo": float(ocean_albedo),
        "iceAlbedo": float(ice_albedo),
        "cloudinessDefault": float(cloudiness_default),
        "moisturePrepassMode": moisture_prepass_mode,
        "computeBackend": str(os.environ.get("PLANETGEN_COMPUTE_BACKEND", "auto")),
        "transportDWm2K": float(transport_d),
        "transportBWm2K": float(transport_b),
        "radiusKm": float(params.planet_radius_km),
        "tidalLock": bool(params.rotation_tidal_lock),
        "retrograde": bool(params.rotation_retrograde),
    }


def _pipeline_const(name: str):
    from . import pipeline as _pl
    return getattr(_pl, name)


def _apply_retrograde_to_wind(wind_out: dict) -> None:
    """Знак ветра при ретроградном вращении (§7.5, решение 5 [Г]).

    Разворачиваются годовые/месячные u/v, поток на рёбрах (`flux`,
    `flux_month` — чтобы MOISTURE получал согласованный поток, Q-T08-2),
    потенциал Гельмгольца и касательная скорость; `wind_kind` не
    перевычисляется (как в растровом конвейере).
    """
    for key in ("u", "v", "u_month", "v_month", "flux", "flux_month",
                "phi", "phi_month"):
        val = wind_out.get(key)
        if isinstance(val, np.ndarray):
            wind_out[key] = -val
    vel = wind_out.get("velocity")
    if isinstance(vel, np.ndarray):
        wind_out["velocity"] = -vel


def _chain_to_cloudiness_mesh(mesh, temperature_c: np.ndarray,
                              height_m: np.ndarray, water: np.ndarray, *,
                              radius_m: float, period_s: float,
                              gravity: float, pressure_pa: float,
                              steps_moisture: int,
                              dt_moisture_s: float,
                              landform_class: Any | None = None,
                              terrain_params: Any | None = None) -> tuple:
    """SURFACE -> WIND -> MOISTURE на меше для облачности prepass-итерации."""
    surf = _surface.surface_corrections_mesh(
        mesh, temperature_c, height_m, water)
    wind_out = _wind.thermal_wind_mesh(
        mesh, surf["t_sfc"], water, period_seconds=period_s, gravity=gravity,
        height_m=height_m, landform_class=landform_class,
        terrain_params=terrain_params)
    moist = _moisture.moisture_budget_mesh(
        mesh, wind_out["u"], wind_out["v"], surf["t_sfc"], height_m, water,
        pressure_pa=pressure_pa, gravity=gravity, steps=steps_moisture,
        dt_seconds=dt_moisture_s, flux=wind_out["flux"])
    return surf, wind_out, moist


def _resolve_steps(*, steps_moisture, steps_energy_balance, steps_ocean,
                   steps_map) -> tuple[int, int, int]:
    from . import pipeline as _pl
    values = {
        "energy_balance": _pl.STEPS_ENERGY_BALANCE,
        "moisture": _pl.STEPS_MOISTURE,
        "ocean": _pl.STEPS_OCEAN,
    }
    if steps_map is not None:
        if not isinstance(steps_map, Mapping):
            # Скаляр `steps=N` — переопределить все итеративные стадии.
            try:
                scalar = int(steps_map)
                is_bad = isinstance(steps_map, bool) or scalar != steps_map
            except (TypeError, ValueError):
                is_bad = True
            if is_bad or scalar < 1:
                raise ValueError(
                    "steps: ожидается словарь переопределений или целое >= 1, "
                    f"получено {steps_map!r}")
            steps_map = {"energy_balance": scalar, "moisture": scalar,
                         "ocean": scalar}
        aliases = {
            "energy_balance": "energy_balance",
            "energyBalance": "energy_balance",
            "ebalance": "energy_balance",
            "moisture": "moisture",
            "ocean": "ocean",
        }
        for key, raw in steps_map.items():
            canon = aliases.get(str(key))
            if canon is None:
                raise ValueError(
                    f"steps: неизвестный ключ {key!r}; допустимы "
                    f"{sorted(set(aliases))}")
            values[canon] = raw
    direct = {
        "energy_balance": steps_energy_balance,
        "moisture": steps_moisture,
        "ocean": steps_ocean,
    }
    for key, raw in direct.items():
        if raw is not None:
            values[key] = raw
    out = {}
    for key, raw in values.items():
        try:
            is_bad = isinstance(raw, bool) or int(raw) != raw
        except (TypeError, ValueError):
            is_bad = True
        if is_bad or int(raw) < 1:
            raise ValueError(
                f"steps[{key}]: ожидается целое >= 1, получено {raw!r}")
        out[key] = int(raw)
    return out["energy_balance"], out["moisture"], out["ocean"]


def _mesh_public_state(mesh, lat: np.ndarray, lon: np.ndarray,
                       height_m: np.ndarray, water: np.ndarray) -> dict:
    return {
        "mesh_mode": POLYGON_MODE,
        "n_cells": int(mesh.n_cells),
        "n_edges": int(mesh.n_edges),
        "lat": lat, "lon": lon,
        "height_m": height_m, "is_water": water,
    }


# ── основной прогон ─────────────────────────────────────────────────────────


def run_pipeline_mesh(params, field, seed: int, rng_algorithm: str = "pcg32",
                      lakes=None, *, reporter=None, checkpoint=None,
                      checkpoint_path=None, inputs_digest=None,
                      checkpoint_every: int = 0, on_layer_ready=None,
                      mesh=None, mesh_freq: int | None = None,
                      mesh_refine_levels: int | None = None,
                      mesh_refine_threshold: float | None = None,
                      steps_moisture: int | None = None,
                      steps_energy_balance: int | None = None,
                      steps_ocean: int | None = None,
                      steps: Mapping[str, Any] | None = None,
                      landform_class_grid: Any | None = None,
                      terrain_influence: bool = True) -> dict:
    """Полный климатический конвейер на полигональной сетке `Mesh` (T11).

    Входы — как у растрового `pipeline.run_pipeline`, плюс:
    - `mesh` — готовый `Mesh` (тогда `mesh_freq`/`mesh_refine_*` не нужны);
    - `mesh_freq`, `mesh_refine_levels`, `mesh_refine_threshold` — параметры
      генератора сетки (None — авточастота под шаг растра/дефолт);
    - `steps_moisture` / `steps_energy_balance` / `steps_ocean` (или
      `steps={"moisture": ...}`) — переопределение числа шагов итеративных
      стадий (для e2e/бюджета; фактические значения идут в диагностику);
    - `landform_class_grid` (W-LF4) — готовая cell-сетка `landform_class`
      `[ny][nx]` (None — запускается штатный классификатор W-LF2 по
      cell-рельефу); класс/маски/высота/уклон переносятся на ячейки Mesh
      (`nearest` для класса, `bilinear` для рельефа);
    - `terrain_influence` (W-LF4) — применять terrain-flow (drag/blocking/
      GWD) к mesh wind по cell height/slope/class; `False` отключает
      рельефный проход ветра (перенос класса в диагностику остаётся).

    Выход — словарь полей по ячейкам `(N,)`/`(12,N)`/`(E,)`, `mesh`,
    `config`, `diagnostics`; ключи стадий совместимы по смыслу с растровым
    выходом. Нативные выходы (слои `planet.climate-map/1` из регионов,
    `climate-points.json` в контрактной grid-форме и опциональный отдельный
    `climate-points-mesh.json`, совместимые срезы для канона/state/field)
    строит компилятор T12 `mesh_map_report` (`cli.generate` и
    `--export-only`); адаптер T11 `mesh_grid_compat` удалён.
    """
    from . import pipeline as _pl
    from ..checkpoint import (
        mark_stage_done as _ck_done,
        mark_stage_running as _ck_run,
        mark_stage_failed as _ck_fail,
        save_checkpoint as _ck_save,
        mark_sub_checkpoint as _ck_sub,
        save_sub_checkpoint_state as _ck_save_state,
        load_sub_checkpoint_state as _ck_load_state,
        sub_checkpoint_path as _ck_sub_path,
    )
    from ..checkpoint import load_stage_artifact as _load_art
    from ..checkpoint import save_stage_artifact as _save_art

    t_total0 = time.perf_counter()
    stage_seconds: dict[str, float] = {}

    def _notify_layer_ready(stage_name: str, partial: dict) -> None:
        if on_layer_ready is None:
            return
        try:
            on_layer_ready(stage_name, partial)
        except Exception:
            pass

    def _pst(name, steps=None):
        if reporter is not None:
            try:
                reporter.stage_started(f"climate.{name}", steps=steps)
            except Exception:
                pass
        if checkpoint is not None and checkpoint_path is not None:
            try:
                _ck_run(checkpoint, f"climate.{name}",
                        inputs_digest=inputs_digest, steps=steps)
                _ck_save(checkpoint_path, checkpoint)
            except Exception:
                pass
        return time.monotonic()

    def _pok(name, t0):
        dt = round(time.monotonic() - t0, 3)
        stage_seconds[name] = round(stage_seconds.get(name, 0.0) + dt, 3)
        if reporter is not None:
            try:
                reporter.stage_done(f"climate.{name}", seconds=dt)
            except Exception:
                pass
        if checkpoint is not None and checkpoint_path is not None:
            try:
                _ck_done(checkpoint, f"climate.{name}",
                         inputs_digest=inputs_digest, seconds=dt)
                _ck_save(checkpoint_path, checkpoint)
            except Exception:
                pass

    def _pfail(name, err):
        if reporter is not None:
            try:
                reporter.stage_failed(f"climate.{name}", error=str(err))
            except Exception:
                pass
        if checkpoint is not None and checkpoint_path is not None:
            try:
                _ck_fail(checkpoint, f"climate.{name}", error=str(err),
                         inputs_digest=inputs_digest)
                _ck_save(checkpoint_path, checkpoint)
            except Exception:
                pass

    def _step_cb(stage_name: str):
        def _cb(step, steps, state=None):
            step_i = int(step)
            steps_i = int(steps)
            if reporter is not None:
                try:
                    reporter.stage_step(f"climate.{stage_name}",
                                        step=step_i, steps=steps_i)
                except Exception:
                    pass
            if checkpoint is not None and checkpoint_path is not None:
                try:
                    from pathlib import Path as _Path
                    base = _Path(checkpoint_path).parent
                    arrays = {}
                    if isinstance(state, dict):
                        for k, v in state.items():
                            if isinstance(v, np.ndarray):
                                arrays[k] = v
                            elif isinstance(v, (int, float, np.integer,
                                                np.floating, bool)):
                                arrays[k] = v
                    if arrays:
                        st_path = _ck_sub_path(
                            base, f"climate.{stage_name}", step_i, ext=".npz")
                        _ck_save_state(st_path, arrays, fmt="npz")
                    else:
                        st_path = (base / "checkpoint"
                                   / f"climate.{stage_name}.step{step_i}.json")
                        _ck_save_state(
                            st_path, {"step": step_i, "steps": steps_i},
                            fmt="json")
                    _ck_sub(checkpoint, f"climate.{stage_name}", step=step_i,
                            steps=steps_i, state_file=str(st_path),
                            inputs_digest=inputs_digest)
                    _ck_save(checkpoint_path, checkpoint)
                except Exception:
                    pass
        return _cb

    def _resume_sub(stage_name: str, expected_steps: int):
        if checkpoint is None or not inputs_digest:
            return 0, None
        st = (checkpoint.get("stages") or {}).get(f"climate.{stage_name}") or {}
        if st.get("status") != "running":
            return 0, None
        if st.get("inputsDigest") != inputs_digest:
            return 0, None
        state_file = st.get("stateFile")
        step = st.get("step")
        if not state_file or step is None:
            return 0, None
        try:
            from pathlib import Path as _Path
            p = _Path(state_file)
            if not p.is_absolute() and checkpoint_path is not None:
                p = _Path(checkpoint_path).parent / p
            if not p.exists():
                return 0, None
            state = _ck_load_state(p)
            step_i = int(step)
            if step_i <= 0 or step_i >= int(expected_steps):
                return 0, None
            return step_i, state
        except Exception:
            return 0, None

    def _sub_artifact_name(stage_name: str) -> str:
        return f"climate.{stage_name}.result"

    def _save_sub_result(stage_name: str, payload):
        if checkpoint_path is None or not inputs_digest:
            return None
        from pathlib import Path as _Path
        base = _Path(checkpoint_path).parent
        try:
            return str(_save_art(base, _sub_artifact_name(stage_name), payload,
                                 inputs_digest=inputs_digest))
        except Exception:
            return None

    def _load_sub_result(stage_name: str):
        if checkpoint_path is None or not inputs_digest:
            return None
        from pathlib import Path as _Path
        base = _Path(checkpoint_path).parent
        return _load_art(base, _sub_artifact_name(stage_name),
                         inputs_digest=inputs_digest)

    def _sub_done(stage_name: str) -> bool:
        if checkpoint is None or not inputs_digest:
            return False
        st = (checkpoint.get("stages") or {}).get(f"climate.{stage_name}") or {}
        return st.get("status") == "done" and st.get("inputsDigest") == inputs_digest

    nx, ny = params.grid
    height_raster = _pl.cell_heights(field, nx, ny)
    if not np.all(np.isfinite(height_raster)):
        raise ValueError("field: содержит NaN/inf")
    water_raster = _pl.water_mask(field, nx, ny, lakes)

    mesh_obj, mesh_info = _build_pipeline_mesh(
        params, height_raster, water_raster, nx, ny, mesh_freq=mesh_freq,
        mesh_refine_levels=mesh_refine_levels,
        mesh_refine_threshold=mesh_refine_threshold, mesh=mesh)
    try:
        validate_report = mesh_obj.validate()
    except Exception as exc:  # pragma: no cover - защита контракта
        raise ValueError(f"mesh.validate() не выполнен: {exc}") from exc
    if not bool(validate_report.get("ok", False)):
        raise ValueError(
            f"mesh.validate(): меш не прошёл инварианты: {validate_report}")

    sampled = _sampling.sample_inputs(
        mesh_obj, height_raster, water_raster.astype(np.uint8),
        height_method="bilinear",
        lat_centers=_lat_centers(ny), lon_centers=_lon_centers(nx))
    height_cells = np.asarray(sampled["height_m"], dtype=float)
    if not np.all(np.isfinite(height_cells)):
        raise ValueError("sampled height_m: содержит NaN/inf")
    water = np.asarray(sampled["is_water"], dtype=bool)
    lat, lon = _sampling.mesh_center_latlon(mesh_obj)
    n = int(mesh_obj.n_cells)
    areas = np.array([float(c.area_m2) for c in mesh_obj.cells], dtype=float)

    steps_eb, steps_moist, steps_ocean = _resolve_steps(
        steps_moisture=steps_moisture,
        steps_energy_balance=steps_energy_balance,
        steps_ocean=steps_ocean, steps_map=steps)
    eff_belts, belts_source = _effective_belts(lat)

    orbit = OrbitConfig.from_params(params)
    radius_m = float(params.planet_radius_km) * 1000.0
    # W-LF4: class/mask/height/slope landforms на ячейках Mesh. Класс
    # переносится nearest с cell-сетки классификатора (W-LF2), рельеф —
    # bilinear; поля идут в mesh wind terrain influence и в диагностику.
    landform_fields = _landform_fields_for_mesh(
        mesh_obj, height_raster, water_raster,
        landform_class_grid=landform_class_grid,
        lat_centers=_lat_centers(ny), lon_centers=_lon_centers(nx),
        radius_m=radius_m)
    landform_class_cells = landform_fields.get("landform_class")
    terrain_influence = bool(terrain_influence)
    tilt = float(params.rotation_axis_tilt_deg)
    period_s = float(params.rotation_period_seconds)
    gravity = float(getattr(params, "gravity_m_s2", _pl.GRAVITY_DEFAULT_MS2))
    p0_pa = float(getattr(params, "p0_hpa",
                          _pl.PRESSURE_DEFAULT_PA / 100.0)) * 100.0
    ocean_albedo = float(getattr(params, "ocean_albedo",
                                 _albedo.ALBEDO_OCEAN))
    land_albedo = float(getattr(params, "land_albedo",
                                _albedo.ALBEDO_LAND_DEFAULT))
    ice_albedo = float(getattr(params, "ice_albedo", _albedo.ALBEDO_ICE))
    cloudiness_default = float(getattr(params, "cloudiness_default",
                                       _albedo.DEFAULT_CLOUDINESS))
    moisture_prepass_mode = str(os.environ.get(
        "PLANETGEN_MOISTURE_PREPASS", "full")).lower().strip()
    if moisture_prepass_mode not in ("full", "fast", "skip"):
        moisture_prepass_mode = "full"
    transport_d = float(getattr(
        params, "transport_d_w_m2_k", 3.0))
    transport_b = float(getattr(params, "transport_b_w_m2_k",
                                _ebalance.B_CONSTANT))
    greenhouse_forcing = float(getattr(
        params, "greenhouse_forcing_w_m2", _pl.GREENHOUSE_DEFAULT_WM2))
    s0_scale = float(getattr(params, "s0_scale", 1.0))
    s0_wm2 = float(orbit.solar_constant_wm2)
    s0_source = ("solar_constant_wm2 * star_luminosity_lsun / "
                 "star_distance_au^2 * s0_scale")
    config = _config_block(
        params, radius_m=radius_m, tilt=tilt, period_s=period_s,
        gravity=gravity, p0_pa=p0_pa, ocean_albedo=ocean_albedo,
        land_albedo=land_albedo, ice_albedo=ice_albedo,
        cloudiness_default=cloudiness_default,
        moisture_prepass_mode=moisture_prepass_mode,
        transport_d=transport_d, transport_b=transport_b,
        greenhouse_forcing=greenhouse_forcing, s0_wm2=s0_wm2,
        s0_scale=s0_scale, s0_source=s0_source)

    base_partial = _mesh_public_state(mesh_obj, lat, lon, height_cells, water)

    # 1. INSOLATION
    _ins_done = _sub_done("insolation")
    _t = _pst("insolation")
    try:
        _ins = _load_sub_result("insolation") if _ins_done else None
        if isinstance(_ins, dict) and "annual" in _ins and "monthly" in _ins:
            insol = _ins
        else:
            insol = _insolation.insolation_mesh_orbit(
                mesh_obj, orbit,
                tidal_lock=bool(params.rotation_tidal_lock),
                phi0_deg=_pl.TIDAL_PHI0_DEG,
                lam0_deg=_pl.TIDAL_LAM0_DEG,
                samples_per_month=8)
            _save_sub_result("insolation", insol)
        _notify_layer_ready("insolation", {
            **base_partial, "insolation": insol})
        _pok("insolation", _t)
    except Exception as _e:
        _pfail("insolation", _e)
        raise

    # 2–3. ALBEDO x ALBEDO_PASSES + ENERGY_BALANCE
    _ab_done = _sub_done("albedo_ebalance")
    _t = _pst("albedo_ebalance", steps=_pl.ALBEDO_PASSES)
    try:
        _ab = _load_sub_result("albedo_ebalance") if _ab_done else None
        if isinstance(_ab, dict) and "t_current" in _ab:
            t_current = _ab["t_current"]
            chain = _ab.get("chain")
        else:
            t_current = np.full(n, 50.0, dtype=float)
            chain = None
            for _pass in range(_pl.ALBEDO_PASSES):
                cloudiness = (cloudiness_default if chain is None
                              else chain[2]["cloudiness"])
                alpha = _albedo.albedo_mesh(
                    mesh_obj, t_current, water,
                    land_albedo=land_albedo, cloudiness=cloudiness,
                    smooth=True, ocean_albedo=ocean_albedo,
                    ice_albedo=ice_albedo)
                _eb_stage = f"energy_balance_pass{_pass + 1}"
                _eb_start, _eb_state = _resume_sub(_eb_stage, steps_eb)
                t_current = _ebalance.energy_balance_mesh(
                    mesh_obj, insol["annual"], alpha, water,
                    radius=radius_m, greenhouse_forcing=greenhouse_forcing,
                    steps=steps_eb, dt_s=_ebalance.DEFAULT_DT_S,
                    initial_c=0.0, belts=eff_belts,
                    checkpoint_every=checkpoint_every,
                    step_callback=(_step_cb(_eb_stage)
                                   if checkpoint_every > 0 else None),
                    transport_b_w_m2_k=transport_b,
                    transport_d_w_m2_k=transport_d,
                    start_step=_eb_start, initial_state=_eb_state)
                if reporter is not None:
                    try:
                        reporter.stage_step("climate.albedo_ebalance",
                                            step=_pass + 1,
                                            steps=_pl.ALBEDO_PASSES)
                    except Exception:
                        pass
                if _pass < _pl.ALBEDO_PASSES - 1:
                    _pre_done = _sub_done("moisture_prepass")
                    _t_pre = _pst("moisture_prepass", steps=steps_moist)
                    try:
                        if moisture_prepass_mode in ("fast", "skip"):
                            chain = None
                            _save_sub_result(
                                "moisture_prepass",
                                {"chain": chain,
                                 "mode": moisture_prepass_mode})
                            _pok("moisture_prepass", _t_pre)
                        else:
                            _mp_cached = (_load_sub_result("moisture_prepass")
                                          if _pre_done else None)
                            if (isinstance(_mp_cached, dict)
                                    and "chain" in _mp_cached
                                    and _mp_cached.get("mode") == "full"):
                                chain = _mp_cached["chain"]
                            else:
                                chain = _chain_to_cloudiness_mesh(
                                    mesh_obj, t_current, height_cells, water,
                                    radius_m=radius_m, period_s=period_s,
                                    gravity=gravity, pressure_pa=p0_pa,
                                    steps_moisture=steps_moist,
                                    dt_moisture_s=_pl.MOISTURE_DT_S,
                                    landform_class=(landform_class_cells
                                                    if terrain_influence
                                                    else None),
                                    terrain_params=params)
                                _save_sub_result(
                                    "moisture_prepass",
                                    {"chain": chain, "mode": "full"})
                            _pok("moisture_prepass", _t_pre)
                    except Exception as _e:
                        _pfail("moisture_prepass", _e)
                        raise
            _save_sub_result("albedo_ebalance",
                             {"t_current": t_current, "chain": chain})
        _notify_layer_ready("albedo_ebalance", {
            **base_partial, "insolation": insol,
            "temperature_c": t_current})
        _pok("albedo_ebalance", _t)
    except Exception as _e:
        _pfail("albedo_ebalance", _e)
        raise

    # 4. SURFACE_CORRECTIONS
    _sf_done = _sub_done("surface")
    _t = _pst("surface")
    try:
        _sv = _load_sub_result("surface") if _sf_done else None
        if isinstance(_sv, dict) and "t_sfc" in _sv:
            surf = _sv
        else:
            surf = _surface.surface_corrections_mesh(
                mesh_obj, t_current, height_cells, water)
            _save_sub_result("surface", surf)
        _notify_layer_ready("surface", {
            **base_partial, "insolation": insol, "surface": surf,
            "temperature_c": t_current})
        _pok("surface", _t)
    except Exception as _e:
        _pfail("surface", _e)
        raise

    # 4b. Сезонный цикл (орбита) на Mesh: monthly EBM + сезонная поверхность.
    _cloudiness = (cloudiness_default if chain is None
                   else chain[2]["cloudiness"])
    _alpha_season = _albedo.albedo_mesh(
        mesh_obj, t_current, water, land_albedo=land_albedo,
        cloudiness=_cloudiness, smooth=True, ocean_albedo=ocean_albedo,
        ice_albedo=ice_albedo)
    _season = _ebalance.seasonal_energy_balance_mesh(
        mesh_obj, t_current, insol["monthly"], _alpha_season, water,
        c_ocean=float(params.heat_capacity_ocean_j_m2_k),
        c_land=float(params.heat_capacity_land_j_m2_k),
        transport_b_w_m2_k=transport_b,
        transport_d_w_m2_k=transport_d,
        belts=eff_belts,
        month_days=float(orbit.period_days) / 12.0)
    _surf_monthly = _surface.surface_corrections_monthly_mesh(
        mesh_obj, t_current, _season["t_month"], height_cells)
    # Численная безопасность downstream (classify/moisture): насыщающий пар
    # переполняется при T < ~-248 C; ограничиваем месячный ход по абсолютной
    # величине, сохраняя сезонную амплитуду и детерминизм (V06/M1,m4).
    _tm = np.clip(np.asarray(_surf_monthly["t_month"], dtype=float),
                  -_ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C,
                  _ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C)
    surf["t_month"] = np.asarray(_tm, dtype=float)
    surf["t_sfc"] = _surf_monthly["t_sfc"]
    surf["a_season"] = (0.5 * (_tm.max(axis=0) - _tm.min(axis=0)))

    # 4c. ICE feedback (R2b): sea ice fields + optional albedo/ocean passes.
    ice_cfg = _ice.SeaIceConfig.from_params(params)
    ice_adjacency = [mesh_obj.neighbors(i) for i in range(n)]
    ice_fields = _ice.sea_ice_fields(
        surf["t_month"], water, ice_cfg,
        month_days=float(orbit.period_days) / 12.0,
        adjacency=ice_adjacency)

    _ice_albedo_passes = int(getattr(params, "ice_albedo_passes", 2))
    if ice_cfg.enabled and _ice_albedo_passes > 1:
        for _ice_pass in range(_ice_albedo_passes - 1):
            _alpha_ice = _albedo.albedo_mesh(
                mesh_obj, t_current, water, land_albedo=land_albedo,
                cloudiness=_cloudiness, smooth=True,
                ocean_albedo=ocean_albedo, ice_albedo=ice_albedo,
                ice_fraction=ice_fields["ice_fraction_annual"])
            t_current = _ebalance.energy_balance_mesh(
                mesh_obj, insol["annual"], _alpha_ice, water,
                radius=radius_m, greenhouse_forcing=greenhouse_forcing,
                steps=steps_eb, dt_s=_ebalance.DEFAULT_DT_S,
                initial_c=0.0, belts=eff_belts,
                transport_b_w_m2_k=transport_b,
                transport_d_w_m2_k=transport_d)
            _season = _ebalance.seasonal_energy_balance_mesh(
                mesh_obj, t_current, insol["monthly"], _alpha_ice, water,
                c_ocean=float(params.heat_capacity_ocean_j_m2_k),
                c_land=float(params.heat_capacity_land_j_m2_k),
                transport_b_w_m2_k=transport_b,
                transport_d_w_m2_k=transport_d,
                belts=eff_belts,
                month_days=float(orbit.period_days) / 12.0)
            _surf_monthly = _surface.surface_corrections_monthly_mesh(
                mesh_obj, t_current, _season["t_month"], height_cells)
            _tm = np.clip(np.asarray(_surf_monthly["t_month"], dtype=float),
                          -_ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C,
                          _ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C)
            surf["t_month"] = np.asarray(_tm, dtype=float)
            surf["t_sfc"] = _surf_monthly["t_sfc"]
            surf["a_season"] = (0.5 * (_tm.max(axis=0) - _tm.min(axis=0)))
            ice_fields = _ice.sea_ice_fields(
                surf["t_month"], water, ice_cfg,
                month_days=float(orbit.period_days) / 12.0,
                adjacency=ice_adjacency)


    # 5. WIND (годовой + 12 месяцев; ретроградность — знак u/v/flux [Г]).
    _wd_done = _sub_done("wind")
    _t = _pst("wind")
    try:
        _wv = _load_sub_result("wind") if _wd_done else None
        if isinstance(_wv, dict) and "wind_out" in _wv:
            wind_out = _wv["wind_out"]
        else:
            wind_out = _wind.thermal_wind_mesh(
                mesh_obj, surf["t_sfc"], water, t_month=surf["t_month"],
                period_seconds=period_s, gravity=gravity,
                height_m=(height_cells if terrain_influence else None),
                landform_class=(landform_class_cells
                                if terrain_influence else None),
                terrain_params=params)
            if params.rotation_retrograde:
                _apply_retrograde_to_wind(wind_out)
            _save_sub_result("wind", {"wind_out": wind_out})
        wind_month = (wind_out["u_month"], wind_out["v_month"])
        _notify_layer_ready("wind", {
            **base_partial, "insolation": insol, "surface": surf,
            "temperature_c": t_current, "wind": wind_out,
            "wind_month": wind_month})
        _pok("wind", _t)
    except Exception as _e:
        _pfail("wind", _e)
        raise

    # 6. MOISTURE: годовой срез; flux передаётся из WIND напрямую (Q-T08-2).
    _mo_done = _sub_done("moisture")
    _t = _pst("moisture", steps=steps_moist)
    try:
        _mv = _load_sub_result("moisture") if _mo_done else None
        if isinstance(_mv, dict) and "moist" in _mv:
            moist = _mv["moist"]
        else:
            _moist_kw: dict[str, Any] = {}
            if ice_cfg.enabled:
                # Monthly moisture wiring (X3b): monthly t/u/v/flux + monthly ice.
                # Annual ice_fraction kept for annual slice (API also accepts both).
                _moist_kw["ice_fraction"] = ice_fields["ice_fraction_annual"]
                _moist_kw["ice_fraction_month"] = ice_fields["ice_fraction"]
                _moist_kw["t_month"] = surf["t_month"]
                _moist_kw["u_month"] = wind_out["u_month"]
                _moist_kw["v_month"] = wind_out["v_month"]
                _moist_kw["flux_month"] = wind_out.get("flux_month")
            moist = _moisture.moisture_budget_mesh(
                mesh_obj, wind_out["u"], wind_out["v"], surf["t_sfc"],
                height_cells, water, pressure_pa=p0_pa, gravity=gravity,
                steps=steps_moist, dt_seconds=_pl.MOISTURE_DT_S,
                flux=wind_out["flux"], **_moist_kw)
            _save_sub_result("moisture", {"moist": moist})
        _notify_layer_ready("moisture", {
            **base_partial, "insolation": insol, "surface": surf,
            "temperature_c": t_current, "wind": wind_out,
            "wind_month": wind_month, "moisture": moist})
        _pok("moisture", _t)
    except Exception as _e:
        _pfail("moisture", _e)
        raise

    # 7. OCEAN: годовой E−P из прогноза MOISTURE (как в растровом конвейере).
    #    При ice enabled ниже передаются monthly u/v/t_month + flow_mask_month
    #    (X3b): OCEAN вызывается в monthly-режиме, sst_month обновляет лёд;
    #    annual flow_mask передаётся отдельно. Mesh monthly E−P не прокидывается
    #    (MOISTURE отдаёт годовой E−P), поэтому в ocean month используется годовой E−P.
    run_seconds = steps_moist * _pl.MOISTURE_DT_S
    e_minus_p = ((moist["evap_mm_year"] - moist["precip_mm_year"])
                 * run_seconds / _moisture.YEAR_S)
    _oc_done = _sub_done("ocean")
    _t = _pst("ocean", steps=steps_ocean)
    try:
        _ov = _load_sub_result("ocean") if _oc_done else None
        if isinstance(_ov, dict) and "ocean_out" in _ov:
            ocean_out = _ov["ocean_out"]
        else:
            _ocean_kw: dict[str, Any] = {}
            if ice_cfg.enabled:
                # Monthly ocean wiring (X3b): monthly u/v/t + monthly flow mask.
                # Annual flow_mask kept for annual slice (API also accepts both).
                _ocean_kw["flow_mask"] = ice_fields["flow_mask_annual"]
                _ocean_kw["flow_mask_month"] = ice_fields["flow_mask_month"]
                _ocean_kw["u_month"] = wind_out["u_month"]
                _ocean_kw["v_month"] = wind_out["v_month"]
                _ocean_kw["t_month"] = surf["t_month"]
            ocean_out = _ocean.ocean_circulation_mesh(
                mesh_obj, wind_out["u"], wind_out["v"], surf["t_sfc"], water,
                height_m=height_cells, radius=radius_m, steps=steps_ocean,
                salinity_ppt=_pl.SALINITY_DEFAULT_PPT,
                e_minus_p_kgm2=e_minus_p, **_ocean_kw)
            _save_sub_result("ocean", {"ocean_out": ocean_out})
        _notify_layer_ready("ocean", {
            **base_partial, "insolation": insol, "surface": surf,
            "temperature_c": t_current, "wind": wind_out,
            "wind_month": wind_month, "moisture": moist,
            "ocean": ocean_out})
        _pok("ocean", _t)
    except Exception as _e:
        _pfail("ocean", _e)
        raise

    # 7b. ICE-OCEAN passes: refresh ice fields and (when passes>1) rerun OCEAN
    # with updated annual flow mask so the pass is not a no-op (V06/M3).
    # Сохранённое (X3b): при ice enabled OCEAN вызывается monthly (u/v/t_month
    # + flow_mask_month, sst_month обновляет источник льда), annual ключи
    # (flow_mask, t_sfc) передаются отдельно; E−P в mesh — годовой (mesh
    # monthly E−P не прокинут). См. контракт sea-ice.md §Monthly wiring.
    _ice_ocean_passes = max(1, int(getattr(params, "ice_ocean_passes", 2)))
    if ice_cfg.enabled:
        for _ice_oc in range(_ice_ocean_passes):
            _ice_source_t = surf["t_month"]
            _sst = ocean_out.get("sst_month") if isinstance(ocean_out, dict) else None
            if isinstance(_sst, np.ndarray) and _sst.shape == (12, n):
                _ice_source_t = _sst
            ice_fields = _ice.sea_ice_fields(
                _ice_source_t, water, ice_cfg,
                month_days=float(orbit.period_days) / 12.0,
                adjacency=ice_adjacency)
            if _ice_oc < _ice_ocean_passes - 1:
                ocean_out = _ocean.ocean_circulation_mesh(
                    mesh_obj, wind_out["u"], wind_out["v"], surf["t_sfc"], water,
                    height_m=height_cells, radius=radius_m, steps=steps_ocean,
                    salinity_ppt=_pl.SALINITY_DEFAULT_PPT,
                    e_minus_p_kgm2=e_minus_p,
                    flow_mask=ice_fields["flow_mask_annual"],
                    flow_mask_month=ice_fields["flow_mask_month"],
                    u_month=wind_out["u_month"],
                    v_month=wind_out["v_month"],
                    t_month=surf["t_month"])
    else:
        # Keep R2a behavior: disabled => zero ice, flow mask = water.
        ice_fields = _ice.sea_ice_fields(
            surf["t_month"], water, ice_cfg,
            month_days=float(orbit.period_days) / 12.0,
            adjacency=ice_adjacency)

    # 8. CLASSIFY
    _cl_done = _sub_done("classify")
    _t = _pst("classify")
    try:
        _cv = _load_sub_result("classify") if _cl_done else None
        if (isinstance(_cv, dict) and "cls" in _cv
                and "precip_month" in _cv):
            cls = _cv["cls"]
            precip_month = _cv["precip_month"]
        else:
            _precip_month_mm = moist.get("precip_mm_year_month")
            if (isinstance(_precip_month_mm, np.ndarray)
                    and _precip_month_mm.shape == (12, n)):
                precip_month = np.asarray(_precip_month_mm, dtype=float)
            else:
                precip_month = _classify.monthly_precip_climatology_cells(
                    moist["precip_mm_year"], surf["t_month"])
            cls = _classify.classify_mesh(
                mesh_obj, surf["t_month"], moist["precip_mm_year"],
                insol["monthly"], precip_month=precip_month)
            _save_sub_result("classify",
                             {"cls": cls, "precip_month": precip_month})
        _notify_layer_ready("classify", {
            **base_partial, "insolation": insol, "surface": surf,
            "temperature_c": t_current, "wind": wind_out,
            "wind_month": wind_month, "moisture": moist,
            "ocean": ocean_out, "classify": cls,
            "precip_month": precip_month})
        _pok("classify", _t)
    except Exception as _e:
        _pfail("classify", _e)
        raise

    # 9. WEATHER: weather_fields_mesh (T09) — модель + месячные/годовые поля.
    _wt_done = _sub_done("weather")
    _t = _pst("weather")
    try:
        _wv2 = _load_sub_result("weather") if _wt_done else None
        if isinstance(_wv2, dict) and "weather" in _wv2:
            weather_fields = _wv2["weather"]
        else:
            weather_fields = _weather.weather_fields_mesh(
                mesh_obj, water, surf, moist, seed,
                wind_month=wind_month, period_seconds=period_s,
                year_seconds=_weather.YEAR_S, pressure_pa=p0_pa,
                radius=radius_m, gravity=gravity,
                rng_algorithm=rng_algorithm)
            _save_sub_result("weather", {"weather": weather_fields})
        model = weather_fields["model"]
        _pok("weather", _t)
    except Exception as _e:
        _pfail("weather", _e)
        raise

    # ── диагностика ────────────────────────────────────────────────────────
    speed = np.hypot(wind_out["u"], wind_out["v"])
    groups = {letter: int(np.count_nonzero(cls["koppen"] >> 5 == code))
              for letter, code in _classify.KOPPEN_GROUPS.items()}
    biomes = {str(_classify.biome_name(int(biome_id))):
              int(np.count_nonzero(cls["biome_id"] == biome_id))
              for biome_id in np.unique(cls["biome_id"])}
    solver_wind = wind_out.get("solver") or {}
    solver_ocean = ocean_out.get("solver") or {}
    terrain_wind_diag = wind_out.get("terrainInfluence") or {}
    if not isinstance(terrain_wind_diag, dict):
        terrain_wind_diag = {}
    mesh_diag = {
        "schema": _mesh_mod.SCHEMA,
        "strategy": getattr(mesh_obj, "strategy", None),
        "freq": int(mesh_info["freq"]),
        "refineLevels": int(mesh_info["refineLevels"]),
        "refineThreshold": float(mesh_info["refineThreshold"]),
        "freqSource": mesh_info["freqSource"],
        "refineLevelsSource": mesh_info["refineLevelsSource"],
        "refineFromRaster": bool(mesh_info["refineFromRaster"]),
        "nCells": n,
        "nEdges": int(mesh_obj.n_edges),
        "radiusKm": float(params.planet_radius_km),
        "buildSeconds": float(mesh_info["buildSeconds"]),
        "validate": {
            "ok": bool(validate_report.get("ok")),
            "areaRelError": float(validate_report.get("area_rel_error",
                                                      0.0)),
            "neighborsMin": int(validate_report.get("neighbors_min", 0)),
            "neighborsMean": float(validate_report.get("neighbors_mean", 0.0)),
            "cellsLt3": int(validate_report.get("cells_lt3", 0)),
            "polygonsOk": bool(validate_report.get("polygons_ok", False)),
            "centersInside": bool(validate_report.get("centers_inside",
                                                      False)),
        },
    }
    moisture_diag = {
        "cflLimit": float(moist.get("cfl_limit", 0.0)),
        "cflMax": float(moist.get("cfl_max", 0.0)),
        "substeps": int(moist.get("substeps", 0)),
        "substepsTotal": int(moist.get("substeps_total", 0)),
        "budget": moist.get("budget"),
    }
    perf = {
        "meshBuildSeconds": float(mesh_info["buildSeconds"]),
        "stageSeconds": {k: round(float(v), 3)
                         for k, v in stage_seconds.items()},
        "totalSeconds": round(float(time.perf_counter() - t_total0), 3),
    }
    moist_sec = float(stage_seconds.get("moisture", 0.0))
    moist_per_step = (moist_sec / float(steps_moist)
                      if steps_moist > 0 else 0.0)
    budget_block = {
        "qT08_1": (
            "freq=64 adaptive refine_levels=2 + refine_from_raster: "
            "N~71k, moisture 20 steps 6.73 s (substeps_total=840, ~42 "
            "substeps/step) => ~1616 s for 4800 steps — exceeded budget; "
            "default pipeline density reduced to uniform base "
            "(refine_levels=0, N=40962, 4800 steps ~20 s); adaptive only "
            "explicit via mesh_refine_levels>0"),
        "moistureSteps": int(steps_moist),
        "moistureStageSeconds": round(moist_sec, 3),
        "moistureSecondsPerStep": round(moist_per_step, 5),
        "substepsTotal": int(moist.get("substeps_total", 0)),
        "cflMax": float(moist.get("cfl_max", 0.0)),
    }
    diagnostics = {
        "meshMode": POLYGON_MODE,
        "sourceGrid": [nx, ny],
        "albedoPasses": int(_pl.ALBEDO_PASSES),
        "steps": {
            "energyBalance": int(steps_eb),
            "moisture": int(steps_moist),
            "moistureDtS": float(_pl.MOISTURE_DT_S),
            "ocean": int(steps_ocean),
        },
        "constants": dict(config),
        "waterBalance": {
            "balanceRatio": float(moist["balance_ratio"]),
            "evapScale": float(moist["evap_scale"]),
        },
        "wind": {
            "clippedCells": int(wind_out["clipped_cells"]),
            "maxSpeedMS": round(float(speed.max()), 3),
            "solver": {
                "iterations": int(solver_wind.get("iterations", 0)),
                "relResidual": float(solver_wind.get("rel_residual", 0.0)),
                "converged": bool(solver_wind.get("converged", False)),
                "divRatio": float(solver_wind.get("div_ratio", 0.0)),
            },
            "monthlyClippedCells": [
                int(v) for v in np.asarray(
                    wind_out.get("clipped_cells_month", []), dtype=int)
            ],
            "terrain": {
                "applied": bool(terrain_wind_diag.get("applied", False)),
                "dragMean": float(terrain_wind_diag.get("dragMean", 1.0)),
                "blockedFraction": float(
                    terrain_wind_diag.get("blockedFraction", 0.0)),
                "maxDragFraction": float(
                    terrain_wind_diag.get("maxDragFraction", 0.0)),
                "clippedCells": int(
                    terrain_wind_diag.get("clippedCells", 0)),
                "divergencePreProjectionMax": float(
                    terrain_wind_diag.get("divergencePreProjectionMax", 0.0)),
                "divergenceProjectedMax": float(
                    terrain_wind_diag.get("divergenceProjectedMax", 0.0)),
                "divergenceAfterTerrainMax": float(
                    terrain_wind_diag.get("divergenceAfterTerrainMax", 0.0)),
                "divergenceRatio": float(
                    terrain_wind_diag.get("divergenceRatio", 0.0)),
                "landformClassApplied": bool(
                    terrain_wind_diag.get("landformClassApplied", False)),
            },
        },
        "ocean": {
            "currentKinds": {
                int(k): int(np.count_nonzero(
                    ocean_out["current_kind"] == k))
                for k in np.unique(ocean_out["current_kind"])
            },
            "solver": {
                "iterations": int(solver_ocean.get("iterations", 0)),
                "relResidual": float(solver_ocean.get("rel_residual", 0.0)),
                "converged": bool(solver_ocean.get("converged", False)),
                "divRatio": float(solver_ocean.get("div_ratio", 0.0)),
            },
        },
        "moisture": moisture_diag,
        "ebalance": {
            "belts": int(eff_belts),
            "beltsSource": belts_source,
        },
        "thermalEquatorLat": float(cls["thermal_equator_lat"]),
        "koppenGroups": groups,
        "biomes": biomes,
        "mesh": mesh_diag,
        "budget": budget_block,
        "cache": {
            "grid": [int(_pl.CACHE_GRID[0]), int(_pl.CACHE_GRID[1])],
            "projection": _weather.MESH_CACHE_PROJECTION,
            "artifactGrid": [72, 37],
        },
        "perf": perf,
        # R-1/F01: нативные выходы (mesh_map_report) компилируют поля Mesh в
        # артефакты/совместимые срезы; адаптер T11 (mesh_grid_compat) удалён.
        # На меше psi/zeta_tau не вычисляются и не подменяются phi: phi —
        # нативный потенциал Гельмгольца (provenance solver=helmholtz-phi),
        # psi_annual/zetaTau_annual в field/1 для mesh-источника отсутствуют
        # (null+provenance, решение КВУ d). Грид-путь не менялся.
        "compat": {
            "note": ("R-1: mesh-native phi (Helmholtz potential, solver=helmholtz-phi); "
                     "psi/zetaTau not computed on mesh and not aliased — "
                     "psi_annual/zetaTau_annual absent (null+provenance) in field/1 for mesh source"),
            "unsupported": ["wind.psi", "ocean.psi", "ocean.zetaTau"],
            "native": ["wind.phi", "ocean.phi"],
            "nativeProvenance": {"solver": "helmholtz-phi", "field": "phi"},
        },
        "seaIce": {
            "enabled": bool(ice_cfg.enabled),
            "albedoPasses": int(_ice_albedo_passes),
            "oceanPasses": int(_ice_ocean_passes),
            "iceFractionAnnualMax": float(np.max(ice_fields["ice_fraction_annual"])) if ice_fields else 0.0,
            "iceThicknessAnnualMaxM": float(np.max(ice_fields["ice_thickness_annual"])) if ice_fields else 0.0,
            "bridgeMaskAnnualCount": int(np.count_nonzero(ice_fields["ice_bridge_mask_annual"])) if ice_fields else 0,
            "flowMaskAnnualCount": int(np.count_nonzero(ice_fields["flow_mask_annual"])) if ice_fields else 0,
        },
    }

    # W-LF4: перенос class/mask на Mesh и рельефный проход mesh wind.
    _class_cells = landform_fields.get("landform_class")
    _class_counts: dict[str, int] = {}
    if _class_cells is not None:
        _values, _counts = np.unique(
            np.asarray(_class_cells, dtype=np.int64), return_counts=True)
        _class_counts = {str(int(value)): int(count)
                         for value, count in zip(_values, _counts)}
    _masks = landform_fields.get("masks") or {}
    diagnostics["landforms"] = {
        "meshClassCounts": _class_counts,
        "meshClassFraction": {
            code: float(count) / float(n)
            for code, count in _class_counts.items()},
        "maskFractions": {
            name: float(np.mean(mask))
            for name, mask in _masks.items() if bool(np.any(mask))},
        "sampling": {"height": "bilinear", "slope": "mesh-gradient",
                     "class": "nearest"},
        "terrainInfluence": {
            "applied": bool(terrain_wind_diag.get("applied", False)),
            "dragMean": float(terrain_wind_diag.get("dragMean", 1.0)),
            "blockedFraction": float(
                terrain_wind_diag.get("blockedFraction", 0.0)),
            "maxDragFraction": float(
                terrain_wind_diag.get("maxDragFraction", 0.0)),
        },
    }

    orbit_payload = {
        "eccentricity": float(orbit.eccentricity),
        "obliquityDeg": float(orbit.obliquity_deg),
        "perihelionLongitudeDeg": float(orbit.perihelion_longitude_deg),
        "periodDays": float(orbit.period_days),
        "months": 12,
        "monthBoundariesDays": [float(x) for x in orbit.month_boundaries_days()],
        "monthWeights": [float(x) for x in orbit.month_weights()],
        "solarConstantWm2": float(orbit.solar_constant_wm2),
        "timeWeighted": True,
    }
    diagnostics["orbit"] = orbit_payload

    climate_out: dict[str, Any] = {"orbit": orbit_payload}
    climate_out["ice"] = ice_fields

    out = {
        "version": MESH_PIPELINE_VERSION,
        "mesh_mode": POLYGON_MODE,
        "grid": [int(nx), int(ny)],
        "config": config,
        "diagnostics": diagnostics,
        "climate": climate_out,
        "mesh": mesh_obj,
        "n_cells": n,
        "n_edges": int(mesh_obj.n_edges),
        "lat": lat,
        "lon": lon,
        "height_m": height_cells,
        "is_water": water,
        "landform_class": landform_fields.get("landform_class"),
        "landform_masks": landform_fields.get("masks"),
        "landform_id": landform_fields.get("landform_id"),
        "insolation": insol,
        "temperature_c": t_current,
        "surface": surf,
        "wind": wind_out,
        "wind_month": wind_month,
        "flux": wind_out["flux"],
        "flux_month": wind_out["flux_month"],
        "moisture": moist,
        "ocean": ocean_out,
        "classify": cls,
        "precip_month": precip_month,
        "weather": weather_fields,
        "weather_model": model,
    }
    return out


# ── T12: нативные выходы и компиляция для совместимых потребителей ──────────


def _project_array(arr: Any, ids: np.ndarray, n: int) -> Any:
    a = np.asarray(arr)
    if a.ndim == 0:
        return a.item()
    if a.ndim == 1 and a.shape[0] == n:
        return a[ids]
    if a.ndim == 2 and a.shape[1] == n:
        return a[:, ids]
    return arr


def mesh_map_report(mesh_out: dict, params=None) -> dict:
    """T12: компилятор выходов polygon-конвейера `Mesh` в два вида.

    Возврат — `{"report_view": dict, "mesh_view": dict}`:

    * `mesh_view` — **нативные** поля по ячейкам для слоёв контракта
      `planet.climate-map/1` (`write_climate_polygons` → регионы Mesh;
      `climate-points.json` — обязательная grid-форма `planet.climate-points/1`,
      `climate-points-mesh.json` — опциональная mesh-форма с `cell_index`):
      `mesh_mode == "polygon"`, `mesh` (объект `Mesh`), `classify` (`koppen`,
      `biome_id`, `aridity` `(N,)`), `moisture` (`precip_mm_year` `(N,)`),
      `is_water` `(N,)`, `surface` (`t_sfc`, `t_month`), `insolation`, `wind`,
      `point`: данные для mesh-таблицы точек;
    * `report_view` — срезы на **сетке источника** `nx×ny` (явная проекция
      nearest-center `weather.project_mesh_field_to_grid`): нужны
      `artifacts` (канон 72×37 SW-0034), `state_export` (`planet.state/1`),
      `field_export` (`planet.field/1`) и `cache.pkl` — их контракты остаются
      растровыми; `mesh_map = True` (флаг компилятора), `mesh_mode =
      "polygon"`, `diagnostics` и `config` — как у mesh-выхода.

    Отличия от адаптера T11 (`mesh_grid_compat`, удалён):
    - нет `compat.placeholders`: `psi`/`zetaTau` не подменяются заглушками;
      нативный mesh-потенциал Гельмгольца — `phi` (solver=`helmholtz-phi`,
      provenance в `diagnostics.compat.nativeProvenance`); `psi` и `zeta_tau`
      на mesh-выходе не вычисляются и отсутствуют (R-1; `field_export`
      пропускает `wind.psi_annual`/`currents.psi_annual`/`currents.zetaTau_annual`
      по unavailable+reason до прямого чтения ключа);
    - `diagnostics.compat` — `{"unsupported": [...], "native": [...], "nativeProvenance": {...}}`;
    - `nx/ny` — сетка источника `params.grid` (или `mesh_out["grid"]`).

    Геометрия меша и сам `mesh_out` не изменяются.
    """
    if not isinstance(mesh_out, dict) or mesh_out.get("mesh_mode") != POLYGON_MODE:
        raise ValueError(
            "mesh_map_report: ожидается выход mesh-конвейера (mesh_mode='polygon')")
    mesh_obj = mesh_out["mesh"]
    if params is not None:
        nx, ny = int(params.grid[0]), int(params.grid[1])
    else:
        g = mesh_out.get("grid") or [360, 180]
        nx, ny = int(g[0]), int(g[1])
    lat_c = _lat_centers(ny)
    lon_c = _lon_centers(nx)
    n = int(mesh_out["n_cells"])
    ids = _weather.project_mesh_field_to_grid(
        mesh_obj, np.arange(n, dtype=np.int64), lat_c, lon_c)

    def proj(value: Any) -> Any:
        return _project_array(value, ids, n)

    def proj_map(mapping: Mapping[str, Any]) -> dict:
        out = {}
        for key, value in mapping.items():
            if isinstance(value, np.ndarray):
                if value.ndim == 0:
                    out[key] = value.item()
                elif ((value.ndim == 1 and value.shape[0] == n)
                        or (value.ndim == 2 and value.shape[1] == n)):
                    out[key] = proj(value)
                else:
                    out[key] = value
            elif isinstance(value, (int, float, bool, np.integer, np.floating)):
                out[key] = value
            else:
                out[key] = value
        return out

    surface_out = proj_map(mesh_out["surface"])
    moisture_out = proj_map(mesh_out["moisture"])
    wind_out = proj_map(mesh_out["wind"])
    # R-1: нативный потенциал Гельмгольца на mesh — `phi` (см. wind.py);
    # `psi` на mesh-выходе отсутствует (не алиасится), export пропускает его.
    ocean_out = proj_map(mesh_out["ocean"])
    cls_out = proj_map(mesh_out["classify"])
    wind_month = mesh_out["wind_month"]
    precip_month = proj(mesh_out["precip_month"])
    diagnostics = mesh_out["diagnostics"]
    # R3: проброс report-полей орбиты и морского льда в скомпилированный
    # report_view (его получают state_export/field_export/export-only).
    # Поля проецируются nearest-center на сетку источника и переформовываются
    # в grid-форму контрактов planet.sea-ice/1: (12, ny, nx)/(ny, nx).
    _climate_raw = (mesh_out.get("climate")
                    if isinstance(mesh_out.get("climate"), dict) else {})
    _orbit_view = _climate_raw.get("orbit")
    _ice_view = _climate_raw.get("ice")
    _ice_grid: dict[str, Any] | None = None
    if isinstance(_ice_view, dict) and _ice_view:
        _ice_grid = {}
        for _key, _value in _ice_view.items():
            if isinstance(_value, np.ndarray):
                if _value.ndim == 1 and _value.shape[0] == n:
                    _ice_grid[_key] = proj(_value).reshape(ny, nx)
                elif _value.ndim == 2 and _value.shape[1] == n:
                    _ice_grid[_key] = proj(_value).reshape(_value.shape[0], ny, nx)
                else:
                    _ice_grid[_key] = _value
            else:
                _ice_grid[_key] = _value
    report_view = {
        "version": mesh_out.get("version", 1),
        "mesh_mode": POLYGON_MODE,
        "mesh_map": True,
        "climate_map": {
            "schema": "planet.climate-map/1",
            "mode": "polygon",
            "layers": ["koppen", "biomes", "precipitation-annual",
                       "temperature-annual"],
            "points": {"file": "maps/climate/climate-points.json",
                       "schema": "planet.climate-points/1",
                       "mode": "grid", "lookup": "nearest-center",
                       "optionalMeshPoints": "maps/climate/climate-points-mesh.json"},
            "overlays": ["temperature.annual", "climate.koppen",
                         "climate.biomes", "climate.precipitation"],
            "regionBasis": "regions.build_regions (Mesh graph, cell polygons)",
        },
        "config": dict(mesh_out["config"]),
        "diagnostics": diagnostics,
        **({"orbit": _orbit_view} if isinstance(_orbit_view, dict) else {}),
        **({"ice": _ice_grid} if _ice_grid else {}),
        "grid": [int(nx), int(ny)],
        "lat": lat_c,
        "lon": lon_c,
        "nx": nx,
        "ny": ny,
        "height_m": proj(mesh_out["height_m"]),
        "is_water": proj(mesh_out["is_water"]).astype(bool),
        "insolation": {
            "annual": proj(mesh_out["insolation"]["annual"]),
            "monthly": proj(mesh_out["insolation"]["monthly"]),
        },
        "temperature_c": proj(mesh_out["temperature_c"]),
        "surface": surface_out,
        "wind": wind_out,
        "wind_month": (proj(wind_month[0]), proj(wind_month[1])),
        "moisture": moisture_out,
        "ocean": ocean_out,
        "classify": cls_out,
        "precip_month": precip_month,
        "weather_model": mesh_out["weather_model"],
    }
    # mesh_view: нативные поля по ячейкам (для регионов/таблицы точек).
    mesh_view = {
        "mesh_mode": POLYGON_MODE,
        "mesh": mesh_obj,
        "n_cells": n,
        "is_water": mesh_out["is_water"],
        "classify": mesh_out["classify"],
        "moisture": mesh_out["moisture"],
        "surface": mesh_out["surface"],
        "insolation": mesh_out["insolation"],
        "wind": mesh_out["wind"],
        "precip_month": mesh_out["precip_month"],
        "config": mesh_out["config"],
        "diagnostics": diagnostics,
    }
    return {"report_view": report_view, "mesh_view": mesh_view}
