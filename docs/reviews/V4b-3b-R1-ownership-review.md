# VEC-V4b-3b-R1: CLI ownership switch review (финальная версия)

Дата: 2026-12-23 (обновлено после V4b-3b-F2, коммит 710a704)
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-3b-ownership-switch.md`, `tools/planet-gen/planetgen/cli.py`, `tools/planet-gen/planetgen/vector_regions/vector_cli.py`, `tools/planet-gen/tests/test_cli_vector_engine.py`, эталон `docs/plans/vector-regions-design.md` §11 (D1), `docs/reviews/V4b-3a-vector-pipeline.md`.

## Вердикт

принято

## Блокеры

Нет блокирующих замечаний.

## Миноры (рекомендации, V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/cli.py:1122-1136` | Векторная ветка не передаёт `lakes`, `reporter`, `checkpoint`, `checkpoint_path`, `inputs_digest`, `checkpoint_every`, `on_layer_ready` (reference-ветка передаёт). | run_pipeline_vector не поддерживает эти параметры; ограничение задокументировано комментарием в cli.py (строки 1124-1126). | Зафиксировать ограничение в документации V4b-3b (или добавить поддержку в run_pipeline_vector, если понадобится в V4). |
| `tools/planet-gen/planetgen/cli.py:636` | Для engine="vector" mesh_mode принудительно None, поэтому в digest для vector записывается `"climateMesh": "None"`. | meshMode для vector не применим; несогласованность с reference ("grid"/"polygon"). | Для vector явно исключать/заполнять climateMesh в digest или документировать, что meshMode валиден только для reference. |

## Проверенные пункты

- `--climate-engine` принимает `auto|vector|mesh|grid`; без флагов default = `vector`; help честно говорит «vector (V4b-3b DEFAULT, domain/relief-anchored vector pipeline) | mesh (reference/debug polygon mesh) | grid (reference/debug raster grid) | auto (alias of vector)» (cli.py:1674-1675).
- `--climate-mesh` default изменён с `"polygon"` на `None`; help помечает DEPRECATED; явный `--climate-mesh polygon|grid` без `--climate-engine` выбирает reference-движок (`grid`/`mesh`) и печатает WARN (проверено: `[WARN] --climate-mesh is deprecated as ownership selector; using reference/debug engine 'grid' for backward compat. Prefer --climate-engine grid (or --climate-engine vector for default).`); `auto` разворачивается в `vector`.
- Промежуточный сломанный снимок 4ba3703 (cli импортировал `run_pipeline_vector_cli` из `vector_pipeline`, которого там не было) исправлен в 45218a7: адаптер (`run_pipeline_vector_cli` + `vector_result_to_cli_climate`) живёт в новом `vector_regions/vector_cli.py`; `vector_pipeline.py` восстановлен к HEAD (без пересечения с V4b-3a); сломанный `tests/test_cli_climate_engine.py` удалён и заменён `tests/test_cli_vector_engine.py`.
- Ветка vector импортирует `run_pipeline_vector_cli` из `planetgen.vector_regions.vector_cli` (файл `tools/planet-gen/planetgen/vector_regions/vector_cli.py`). С вызовом: `seed=seed, field=field, params=params, rng_algorithm=algorithm, sea_level=0.0, steps=mesh_steps, steps_moisture=steps_override["moisture"], steps_energy=steps_override["energy_balance"], steps_ocean=steps_override["ocean"], dt_seconds=None, export=True, min_area_m2=0.0` — все аргументы совпадают со сигнатурой `run_pipeline_vector_cli`. Тест assert'ит наличие всех ключей и значения seed==7, export==True, min_area_m2==0.0.
- Reference-ветка (mesh/grid) вызывает прежний `run_pipeline` без изменений (те же kwargs, что до switch).
- Digest: `_build_inputs_digest` включает `"climateEngine": str(climate_engine)` и вызывается с `climate_engine=climate_engine_resolved`; default параметра исправлен на `"vector"` (cli.py:497); тест проверяет, что digest отличается для vector/mesh и что default (без аргумента) == digest с `climate_engine="vector"`.
- report: `report["climateEngine"] = {engine, meshMode, default, defaultApplied, legacyClimateMeshFlag, note}`. Для default (без флагов): `{engine: "vector", meshMode: null, default: "vector", defaultApplied: true, legacyClimateMeshFlag: null}`. Для явного `engine="grid"`: `{engine: "grid", meshMode: "grid", default: "grid", defaultApplied: false, legacyClimateMeshFlag: null}`. Для legacy `--climate-mesh grid`: `{engine: "grid", meshMode: "grid", default: "grid", defaultApplied: false, legacyClimateMeshFlag: "grid"}`. meshMode для vector — None (vector-ветка игнорирует mesh_mode).
- report.climateVector для vector: mode, pipeline, version, nDomains, nEdges, projection ("nearest-domain-centroid-to-grid"), note.
- Adapter `vector_result_to_cli_climate`: проекция nearest-domain-centroid детерминирована (два прогона дали байт-в-байт совпадающие массивы); `diagnostics["projection"] = "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)"`; `diagnostics["engine"] = "vector"`; stage-физика не перезапускается (адаптер только проецирует domain-результаты); форма climate dict содержит ожидаемые ключи (version, nx, ny, lat, lon, height_m, is_water, insolation, temperature_c, orbit, surface, wind, wind_month, moisture, ocean, classify, precip_month, weather_model, diagnostics, config, climate, vector).
- B1 (KeyError 'precip_mm_year') закрыт: `vector_cli.py` передаёт `moisture_out` с ключами `precip_mm_year` (= projected annual precip, shape (ny,nx)), `cloudiness` (zeros) и `w` (max(precip/50,0)) в `_weather.build_weather_model`; тест прогоняет `vector_result_to_cli_climate` без мока и проверяет наличие ключей и shape.
- Реальный (без моков) прогон адаптера: `vector_result_to_cli_climate` завершается без исключения, `weather_model` — реальный `WeatherModel`, `moisture` содержит `precip_mm_year`, `evap_mm_year`, `cloudiness`, `w`; детерминированность подтверждена (все массивы byte-equal между двумя прогонами).
- Границы (по фактическому main 45218a7, плюс коммит 710a704 для F2): коммиты 4ba3703+45218a7+710a704 меняют только `tools/planet-gen/planetgen/cli.py`, `tools/planet-gen/planetgen/vector_regions/vector_cli.py` (новый), `tools/planet-gen/tests/test_cli_vector_engine.py` (новый; сломанный `test_cli_climate_engine.py` удалён), `docs/reviews/V4b-3b-ownership-switch.md`, `docs/reviews/V4b-3b-F2-fixes.md`, `docs/reviews/V4b-2b-R1-moisture-parity-review.md`. `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` и `tools/planet-gen/tests/test_vector_pipeline.py` не меняются в рамках V4b-3b (правки в диапазоне 903f862..HEAD относятся к a4ad6fa, отдельный коммит). `planetgen/vector.py`, `climate/*` — без изменений; legacy не удалён (V4c не трогат).

