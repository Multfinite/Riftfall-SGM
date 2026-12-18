"""Сборка климатического конвейера §7.10 в один прогон (CLIMATE-07).

Порядок стадий — таблица §7.10:

```text
INSOLATION → ALBEDO → ENERGY_BALANCE → SURFACE_CORRECTIONS → WIND
           → MOISTURE → OCEAN → CLASSIFY → WEATHER
```

Альбедо — 2 фиксированных прохода (`ALBEDO_PASSES = 2`, решение владельца,
07.12.2026): первый — без льда (T-затравка +50 °C, вес льда ≈ 0) с
облачностью `albedo.DEFAULT_CLOUDINESS` = 0,5 [А §7.2]; между проходами
облачность обновляется по выходу MOISTURE от текущей температуры
(«облачность из прошлой итерации», §7.2); итоговая температура — второго
прохода. Итераций «до сходимости» нет (§8.4): число проходов и шагов
фиксировано.

## Параметры орбиты и сезонов

Орбита берётся только из `params` через `OrbitConfig.from_params`
(`orbit_eccentricity`, `orbit_perihelion_longitude_deg`, `orbit_period_days`,
`rotation_axis_tilt_deg`, звёздные `star_luminosity_lsun`/`star_distance_au`/
`s0_scale`); скрытых орбитальных констант в расчётном пути нет. Месячная
температура выводится из месячного форсинга и теплоёмкостей
(`heat_capacity_ocean_j_m2_k`, `heat_capacity_land_j_m2_k`,
`transport_b_w_m2_k`) сезонной надстройкой EBM; `a_season` — только
диагностика. Земные дефолты [Г] остаются для величин, которых нет в
`PlanetParams` (парниковый форсинг, давление, гравитация, солёность), они
зафиксированы ниже.

## Решения интеграции [Г]

1. Маска воды — `hydro.ocean_mask` (крупнейшая связная область ниже уровня
   моря 0 м) плюс ячейки озёр гидрологии: климату важно «вода/не вода», а
   изолированная впадина с озером — вода.
2. Месячный P для CLASSIFY — `classify.monthly_precip_climatology`:
   годовая сумма по весам e_s(T_month) (Клаузиус–Клапейрон) с минимальным
   весом и перенормировкой — «доля месяца с корректировкой» [А владельца];
   решение совпадает с [Г]10 стадии CLASSIFY.
3. Месячные ветра — `wind.thermal_wind` по каждому месячному срезу T
   (`wind_month`), тот же путь, что дефолт `build_weather_model`; нужны
   муссону (§7.5.6) и месячной интерполяции погоды (§7.9.7).
4. E − P в OCEAN: солёность подключается (решение 5 [Г] стадии OCEAN
   обещало это при интеграции): вход `e_minus_p_kgm2` — накопленный за
   прогон MOISTURE дисбаланс, `(evap − precip)·(прогон/год)`, кг/м².
5. Ретроградность: стадия WIND знака не знает; при
   `params.rotation_retrograde` конвейер меняет знак u/v (годовых и
   месячных) после стадии [Г]; `wind_kind` стадии при этом не
   перевычисляется и в канонические артефакты не входит.
6. Кэш климата: поля, нужные архивному превью для сборки `WeatherModel`,
   пересэмплируются на сетку 1° (`CACHE_GRID = 360×180`, билинейно для
   float, ближайшим соседом для u8) и пишутся float32 — полная сетка
   1440×720 в float64 дала бы сотни мегабайт на поле, а превью достаточно
   1° [Г].

Все функции чистые относительно входов; глобального состояния нет; число
шагов и проходов фиксировано (§8).
"""

from __future__ import annotations

import os
from typing import Any

import numpy as np

from .. import hydro
from ..orbit import OrbitConfig
from . import albedo as _albedo
from . import classify as _classify
from . import ebalance as _ebalance
from . import ice as _ice
from . import insolation as _insolation
from . import moisture as _moisture
from . import ocean as _ocean
from . import surface as _surface
from . import weather as _weather
from . import wind as _wind

# ── параметры конвейера ─────────────────────────────────────────────────────
ALBEDO_PASSES = 2              # фиксированные проходы альбедо [А владельца]
STEPS_ENERGY_BALANCE = _ebalance.DEFAULT_STEPS      # 600 (§4)
# MOISTURE: 400 шагов §4 при Δt = 6 ч дают те же 100 суток, но на реальном
# ветре (|V| до 25 м/с) явная схема расходится: Δt/τ_c = 3,6 > 1 даёт
# период-2 цикл с ростом амплитуды ×2,6 за пару шагов, отрицательные
# выбросы W проходят через clamp(0, W_max), а нормировка массы §7.6.9
# «восстанавливает» отрицательную массу — W уходит в 1e100 за 400 шагов
# (замерено на сиде 0x5eed, сетка 96×48). Интеграция фиксирует Δt = 1800 с
# с ×4800 шагов: те же 100 суток, суммарный коэффициент обратной связи
# Δt·(1/τ_c + 1/τ_conv + 1/τ_evap) ≈ 0,43 < 1 — монотонность [Г]. Сдвиг
# стационара при уменьшении Δt замерен автором стадии (докстринг
# moisture.py, решение 1): до ~11 % в наветренных тени, ≤1 % зонально.
MOISTURE_DT_S = 1800.0
STEPS_MOISTURE = 4800          # 4800·1800 с = 400·21600 с (§4, 100 суток)
STEPS_OCEAN = _ocean.STEPS_DEFAULT                  # 300 (§4)
# Константы / дефолты модели.
# SOLAR_CONSTANT_WM2 — солнечная постоянная на 1 AU (физическая константа источника),
# не "жёсткий S0 модели": реальный S0 вычисляется из luminosity/distance/s0Scale (D0-2).
SOLAR_CONSTANT_WM2 = 1361.0
GREENHOUSE_DEFAULT_WM2 = 0.0
PRESSURE_DEFAULT_PA = _moisture.PRESSURE_DEFAULT   # 101325 Pa (fallback)
GRAVITY_DEFAULT_MS2 = _wind.GRAVITY_DEFAULT        # 9.81 m/s^2 (fallback)
SALINITY_DEFAULT_PPT = _ocean.SALINITY_REF_PPT     # 35 ppt
LAND_ALBEDO_DEFAULT = _albedo.ALBEDO_LAND_DEFAULT  # 0.16 (legacy fallback)
TIDAL_PHI0_DEG = 0.0   # подсолнечная точка приливного замка: координата, φ=0 [Г]
TIDAL_LAM0_DEG = 0.0

# Сетка кэша климата для архивного превью [Г]: 1°, float32.
CACHE_GRID = (360, 180)        # (cnx, cny)

PIPELINE_VERSION = 1


def _lat_centers(ny: int) -> np.ndarray:
    """Широты центров строк: 90° − (j+0,5)·180°/ny, строка 0 — север."""
    return 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny


