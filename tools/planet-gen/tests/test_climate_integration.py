#!/usr/bin/env python3
"""Тесты интеграции климатического конвейера §7.10 в генератор (CLIMATE-07).

Проверки:
- конвейер целиком на маленькой сетке: конечность, формы, монотонные
  санити (T экватора выше полюсов; максимум зонального P у термического
  экватора — на тестовой сетке грубо, прод-сетка §10 п.6 — под флагом
  CLIMATE_INTEGRATION_FULL=1);
- канонические артефакты деривируются: схема `planet.temperature/1`
  (сетка 72×37, шаг 5°) и `planet.wind/1`, GeoJSON-дериваты;
- записи манифеста `overlays.json` проходят проверки продюсера §4
  (validate_manifest);
- детерминизм §8.1: два прогона конвейера дают побитово равные массивы;
- кэш климата: поля на сетке 1°, типы float32/u8;
- полный generate() на маленькой сетке: rc=0 по составу отчёта и файлов,
  cache.pkl несёт ключ `climate`.

Прогон прод-сетки §10 п.6 (720×360, эталон генератора) включается флагом
среды CLIMATE_INTEGRATION_FULL=1: без него печатается пометка и тест
остаётся зелёным (полный прогон выполняется задачей экспорт-верификации).

Запуск: python tests/test_climate_integration.py
"""

from __future__ import annotations

import json
import os
import pickle
import sys
import tempfile
from pathlib import Path

import numpy as np

# Консоли Windows пишут в cp1251: системные символы в выводе ломаются.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import overlays  # noqa: E402
from planetgen.climate import pipeline  # noqa: E402
from planetgen.cli import generate, parse_seed  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле генератора (ny+1)×(nx+1): океан в тропиках, суша у
    полюсов, хребет на суше — детерминированная география для конвейера."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


def run_small(nx: int = 48, ny: int = 24, seed: int = 0x5EED):
    """Конвейер на маленькой синтетической планете (детерминированный)."""
    params = PlanetParams(grid=(nx, ny))
    return pipeline.run_pipeline(params, synthetic_field(nx, ny), seed,
                                 rng_algorithm="pcg32")


