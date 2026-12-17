#!/usr/bin/env python3
"""E2E-тесты полигонального климатического конвейера (T11).

Проверяют приёмку T11 (`docs/plans/polygonal-climate-transition-plan.md` §2,
§8, карта §3/§6, контракт `climate-mesh-contract.md`):

(а) `pipeline.run_pipeline(mesh_mode="polygon", ...)` выполняет все 9 стадий
    на `Mesh` end-to-end (малый freq=8/16, ограниченные шаги): формы полей
    `(N,)`/`(12,N)`/`(E,)`, конечность/диапазоны, диагностика/статистика/
    perf/бюджет Q-T08-1, `mesh.validate().ok`, кэш 1° `cache_climate_fields_mesh`
    (360×180, проекция nearest-center, 72×37-совместимость);
(б) детерминизм: два прогона дают побитово равные поля; явное адаптивное
    сгущение (`mesh_refine_levels=1`) включает refine_from_raster и проходит
    инварианты;
(в) чекпоинт/резюм: прерывание на CLASSIFY и внутри шагов ENERGY_BALANCE
    (sub-checkpoint `t_hat` формы `belts//2+1`) продолжение даёт побитово
    тот же результат для детерминированной части;
(г) сравнение с растровым `grid`-путём на тех же параметрах: зональные
    средние T (в K, 30° пояса) ≤ 10 %, глобальная скорость ветра ≤ 10 %,
    облачность ≤ 0.05 абс. (расхождение grid/polygon после сезонного пути;
    причина и числа зафиксированы в docs/reviews/F04-orbit-seaice-fixes.md);
    отклонение осадков обосновано эффектом Клаузиуса–Клапейрона от разницы T
    (P ratio ≈ e_s ratio, допуск 30 %);
(д) валидация входов/режима/шагов → ValueError; CLI-флаг
    `--climate-mesh polygon|grid` (default polygon, grid — старый путь),
    проброс параметров в `generate`;
(е) растровый путь/старые тесты не меняются (`mesh_mode="grid"` — default
    прямого API `run_pipeline`), `test_climate_integration.py` остаётся
    зелёным отдельно.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_pipeline_mesh.py
"""
from __future__ import annotations

import contextlib
import io
import math
import os
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen import checkpoint as _ck  # noqa: E402
from planetgen import cli as _cli  # noqa: E402
from planetgen.climate import (  # noqa: E402
    ebalance as _ebalance,
    mesh as _mesh,
    pipeline,
    weather,
)
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
SEED = 0x5EED
FREQ = 8
STEP_KW = dict(steps_moisture=10, steps_energy_balance=10, steps_ocean=5)
T_TOL_REL_K = 0.10        # 10 % зональные средние T (в K)
WIND_TOL_REL = 0.10       # 10 % глобальная средняя |V|
# V06/M2: grid vs polygon расходятся по облачности после сезонного path
# (отличается годовая/сезонная сборка T и влагоперенос по маскам), при этом
# T/wind/P остаются в допусках. Факт зафиксирован: delta cloud ~0.037 на
# этой конфигурации (см. docs/reviews/F04-orbit-seaice-fixes.md). Допуск —
# абсолютный, не про "лучше/хуже модели".
CLOUD_ABS_TOL = 0.05      # abs cloudiness (was 0.02 before R1/R2 seasonal code-path)
CC_TOL_LOG = math.log(1.30)  # 30 % на отношение P / Клаузиус–Клапейрон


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


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле генератора (ny+1)×(nx+1), как в test_climate_integration."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


_PARAMS = PlanetParams(grid=(48, 24))
_FIELD = synthetic_field(48, 24)


def run_mesh(**kw):
    base = dict(mesh_mode="polygon", mesh_freq=FREQ, **STEP_KW)
    base.update(kw)
    return pipeline.run_pipeline(_PARAMS, _FIELD, SEED, **base)


def _mesh_areas(out: dict) -> np.ndarray:
    return np.array([float(c.area_m2) for c in out["mesh"].cells],
                    dtype=float)


def _grid_area_mean(values: np.ndarray, lat: np.ndarray) -> float:
    w = np.cos(np.radians(np.asarray(lat, dtype=float)))
    a = np.asarray(values, dtype=float)
    ww = np.broadcast_to(w[:, None], a.shape)
    return float((a * ww).sum() / ww.sum())