def _lon_centers(nx: int) -> np.ndarray:
    """Долготы центров столбцов: −180° + (i+0,5)·360°/nx."""
    return -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx


def _cells_from_nodes(nodes: np.ndarray) -> np.ndarray:
    """Поле центров ячеек (ny, nx) из узлового поля (ny+1, nx+1) [Г].

    Высота ячейки — среднее четырёх окружающих узлов; долгота замкнута
    (столбец nx+1 совпадает с нулевым), у полюсов узловая строка одна.
    """
    nodes = np.asarray(nodes, dtype=float)
    core = nodes[:-1, :-1]
    nxt = nodes[:-1, 1:]
    low = nodes[1:, :-1]
    low_nxt = nodes[1:, 1:]
    return 0.25 * (core + nxt + low + low_nxt)


def cell_heights(field, nx: int, ny: int) -> np.ndarray:
    """Высоты в центрах ячеек (ny, nx) из входа генератора [Г].

    `field` генератора — узловая сетка (ny+1)×(nx+1): узел j — широта
    90° − 180°·j/ny. Климатические стадии работают на центрах ячеек, как
    инсоляция/wind/moisture; узлы пересэмплируются средним четырёх узлов.
    Поле уже центров ячеек (ny, nx) проходит как есть (тесты конвейера).
    """
    nodes = np.asarray(field, dtype=float)
    if nodes.shape == (ny + 1, nx + 1):
        return _cells_from_nodes(nodes)
    if nodes.shape == (ny, nx):
        return nodes
    raise ValueError(f"field: форма {nodes.shape} не совпадает ни с узловой "
                     f"({ny + 1}, {nx + 1}), ни с клеточной ({ny}, {nx})")


def water_mask(field, nx: int, ny: int, lakes=None) -> np.ndarray:
    """Маска воды: океан (крупнейшая связная область ≤ уровня моря) + озёра [Г]."""
    ocean = np.asarray(hydro.ocean_mask(field, nx, ny, sea_level=0.0),
                       dtype=bool)
    if lakes:
        for lake in lakes:
            for ci, cj in lake.get("cells", []):
                ocean[cj, ci] = True
    return ocean


def _insolation_fields_orbit(lat: np.ndarray, lon: np.ndarray,
                             orbit: OrbitConfig, tidal_lock: bool) -> dict:
    """Стадия INSOLATION на орбитальной конфигурации: годовой + месячный S̄.

    Без приливного захвата месяцы время-взвешенные (`OrbitConfig.monthly_mean_flux`,
    e/ε/ϖ и Кеплер), зональный расчёт `(12, ny)` транслируется по долготе;
    при `tidal_lock` — прежняя семантика `tidal_locked_grid` (12 одинаковых
    срезов) с `S0 = orbit.solar_constant_wm2`. Возврат — `{"annual", "monthly"}`
    с формами `(ny, nx)` и `(12, ny, nx)`.
    """
    if tidal_lock:
        annual = _insolation.tidal_locked_grid(
            lat, lon, TIDAL_PHI0_DEG, TIDAL_LAM0_DEG,
            s0=orbit.solar_constant_wm2)
        monthly = np.repeat(annual[None, :, :], 12, axis=0)  # [Г]: нет по сезонам
    else:
        zonal = orbit.monthly_mean_flux(lat, samples_per_month=8)  # (12, ny)
        monthly = np.broadcast_to(
            zonal[:, :, None], (12, lat.size, lon.size)).copy()
        annual = monthly.mean(axis=0)
    return {"annual": np.asarray(annual, dtype=float),
            "monthly": np.asarray(monthly, dtype=float)}


def _orbit_diagnostics(orbit: OrbitConfig) -> dict:
    """Поля контракта `planet.orbit/1` (JSON-совместимый словарь)."""
    return {
        "eccentricity": float(orbit.eccentricity),
        "obliquityDeg": float(orbit.obliquity_deg),
        "perihelionLongitudeDeg": float(orbit.perihelion_longitude_deg),
        "periodDays": float(orbit.period_days),
        "months": 12,
        "monthBoundariesDays": [float(d) for d in orbit.month_boundaries_days()],
        "monthWeights": [float(w) for w in orbit.month_weights()],
        "solarConstantWm2": float(orbit.solar_constant_wm2),
        "timeWeighted": True,
    }


def _chain_to_cloudiness(temperature_c: np.ndarray, height_m: np.ndarray,
                         water: np.ndarray, lat: np.ndarray,
                         radius_m: float, period_s: float,
                         gravity: float, *,
                         pressure_pa: float = PRESSURE_DEFAULT_PA,
                         moisture_checkpoint_every: int = 0,
                         moisture_step_callback=None,
                         moisture_start_step: int = 0,
                         moisture_initial_state: dict | None = None) -> tuple:
    """Цепочка SURFACE→WIND→MOISTURE от текущей T EBM: облачность итерации.

    Используется в первом albedo-проходе для получения cloudiness
    (обратная связь §7.2, «облачность из прошлой итерации»). Полный
    прогон moisture здесь обязателен для численной идентичности 7276cb6.
    """
    surf = _surface.surface_corrections(temperature_c, height_m, water, lat,
                                        radius=radius_m)
    wind_out = _wind.thermal_wind(surf["t_sfc"], water, lat, radius=radius_m,
                                  period_seconds=period_s, gravity=gravity)
    _t_limit_c = 100.0 if pressure_pa >= 90000.0 else 60.0
    _t_moist = np.minimum(np.asarray(surf["t_sfc"], dtype=float), _t_limit_c)
    moist = _moisture.moisture_budget(
        wind_out["u"], wind_out["v"], _t_moist, height_m, water, lat,
        pressure_pa=pressure_pa, gravity=gravity, radius=radius_m,
        steps=STEPS_MOISTURE, dt_seconds=MOISTURE_DT_S,
        checkpoint_every=moisture_checkpoint_every,
        step_callback=moisture_step_callback,
        start_step=moisture_start_step,
        initial_state=moisture_initial_state)
    return surf, wind_out, moist


