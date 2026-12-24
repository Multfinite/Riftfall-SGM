# V4c-b2c1 Legacy Purge Report

## Модельный паспорт
- Исполнитель: exec-purge1 (HYAI/Executor/Executor), команда polygonal-climate.
- Модель: commandcode/beam-contributor:free (большой контекст, coding).
- Ревьюер: flint-v1.1:free (независимо после волны).

## Цель
Максимальный вывод отслужившего mesh/grid CLIMATE legacy writer/export слоя по приказу владельца: vector-native artifact/export путь становится единственным. Живой физический движок (ocean, ice, wind, solver, sampling, moisture, ebalance, classify, insolation, albedo, surface, weather, common, mesh, polygons, climate/__init__) не удалён.

## Удалённые файлы
- `tools/planet-gen/planetgen/climate/artifacts.py` — grid temp/wind writer `write_pipeline_artifacts` + `_sample_points`/`node_grid`/canonical helpers.
- `tools/planet-gen/planetgen/climate/currents_lines.py` — grid streamline writer, overlay writer, seed-step surface, constants/legend/feature/layer helpers.
- `tools/planet-gen/tests/test_currents_lines.py` — legacy grid streamline writer + export-only currents overlay + T14 seed-step тесты (удаляемая фича).

## Перенесённые символы
- `node_grid` (и `_sample_points`) перенесены в `planetgen/climate/polygons.py` (было `from .artifacts import node_grid`).
- Wind-константы `WIND_SCHEMA`, `WIND_FIELD_FILE`, `WIND_ARROWS_FILE`, `WIND_STAGE` перенесены в `planetgen/vector_regions/vector_writers.py` (источник — `planetgen/wind.py` MVP-константы, как и раньше в artifacts).
- Currents-контракт перенесён в `planetgen/vector_regions/vector_writers.py`: `CURRENTS_FILE`, `CURRENTS_LAYER_ID`, `CURRENTS_STAGE`, `CURRENTS_ORDER`, `KIND_*`, `KIND_NAME/COLOR/LABEL`, `SPEED_NONE_MS`, `SEED_STEP_DEG`, `MAX_STEPS_PER_DIR`, `SEED_LAT_MAX`, `LAT_LIMIT_DEG`, `MIN_LINE_LENGTH_DEG`, `_round_coord`, `validate_seed_step_deg`, `_kind_counts`, `currents_layer_entry`.
- `CLIMATE_VERSION` остаётся в `planetgen/climate/__init__.py` (не менялся).

## Изменения cli.py
### generate() артефактная стадия
- Удалены вызовы `write_pipeline_artifacts`, `write_climate_polygon_layers`, `write_currents_lines`.
- Оставлена только `vector_writers.write_vector_pipeline_artifacts(maps, vector_result=climate["vector"], seed=..., rng=...)`.
- Отчёт заполняется из результата writer: `currentsLines`, `climatePolygons`, `windField`, `temperatureField`.
- `climate`, `climatePipeline`, `fill_orbit_ice_report`, `climateEngine`/`climateVector` отчёты сохранены.
- overlays.json владелец — vector writer (`write_vector_overlays`, полный манифест из векторных слоёв); дублирующий rewrite через `write_overlays`/`build_manifest` убран (V4c-b2c1-F1).

### export_only()
- Удалены legacy currents_lines/overlays перезапись карт и seed-step export-флаги.
- Сохранены cache load, field_export/state_export, world-sim export.
- Добавлена явная запись в report: `currentsLines=None`, `exportOnlyLegacyMapRewrite="skipped"`, `exportOnlyVectorGraphAvailable`, `exportOnlyNote`.
- Если vector graph в кэше есть — отмечается, но re-write не выполняется (единственный источник полных карт — generate).

### CLI surface
- Удалён аргумент `--currents-seed-step`, `_positive_finite_float`, `_resolve_currents_seed_step`.
- Удалены параметры `currents_seed_step` из `generate()` и `export_only()`.

### Импорты
- Удалены `from .climate.artifacts import write_pipeline_artifacts` и `from .climate.currents_lines import ...`.
- Удалён `from .climate.polygons import write_climate_polygons as write_climate_polygon_layers` (модуль polygons остаётся).

## Изменения тестов
- Удалён `tests/test_currents_lines.py` (целиком).
- `tests/test_cli_vector_engine.py`: monkeypatch `cli.write_pipeline_artifacts/write_climate_polygon_layers/write_currents_lines` заменён на mock `vector_regions.vector_writers.write_vector_pipeline_artifacts`; фейковый vector climate получил `vector.graph`; реальные ассерты сохранены.
- `tests/test_field_export.py`: аналогично, `run_small()` получил `climate_engine`/`vector.graph`.
- `tests/test_climate_weather_mesh.py`: импорт `planetgen.climate.artifacts` заменён на `planetgen.climate.polygons._sample_points` + `planetgen.temperature` константы.