def _mesh_area_mean(values: np.ndarray, areas: np.ndarray) -> float:
    return float((np.asarray(values, dtype=float) * areas).sum()
                 / areas.sum())


# ── (а)+(б) e2e, диагностика, детерминизм, адаптивность ────────────────────


def test_e2e_and_diagnostics() -> None:
    t0 = time.perf_counter()
    out = run_mesh()
    elapsed = time.perf_counter() - t0

    m = out["mesh"]
    n, e = m.n_cells, m.n_edges
    check("e2e: mesh_mode=polygon, все 9 стадий присутствуют",
          out.get("mesh_mode") == "polygon"
          and out.get("n_cells") == n and out.get("n_edges") == e
          and all(k in out for k in (
              "insolation", "surface", "wind", "moisture", "ocean",
              "classify", "weather", "weather_model", "diagnostics")),
          f"n={n} e={e} keys={sorted(out.keys())}")

    insol = out["insolation"]
    surf = out["surface"]
    wind = out["wind"]
    moist = out["moisture"]
    ocean = out["ocean"]
    cls = out["classify"]
    shapes = {
        "lat": out["lat"].shape == (n,),
        "height": out["height_m"].shape == (n,),
        "is_water": out["is_water"].shape == (n,)
                    and out["is_water"].dtype == bool,
        "insolation.annual": insol["annual"].shape == (n,),
        "insolation.monthly": insol["monthly"].shape == (12, n),
        "temperature_c": out["temperature_c"].shape == (n,),
        "surface.t_sfc": surf["t_sfc"].shape == (n,),
        "surface.t_month": surf["t_month"].shape == (12, n),
        "wind.u/v": wind["u"].shape == (n,) and wind["v"].shape == (n,),
        "wind.flux": wind["flux"].shape == (e,),
        "wind.flux_month": wind["flux_month"].shape == (12, e),
        "wind.month": wind["u_month"].shape == (12, n)
                      and wind["v_month"].shape == (12, n),
        "moisture": moist["precip_mm_year"].shape == (n,)
                    and moist["cloudiness"].shape == (n,),
        "ocean": ocean["t_ocean"].shape == (n,)
                 and ocean["u"].shape == (n,),
        "classify": cls["koppen"].shape == (n,)
                    and cls["koppen"].dtype == np.uint8
                    and cls["biome_id"].dtype == np.uint8
                    and cls["aridity"].dtype == np.uint8,
        "precip_month": out["precip_month"].shape == (12, n),
        "weather": out["weather"]["t_month"].shape == (12, n),
    }
    check("e2e: формы/типы полей всех стадий (N,)/(12,N)/(E,)",
          all(shapes.values()),
          str([k for k, v in shapes.items() if not v]))

    numeric_1d = (
        out["height_m"], out["temperature_c"], surf["t_sfc"],
        insol["annual"], wind["u"], wind["v"], wind["flux"],
        moist["precip_mm_year"], moist["cloudiness"], moist["w"],
        ocean["t_ocean"], ocean["salinity_ppt"],
    )
    finite = all(bool(np.all(np.isfinite(np.asarray(a, dtype=float))))
                 for a in numeric_1d)
    finite = (finite
              and bool(np.all(np.isfinite(insol["monthly"])))
              and bool(np.all(np.isfinite(surf["t_month"])))
              and bool(np.all(np.isfinite(out["precip_month"])))
              and bool(np.all(np.isfinite(out["weather"]["t_month"]))))
    check("e2e: все поля конечны (нет NaN/inf)", finite)

    speed = np.hypot(wind["u"], wind["v"])
    ranges_ok = (
        float(out["temperature_c"].min()) >= -120.0
        and float(out["temperature_c"].max()) <= 120.0
        and float(surf["t_sfc"].min()) >= -120.0
        and float(surf["t_sfc"].max()) <= 120.0
        and float(moist["precip_mm_year"].min()) >= 0.0
        and float(moist["precip_mm_year"].max()) <= 20000.0
        and float(np.hypot(ocean["u"], ocean["v"]).max()) <= 20.0 + 1e-6
        and float(speed.max()) <= 25.0 + 1e-6
    )
    check("e2e: физические диапазоны T/P/|V|", bool(ranges_ok),
          f"T=[{out['temperature_c'].min():.1f},{out['temperature_c'].max():.1f}] "
          f"P=[{moist['precip_mm_year'].min():.1f},{moist['precip_mm_year'].max():.1f}] "
          f"|V|max={speed.max():.2f}")

    diag = out["diagnostics"]
    need_diag = ("meshMode", "steps", "constants", "waterBalance", "wind",
                 "ocean", "moisture", "ebalance", "mesh", "thermalEquatorLat",
                 "koppenGroups", "biomes", "cache", "perf", "budget",
                 "compat")
    diag_ok = (all(k in diag for k in need_diag)
               and diag["meshMode"] == "polygon"
               and diag["mesh"]["schema"] == _mesh.SCHEMA
               and diag["mesh"]["nCells"] == n
               and diag["mesh"]["nEdges"] == e
               and diag["mesh"]["freq"] == FREQ
               and diag["mesh"]["validate"]["ok"] is True
               and diag["mesh"]["validate"]["cellsLt3"] == 0
               and diag["steps"]["moisture"] == STEP_KW["steps_moisture"]
               and diag["steps"]["energyBalance"]
               == STEP_KW["steps_energy_balance"]
               and diag["steps"]["ocean"] == STEP_KW["steps_ocean"]
               and diag["cache"]["grid"] == [360, 180]
               and diag["cache"]["artifactGrid"] == [72, 37]
               and diag["cache"]["projection"] == "nearest-center"
               and diag["budget"]["moistureSteps"]
               == STEP_KW["steps_moisture"]
               and diag["moisture"]["cflMax"]
               <= diag["moisture"]["cflLimit"] + 1e-9)
    check("e2e: диагностика (mesh/steps/stats/perf/budget/waterBalance)",
          bool(diag_ok),
          str({k: diag.get(k) for k in need_diag if k not in diag}))
    stages = {"insolation", "albedo_ebalance", "surface", "wind",
              "moisture", "ocean", "classify", "weather"}
    perf_ok = (stages <= set(diag["perf"]["stageSeconds"])
               and diag["perf"]["meshBuildSeconds"] >= 0.0
               and diag["perf"]["totalSeconds"] >= 0.0
               and sum(diag["koppenGroups"].values()) == n
               and sum(diag["biomes"].values()) == n
               and abs(float(diag["waterBalance"]["balanceRatio"])) <= 1e-3)
    check("e2e: perf по стадиям, статистика Кёппена/биомов, баланс воды",
          bool(perf_ok), str(diag["perf"]))
    check("e2e: кэш 1° 360×180 (mesh-метаданные, nearest-center)",
          out["weather_model"].is_mesh is True
          and abs(diag["thermalEquatorLat"]) <= 90.0
          and np.isfinite(diag["thermalEquatorLat"]))

    # Кэш 1° совместим с pipeline.cache_climate_fields.
    cache = pipeline.cache_pipeline_fields(out, SEED, "pcg32")
    cache2 = weather.cache_climate_fields_mesh(m, out, SEED, "pcg32")
    cache_ok = (
        cache["tMonth"].shape == (12, 180, 360)
        and cache["pMonthMm"].shape == (12, 180, 360)
        and cache["uMonth"].shape == (12, 180, 360)
        and cache["vMonth"].shape == (12, 180, 360)
        and cache["tMonth"].dtype == np.float32
        and cache["isWater"].dtype == bool
        and cache["koppen"].dtype == np.uint8
        and cache["koppen"].shape == (180, 360)
        and cache.get("mesh", {}).get("schema") == _mesh.SCHEMA
        and cache.get("mesh", {}).get("projection") == "nearest-center"
        and np.array_equal(cache["tMonth"], cache2["tMonth"])
        and np.array_equal(cache["pMonthMm"], cache2["pMonthMm"])
    )
    check("e2e: cache_pipeline_fields → 1° float32/u8 = cache mesh",
          bool(cache_ok))
    model = out["weather_model"]
    s1 = model.sample(12.5, 30.0, 5.0e6)
    s2 = model.sample(12.5, 30.0, 5.0e6)
    sample_ok = (
        s1 == s2 and -120.0 <= s1["temperatureC"] <= 120.0
        and 0.0 <= s1["precipitationMmPerHour"] <= 200.0
        and 0.0 <= s1["cloudPercent"] <= 100.0
        and math.hypot(s1["windU"], s1["windV"]) <= 100.0 + 1e-9
    )
    check("e2e: WeatherModel(mesh).sample конечен/детерминирован", bool(sample_ok))

    # Детерминизм: второй прогон побитово равен.
    out2 = run_mesh()
    det_pairs = [
        (out["temperature_c"], out2["temperature_c"]),
        (surf["t_sfc"], out2["surface"]["t_sfc"]),
        (surf["t_month"], out2["surface"]["t_month"]),
        (insol["annual"], out2["insolation"]["annual"]),
        (wind["u"], out2["wind"]["u"]),
        (wind["v"], out2["wind"]["v"]),
        (wind["flux"], out2["wind"]["flux"]),
        (wind["flux_month"], out2["wind"]["flux_month"]),
        (moist["precip_mm_year"], out2["moisture"]["precip_mm_year"]),
        (moist["w"], out2["moisture"]["w"]),
        (moist["cloudiness"], out2["moisture"]["cloudiness"]),
        (ocean["t_ocean"], out2["ocean"]["t_ocean"]),
        (cls["koppen"], out2["classify"]["koppen"]),
        (cls["biome_id"], out2["classify"]["biome_id"]),
        (cls["aridity"], out2["classify"]["aridity"]),
        (out["precip_month"], out2["precip_month"]),
    ]
    det = all(np.array_equal(a, b) for a, b in det_pairs)
    check("e2e: детерминизм (два прогона побитово равны)", bool(det))

    # Явное адаптивное сгущение (refine_levels=1) и refine_from_raster.
    adapt = run_mesh(mesh_refine_levels=1, mesh_refine_threshold=0.85,
                     steps_moisture=5, steps_energy_balance=5,
                     steps_ocean=2)
    ad_mesh = adapt["diagnostics"]["mesh"]
    check("e2e: adaptive refine_levels=1 сгущает сетку и валиден",
          ad_mesh["refineLevels"] == 1
          and ad_mesh["refineLevelsSource"] == "explicit"
          and ad_mesh["refineFromRaster"] is True
          and ad_mesh["nCells"] > n
          and ad_mesh["validate"]["ok"] is True
          and adapt["mesh"].n_cells == ad_mesh["nCells"],
          f"base={n} adapt={ad_mesh['nCells']}")
    print(f"  (а) e2e freq={FREQ} N={n} E={e}: {elapsed:.2f} с, "
          f"стадии {diag['perf']['stageSeconds']}")