def run_pipeline(params, field, seed: int, rng_algorithm: str = "pcg32",
                 lakes=None, *, reporter=None, checkpoint=None,
                 checkpoint_path=None, inputs_digest=None,
                 checkpoint_every: int = 0,
                 on_layer_ready=None,
                 mesh_mode: str = "grid",
                 mesh=None,
                 mesh_freq: int | None = None,
                 freq: int | None = None,
                 mesh_refine_levels: int | None = None,
                 mesh_refine_threshold: float | None = None,
                 steps_moisture: int | None = None,
                 steps_energy_balance: int | None = None,
                 steps_ocean: int | None = None,
                 steps: dict | int | None = None) -> dict:
    """Полный климатический конвейер §7.10 на сетке `params.grid` или `Mesh`.

    Вход: `params` — `PlanetParams`; `field` — поле высот генератора,
    узловая сетка (ny+1)×(nx+1) или центры ячеек (ny, nx), строка 0 —
    север, м; `seed` — сид планеты (WEATHER); `rng_algorithm`
    — алгоритм ГСЧ репо (§8.6); `lakes` — список озёр гидрологии
    (`build_water_svg`) для маски воды, None — только океан.

    `mesh_mode`:
    - `"grid"` (по умолчанию для прямого API — совместимость с растровыми
      тестами/конвейером) — старый путь на регулярной сетке;
    - `"polygon"` (T11) — все 9 стадий на полигональной сетке `Mesh`, см.
      `planetgen.climate.mesh_pipeline.run_pipeline_mesh`; параметры
      `mesh`/`mesh_freq`/`mesh_refine_levels`/`mesh_refine_threshold` и
      `steps_moisture`/`steps_energy_balance`/`steps_ocean`/`steps`
      действуют только в этом режиме.

    Выход — словарь стадий и диагностики (см. ключи ниже); канонические
    артефакты из него пишет `climate.artifacts.write_pipeline_artifacts`.
    """
    mode = str(mesh_mode).strip().lower()
    if mode == "polygon":
        from . import mesh_pipeline as _mesh_pipeline
        if mesh_freq is None and freq is not None:
            mesh_freq = freq
        return _mesh_pipeline.run_pipeline_mesh(
            params, field, seed, rng_algorithm=rng_algorithm, lakes=lakes,
            reporter=reporter, checkpoint=checkpoint,
            checkpoint_path=checkpoint_path, inputs_digest=inputs_digest,
            checkpoint_every=checkpoint_every, on_layer_ready=on_layer_ready,
            mesh=mesh, mesh_freq=mesh_freq,
            mesh_refine_levels=mesh_refine_levels,
            mesh_refine_threshold=mesh_refine_threshold,
            steps_moisture=steps_moisture,
            steps_energy_balance=steps_energy_balance,
            steps_ocean=steps_ocean, steps=steps)
    if mode != "grid":
        raise ValueError(
            f"mesh_mode={mesh_mode!r}: ожидается 'grid' или 'polygon'")

    import time as _time
    from ..checkpoint import (
        mark_stage_done as _ck_done,
        mark_stage_running as _ck_run,
        mark_stage_failed as _ck_fail,
        save_checkpoint as _ck_save,
        mark_sub_checkpoint as _ck_sub,
        save_sub_checkpoint_state as _ck_save_state,
        load_sub_checkpoint_state as _ck_load_state,
        sub_checkpoint_path as _ck_sub_path,
        should_run_stage as _ck_should_run,
    )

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
                _ck_run(checkpoint, f"climate.{name}", inputs_digest=inputs_digest, steps=steps)
                _ck_save(checkpoint_path, checkpoint)
            except Exception:
                pass
        return _time.monotonic()

    def _pok(name, t0):
        dt = round(_time.monotonic() - t0, 3)
        if reporter is not None:
            try:
                reporter.stage_done(f"climate.{name}", seconds=dt)
            except Exception:
                pass
        if checkpoint is not None and checkpoint_path is not None:
            try:
                _ck_done(checkpoint, f"climate.{name}", inputs_digest=inputs_digest, seconds=dt)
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
                _ck_fail(checkpoint, f"climate.{name}", error=str(err), inputs_digest=inputs_digest)
                _ck_save(checkpoint_path, checkpoint)
            except Exception:
                pass

    def _step_cb(stage_name: str):
        def _cb(step, steps, state=None):
            step_i = int(step)
            steps_i = int(steps)
            if reporter is not None:
                try:
                    reporter.stage_step(f"climate.{stage_name}", step=step_i, steps=steps_i)
                except Exception:
                    pass
            if checkpoint is not None and checkpoint_path is not None:
                try:
                    from pathlib import Path as _Path
                    import numpy as _np
                    base = _Path(checkpoint_path).parent
                    arrays = {}
                    if isinstance(state, dict):
                        for k, v in state.items():
                            if isinstance(v, _np.ndarray):
                                arrays[k] = v
                            elif isinstance(v, (int, float, _np.integer, _np.floating)):
                                arrays[k] = v
                    if arrays:
                        st_path = _ck_sub_path(base, f"climate.{stage_name}", step_i, ext=".npz")
                        _ck_save_state(st_path, arrays, fmt="npz")
                    else:
                        st_path = base / "checkpoint" / f"climate.{stage_name}.step{step_i}.json"
                        _ck_save_state(st_path, {"step": step_i, "steps": steps_i}, fmt="json")
                    _ck_sub(checkpoint, f"climate.{stage_name}", step=step_i, steps=steps_i,
                            state_file=str(st_path), inputs_digest=inputs_digest)
                    _ck_save(checkpoint_path, checkpoint)
                except Exception:
                    pass
        return _cb

    def _resume_sub(stage_name: str, expected_steps: int):
        """Return (start_step, initial_state) for partial step-resume, or (0, None)."""
        if checkpoint is None or not inputs_digest:
            return 0, None
        st = (checkpoint.get("stages") or {}).get(f"climate.{stage_name}") or {}
        # Resume only an interrupted (running) stage with matching digest.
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
        from ..checkpoint import save_stage_artifact as _save_art
        base = _Path(checkpoint_path).parent
        try:
            return str(_save_art(base, _sub_artifact_name(stage_name), payload, inputs_digest=inputs_digest))
        except Exception:
            return None

    def _load_sub_result(stage_name: str):
        if checkpoint_path is None or not inputs_digest:
            return None
        from pathlib import Path as _Path
        from ..checkpoint import load_stage_artifact as _load_art
        base = _Path(checkpoint_path).parent
        return _load_art(base, _sub_artifact_name(stage_name), inputs_digest=inputs_digest)

    def _sub_done(stage_name: str) -> bool:
        if checkpoint is None or not inputs_digest:
            return False
        st = (checkpoint.get("stages") or {}).get(f"climate.{stage_name}") or {}
        return st.get("status") == "done" and st.get("inputsDigest") == inputs_digest



    nx, ny = params.grid
    height = cell_heights(field, nx, ny)
    if not np.all(np.isfinite(height)):
        raise ValueError("field: содержит NaN/inf")
    lat = _lat_centers(ny)
    lon = _lon_centers(nx)
    water = water_mask(field, nx, ny, lakes)
    radius_m = params.planet_radius_km * 1000.0
    tilt = float(params.rotation_axis_tilt_deg)
    orbit = OrbitConfig.from_params(params)
    period_s = float(params.rotation_period_seconds)
    gravity = float(getattr(params, 'gravity_m_s2', GRAVITY_DEFAULT_MS2))
    p0_pa = float(getattr(params, 'p0_hpa', PRESSURE_DEFAULT_PA / 100.0)) * 100.0
    ocean_albedo = float(getattr(params, 'ocean_albedo', _albedo.ALBEDO_OCEAN))
    land_albedo = float(getattr(params, 'land_albedo', _albedo.ALBEDO_LAND_DEFAULT))
    ice_albedo = float(getattr(params, 'ice_albedo', _albedo.ALBEDO_ICE))
    cloudiness_default = float(getattr(params, 'cloudiness_default', _albedo.DEFAULT_CLOUDINESS))
    moisture_prepass_mode = str(os.environ.get('PLANETGEN_MOISTURE_PREPASS', 'full')).lower().strip()
    if moisture_prepass_mode not in ('full', 'fast', 'skip'):
        moisture_prepass_mode = 'full'
    transport_d = float(getattr(params, 'transport_d_w_m2_k', 1.1e13 / max(radius_m * radius_m, 1.0)))
    transport_b = float(getattr(params, 'transport_b_w_m2_k', _ebalance.B_CONSTANT))
    greenhouse_forcing = float(getattr(params, 'greenhouse_forcing_w_m2', GREENHOUSE_DEFAULT_WM2))
    s0_scale = float(getattr(params, 's0_scale', 1.0))
    s0_wm2 = float(orbit.solar_constant_wm2)
    s0_source = "solar_constant_wm2 * star_luminosity_lsun / star_distance_au^2 * s0_scale"

    # 1. INSOLATION: годовое + 12 месячных S̄ (§7.1).
    _t = _pst("insolation")
    try:
        _ins = _load_sub_result("insolation") if _sub_done("insolation") else None
        if isinstance(_ins, dict) and "annual" in _ins:
            insol = _ins
        else:
            insol = _insolation_fields_orbit(
                lat, lon, orbit, bool(params.rotation_tidal_lock))
            _save_sub_result("insolation", insol)
        _notify_layer_ready("insolation", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                           "insolation": insol})
        _pok("insolation", _t)
    except Exception as _e:
        _pfail("insolation", _e)
        raise

    # 2–3. ALBEDO × ALBEDO_PASSES + ENERGY_BALANCE (§7.2, §7.3).
    # Первый проход — без льда: T-затравка +50 °C даёт вес льда ≈ 0 [Г].
    # Между проходами облачность обновляется по выходу MOISTURE от текущей
    # температуры (обратная связь §7.2). Для численной идентичности 7276cb6
    # prepass moisture выполняется полностью (2 полных moisture-прогона).
    _t = _pst("albedo_ebalance", steps=ALBEDO_PASSES)
    try:
        _ab = _load_sub_result("albedo_ebalance") if _sub_done("albedo_ebalance") else None
        if isinstance(_ab, dict) and "t_current" in _ab:
            t_current = _ab["t_current"]
            chain = _ab.get("chain")
        else:
            t_current = np.full((ny, nx), 50.0)
            chain = None
            # if moisture_prepass already done, preload its result for the chain
            if _sub_done("moisture_prepass"):
                _mp = _load_sub_result("moisture_prepass")
                if isinstance(_mp, dict) and "chain" in _mp:
                    chain = _mp["chain"]
            for _pass in range(ALBEDO_PASSES):
                cloudiness = (cloudiness_default if chain is None
                              else chain[2]["cloudiness"])
                alpha = _albedo.albedo_grid(t_current, water,
                                            land_albedo=land_albedo,
                                            cloudiness=cloudiness, smooth=True,
                                            ocean_albedo=ocean_albedo,
                                            ice_albedo=ice_albedo)
                _eb_stage = f"energy_balance_pass{_pass + 1}"
                _eb_start, _eb_state = _resume_sub(_eb_stage, STEPS_ENERGY_BALANCE)
                t_current = _ebalance.energy_balance(
                    insol["annual"], alpha, water, lat, radius=radius_m,
                    greenhouse_forcing=greenhouse_forcing,
                    steps=STEPS_ENERGY_BALANCE,
                    checkpoint_every=checkpoint_every,
                    step_callback=_step_cb(_eb_stage) if checkpoint_every > 0 else None,
                    transport_b_w_m2_k=transport_b,
                    transport_d_w_m2_k=transport_d,
                    start_step=_eb_start,
                    initial_state=_eb_state)
                if reporter is not None:
                    try:
                        reporter.stage_step("climate.albedo_ebalance", step=_pass + 1, steps=ALBEDO_PASSES)
                    except Exception:
                        pass
                # rerun moisture prepass only when not already done
                if _pass < ALBEDO_PASSES - 1:
                    _t_pre = _pst("moisture_prepass", steps=STEPS_MOISTURE)
                    try:
                        if moisture_prepass_mode in ('fast', 'skip'):
                            # Explicit opt-in: skip expensive prepass, keep constant cloudiness.
                            # NOT bit-identical to full mode; recorded in report provenance.
                            chain = None
                            _save_sub_result("moisture_prepass", {"chain": chain, "mode": moisture_prepass_mode})
                            _pok("moisture_prepass", _t_pre)
                        else:
                            _mp_cached = _load_sub_result("moisture_prepass") if _sub_done("moisture_prepass") else None
                            if isinstance(_mp_cached, dict) and "chain" in _mp_cached:
                                chain = _mp_cached["chain"]
                            else:
                                _mp_start, _mp_state = _resume_sub("moisture_prepass", STEPS_MOISTURE)
                                chain = _chain_to_cloudiness(
                                    t_current, height, water, lat,
                                    radius_m, period_s, gravity,
                                    pressure_pa=p0_pa,
                                    moisture_checkpoint_every=checkpoint_every,
                                    moisture_step_callback=_step_cb("moisture_prepass") if checkpoint_every > 0 else None,
                                    moisture_start_step=_mp_start,
                                    moisture_initial_state=_mp_state)
                                _save_sub_result("moisture_prepass", {"chain": chain, "mode": "full"})
                            _pok("moisture_prepass", _t_pre)
                    except Exception as _e:
                        _pfail("moisture_prepass", _e)
                        raise
            _save_sub_result("albedo_ebalance", {"t_current": t_current, "chain": chain})
        # Альбедо итогового прохода (тот же вход, что у последнего energy_balance):
        # нужен сезонному EBM как alpha_month; пересчёт детерминирован и не
        # зависит от того, пришли t_current/chain из кэша или из цикла.
        _cloudiness_final = (cloudiness_default if chain is None
                             else chain[2]["cloudiness"])
        alpha_annual = _albedo.albedo_grid(
            t_current, water, land_albedo=land_albedo,
            cloudiness=_cloudiness_final, smooth=True,
            ocean_albedo=ocean_albedo, ice_albedo=ice_albedo)
        _notify_layer_ready("albedo_ebalance", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                                "insolation": insol, "temperature_c": t_current})
        _pok("albedo_ebalance", _t)
    except Exception as _e:
        _pfail("albedo_ebalance", _e)
        raise

    # 4. SURFACE_CORRECTIONS от итоговой T (§7.4) + сезонная надстройка:
    #    месячная T выводится из орбитального форсинга и теплоёмкости
    #    (seasonal EBM), a_season остаётся диагностикой, а не входом.
    _t = _pst("surface")
    try:
        _sv = _load_sub_result("surface") if _sub_done("surface") else None
        if isinstance(_sv, dict) and "t_sfc" in _sv:
            surf = _sv
        else:
            surf = _surface.surface_corrections(t_current, height, water, lat,
                                                radius=radius_m)
            # Плоские поля (ny*nx): lat по строкам, повторённый по nx.
            _lat_flat = np.repeat(lat, nx)
            _season = _ebalance.seasonal_energy_balance_cells(
                np.asarray(t_current, dtype=float).ravel(),
                np.asarray(insol["monthly"], dtype=float).reshape(12, -1),
                np.asarray(alpha_annual, dtype=float).ravel(),
                water.ravel(), _lat_flat,
                c_ocean=float(params.heat_capacity_ocean_j_m2_k),
                c_land=float(params.heat_capacity_land_j_m2_k),
                transport_b_w_m2_k=transport_b,
                transport_d_w_m2_k=transport_d,
                radius=radius_m,
                month_days=float(orbit.period_days) / 12.0)
            _mon_surf = _surface.surface_corrections_monthly_cells(
                np.asarray(t_current, dtype=float).ravel(),
                _season["t_month"], height.ravel())
            # Остальные ключи surf (f_c, d_coast_km) сохраняются: они нужны
            # downstream-стадиям и кэшу климата.
            _tm = np.clip(np.asarray(_mon_surf["t_month"], dtype=float),
                          -_ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C,
                          _ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C)
            surf["t_sfc"] = _mon_surf["t_sfc"].reshape(ny, nx)
            surf["t_month"] = _tm.reshape(12, ny, nx)
            surf["a_season"] = (0.5 * (surf["t_month"].max(axis=0)
                                       - surf["t_month"].min(axis=0))).reshape(ny, nx)
            _save_sub_result("surface", surf)
        _notify_layer_ready("surface", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                        "insolation": insol, "surface": surf, "temperature_c": t_current})
        _pok("surface", _t)
    except Exception as _e:
        _pfail("surface", _e)
        raise

    # 4c. ICE feedback (R1b): sea ice fields + optional albedo/ocean passes.
    ice_cfg = _ice.SeaIceConfig.from_params(params)
    ice_fields = _ice.sea_ice_fields(
        surf["t_month"], water, ice_cfg,
        month_days=float(orbit.period_days) / 12.0, adjacency="grid4")

    _ice_albedo_passes = int(getattr(params, "ice_albedo_passes", 2))
    if ice_cfg.enabled and _ice_albedo_passes > 1:
        _lat_flat_ice = np.repeat(lat, nx)
        for _ice_pass in range(_ice_albedo_passes - 1):
            _cloudiness_ice = (cloudiness_default if chain is None
                               else chain[2]["cloudiness"])
            alpha_ice = _albedo.albedo_grid(
                t_current, water, land_albedo=land_albedo,
                cloudiness=_cloudiness_ice, smooth=True,
                ocean_albedo=ocean_albedo, ice_albedo=ice_albedo,
                ice_fraction=ice_fields["ice_fraction_annual"])
            t_current = _ebalance.energy_balance(
                insol["annual"], alpha_ice, water, lat, radius=radius_m,
                greenhouse_forcing=greenhouse_forcing,
                steps=STEPS_ENERGY_BALANCE,
                transport_b_w_m2_k=transport_b,
                transport_d_w_m2_k=transport_d)
            _season_ice = _ebalance.seasonal_energy_balance_cells(
                np.asarray(t_current, dtype=float).ravel(),
                np.asarray(insol["monthly"], dtype=float).reshape(12, -1),
                np.asarray(alpha_ice, dtype=float).ravel(),
                water.ravel(), _lat_flat_ice,
                c_ocean=float(params.heat_capacity_ocean_j_m2_k),
                c_land=float(params.heat_capacity_land_j_m2_k),
                transport_b_w_m2_k=transport_b,
                transport_d_w_m2_k=transport_d,
                radius=radius_m,
                month_days=float(orbit.period_days) / 12.0)
            _mon_surf_ice = _surface.surface_corrections_monthly_cells(
                np.asarray(t_current, dtype=float).ravel(),
                _season_ice["t_month"], height.ravel())
            _tm_ice = np.clip(np.asarray(_mon_surf_ice["t_month"], dtype=float),
                              -_ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C,
                              _ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C)
            surf["t_month"] = np.asarray(_tm_ice).reshape(12, ny, nx)
            surf["t_sfc"] = np.asarray(_mon_surf_ice["t_sfc"]).reshape(ny, nx)
            surf["a_season"] = (0.5 * (surf["t_month"].max(axis=0)
                                       - surf["t_month"].min(axis=0))).reshape(ny, nx)
            ice_fields = _ice.sea_ice_fields(
                surf["t_month"], water, ice_cfg,
                month_days=float(orbit.period_days) / 12.0, adjacency="grid4")

    # 5. WIND: годовой ветер по T_sfc (§7.5); ретроградность — знак u/v [Г].
    _t = _pst("wind")
    try:
        _wv = _load_sub_result("wind") if _sub_done("wind") else None
        if isinstance(_wv, dict) and "wind_out" in _wv and "wind_month" in _wv:
            wind_out = _wv["wind_out"]
            wind_month = _wv["wind_month"]
        else:
            wind_out = _wind.thermal_wind(surf["t_sfc"], water, lat, radius=radius_m,
                                          period_seconds=period_s, gravity=gravity,
                                          height_m=height, terrain_influence=True)
            sign = -1.0 if params.rotation_retrograde else 1.0
            if sign < 0.0:
                wind_out["u"] = wind_out["u"] * sign
                wind_out["v"] = wind_out["v"] * sign
            u_month = []
            v_month = []
            for m in range(12):
                month_wind = _wind.thermal_wind(surf["t_month"][m], water, lat,
                                                radius=radius_m,
                                                period_seconds=period_s,
                                                gravity=gravity,
                                                height_m=height, terrain_influence=True)
                u_month.append(month_wind["u"] * sign)
                v_month.append(month_wind["v"] * sign)
            wind_month = (np.stack(u_month), np.stack(v_month))
            _save_sub_result("wind", {"wind_out": wind_out, "wind_month": wind_month})
        _notify_layer_ready("wind", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                     "insolation": insol, "surface": surf, "temperature_c": t_current,
                                     "wind": wind_out, "wind_month": wind_month})
        _pok("wind", _t)
    except Exception as _e:
        _pfail("wind", _e)
        raise

    # 6. MOISTURE: P/E from wind+T. When sea ice is enabled run 12 monthly
    # passes with monthly ice_fraction and aggregate annual fields as mean of
    # monthly mm/year rates (same unit). When disabled keep the legacy annual
    # path (and existing checkpoint/resume behavior) unchanged.
    _t = _pst("moisture", steps=STEPS_MOISTURE)
    try:
        _mv = _load_sub_result("moisture") if _sub_done("moisture") else None
        if isinstance(_mv, dict) and "moist" in _mv:
            moist = _mv["moist"]
        elif ice_cfg.enabled:
            _precip_m = []
            _evap_m = []
            _p_ls_m = []
            _p_conv_m = []
            _p_oro_m = []
            _w_m = []
            _rh_m = []
            _cloud_m = []
            _last_moist = None
            # guard: Magnus saturation formula is invalid above boiling point at p0.
            _t_limit_c = 100.0 if p0_pa >= 90000.0 else 60.0
            for _mi in range(12):
                _t_m = np.minimum(np.asarray(surf["t_month"][_mi], dtype=float), _t_limit_c)
                _mm = _moisture.moisture_budget(
                    wind_month[0][_mi], wind_month[1][_mi], _t_m,
                    height, water, lat,
                    pressure_pa=p0_pa, gravity=gravity, radius=radius_m,
                    steps=STEPS_MOISTURE, dt_seconds=MOISTURE_DT_S,
                    ice_fraction=ice_fields["ice_fraction"][_mi])
                _precip_m.append(_mm["precip_mm_year"])
                _evap_m.append(_mm["evap_mm_year"])
                _p_ls_m.append(_mm["p_ls_mm_year"])
                _p_conv_m.append(_mm["p_conv_mm_year"])
                _p_oro_m.append(_mm["p_oro_mm_year"])
                _w_m.append(_mm["w"])
                _rh_m.append(_mm["rh"])
                _cloud_m.append(_mm["cloudiness"])
                _last_moist = _mm
            moist = dict(_last_moist)
            moist["precip_mm_year"] = np.mean(np.stack(_precip_m), axis=0)
            moist["evap_mm_year"] = np.mean(np.stack(_evap_m), axis=0)
            moist["p_ls_mm_year"] = np.mean(np.stack(_p_ls_m), axis=0)
            moist["p_conv_mm_year"] = np.mean(np.stack(_p_conv_m), axis=0)
            moist["p_oro_mm_year"] = np.mean(np.stack(_p_oro_m), axis=0)
            moist["w"] = np.mean(np.stack(_w_m), axis=0)
            moist["rh"] = np.mean(np.stack(_rh_m), axis=0)
            moist["cloudiness"] = np.mean(np.stack(_cloud_m), axis=0)
            moist["precip_mm_year_month"] = np.stack(_precip_m)
            moist["evap_mm_year_month"] = np.stack(_evap_m)
            _sum_p = float(np.sum(moist["precip_mm_year"]))
            _sum_e = float(np.sum(moist["evap_mm_year"]))
            moist["balance_ratio"] = (abs(_sum_p - _sum_e) / _sum_e
                                      if _sum_e > 1.0e-12 else 0.0)
            _save_sub_result("moisture", {"moist": moist})
        else:
            _moist_start, _moist_state = _resume_sub("moisture", STEPS_MOISTURE)
            if _moist_start > 0 and reporter is not None:
                try:
                    reporter.stage_step("climate.moisture", step=_moist_start, steps=STEPS_MOISTURE)
                except Exception:
                    pass
            _moist_kw: dict[str, Any] = {}
            moist = _moisture.moisture_budget(
                wind_out["u"], wind_out["v"], surf["t_sfc"], height, water, lat,
                pressure_pa=p0_pa, gravity=gravity, radius=radius_m,
                steps=STEPS_MOISTURE, dt_seconds=MOISTURE_DT_S,
                checkpoint_every=checkpoint_every,
                step_callback=_step_cb("moisture") if checkpoint_every > 0 else None,
                start_step=_moist_start,
                initial_state=_moist_state,
                **_moist_kw)
            _save_sub_result("moisture", {"moist": moist})
        _notify_layer_ready("moisture", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                         "insolation": insol, "surface": surf, "temperature_c": t_current,
                                         "wind": wind_out, "wind_month": wind_month,
                                         "moisture": moist})
        _pok("moisture", _t)
    except Exception as _e:
        _pfail("moisture", _e)
        raise

    # 7. OCEAN: currents/heat transport. E-P uses moisture run window (kg/m^2).
    run_seconds = STEPS_MOISTURE * MOISTURE_DT_S
    e_minus_p = ((moist["evap_mm_year"] - moist["precip_mm_year"])
                 * run_seconds / _moisture.YEAR_S)

    def _run_ocean_monthly(flow_mask_month, e_minus_p_month):
        """12 monthly ocean passes + annual aggregate (mean + classify)."""
        _keys_mean = ("u", "v", "u_wind", "v_wind", "u_th", "v_th",
                      "t_ocean", "t_anomaly", "salinity_ppt", "psi", "zeta_tau")
        _acc = {k: [] for k in _keys_mean}
        _acc["sst_month"] = []
        _acc["current_kind_month"] = []
        for _mi in range(12):
            _emp = (e_minus_p_month[_mi]
                    if isinstance(e_minus_p_month, np.ndarray)
                    else e_minus_p_month)
            _om = _ocean.ocean_circulation(
                wind_month[0][_mi], wind_month[1][_mi], surf["t_month"][_mi],
                water, lat,
                height_m=height, radius=radius_m, steps=STEPS_OCEAN,
                salinity_ppt=SALINITY_DEFAULT_PPT, e_minus_p_kgm2=_emp,
                flow_mask=flow_mask_month[_mi])
            for k in _keys_mean:
                _acc[k].append(_om[k])
            _acc["sst_month"].append(_om["t_ocean"])
            _acc["current_kind_month"].append(_om["current_kind"])
        out_o = {k: np.mean(np.stack(vv), axis=0) for k, vv in _acc.items()
                 if not k.endswith("_month")}
        # classify from aggregated currents/anomaly (stable).
        out_o["current_kind"] = _ocean.classify_current_kind(
            np.hypot(out_o["u"], out_o["v"]), out_o["t_anomaly"], water)
        for k in _keys_mean:
            out_o[f"{k}_month"] = np.stack(_acc[k])
        out_o["sst_month"] = np.stack(_acc["sst_month"])
        out_o["current_kind_month"] = np.stack(_acc["current_kind_month"])
        return out_o

    _t = _pst("ocean", steps=STEPS_OCEAN)
    try:
        _ov = _load_sub_result("ocean") if _sub_done("ocean") else None
        if isinstance(_ov, dict) and "ocean_out" in _ov:
            ocean_out = _ov["ocean_out"]
        elif ice_cfg.enabled:
            _emp_month = ((moist["evap_mm_year_month"] - moist["precip_mm_year_month"])
                          * run_seconds / _moisture.YEAR_S)
            ocean_out = _run_ocean_monthly(ice_fields["flow_mask_month"], _emp_month)
            _save_sub_result("ocean", {"ocean_out": ocean_out})
        else:
            _ocean_start, _ocean_state = _resume_sub("ocean", STEPS_OCEAN)
            if _ocean_start > 0 and reporter is not None:
                try:
                    reporter.stage_step("climate.ocean", step=_ocean_start, steps=STEPS_OCEAN)
                except Exception:
                    pass
            _ocean_kw: dict[str, Any] = {}
            ocean_out = _ocean.ocean_circulation(
                wind_out["u"], wind_out["v"], surf["t_sfc"], water, lat,
                height_m=height, radius=radius_m, steps=STEPS_OCEAN,
                salinity_ppt=SALINITY_DEFAULT_PPT, e_minus_p_kgm2=e_minus_p,
                checkpoint_every=checkpoint_every,
                step_callback=_step_cb("ocean") if checkpoint_every > 0 else None,
                start_step=_ocean_start,
                initial_state=_ocean_state,
                **_ocean_kw)
            _save_sub_result("ocean", {"ocean_out": ocean_out})
        _notify_layer_ready("ocean", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                      "insolation": insol, "surface": surf, "temperature_c": t_current,
                                      "wind": wind_out, "wind_month": wind_month,
                                      "moisture": moist, "ocean": ocean_out})
        _pok("ocean", _t)
    except Exception as _e:
        _pfail("ocean", _e)
        raise

    # 7b. ICE-OCEAN passes: refresh ice fields and rerun monthly ocean when
    # passes>1 (raster ocean is annual-only in legacy path; monthly here).
    _ice_ocean_passes = max(1, int(getattr(params, "ice_ocean_passes", 2)))
    if ice_cfg.enabled:
        for _ice_oc in range(_ice_ocean_passes):
            _ice_source_t = surf["t_month"]
            _sst = ocean_out.get("sst_month") if isinstance(ocean_out, dict) else None
            if isinstance(_sst, np.ndarray) and _sst.shape == (12, ny, nx):
                _ice_source_t = _sst
            ice_fields = _ice.sea_ice_fields(
                _ice_source_t, water, ice_cfg,
                month_days=float(orbit.period_days) / 12.0, adjacency="grid4")
            if _ice_oc < _ice_ocean_passes - 1:
                _emp_month = ((moist["evap_mm_year_month"] - moist["precip_mm_year_month"])
                              * run_seconds / _moisture.YEAR_S)
                ocean_out = _run_ocean_monthly(ice_fields["flow_mask_month"], _emp_month)
    else:
        ice_fields = _ice.sea_ice_fields(
            surf["t_month"], water, ice_cfg,
            month_days=float(orbit.period_days) / 12.0, adjacency="grid4")
    # 8. CLASSIFY: Кёппен/биомы по месячным T и P (§7.8); месячный P —
    #    климатология по весам e_s(T_month), решение 2 [Г].
    _t = _pst("classify")
    try:
        _cv = _load_sub_result("classify") if _sub_done("classify") else None
        if isinstance(_cv, dict) and "cls" in _cv and "precip_month" in _cv:
            cls = _cv["cls"]
            precip_month = _cv["precip_month"]
        else:
            precip_month = _classify.monthly_precip_climatology(
                moist["precip_mm_year"], surf["t_month"])
            cls = _classify.classify(surf["t_month"], moist["precip_mm_year"], lat,
                                     insol["monthly"], precip_month=precip_month)
            _save_sub_result("classify", {"cls": cls, "precip_month": precip_month})
        _notify_layer_ready("classify", {"nx": nx, "ny": ny, "height_m": height, "is_water": water, "lat": lat,
                                         "insolation": insol, "surface": surf, "temperature_c": t_current,
                                         "wind": wind_out, "wind_month": wind_month,
                                         "moisture": moist, "ocean": ocean_out,
                                         "classify": cls, "precip_month": precip_month})
        _pok("classify", _t)
    except Exception as _e:
        _pfail("classify", _e)
        raise

    # 9. WEATHER: модель из месячных полей; sample в оффлайн-прогоне не
    #    вызывается — в кэш идут поля (§7.9).
    _t = _pst("weather")
    try:
        _wv2 = _load_sub_result("weather") if _sub_done("weather") else None
        if isinstance(_wv2, dict) and "model" in _wv2:
            model = _wv2["model"]
        else:
            model = _weather.build_weather_model(
                lat, water, surf, moist, seed,
                wind_month=wind_month, period_seconds=period_s,
                pressure_pa=p0_pa, radius=radius_m, gravity=gravity,
                rng_algorithm=rng_algorithm)
            _save_sub_result("weather", {"model": model})
        _pok("weather", _t)
    except Exception as _e:
        _pfail("weather", _e)
        raise

    speed = np.hypot(wind_out["u"], wind_out["v"])
    groups = {letter: int(np.count_nonzero(cls["koppen"] >> 5 == code))
              for letter, code in _classify.KOPPEN_GROUPS.items()}
    orbit_diag = _orbit_diagnostics(orbit)
    diagnostics = {
        "grid": [nx, ny],
        "albedoPasses": ALBEDO_PASSES,
        "orbit": orbit_diag,
        "steps": {"energyBalance": STEPS_ENERGY_BALANCE,
                  "moisture": STEPS_MOISTURE,
                  "moistureDtS": MOISTURE_DT_S,
                  "ocean": STEPS_OCEAN},
        "constants": {
            "s0Wm2": float(s0_wm2),
            "s0Scale": float(s0_scale),
            "s0Source": s0_source,
            "starLuminosityLSun": float(params.star_luminosity_lsun),
            "starDistanceAU": float(params.star_distance_au),
            "tiltDeg": tilt,
            "periodSeconds": period_s,
            "eccentricity": float(orbit.eccentricity),
            "orbitPeriodDays": float(orbit.period_days),
            "perihelionLongitudeDeg": float(orbit.perihelion_longitude_deg),
            "greenhouseForcingWm2": float(greenhouse_forcing),
            "pressurePa": float(p0_pa),
            "gravityMs2": float(gravity),
            "salinityPpt": SALINITY_DEFAULT_PPT,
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
        },
        "waterBalance": {"balanceRatio": float(moist["balance_ratio"]),
                         "evapScale": float(moist["evap_scale"])},
        "wind": {"clippedCells": int(wind_out["clipped_cells"]),
                 "maxSpeedMS": round(float(speed.max()), 3)},
        "ocean": {"currentKinds": {int(k): int(np.count_nonzero(
            ocean_out["current_kind"] == k))
            for k in np.unique(ocean_out["current_kind"])}},
        "seaIce": {
            "enabled": bool(ice_cfg.enabled),
            "albedoPasses": int(_ice_albedo_passes),
            "oceanPasses": int(_ice_ocean_passes),
            "iceFractionAnnualMax": float(np.max(ice_fields["ice_fraction_annual"])) if ice_fields else 0.0,
            "iceThicknessAnnualMaxM": float(np.max(ice_fields["ice_thickness_annual"])) if ice_fields else 0.0,
            "bridgeMaskAnnualCount": int(np.count_nonzero(ice_fields["ice_bridge_mask_annual"])) if ice_fields else 0,
            "flowMaskAnnualCount": int(np.count_nonzero(ice_fields["flow_mask_annual"])) if ice_fields else 0,
        },
        "thermalEquatorLat": float(cls["thermal_equator_lat"]),
        "koppenGroups": groups,
        "biomes": {str(_classify.biome_name(int(biome_id))):
                   int(np.count_nonzero(cls["biome_id"] == biome_id))
                   for biome_id in np.unique(cls["biome_id"])},
    }
    return {
        "version": PIPELINE_VERSION,
        "config": diagnostics["constants"],
        "diagnostics": diagnostics,
        "lat": lat, "lon": lon, "ny": ny, "nx": nx,
        "height_m": height, "is_water": water,
        "insolation": insol, "temperature_c": t_current,
        "orbit": orbit_diag,
        "surface": surf, "wind": wind_out, "wind_month": wind_month,
        "moisture": moist, "ocean": ocean_out, "classify": cls,
        "precip_month": precip_month, "weather_model": model,
        "ice": ice_fields,
        "climate": {"orbit": orbit_diag, "ice": ice_fields},
    }