## Тесты

- `tests/test_cli_vector_engine.py`: 57 ok, 0 fail. Проверки: help rc/модели/DEFAULT/DEPRECATED; default engine -> vector branch, не вызывает mesh pipeline; vector kwargs (все ключи, seed==7, export==True, min_area_m2==0.0); report.climateEngine (engine, meshMode None для vector, default, defaultApplied, legacyClimateMeshFlag None); report has climateVector; explicit grid -> mesh pipeline с mesh_mode=grid и честным report (default=="grid", defaultApplied False); explicit mesh -> mesh_mode=polygon; legacy --climate-mesh grid (без engine) -> reference grid + текст WARN; digest (differs by climate_engine; default == vector); real adapter call без мока (precip_mm_year/cloudiness/w присутствуют, shape (12,24), weather_model не mock).
- `tests/test_cli_orbit_ice.py`: rc=0.
- Реальный (без моков) прогон адаптера: OK (без исключений).

## Итоговые числа

- B1 (KeyError 'precip_mm_year') воспроизводился на промежуточном состоянии, закрыт коммитом 710a704.
- report.climateEngine для default: {engine: "vector", meshMode: null, default: "vector", defaultApplied: true, legacyClimateMeshFlag: null}.

## V4b-3b-R1R (повторная проверка)

Verdict: pass
Строка: `V4b-3b ownership switch ACCEPTED.`

Проверено (закрытие):

- `moisture_out` в `vector_result_to_cli_climate` содержит ровно требуемые ключи `build_weather_model`: `precip_mm_year` (= projected annual precip, shape (ny,nx)), `cloudiness` (zeros), `w` (max(precip/50,0)); лишних фантомных ключей нет (vector_cli.py:59-66).
- Тест прогоняет `vector_result_to_cli_climate` БЕЗ мока build_weather_model: `weather_model` — реальный WeatherModel (не mock dict); moisture содержит `precip_mm_year`, `cloudiness`, `w`; shape `precip_mm_year` == (ny,nx) = (12,24) для nx=24/ny=12.
- digest default 'vector' исправлен (`_build_inputs_digest(..., climate_engine: str = "vector")`, cli.py:497); тест: `d_default == d_vec`.
- vector-ветка не репортит misleading meshMode: `mesh_mode` принудительно None для engine="vector" (cli.py:636) и в report.climateEngine.meshMode для vector — None; note дополнен: "meshMode is only meaningful for reference mesh/grid engines." (cli.py:1203).
- report.climateEngine.default честный (+ defaultApplied): для явного engine="grid" default=="grid", defaultApplied False; для default default=="vector", defaultApplied True (cli.py:1194-1199; тест: "report.climateEngine.default reflects actual when explicitly selected", "report.climateEngine.defaultApplied is False for explicit engine").
- неприменимые mesh-параметры задокументированы (комментарий в cli.py:1124-1126: lakes/reporter/checkpoint/checkpoint_path/inputs_digest/checkpoint_every/on_layer_ready — mesh/grid-конкретные, run_pipeline_vector их не поддерживает).
- тест проверяет warning text (legacy `--climate-mesh`), digest (differs by climate_engine; default == vector), report поля для explicit grid/mesh, vector kwargs (все ключи; seed==7, export==True, min_area_m2==0.0).

Неблокирующих остатков нет.