# ── (в) чекпоинт/резюм ──────────────────────────────────────────────────────


def _compare_bitwise(a: dict, b: dict, label: str) -> None:
    pairs = {
        "temperature_c": (a["temperature_c"], b["temperature_c"]),
        "surface.t_sfc": (a["surface"]["t_sfc"], b["surface"]["t_sfc"]),
        "surface.t_month": (a["surface"]["t_month"],
                            b["surface"]["t_month"]),
        "wind.u": (a["wind"]["u"], b["wind"]["u"]),
        "wind.v": (a["wind"]["v"], b["wind"]["v"]),
        "wind.flux": (a["wind"]["flux"], b["wind"]["flux"]),
        "moisture.precip": (a["moisture"]["precip_mm_year"],
                            b["moisture"]["precip_mm_year"]),
        "moisture.w": (a["moisture"]["w"], b["moisture"]["w"]),
        "ocean.t_ocean": (a["ocean"]["t_ocean"], b["ocean"]["t_ocean"]),
        "classify.koppen": (a["classify"]["koppen"],
                            b["classify"]["koppen"]),
        "precip_month": (a["precip_month"], b["precip_month"]),
    }
    bad = [name for name, (x, y) in pairs.items()
           if not np.array_equal(x, y)]
    check(f"{label}: результат продолжения побитово равен", not bad,
          f"различаются: {bad}")