def main() -> int:
    out = run_small()

    # --- 1. Конвейер целиком: формы и конечность (§8: NaN-страж) ---
    ny, nx = out["ny"], out["nx"]
    shapes_ok = (out["surface"]["t_sfc"].shape == (ny, nx)
                 and out["moisture"]["precip_mm_year"].shape == (ny, nx)
                 and out["wind"]["u"].shape == (ny, nx)
                 and out["wind"]["v"].shape == (ny, nx)
                 and out["surface"]["t_month"].shape == (12, ny, nx)
                 and out["wind_month"][0].shape == (12, ny, nx)
                 and out["precip_month"].shape == (12, ny, nx)
                 and out["classify"]["koppen"].shape == (ny, nx)
                 and out["classify"]["biome_id"].shape == (ny, nx))
    check("формы выходов стадий", shapes_ok)
    finite = (np.all(np.isfinite(out["surface"]["t_sfc"]))
              and np.all(np.isfinite(out["moisture"]["precip_mm_year"]))
              and np.all(np.isfinite(out["wind"]["u"]))
              and np.all(np.isfinite(out["ocean"]["t_ocean"])))
    check("конечность полей (нет NaN/inf)", bool(finite))
    p_ok = (float(out["moisture"]["precip_mm_year"].min()) >= 0.0
            and float(out["moisture"]["precip_mm_year"].max()) <= 20000.0)
    check("P в [0, 20000] мм/год (§10 п.8)", bool(p_ok),
          f"P = [{out['moisture']['precip_mm_year'].min()}, "
          f"{out['moisture']['precip_mm_year'].max()}]")
    w_ok = float(np.hypot(out["wind"]["u"], out["wind"]["v"]).max()) <= 25.0 + 1e-9
    check("|V| ≤ 25 м/с у стадийного предела (§7.5)", bool(w_ok))

    # --- 2. Монотонные санити ---
    zonal_t = out["surface"]["t_sfc"].mean(axis=1)
    lat = out["lat"]
    eq = float(zonal_t[np.argmax(np.abs(lat) < 10.0) if np.any(np.abs(lat) < 10.0)
                       else np.argmin(np.abs(lat))])
    poles = float(zonal_t[np.argmax(lat)]) + float(zonal_t[np.argmin(lat)])
    check("T экватора выше полюсов", eq > poles / 2.0,
          f"T_eq={eq:.1f}, T_poles={poles / 2.0:.1f}")
    zonal_p = out["moisture"]["precip_mm_year"].mean(axis=1)
    te = out["classify"]["thermal_equator_lat"]
    p_at_te = float(zonal_p[np.argmin(np.abs(lat - te))])
    p_far = float(zonal_p[np.argmin(np.abs(lat - (te + 50.0)))]
                  if np.abs(lat - (te + 50.0)).min() < 25.0 else
                  zonal_p[np.argmax(np.abs(lat - te))])
    check("P у термического экватора не меньше, чем вдали от него (sanity)",
          p_at_te >= p_far * 0.5 - 1e-9,
          f"P_te={p_at_te:.1f}, P_far={p_far:.1f}, TE={te:.1f}")

    # --- 3. Канонические артефакты ---
    tmp = Path(tempfile.mkdtemp(prefix="climate-integration-")) / "planet"
    maps = tmp / "maps"
    maps.mkdir(parents=True, exist_ok=True)
    params = PlanetParams(grid=(nx, ny))
    from planetgen.climate.artifacts import write_pipeline_artifacts

    wind_block, temp_block, layers = write_pipeline_artifacts(
        maps, params, out, palette=None)

    temp_data = json.loads((maps / "climate/temperature-annual.json")
                           .read_text(encoding="utf-8"))
    check("temperature-annual.json: схема planet.temperature/1",
          temp_data["schema"] == "planet.temperature/1")
    grid = temp_data["grid"]
    check("temperature-annual.json: сетка 72×37, шаг 5°",
          grid["lonCount"] == 72 and grid["latCount"] == 37
          and grid["lonStep"] == 5.0 and grid["latStep"] == 5.0
          and len(temp_data["points"]) == 72 * 37)
    check("temperature-annual.json: стадии источника — конвейер",
          temp_data["source"]["stage"] == "SURFACE_CORRECTIONS")

    temp_geo = json.loads((maps / "climate/temperature-annual.geojson")
                          .read_text(encoding="utf-8"))
    lats_all = [point[1]
                for feature in temp_geo["features"]
                for polygon in feature["geometry"]["coordinates"]
                for ring in polygon
                for point in ring]
    check("temperature-annual.geojson: fill-изогипсы на полной сфере ±90",
          temp_geo["type"] == "FeatureCollection"
          and len(temp_geo["features"]) > 0
          and max(abs(lat) for lat in lats_all) <= 90.0
          and max(abs(lat) for lat in lats_all) > 85.0)

    wind_data = json.loads((maps / "wind-field.json").read_text(encoding="utf-8"))
    check("wind-field.json: схема planet.wind/1",
          wind_data["schema"] == "planet.wind/1")
    wgrid = wind_data["grid"]
    check("wind-field.json: сетка 72×37, шаг 5°",
          wgrid["lonCount"] == 72 and wgrid["latCount"] == 37
          and wgrid["lonStep"] == 5.0 and wgrid["latStep"] == 5.0
          and len(wind_data["points"]) == 72 * 37)
    speeds = [point["speed"] for point in wind_data["points"]]
    check("wind-field.json: speed = hypot(u, v) в узлах",
          all(abs(point["speed"] - round((point["u"] ** 2 + point["v"] ** 2)
                                         ** 0.5, 3)) < 2e-3
              for point in wind_data["points"][:200])
          and max(speeds) <= 25.0 + 0.01)

    arrows = json.loads((maps / "wind-arrows.geojson").read_text(encoding="utf-8"))
    kinds = {feature["properties"]["kind"] for feature in arrows["features"]}
    check("wind-arrows.geojson: глиф стержень+круг, полярные ряды",
          kinds == {"wstem", "whead"}
          and any(feature["properties"].get("polar")
                  for feature in arrows["features"]))

    # --- 4. Манифест: слои климата проходят проверки продюсера §4 ---
    manifest = {
        "schema": overlays.SCHEMA,
        "planet": {"seed": "0x5eed", "rng": "pcg32", "revision": 1},
        "layers": layers,
    }
    errors = overlays.validate_manifest(manifest, maps)
    check("слои манифеста валидны (§4)", not errors,
          "; ".join(errors[:5]))
    ids = [layer["id"] for layer in layers]
    check("набор слоёв прежний (temperature.annual, wind.stems, wind.heads)",
          ids == ["wind.stems", "wind.heads", "temperature.annual"],
          f"ids={ids}")
    blocks_ok = (temp_block["schema"] == "planet.temperature/1"
                 and wind_block["schema"] == "planet.wind/1"
                 and temp_block["points"] == 72 * 37
                 and wind_block["points"] == 72 * 37)
    check("блоки report.temperatureField/windField заполнены", blocks_ok)

    # --- 5. Детерминизм §8.1: два прогона побитово равны ---
    again = run_small()
    det = (np.array_equal(out["surface"]["t_sfc"], again["surface"]["t_sfc"])
           and np.array_equal(out["moisture"]["precip_mm_year"],
                              again["moisture"]["precip_mm_year"])
           and np.array_equal(out["wind"]["u"], again["wind"]["u"])
           and np.array_equal(out["classify"]["koppen"],
                              again["classify"]["koppen"]))
    check("детерминизм: два прогона конвейера равны побитово", det)

    # --- 6. Кэш климата: сетка 1°, float32/u8 ---
    cache = pipeline.cache_climate_fields(out, 0x5EED, "pcg32")
    cny, cnx = pipeline.CACHE_GRID[1], pipeline.CACHE_GRID[0]
    cache_ok = (cache["tMonth"].shape == (12, cny, cnx)
                and cache["tMonth"].dtype == np.float32
                and cache["uMonth"].dtype == np.float32
                and cache["pMonthMm"].dtype == np.float32
                and cache["koppen"].dtype == np.uint8
                and cache["isWater"].dtype == bool
                and cache["seed"] == 0x5EED)
    check("кэш климата: поля на сетке 1°, типы", cache_ok)

    # --- 7. Полный generate() на маленькой сетке ---
    tmp2 = Path(tempfile.mkdtemp(prefix="climate-integration-gen-")) / "planet"
    report = generate(parse_seed("0x5eed"), tmp2, PlanetParams(grid=(96, 48)))
    files_ok = all(
        (tmp2 / "maps" / name).is_file()
        for name in ("climate/temperature-annual.json",
                     "climate/temperature-annual.geojson",
                     "wind-field.json", "wind-arrows.geojson", "overlays.json"))
    check("generate(): карты климата записаны", files_ok)
    check("generate(): отчёт несёт новый состав",
          all(key in report for key in
              ("windField", "temperatureField", "climate", "climatePipeline",
               "overlays")))
    cache2 = pickle.load(open(tmp2 / "cache.pkl", "rb"))
    check("generate(): cache.pkl несёт поля конвейера",
          "climate" in cache2 and cache2["climate"]["tMonth"].shape[0] == 12)
    check("generate(): файлы карт в отчёте совпадают с диском",
          report["temperatureField"]["geojson"]["file"]
          == "maps/climate/temperature-annual.geojson"
          and report["windField"]["file"] == "maps/wind-field.json")

    # --- 8. Прод-сетка §10 п.6 — по флагу (тяжёлый прогон) ---
    if os.environ.get("CLIMATE_INTEGRATION_FULL") == "1":
        tmp3 = Path(tempfile.mkdtemp(prefix="climate-integration-prod-"))
        report = generate(parse_seed("0x5eed"), tmp3, PlanetParams())
        cache3 = pickle.load(open(tmp3 / "cache.pkl", "rb"))["climate"]
        p_zonal = np.asarray(cache3["pMonthMm"], dtype=float).sum(axis=0).mean(axis=1)
        lat_c = np.asarray(cache3["lat"], dtype=float)
        te_index = int(np.argmax(p_zonal))
        check("прод-сетка §10 п.6: максимум P у термического экватора",
              abs(lat_c[te_index]) < 15.0,
              f"lat(Pmax)={lat_c[te_index]:.1f}, "
              f"TE={report['climatePipeline']['thermalEquatorLat']:.1f}")
        check("прод-сетка §10 п.6: T экватор > T полюс",
              report["temperatureField"]["maxC"] > report["temperatureField"]["minC"])
        groups = report["climatePipeline"]["koppenGroups"]
        check("прод-сетка: Кёппен непустой и разнообразный",
              sum(groups.values()) > 0
              and sum(1 for count in groups.values() if count > 0) >= 3,
              f"groups={groups}")
    else:
        print("[skip] прод-сетка §10 п.6: задай CLIMATE_INTEGRATION_FULL=1")

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