## Keep-list с importer-evidence
- `planetgen/climate/__init__.py` (`CLIMATE_VERSION`): импортируется `field_export.py:52`, `state_export` (через report).
- `planetgen/climate/polygons.py` (`node_grid` перенесён сюда): используется внутри модуля (`write_climate_polygons`); `vector_export`/`vector_regions` не импортируют напрямую, но модуль используется тестами и legacy polygon path.
- `planetgen/climate/mesh.py`: импортируется `vector_regions/mesh_adapter.py:12`, `tests/test_ebalance_seasonal.py`.
- `planetgen/climate/ocean.py`, `wind.py`, `solver.py`, `sampling.py`, `moisture.py`, `ebalance.py`, `classify.py`, `insolation.py`, `albedo.py`, `surface.py`, `weather.py`, `common.py`: физика/движок, импортируются state_export/field_export/native_kernels/domain_* и тестами.
- `planetgen/overlays.py`: `validate_manifest`, `build_manifest`, `_sha256_file` — используются vector_writers и cli.
- `planetgen/vector_regions/vector_writers.py`, `vector_pipeline.py`, `vector_cli.py`, `vector_export.py`: финальный путь.
- `planetgen/state_export.py`, `field_export.py`, `field_viewer.py`, `native_kernels.py`: финальный export.

## P2 dead-module registry (V4c-b2c1-F1 / flint R1)

**Реестр не «zero external importer».** flint V4c-b2c1-R1 выявил, что перечисленные
модули имеют внешние импортеры и не являются кандидатами на удаление:
- `planetgen/climate/regions.py` - **retained shared**: импортируется `planetgen/climate/polygons.py:316` (потребность climate polygons/engine).
- `planetgen/climate/terrain_flow.py` - **retained shared**: импортируется `planetgen/climate/wind.py:302,425,631,846` (wind/flow).
- `planetgen/climate/point.py` - **retained shared/test-utility**: импортируется `tests/test_climate_polygons.py:101`.

Итого: **zero-importer sweep** исчерпан после P1 (нет очевидных deletable legacy reference
модулей); физика и retained shared/test-модули оставлены по keep-list.

## Команды и RC
- `python tests/test_cli_vector_engine.py` → OK (RC 0).
- `python tests/test_field_export.py` → OK (RC 0).
- `python tests/test_field_export_ice.py` → All checks passed (RC 0).
- `python tests/test_field_export_vector_unavailable.py` → All checks passed (RC 0).
- `python tests/test_vector_writers.py` → OK (RC 0).
- `python tests/test_vector_pipeline.py` → OK (4 tests, RC 0).
- `python tests/test_vector_foundation.py` → ALL VEC-V1a/V1b TESTS OK (RC 0).
- `python tests/test_climate_mesh.py` → ALL CLIMATE MESH TESTS OK (RC 0).
- `python tests/test_climate_sampling.py` → все проверки пройдены (RC 0).
- `python tests/test_climate_solver.py` → ALL CLIMATE SOLVER TESTS OK (RC 0).
- `python tests/test_climate_weather_mesh.py` → Итог: всё прошло (RC 0).
- `python tests/test_real_climate_gen_to_sim_e2e.py` (world-sim) → ok (RC 0).
- `python tests/test_map_l1_l3.py` (world-sim) → ok (RC 0).
- `python tests/test_plan_export_contract.py` (world-sim) → ok (RC 0).
- Smoke `cli.generate(...)` → ok, overlays written.
- Smoke `cli.export_only(...)` → rc 0.

## Что не удалось чисто удалить и почему
- `climate/polygons.py` остаётся целиком: содержит живые vector/polygon функции (`write_climate_polygons`, `write_climate_points`, mesh helpers) и импортируется тестами; удаление выходит за рамки волны.
- `mesh.py` остаётся: используется `vector_regions/mesh_adapter.py` и тестами.
- `test_climate_weather_mesh.py` сохранён с обновлёнными импортами, чтобы не сломать покрытие растрового канона.

## Sea-ice wave S1 note
- domain_ocean V3b-5d hooks -> vector_pipeline/state_export — следующая последовательная волна. В этой волне не трогались; sea-ice отчётные блоки (fill_orbit_ice_report) сохранены без изменений.

## V4c-b2c1-R1 review (независимая проверка b1e9fad)

Verdict: **доработать** (fail).

### Blockers

| Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- |
| tools/planet-gen/planetgen/cli.py:1168-1171 (fallback :1178) | generate-путь перезаписывает `maps/overlays.json`, уже записанный `vector_writers.write_vector_overlays` (`tools/planet-gen/planetgen/vector_regions/vector_writers.py:460,574`), манифестом только скелетных слоёв | `build_manifest` (`tools/planet-gen/planetgen/overlays.py:174-208`) собирает только skeleton-слои + `extra`; новый вызов передаёт `extra=[]` (cli.py:1171, fallback :1178), поэтому слои `temperature.annual`, `precipitation.annual`, `wind.stems`, `wind.heads`, `currents.lines` теряются из `maps/overlays.json` (проверено: после полного CLI generate в `overlays.json` только `hillshade/coast/meridians/parallels`; у vector writer до перезаписи — 9 слоёв; `layers.json` при этом содержит все 9) | Убрать дубльный `write_overlays`/fallback в generate-пути (vector writer уже пишет overlays.json через `write_vector_overlays`) либо передать в `extra` записи слоёв из результата vector writer (id из `_vw_result["layers"]`). Фиксер: beam (commandcode/beam-contributor:free). |

### Verified (no finding)

- Удаление `climate/artifacts.py`, `climate/currents_lines.py`, `tests/test_currents_lines.py` безопасно: grep по `*.py` не находит импортов удалённых модулей/функций (только пояснительные комментарии cli.py:1127-1128, vector_writers.py:19).
- Импорты целы: `planetgen.cli`, `planetgen.vector_regions.vector_writers`, `planetgen.climate.polygons`, `planetgen.field_export`, `planetgen.state_export`, физика (ocean/ice/wind/solver/sampling/moisture/ebalance/classify/insolation/albedo/surface/weather/common), `planetgen.vector_regions.mesh_adapter`, `CLIMATE_VERSION` из `planetgen.climate`.
- Миграция `node_grid`/`_sample_points` в `planetgen/climate/polygons.py`: код совпадает с retired `climate/artifacts.py` (билинейная выборка, узлы (ny+1)x(nx+1)); без циклических импортов; `node_grid` используется внутри polygons (polygons.py:101,169).
- Константы/хелперы currents -> `vector_regions/vector_writers.py`: значения совпадают (CURRENTS_FILE/LAYER_ID/STAGE/ORDER=380, KIND_*, SPEED_NONE_MS=0.02, SEED_STEP_DEG=25.0, MAX_STEPS_PER_DIR=60, SEED_LAT_MAX=75.0, LAT_LIMIT_DEG=85.0, MIN_LINE_LENGTH_DEG=0.75, STEP_DEG=0.75, SEED_LON_STEP/SEED_LAT_STEP=25.0); логика `_round_coord`/`validate_seed_step_deg`/`_kind_counts`/`currents_layer_entry` идентична (докстринги/аннотации с потерей — cosmetic).
- CLI generate: stage артефактов вызывает только `vector_writers.write_vector_pipeline_artifacts(climate["vector"])` (с check `vector.graph`); report блоки `currentsLines`/`climatePolygons`/`windField`/`temperatureField` заполнены из результата writer; orbit/ice/state/field экспорт сохранены.
- CLI export_only: cache load + field/state export сохранены (проверено: экспорт полей с `--export-fields annual` rc=0, state.t000000.json/budget-report.json записаны); legacy currents/overlays rewrite удалён; report: `currentsLines: null`, `exportOnlyLegacyMapRewrite: "skipped"`, `exportOnlyVectorGraphAvailable`, `exportOnlyNote`. `--currents-seed-step`/`currents_seed_step` убраны.
- Тесты миграции (test_cli_vector_engine, test_field_export, test_climate_weather_mesh) моки переведены на `vector_writers.write_vector_pipeline_artifacts`; фейковый vector climate имеет `vector.graph`; реальные ассерты сохранены.
- Спот-прогон: `tests/test_climate_mesh.py`, `tests/test_climate_sampling.py`, `tests/test_climate_solver.py` (planet-gen) и `tests/test_real_climate_gen_to_sim_e2e.py` (world-sim) — rc=0; `tests/test_climate_polygons.py` — rc=0 (node_grid/_sample_points в polygons).

### Minors

| Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- |
| tools/planet-gen/planetgen/cli.py:1143 | `climate_layers_list` назначен, но нигде не используется | `_vw_result.get("layers")` больше список id, а не записей слоёв | Удалить переменную или восстановить список записей (если понадобится для extra). |
| tools/planet-gen/planetgen/climate/polygons.py:766-793 | `node_grid`/`_sample_points` потеряли аннотации/докстринги (были в artifacts.py) | миграция сократила сигнатуру | Восстановить сигнатуры/докстринги при возможности. |
| tools/planet-gen/planetgen/vector_regions/vector_writers.py:60-115 | `_round_coord`, `validate_seed_step_deg`, `_kind_counts`, `currents_layer_entry` потеряли аннотации/докстринги | миграция сократила сигнатуры | Восстановить сигнатуры/докстринги при возможности. |
| Константы LOOP_CELL_DEG/LOOP_MIN_STEPS/LOOP_TOL_DEG и хелперы `_wrap_lon`/`_approx_dist_deg` из currents_lines.py не перенесены | grep по всему tools/planet-gen: нигде не используются | Удаление без потери поведения; не мигрировать. |
| Утверждение отчёта "P2 dead-module кандидаты (zero external importer)" неточное | `regions.py` импортируется polygons.py:316, `terrain_flow.py` — climate/wind.py:302,425,631,846, `point.py` — tests/test_climate_polygons.py:101 | модули корректно оставлены, но claim неверна | Уточнить текст отчёта. |
| Нет регрессионного теста, ловящего потерю слоёв в `maps/overlays.json` после CLI generate | тесты мокают `write_overlays`; реальный overlays.json проверялся только вручную | добавить smoke-тест: run CLI generate -> assert overlays.json layer ids == [hillshade, coast, meridians, parallels, temperature.annual, precipitation.annual, wind.stems, wind.heads, currents.lines] | добавить/поправить тест в fix. |

## V4c-b2c1-R1R review (фикс F1 ce58d03)

Предыдущая секция «V4c-b2c1-R1 review» сохранена как история (fail до F1).

Verdict: **принято** (pass).

Строка вердикта: `V4c-b2c1 legacy purge + F1 ACCEPTED (vector-only artifacts; shared physics/regions/terrain_flow/point retained; real vector sea-ice S1 remains).`

### Blockers

(none)

### Minors — закрыты
1. `cli.py`: неиспользуемый `climate_layers_list` удалён (grep: 0 вхождений).
2. `tools/planet-gen/planetgen/climate/polygons.py`: `node_grid`/`_sample_points` восстановлены — аннотации (`field2d: np.ndarray`, `lat_pts: np.ndarray`, `lon_pts: np.ndarray`, `-> np.ndarray`; `node_grid(field2d: np.ndarray) -> list[list[float]]`) и docstring; логика без изменений.
3. `tools/planet-gen/planetgen/vector_regions/vector_writers.py`: хелперы currents восстановлены — `_round_coord(value: float | int) -> float`, `validate_seed_step_deg(value: object) -> float`, `_kind_counts(features: list[dict]) -> dict[str, int]`, `currents_layer_entry(collection: dict, *, file: str = CURRENTS_FILE, digest: str | None = None) -> dict` (+ docstring); логика/константы без изменений.
4. `LOOP_CELL_DEG`/`LOOP_MIN_STEPS`/`LOOP_TOL_DEG`, `_wrap_lon`, `_approx_dist_deg` не перенесены — grep по tools/planet-gen: нигде не используются (принадлежат удалённому grid-streamline интегратору).
5. P2 registry исправлен: `regions.py <- planetgen/climate/polygons.py:316`, `terrain_flow.py <- planetgen/climate/wind.py:302,425,631,846`, `point.py <- tests/test_climate_polygons.py:101`; модули не удалены.
6. Регрессионный тест `tools/planet-gen/tests/test_vector_writers.py::test_vector_overlays_manifest_not_clobbered_by_skeleton_rewrite`: asserts все 9 id слоёв в `overlays.json` (hillshade, coast, meridians, parallels, temperature.annual, precipitation.annual, wind.stems, wind.heads, currents.lines), `out["overlays"]["layers"] == 9`, characterizes skeleton-only (4 id) как плохую форму; `layers.json` совпадает с полным манифестом.

### Verified
- Блокер закрыт: в `tools/planet-gen/planetgen/cli.py` нет вызовов `write_overlays`/`build_manifest` и `extra=[]`; остались только комментарий (L1164-1166) и `report["overlays"] = _vw_result.get("overlays")` (L1168).
- Fresh CLI generate (`--seed 0x5eed --out <tmp> --grid 16 8 --export-fields none`): rc=0; `maps/overlays.json` содержит все 9 слоёв (hillshade, coast, meridians, parallels, temperature.annual, precipitation.annual, wind.stems, wind.heads, currents.lines).
- vector_writers — единственный владелец overlays.json (`write_vector_overlays` строит manifest через `build_manifest` с vector-слоями и валидирует через `validate_manifest`); пустые features разрешены только для `currents.lines` (filter в `vector_writers.py:470`; для остальных слоёв `validate_manifest` строг).
- `write_overlays` функция остаётся определена в `tools/planet-gen/planetgen/overlays.py:220` без импортеров (dead code; не мешает контракту).
- Спот-прогоны (rc=0): `tests/test_climate_mesh.py`, `tests/test_climate_sampling.py`, `tests/test_climate_solver.py` (tools/planet-gen); `tests/test_real_climate_gen_to_sim_e2e.py` (tools/world-sim); `tests/test_vector_writers.py` (включая новый регрессионный тест).