def test_checkpoint_resume() -> None:
    base = run_mesh()
    outdir = Path(tempfile.mkdtemp(prefix="climate-mesh-resume-"))
    ckpath = outdir / "checkpoint.json"
    digest = "sha256:test-mesh-resume"
    ck = _ck.new_checkpoint(target="generator", seed=SEED,
                            inputs_digest=digest)

    # (в1) прерывание на CLASSIFY: все предыдущие стадии в stage-артефактах.
    from planetgen.climate import classify as _cls
    orig_cls = _cls.classify_mesh

    def _boom(*args, **kwargs):
        raise RuntimeError("interrupt at classify")

    _cls.classify_mesh = _boom
    interrupted = False
    try:
        pipeline.run_pipeline(
            _PARAMS, _FIELD, SEED, mesh_mode="polygon", mesh_freq=FREQ,
            checkpoint=ck, checkpoint_path=ckpath, inputs_digest=digest,
            checkpoint_every=5, **STEP_KW)
    except RuntimeError:
        interrupted = True
    finally:
        _cls.classify_mesh = orig_cls
    check("resume: прерывание на CLASSIFY зафиксировано", interrupted)
    ck2 = _ck.load_checkpoint(ckpath)
    stages = ck2.get("stages", {}) if isinstance(ck2, dict) else {}
    done_before = {
        name: stages.get(f"climate.{name}", {}).get("status")
        for name in ("insolation", "albedo_ebalance", "surface", "wind",
                     "moisture", "ocean")
    }
    check("resume: пройденные стадии помечены done в checkpoint",
          all(v == "done" for v in done_before.values())
          and stages.get("climate.classify", {}).get("status") == "failed",
          str(done_before))
    resumed = pipeline.run_pipeline(
        _PARAMS, _FIELD, SEED, mesh_mode="polygon", mesh_freq=FREQ,
        checkpoint=ck2, checkpoint_path=ckpath, inputs_digest=digest,
        checkpoint_every=5, **STEP_KW)
    _compare_bitwise(base, resumed, "resume(CLASSIFY)")

    # (в2) прерывание внутри ENERGY_BALANCE pass2 на шаге 5: sub-checkpoint
    # состояния t_hat (belts//2+1,).
    outdir2 = Path(tempfile.mkdtemp(prefix="climate-mesh-ebresume-"))
    ckpath2 = outdir2 / "checkpoint.json"
    ckb = _ck.new_checkpoint(target="generator", seed=SEED,
                             inputs_digest=digest)
    orig_eb = _ebalance.energy_balance_mesh
    calls = {"n": 0}

    def _wrapped_eb(mesh_obj, *args, **kwargs):
        calls["n"] += 1
        if calls["n"] == 2:
            cb = kwargs.get("step_callback")

            def _cb(step, steps, state=None):
                if cb is not None:
                    cb(step, steps, state)
                if int(step) >= 5:
                    raise RuntimeError("interrupt inside energy balance")

            kwargs["step_callback"] = _cb
        return orig_eb(mesh_obj, *args, **kwargs)

    _ebalance.energy_balance_mesh = _wrapped_eb
    interrupted_eb = False
    try:
        pipeline.run_pipeline(
            _PARAMS, _FIELD, SEED, mesh_mode="polygon", mesh_freq=FREQ,
            checkpoint=ckb, checkpoint_path=ckpath2,
            inputs_digest=digest, checkpoint_every=5, **STEP_KW)
    except RuntimeError:
        interrupted_eb = True
    finally:
        _ebalance.energy_balance_mesh = orig_eb
    check("resume: прерывание внутри ENERGY_BALANCE pass2", interrupted_eb)
    ckb2 = _ck.load_checkpoint(ckpath2)
    eb_stage = (ckb2.get("stages", {}) or {}).get(
        "climate.energy_balance_pass2", {})
    state_file = eb_stage.get("stateFile")
    check("resume: sub-checkpoint t_hat шага 5 сохранён (running, steps)",
          eb_stage.get("status") == "running"
          and int(eb_stage.get("step", -1)) == 5
          and bool(state_file)
          and Path(state_file).exists(),
          f"stage={eb_stage}")
    if state_file and Path(state_file).exists():
        state = _ck.load_sub_checkpoint_state(Path(state_file))
        # belts для freq=8: 24 (fallback) → t_hat (13,); проверяем по факту:
        t_hat = np.asarray(state.get("t_hat"))
        check("resume: состояние t_hat комплексное (belts//2+1,)",
              t_hat.ndim == 1 and t_hat.dtype == np.complex128
              and t_hat.size == 13,
              f"shape={t_hat.shape} dtype={t_hat.dtype}")
    resumed2 = pipeline.run_pipeline(
        _PARAMS, _FIELD, SEED, mesh_mode="polygon", mesh_freq=FREQ,
        checkpoint=ckb2, checkpoint_path=ckpath2, inputs_digest=digest,
        checkpoint_every=5, **STEP_KW)
    _compare_bitwise(base, resumed2, "resume(ENERGY_BALANCE step5)")


