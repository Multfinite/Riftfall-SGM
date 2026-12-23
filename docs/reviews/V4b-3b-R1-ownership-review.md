# VEC-V4b-3b-R1: CLI ownership switch review

Дата: 2026-12-23
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-3b-ownership-switch.md`, `tools/planet-gen/planetgen/cli.py`, `tools/planet-gen/planetgen/vector_regions/vector_cli.py`, `tools/planet-gen/tests/test_cli_vector_engine.py`, эталон `docs/plans/vector-regions-design.md` §11 (D1), `docs/reviews/V4b-3a-vector-pipeline.md`.

## Вердикт

fail (доработать)

## Блокеры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/vector_cli.py:62` | `moisture_out` при вызове `_weather.build_weather_model` содержит только `cloudiness` и `w`; не хватает обязательного ключа `precip_mm_year` (build_weather_model обращается к `moisture_out["precip_mm_year"]`). | Реальный прогон векторной CLI ветки падает с `KeyError: 'precip_mm_year'`; тест покрывает векторную ветку только моком (`fake_run_pipeline_vector_cli`), поэтому этот дефект не обнаружен. | Добавить `"precip_mm_year": <проецируемое annual precip (ny,nx)>` в `moisture_out`. |

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/cli.py:1192` | `report["climateEngine"]["default"]` жёстко `"vector"`; для `engine="mesh"`/`"grid"` это неверно. | report должна отражать реально разрешённый engine. | Заполнять фактическим `climate_engine_resolved`. |
| `tools/planet-gen/planetgen/cli.py:615` | При vector-движении `mesh_mode` получает значение по умолчанию `"polygon"` и попадает в `report["climateEngine"]["meshMode"]`, хотя vector-ветка игнорирует mesh_mode. | Путаница в report для vector. | Для engine="vector" фиксировать meshMode как None/не применимо или явно документировать. |
| `tools/planet-gen/planetgen/cli.py:1122-1131` | Векторная ветка не передаёт `lakes`, `reporter`, `checkpoint`, `checkpoint_path`, `inputs_digest`, `checkpoint_every`, `on_layer_ready` (reference-ветка передаёт). | run_pipeline_vector не поддерживает эти параметры; известное ограничение, но поведение не согласовано с reference-веткой. | Зафиксировать ограничение в report/докментации или добавить поддержку. |
| `tools/planet-gen/planetgen/cli.py:497` | Параметр `_build_inputs_digest(..., climate_engine: str = "mesh")` — несоответствует фактическому default ("vector"). | Digest может содержать неверный engine при вызове без аргумента. | Поменять default на `"vector"`. |
| `tools/planet-gen/tests/test_cli_vector_engine.py` | Тест не проверяет текст предупреждения для legacy `--climate-mesh`, не проверяет digest (engine входит в digest), не проверяет report.climateEngine полей для reference-режимов, не assert'ит аргументы vector-ветки (seed/field/params/steps/export/min_area). | Тест частично вакуумный. | Добавить проверки warning-текста, digest, report для mesh/grid и kwargs vector-ветки. |
| `tools/planet-gen/tests/test_cli_vector_engine.py` | Задача ссылалась на `tests/test_cli_climate_engine.py`; фактически тест — `tests/test_cli_vector_engine.py` (переименован в 45218a7). | Номенклатура отчёта расходится с задачей. | Уточнить в отчёте. |

## Проверенные пункты

- `--climate-engine` принимает `auto|vector|mesh|grid`; без флагов default = `vector`; help честно говорит «vector (V4b-3b DEFAULT, domain/relief-anchored vector pipeline) | mesh (reference/debug polygon mesh) | grid (reference/debug raster grid) | auto (alias of vector)».
- `--climate-mesh` default изменён с `"polygon"` на `None`; help помечает DEPRECATED; явный `--climate-mesh polygon|grid` без `--climate-engine` выбирает reference-движок (`grid`/`mesh`) и печатает WARN (проверено: `[WARN] --climate-mesh is deprecated...`); `auto` разворачивается в `vector`.
- Ветка vector импортирует `run_pipeline_vector_cli` из `planetgen.vector_regions.vector_cli` (файл `tools/planet-gen/planetgen/vector_regions/vector_cli.py`). С вызовом: `seed=seed, field=field, params=params, rng_algorithm=algorithm, sea_level=0.0, steps=mesh_steps, steps_moisture=steps_override["moisture"], steps_energy=steps_override["energy_balance"], steps_ocean=steps_override["ocean"], dt_seconds=None, export=True, min_area_m2=0.0` — все аргументы совпадают со сигнатурой `run_pipeline_vector_cli`.
- Промежуточный сломанный снимок 4ba3703 (cli импортировал `run_pipeline_vector_cli` из `vector_pipeline`, которого там не было) исправлен в 45218a7: адаптер (`run_pipeline_vector_cli` + `vector_result_to_cli_climate`) живёт в новом `vector_regions/vector_cli.py`; `vector_pipeline.py` восстановлен к HEAD (без пересечения с V4b-3a); сломанный `tests/test_cli_climate_engine.py` удалён и заменён `tests/test_cli_vector_engine.py`.
- Reference-ветка (mesh/grid) вызывает прежний `run_pipeline` без изменений (те же kwargs, что до switch).
- Digest: `_build_inputs_digest` теперь включает `"climateEngine": str(climate_engine_resolved)` и вызывается с `climate_engine=climate_engine_resolved`.
- report: `report["climateEngine"] = {engine, meshMode, default, legacyClimateMeshFlag, note}`; для vector-ветки добавляется `report["climateVector"]` (mode, pipeline, version, nDomains, nEdges, projection, note) через ветку `elif climate.get("climate_engine") == "vector"`.
- Adapter `vector_result_to_cli_climate`: проекция nearest-domain-centroid детерминирована (два прогона дали байт-в-байт совпадающие массивы); `diagnostics["projection"] = "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)"` (точный текст: `nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)`); stage-физика не перезапускается (адаптер только проецирует domain-результаты); форма climate dict содержит ожидаемые ключи (version, nx, ny, lat, lon, height_m, is_water, insolation, temperature_c, orbit, surface, wind, wind_month, moisture, ocean, classify, precip_month, weather_model, diagnostics, config, climate, vector).
- Границы (по фактическому main 45218a7): коммиты 4ba3703+45218a7 меняют только `tools/planet-gen/planetgen/cli.py`, `tools/planet-gen/planetgen/vector_regions/vector_cli.py` (новый), `tools/planet-gen/tests/test_cli_vector_engine.py` (новый; сломанный `test_cli_climate_engine.py` удалён), `docs/reviews/V4b-3b-ownership-switch.md`, `docs/reviews/V4b-2b-R1-moisture-parity-review.md`. `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` и `tools/planet-gen/tests/test_vector_pipeline.py` при этом не меняются (в 45218a7 vector_pipeline.py восстановлен к HEAD, без пересечения с V4b-3a). Изменения vector_pipeline.py/test_vector_pipeline.py в диапазоне 903f862..HEAD относятся к отдельному коммиту a4ad6fa (V4b-3a-F1). `planetgen/vector.py`, `climate/*` — без изменений; legacy не удалён (V4c не трогат).

## Тесты

- `tests/test_cli_vector_engine.py`: все проверки ok (help rc/модели/DEFAULT/DEPRECATED; default engine -> vector branch (мок), не вызывает mesh pipeline; report.climateEngine.engine == vector; report has climateVector; explicit grid -> mesh pipeline с mesh_mode=grid; explicit mesh -> mesh_mode=polygon; legacy --climate-mesh grid (без engine) -> reference grid; `--dump-params` rc=0). WARN для legacy `--climate-mesh` печатается (проверено вручную).
- Реальный прогон адаптера (без моков) падает на B1 (KeyError 'precip_mm_year'); после симуляции добавления этого ключа адаптер завершается и выдаёт climate dict с weather_model типа WeatherModel, детерминированными проекциями. (Проверено на текущем дереве; код V4b-3b — cli.py, vector_cli.py, test_cli_vector_engine.py — идентичен состоянию main 45218a7.)
- Существующий `tests/test_cli_orbit_ice.py` (лид перепрогнал): rc=0.

## Итоговые числа

- B1 воспроизведён: `vector_result_to_cli_climate` -> `_weather.build_weather_model` -> `KeyError: 'precip_mm_year'` (moisture_out = {cloudiness, w}).
- report.climateEngine для default: {engine: "vector", meshMode: "polygon", default: "vector", legacyClimateMeshFlag: null}.