# ── кэш климата для архивного превью ────────────────────────────────────────

def _resample_bilinear(field2d: np.ndarray, cny: int, cnx: int) -> np.ndarray:
    """Пересэмплирование (ny, nx) → (cny, cnx): билинейно, lon замкнут,
    широта зажата (крайние строки повторяются) [Г]."""
    src = np.asarray(field2d, dtype=float)
    ny, nx = src.shape
    fy = (np.arange(cny, dtype=float) + 0.5) * ny / cny - 0.5
    fx = (np.arange(cnx, dtype=float) + 0.5) * nx / cnx - 0.5
    fy = np.clip(fy, 0.0, ny - 1.0)
    j0 = np.floor(fy).astype(np.int64)
    i0 = np.floor(fx).astype(np.int64)
    aj = (fy - j0)[:, None]
    ai = (fx - i0)[None, :]
    j1 = np.minimum(j0 + 1, ny - 1)
    i1 = (i0 + 1) % nx
    i0m = i0 % nx
    f00 = src[np.ix_(j0, i0m)]
    f10 = src[np.ix_(j1, i0m)]
    f01 = src[np.ix_(j0, i1)]
    f11 = src[np.ix_(j1, i1)]
    return ((1.0 - aj) * (1.0 - ai) * f00 + aj * (1.0 - ai) * f10
            + (1.0 - aj) * ai * f01 + aj * ai * f11)