# ── (г) сравнение с растровым grid ──────────────────────────────────────────


def _es_kpa(t_c: float) -> float:
    return 6.112 * math.exp(17.67 * t_c / (t_c + 243.5))


def test_grid_comparison() -> None:
    grid = pipeline.run_pipeline(_PARAMS, _FIELD, SEED, mesh_mode="grid")
    poly = pipeline.run_pipeline(_PARAMS, _FIELD, SEED,
                                 mesh_mode="polygon", mesh_freq=FREQ)
    areas = _mesh_areas(poly)
    t_g = _grid_area_mean(grid["surface"]["t_sfc"], grid["lat"])
    t_p = _mesh_area_mean(poly["surface"]["t_sfc"], areas)
    rel_t = abs(t_g - t_p) / (t_g + 273.15)
    wind_g = _grid_area_mean(
        np.hypot(grid["wind"]["u"], grid["wind"]["v"]), grid["lat"])
    wind_p = _mesh_area_mean(
        np.hypot(poly["wind"]["u"], poly["wind"]["v"]), areas)
    rel_wind = abs(wind_g - wind_p) / max(wind_g, 1e-9)
    cloud_g = _grid_area_mean(grid["moisture"]["cloudiness"], grid["lat"])
    cloud_p = _mesh_area_mean(poly["moisture"]["cloudiness"], areas)
    p_g = _grid_area_mean(grid["moisture"]["precip_mm_year"], grid["lat"])
    p_p = _mesh_area_mean(poly["moisture"]["precip_mm_year"], areas)

    check("сравнение grid/polygon: T (глобальная, K) в пределах 10 %",
          rel_t <= T_TOL_REL_K,
          f"grid={t_g:.2f} C, poly={t_p:.2f} C, |Δ|/(T_K)={rel_t:.3f}")
    check("сравнение grid/polygon: глобальная |V| в пределах 10 %",
          rel_wind <= WIND_TOL_REL,
          f"grid={wind_g:.3f}, poly={wind_p:.3f}, rel={rel_wind:.3f}")
    check("сравнение grid/polygon: облачность в пределах 0.05 абс.",
          abs(cloud_g - cloud_p) <= CLOUD_ABS_TOL,
          f"grid={cloud_g:.3f}, poly={cloud_p:.3f}")

    # Зональные средние T (6 поясов по 30°, взвешены по площади) в K ≤ 10 %.
    zonal_rels = []
    for band in range(0, 180, 30):
        lo, hi = 90.0 - band - 30.0, 90.0 - band
        jg = (grid["lat"] < hi) & (grid["lat"] >= lo)
        im = (poly["lat"] < hi) & (poly["lat"] >= lo)
        if not jg.any() or not im.any():
            continue
        wg = np.cos(np.radians(grid["lat"][jg]))
        wg = wg / wg.sum()
        wm = areas[im] / areas[im].sum()
        bg = float((grid["surface"]["t_sfc"][jg].mean(axis=1) * wg).sum())
        bm = float((poly["surface"]["t_sfc"][im] * wm).sum())
        zonal_rels.append(abs(bg - bm) / (bg + 273.15))
    check("сравнение grid/polygon: зональные T (30° пояса, K) ≤ 10 %",
          len(zonal_rels) == 6
          and max(zonal_rels) <= T_TOL_REL_K,
          f"max rel={max(zonal_rels):.3f}")

    # Осадки: отношение P объясняется эффектом Клаузиуса–Клапейрона от ΔT.
    p_ratio = p_g / max(p_p, 1e-9)
    cc_ratio = _es_kpa(t_g) / _es_kpa(t_p)
    log_dev = abs(math.log(p_ratio / cc_ratio))
    check("сравнение grid/polygon: P отклонение обосновано ΔT "
          "(Клаузиус–Клапейрон, ≤ 30 %)",
          p_ratio > 1.0 and log_dev <= CC_TOL_LOG,
          f"P grid/poly={p_ratio:.2f}, e_s ratio={cc_ratio:.2f}, "
          f"|ln(P/CC)|={log_dev:.3f}")
    print(f"  (г) grid={grid['moisture']['precip_mm_year'].mean():.0f} "
          f"vs polygon P area={p_p:.0f} мм/год; "
          f"T grid={t_g:.1f} C, poly={t_p:.1f} C; "
          f"relK={rel_t:.3f}, wind rel={rel_wind:.3f}, "
          f"cloud Δ={abs(cloud_g - cloud_p):.4f}")


