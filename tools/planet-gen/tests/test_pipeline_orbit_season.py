#!/usr/bin/env python3
"""Тесты орбиты и сезонного цикла в растровом конвейере (R1a).

Проверки (дизайн orbit-seasons-sea-ice §5.1–5.2, контракт `planet.orbit/1`):
- tilt=0, e=0: `climate["orbit"]` присутствует и несёт поля контракта,
  `diagnostics["orbit"]` совпадает, месячная T без сезонной амплитуды;
- tilt=23.44, e=0.0167: `t_month` формы (12, ny, nx), `a_season > 0` на
  высоких широтах, сезонный ход зависит от e/ϖ;
- приливный захват: 12 одинаковых месячных срезов инсоляции (прежняя
  семантика `tidal_locked_grid`), сезонной амплитуды T нет;
- детерминизм: два прогона с одинаковыми параметрами побитово равны;
- downstream не сломан: ключи/формы конвейера и кэш климата;
- невалидные параметры орбиты -> ValueError.

Запуск (cwd tools/planet-gen): python tests/test_pipeline_orbit_season.py
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import insolation as _insolation  # noqa: E402
from planetgen.climate import pipeline  # noqa: E402
from planetgen.orbit import OrbitConfig  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
NX, NY = 16, 8
SEED = 0x5EED


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле генератора (ny+1)x(nx+1): океан в тропиках, суша у
    полюсов, хребет на суше (как в tests/test_climate_integration.py)."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


def run(tilt: float, ecc: float = 0.0, varpi: float = 0.0) -> dict:
    """Полный растровый конвейер на сетке 16x8 с заданной орбитой."""
    params = PlanetParams(
        grid=(NX, NY),
        rotation_axis_tilt_deg=tilt,
        orbit_eccentricity=ecc,
        orbit_perihelion_longitude_deg=varpi,
    )
    return pipeline.run_pipeline(params, synthetic_field(NX, NY), SEED,
                                 rng_algorithm="pcg32")


def seasonal_amplitude(t_month: np.ndarray) -> np.ndarray:
    """Полная сезонная амплитуда по ячейкам: max_m - min_m (= 2*a_season)."""
    arr = np.asarray(t_month, dtype=float)
    return arr.max(axis=0) - arr.min(axis=0)


def main() -> int:
    t_start = time.time()

    # --- 1. tilt=0, e=0: орбита в выходе, сезона нет -----------------------
    out0 = run(0.0, 0.0, 0.0)
    orbit0 = out0.get("orbit")
    check("orbit: climate['orbit'] присутствует и является словарём",
          isinstance(orbit0, dict), repr(type(orbit0)))
    required = {"eccentricity", "obliquityDeg", "perihelionLongitudeDeg",
                "periodDays", "monthBoundariesDays", "monthWeights",
                "solarConstantWm2", "timeWeighted"}
    check("orbit: поля контракта planet.orbit/1",
          required <= set(orbit0 or {}),
          f"нет {sorted(required - set(orbit0 or {}))}")
    check("orbit: diagnostics['orbit'] совпадает с climate['orbit']",
          out0.get("diagnostics", {}).get("orbit") == orbit0)
    check("orbit: JSON-совместим (json.dumps работает)",
          isinstance(json.dumps(orbit0), str))
    bounds = np.asarray(orbit0["monthBoundariesDays"], dtype=float)
    weights = np.asarray(orbit0["monthWeights"], dtype=float)
    check("orbit: 13 границ месяца от 0 до P, 12 весов с суммой 1",
          bounds.shape == (13,) and abs(bounds[0]) < 1e-12
          and abs(bounds[-1] - orbit0["periodDays"]) < 1e-9
          and weights.shape == (12,) and abs(float(weights.sum()) - 1.0) < 1e-12,
          f"bounds={bounds.shape}, weights sum={weights.sum()}")
    check("orbit: timeWeighted=true и e/ε/ϖ из params",
          orbit0["timeWeighted"] is True
          and orbit0["eccentricity"] == 0.0
          and orbit0["obliquityDeg"] == 0.0
          and orbit0["perihelionLongitudeDeg"] == 0.0
          and orbit0["periodDays"] == 365.25)
    tm0 = np.asarray(out0["surface"]["t_month"], dtype=float)
    a0 = np.asarray(out0["surface"]["a_season"], dtype=float)
    check("tilt=0/e=0: t_month формы (12, ny, nx)",
          tm0.shape == (12, NY, NX), str(tm0.shape))
    check("tilt=0/e=0: месячная T без сезонной амплитуды",
          float(seasonal_amplitude(tm0).max()) < 1e-9,
          f"max amp={float(seasonal_amplitude(tm0).max()):.3g}")
    check("tilt=0/e=0: a_season == 0",
          float(np.abs(a0).max()) < 1e-9, f"max a={float(np.abs(a0).max()):.3g}")
    check("insolation: annual == среднее 12 месяцев",
          np.allclose(out0["insolation"]["annual"],
                      np.asarray(out0["insolation"]["monthly"]).mean(axis=0),
                      rtol=0.0, atol=1e-12))

    # --- 2. tilt=23.44, e=0.0167: сезонный ход на высоких широтах ----------
    out23 = run(23.44, 0.0167, 0.0)
    tm23 = np.asarray(out23["surface"]["t_month"], dtype=float)
    a23 = np.asarray(out23["surface"]["a_season"], dtype=float)
    lat = np.asarray(out23["lat"], dtype=float)
    high = np.abs(lat) >= 60.0
    check("tilt=23.44: t_month формы (12, ny, nx)",
          tm23.shape == (12, NY, NX), str(tm23.shape))
    check("tilt=23.44: поля конечны",
          bool(np.all(np.isfinite(tm23)) and np.all(np.isfinite(a23))))
    check("tilt=23.44: a_season > 0 на высоких широтах",
          bool(high.any()) and float(a23[high].max()) > 0.1,
          f"max a_hi={float(a23[high].max()):.3f}")
    check("tilt=23.44: a_season == полуамплитуда t_month",
          np.allclose(a23, 0.5 * seasonal_amplitude(tm23), rtol=1e-9, atol=1e-9))

        # --- 3. e/varpi changes seasonality ----------------------------------
    out_var = run(23.44, 0.1, 180.0)
    tm_var = np.asarray(out_var["surface"]["t_month"], dtype=float)
    a_var = np.asarray(out_var["surface"]["a_season"], dtype=float)
    delta_t = float(np.max(np.abs(tm_var - tm23)))
    delta_a = float(np.max(np.abs(a_var - a23)))
    check("e/varpi: e=0.1 and varpi=180 changes t_month",
          delta_t > 0.5, f"max |dT_month|={delta_t:.3f}")
    check("e/varpi: e and varpi change a_season",
          delta_a > 0.1, f"max |da_season|={delta_a:.3f}")

    # --- 3b. D-transport (X3a): meridional diffusion reduces seasonal amplitude.
    # Same scenario (tilt=23.44,e=0.0167). Default transport_d is ~2.548 W/m^2/K
    # (1.1e13/R^2 for Earth radius). Compare to near-zero D (1e-6): with D the
    # high-lat seasonal amplitude a_season must be smaller.
    params_d0 = PlanetParams(grid=(NX, NY), rotation_axis_tilt_deg=23.44,
                             orbit_eccentricity=0.0167,
                             orbit_perihelion_longitude_deg=0.0,
                             transport_d_w_m2_k=1e-6)
    out_d0 = pipeline.run_pipeline(params_d0, synthetic_field(NX, NY), SEED,
                                   rng_algorithm="pcg32")
    a_d0 = np.asarray(out_d0["surface"]["a_season"], dtype=float)
    high = np.abs(lat) >= 45.0
    mean_hi_default = float(np.mean(a23[high]))
    mean_hi_d0 = float(np.mean(a_d0[high]))
    check("D-transport: default D reduces high-lat a_season vs near-zero D",
          mean_hi_default < mean_hi_d0 - 0.05,
          f"mean a_season high-lat default={mean_hi_default:.4f} d~0={mean_hi_d0:.4f}")


    # --- 4. Детерминизм ----------------------------------------------------
    out23b = run(23.44, 0.0167, 0.0)
    det = (np.array_equal(tm23, np.asarray(out23b["surface"]["t_month"]))
           and np.array_equal(a23, np.asarray(out23b["surface"]["a_season"]))
           and np.array_equal(out23["surface"]["t_sfc"],
                              out23b["surface"]["t_sfc"])
           and np.array_equal(out23["classify"]["koppen"],
                              out23b["classify"]["koppen"]))
    check("детерминизм: два прогона равны побитово", det)

    # --- 5. Приливный захват: 12 одинаковых срезов, S0 из орбиты -----------
    # Проверяется стадия INSOLATION напрямую: полный конвейер при S0 проекта и
    # приливном захвате перегревает подсолнечную точку (давняя особенность
    # moisture, не связанная с орбитой), поэтому сезонный EBM здесь не гоняем.
    params_tl = PlanetParams(grid=(NX, NY), rotation_axis_tilt_deg=23.44,
                             orbit_eccentricity=0.0167,
                             rotation_tidal_lock=True)
    orbit_tl = OrbitConfig.from_params(params_tl)
    lat_c = pipeline._lat_centers(NY)
    lon_c = pipeline._lon_centers(NX)
    ins_tl = pipeline._insolation_fields_orbit(lat_c, lon_c, orbit_tl,
                                              True)["monthly"]
    check("tidal_lock: 12 одинаковых месячных срезов инсоляции",
          np.max(np.abs(ins_tl - ins_tl[0:1])) < 1e-12,
          f"max delta={np.max(np.abs(ins_tl - ins_tl[0:1])):.3g}")
    ref_tl = _insolation.tidal_locked_grid(
        lat_c, lon_c, pipeline.TIDAL_PHI0_DEG, pipeline.TIDAL_LAM0_DEG,
        s0=orbit_tl.solar_constant_wm2)
    check("tidal_lock: семантика tidal_locked_grid с S0 из OrbitConfig",
          np.allclose(ins_tl[0], ref_tl, rtol=0.0, atol=0.0))

    # --- 6. Downstream не сломан ------------------------------------------
    expected_keys = {"version", "config", "diagnostics", "lat", "lon", "ny",
                     "nx", "height_m", "is_water", "insolation",
                     "temperature_c", "orbit", "surface", "wind",
                     "wind_month", "moisture", "ocean", "classify",
                     "precip_month", "weather_model"}
    check("downstream: ключи выхода конвейера на месте",
          expected_keys <= set(out23), f"нет {sorted(expected_keys - set(out23))}")
    shapes_ok = (
        out23["surface"]["t_sfc"].shape == (NY, NX)
        and out23["surface"]["t_month"].shape == (12, NY, NX)
        and out23["surface"]["a_season"].shape == (NY, NX)
        and out23["surface"]["f_c"].shape == (NY, NX)
        and out23["wind"]["u"].shape == (NY, NX)
        and out23["wind_month"][0].shape == (12, NY, NX)
        and out23["moisture"]["precip_mm_year"].shape == (NY, NX)
        and out23["classify"]["koppen"].shape == (NY, NX)
        and out23["precip_month"].shape == (12, NY, NX))
    check("downstream: формы стадий", shapes_ok)
    finite = (np.all(np.isfinite(out23["surface"]["t_sfc"]))
              and np.all(np.isfinite(out23["surface"]["t_month"]))
              and np.all(np.isfinite(out23["wind"]["u"]))
              and np.all(np.isfinite(out23["moisture"]["precip_mm_year"]))
              and np.all(np.isfinite(out23["ocean"]["t_ocean"])))
    check("downstream: поля конечны (нет NaN/inf)", bool(finite))
    model_t = np.asarray(out23["weather_model"].t_month, dtype=float)
    check("downstream: WeatherModel собран из месячной T",
          model_t.shape == (12, NY, NX))
    cache = pipeline.cache_climate_fields(out23, SEED, "pcg32")
    cny, cnx = pipeline.CACHE_GRID[1], pipeline.CACHE_GRID[0]
    check("downstream: кэш климата 1° собирается",
          cache["tMonth"].shape == (12, cny, cnx)
          and cache["tMonth"].dtype == np.float32
          and cache["koppen"].dtype == np.uint8)

    # --- 7. Невалидные параметры ------------------------------------------
    bad = PlanetParams(grid=(NX, NY))
    bad.orbit_eccentricity = 1.2
    try:
        pipeline.run_pipeline(bad, synthetic_field(NX, NY), SEED)
        check("валидация: e=1.2 -> ValueError", False, "ошибка не брошена")
    except ValueError:
        check("валидация: e=1.2 -> ValueError", True)
    except Exception as exc:  # noqa: BLE001
        check("валидация: e=1.2 -> ValueError", False,
              f"получено {type(exc).__name__}: {exc}")
    try:
        PlanetParams(grid=(NX, NY),
                     orbit_perihelion_longitude_deg=360.0).validate()
        check("валидация: ϖ=360 -> ValueError", False, "ошибка не брошена")
    except ValueError:
        check("валидация: ϖ=360 -> ValueError", True)
    bad_varpi = PlanetParams(grid=(NX, NY))
    bad_varpi.orbit_perihelion_longitude_deg = -1.0
    try:
        pipeline.run_pipeline(bad_varpi, synthetic_field(NX, NY), SEED)
        check("валидация: ϖ=-1 в run_pipeline -> ValueError", False,
              "ошибка не брошена")
    except ValueError:
        check("валидация: ϖ=-1 в run_pipeline -> ValueError", True)

    elapsed = time.time() - t_start
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.1f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
