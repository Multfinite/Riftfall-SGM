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
- Best-effort overlays сохранён через `write_overlays` (extra=[]) + fallback build_manifest.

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

## P2 dead-module кандидаты (не удалены в этой волне)
- `planetgen/climate/regions.py` — grep не показывает импортов модуля вне самого файла.
- `planetgen/climate/terrain_flow.py` — grep не показывает импортов модуля вне самого файла.
- `planetgen/climate/point.py` — используется только `tests/test_climate_polygons.py` и CLI-утилита; кандидат на вынос в tools, не в ядро.
Решение по удалению — за лидом после ревью.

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