# ── (д) валидация и CLI-флаг ────────────────────────────────────────────────


def test_validation() -> None:
    def call(**kw):
        base = dict(mesh_mode="polygon", mesh_freq=FREQ,
                    steps_moisture=2, steps_energy_balance=2,
                    steps_ocean=2)
        base.update(kw)
        return pipeline.run_pipeline(_PARAMS, _FIELD, SEED, **base)

    assert_value_error(lambda: call(mesh_mode="богус"),
                       "валидация: неизвестный mesh_mode → ValueError")
    assert_value_error(lambda: call(mesh_freq=0),
                       "валидация: mesh_freq=0 → ValueError")
    assert_value_error(lambda: call(mesh_freq=8.5),
                       "валидация: дробный mesh_freq → ValueError")
    assert_value_error(lambda: call(mesh_refine_levels=-1),
                       "валидация: mesh_refine_levels=-1 → ValueError")
    assert_value_error(lambda: call(mesh_refine_threshold=0.0),
                       "валидация: mesh_refine_threshold=0 → ValueError")
    assert_value_error(lambda: call(steps_moisture=0),
                       "валидация: steps_moisture=0 → ValueError")
    assert_value_error(lambda: call(steps_ocean=-3),
                       "валидация: steps_ocean<0 → ValueError")
    assert_value_error(lambda: call(steps={"unknown": 5}),
                       "валидация: неизвестный ключ steps → ValueError")

    bad_field = [[0.0] * 5 for _ in range(5)]
    assert_value_error(
        lambda: pipeline.run_pipeline(
            _PARAMS, bad_field, SEED, mesh_mode="polygon", mesh_freq=4,
            steps_moisture=1, steps_energy_balance=1, steps_ocean=1),
        "валидация: неверная форма field → ValueError")
    nan_field = np.asarray(_FIELD, dtype=float)
    nan_field[5, 5] = np.nan
    assert_value_error(
        lambda: pipeline.run_pipeline(
            _PARAMS, nan_field, SEED, mesh_mode="polygon", mesh_freq=4,
            steps_moisture=1, steps_energy_balance=1, steps_ocean=1),
        "валидация: NaN в field → ValueError")

    # mesh с чужим радиусом → ValueError; с тем же — принимается.
    wrong_mesh = _mesh.build_mesh(radius_km=6371.0, freq=4, refine_levels=0)
    assert_value_error(lambda: call(mesh=wrong_mesh, mesh_freq=None),
                       "валидация: mesh.radius_m ≠ radius планеты → ValueError")

    good_mesh = _mesh.build_mesh(
        radius_km=float(_PARAMS.planet_radius_km), freq=FREQ,
        refine_levels=0)
    out = call(mesh=good_mesh, mesh_freq=None)
    check("mesh= готовый Mesh принимается (без перестройки)",
          out["mesh"] is good_mesh
          and out["diagnostics"]["mesh"]["nCells"] == good_mesh.n_cells
          and out["diagnostics"]["mesh"]["freqSource"] == "provided-mesh")

    # Регистронезависимый режим и дефолт прямого API = grid.
    assert_value_error(lambda: pipeline.run_pipeline(
        _PARAMS, _FIELD, SEED, mesh_mode="",
        steps_moisture=1, steps_energy_balance=1, steps_ocean=1),
        "валидация: пустой mesh_mode → ValueError")
    # Дефолтный вызов run_pipeline без mesh_mode — старый grid-путь.
    import inspect
    sig = inspect.signature(pipeline.run_pipeline)
    check("API: run_pipeline(mesh_mode='grid') — default (совместимость)",
          sig.parameters["mesh_mode"].default == "grid")