def _resample_nearest(field2d: np.ndarray, cny: int, cnx: int) -> np.ndarray:
    """Пересэмплирование ближайшим соседом (для категорий u8) [Г]."""
    src = np.asarray(field2d)
    ny, nx = src.shape
    j = np.clip(((np.arange(cny, dtype=float) + 0.5) * ny / cny).astype(np.int64),
                0, ny - 1)
    i = ((np.arange(cnx, dtype=float) + 0.5) * nx / cnx).astype(np.int64) % nx
    return src[np.ix_(j, i)]


def cache_climate_fields(out: dict, seed: int, rng_algorithm: str) -> dict:
    """Поля конвейера для `cache.pkl`: сетка 1°, float32/u8 [Г].

    Архивное превью строит из них `WeatherModel` без пересчёта мира.
    """
    cny, cnx = CACHE_GRID[1], CACHE_GRID[0]
    monthly = out["precip_month"]
    return {
        "version": out["version"],
        "grid": [out["nx"], out["ny"]],
        "cacheGrid": [cnx, cny],
        "lat": out["lat"][_resample_rows(out["ny"], cny)].astype(np.float32),
        "periodSeconds": out["config"]["periodSeconds"],
        "radiusM": out["config"]["radiusKm"] * 1000.0,
        "pressurePa": out["config"]["pressurePa"],
        "gravityMs2": out["config"]["gravityMs2"],
        "seed": int(seed),
        "rng": rng_algorithm,
        "isWater": _resample_nearest(out["is_water"], cny, cnx),
        "fC": _resample_bilinear(out["surface"]["f_c"], cny, cnx).astype(np.float32),
        "cloudiness": _resample_bilinear(out["moisture"]["cloudiness"],
                                         cny, cnx).astype(np.float32),
        "wMm": _resample_bilinear(out["moisture"]["w"], cny, cnx).astype(np.float32),
        "tMonth": np.stack([
            _resample_bilinear(out["surface"]["t_month"][m], cny, cnx)
            for m in range(12)]).astype(np.float32),
        "pMonthMm": np.stack([
            _resample_bilinear(monthly[m], cny, cnx)
            for m in range(12)]).astype(np.float32),
        "uMonth": np.stack([
            _resample_bilinear(out["wind_month"][0][m], cny, cnx)
            for m in range(12)]).astype(np.float32),
        "vMonth": np.stack([
            _resample_bilinear(out["wind_month"][1][m], cny, cnx)
            for m in range(12)]).astype(np.float32),
        "koppen": _resample_nearest(out["classify"]["koppen"], cny, cnx),
        "biomeId": _resample_nearest(out["classify"]["biome_id"], cny, cnx),
        "aridity": _resample_nearest(out["classify"]["aridity"], cny, cnx),
    }


def _resample_rows(ny: int, cny: int) -> np.ndarray:
    """Индексы строк исходной сетки для кэша (край — зажим)."""
    return np.clip(((np.arange(cny, dtype=float) + 0.5) * ny / cny
                    ).astype(np.int64), 0, ny - 1)


def cache_pipeline_fields(out: dict, seed: int, rng_algorithm: str) -> dict:
    """Кэш превью 1° для выхода любого режима конвейера.

    `mesh_mode="polygon"` (T11) — `weather.cache_climate_fields_mesh`
    (проекция nearest-center на 360×180, ключи совместимы с
    `cache_climate_fields`); иначе — растровый `cache_climate_fields`.
    """
    if (isinstance(out, dict) and out.get("mesh_mode") == "polygon"
            and out.get("mesh") is not None):
        from . import weather as _weather
        return _weather.cache_climate_fields_mesh(
            out["mesh"], out, seed, rng_algorithm)
    return cache_climate_fields(out, seed, rng_algorithm)