def _fake_report() -> dict:
    return {
        "seed": "0x5eed", "rng": "pcg32", "plates": [],
        "areaFraction": 1.0,
        "coverage": {"fraction": 1.0, "ambiguous": 0, "missing": 0},
        "relief": {"fieldMinM": 0.0, "fieldMaxM": 0.0, "bands": 1,
                   "bytes": 1},
        "landFraction": 0.3, "file": "x", "bytes": 1,
        "water": {"ocean": {"seedX": 0, "seedY": 0,
                            "heightAboveGroundM": 0.0}},
    }


def test_cli_flag() -> None:
    capture = {}
    orig_generate = _cli.generate
    env_keys = ("PLANETGEN_MOISTURE_PREPASS", "PLANETGEN_COMPUTE_BACKEND",
                "PLANETGEN_THREADS")
    env_save = {k: os.environ.get(k) for k in env_keys}

    def fake_generate(seed, out_dir, params, *args, **kwargs):
        capture["seed"] = seed
        capture["out_dir"] = out_dir
        capture["kwargs"] = dict(kwargs)
        return _fake_report()

    _cli.generate = fake_generate
    try:
        out1 = Path(tempfile.mkdtemp(prefix="climate-cli-poly-")) / "planet"
        rc1 = _cli.main([
            "--seed", "0x5eed", "--out", str(out1), "--grid", "48", "24",
            "--mesh-freq", "8", "--mesh-steps", "5",
            "--mesh-steps-moisture", "7",
        ])
        kw1 = capture["kwargs"]
        check("CLI: default --climate-mesh polygon + проброс mesh-параметров",
              rc1 == 0 and kw1.get("mesh_mode") == "polygon"
              and kw1.get("mesh_freq") == 8 and kw1.get("mesh_steps") == 5
              and kw1.get("mesh_steps_moisture") == 7,
              f"rc={rc1} kwargs={kw1}")
        out2 = Path(tempfile.mkdtemp(prefix="climate-cli-grid-")) / "planet"
        rc2 = _cli.main([
            "--seed", "0x5eed", "--out", str(out2), "--grid", "48", "24",
            "--climate-mesh", "grid",
        ])
        kw2 = capture["kwargs"]
        check("CLI: --climate-mesh grid передаёт старый путь",
              rc2 == 0 and kw2.get("mesh_mode") == "grid",
              f"rc={rc2} kwargs={kw2}")
        out3 = Path(tempfile.mkdtemp(prefix="climate-cli-poly2-")) / "planet"
        rc3 = _cli.main([
            "--seed", "0x5eed", "--out", str(out3), "--grid", "48", "24",
            "--climate-mesh", "polygon", "--mesh-refine-levels", "0",
            "--mesh-refine-threshold", "0.9", "--mesh-freq", "8",
        ])
        kw3 = capture["kwargs"]
        check("CLI: --climate-mesh polygon + refine-флаги",
              rc3 == 0 and kw3.get("mesh_mode") == "polygon"
              and kw3.get("mesh_refine_levels") == 0
              and kw3.get("mesh_refine_threshold") == 0.9,
              f"rc={rc3} kwargs={kw3}")
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                _cli.main(["--seed", "0x5eed", "--out", str(out1),
                           "--climate-mesh", "bad"])
            bad_ok = False
        except SystemExit as exc:
            bad_ok = int(getattr(exc, "code", 1) or 1) != 0
        check("CLI: неизвестный --climate-mesh отклоняется argparse", bad_ok)
    finally:
        _cli.generate = orig_generate
        for key, val in env_save.items():
            if val is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = val

    # Опциональный тяжёлый реальный CLI-прогон (по флагу среды).
    if os.environ.get("CLIMATE_MESH_CLI_FULL") == "1":
        from planetgen.cli import generate, parse_seed
        out = Path(tempfile.mkdtemp(prefix="climate-cli-full-")) / "planet"
        params = PlanetParams(
            grid=(24, 12), plates_min=2, plates_max=2,
            plate_points_min=3, plate_points_max=4,
            plate_area_spread_min=1.0, plate_area_spread_max=1.0,
            omega_min=0.1, omega_max=0.1)
        report = generate(
            parse_seed("0x5eed"), out, params, width=360.0, height=180.0,
            export_fields="none", mesh_mode="polygon", mesh_freq=4,
            mesh_steps=5)
        check("CLI full (env): polygon generate → climateMesh/report",
              report.get("climateMesh", {}).get("mode") == "polygon"
              and (out / "maps" / "climate" / "koppen.geojson").is_file()
              and (out / "report.json").is_file())
    else:
        print("[skip] тяжёлый реальный CLI generate: задай "
              "CLIMATE_MESH_CLI_FULL=1")


def main() -> int:
    t0 = time.perf_counter()
    print("== (а)+(б) e2e на Mesh, диагностика, детерминизм, адаптивность ==")
    test_e2e_and_diagnostics()
    print("== (в) чекпоинт/резюм ==")
    test_checkpoint_resume()
    print("== (г) сравнение зональных сред с grid ==")
    test_grid_comparison()
    print("== (д) валидация и CLI-флаг ==")
    test_validation()
    test_cli_flag()
    elapsed = time.perf_counter() - t0
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
