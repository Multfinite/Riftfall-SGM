# V4c-a — Аудит вывода legacy mesh/grid/raster климата из оборота (без удаления)

- Статус: **audit only, NOT approved** (решение/подтверждение удаления — за владельцем).
- Автор: `exec-v4c` (HYAI/Executor/Executor, team `polygonal-climate`).
- Дата аудита: 2026-12-23.
- Область: `tools/planet-gen/` (Python). Внешний потребитель `Riftfall-Topology-Planet` (мод) в этом репозитории **не найден** поиском по имени; трактуется как внешний потребитель экспортируемых артефактов (см. §7).
- Ограничения задачи соблюдены: код/поведение не менялись, ничего не удалялось/не переименовывалось, `pip`/сеть/git commit/push не выполнялись, тесты не запускались (только чтение/grep).

## 1) Контекст и факт ownership switch (по коду)

- `planetgen/cli.py` (около `generate()`, строки ~592-660, 1194-1216): `--climate-engine` принимает `auto|vector|mesh|grid`; default = `vector` (V4b-3b D1). Явный `--climate-mesh` без `--climate-engine` выбирает reference mesh/grid engine и печатает deprecation warning; `--climate-engine vector` — CLI default.
- Ветка vector: `from .vector_regions.vector_cli import run_pipeline_vector_cli` и вызов `run_pipeline_vector_cli(...)` (`cli.py:1122-1137`). Reference-ветка: `run_pipeline(...)` из `planetgen.climate.pipeline` (`cli.py:1138-1155`).
- CLI-адаптер vector: `planetgen/vector_regions/vector_cli.py` (`run_pipeline_vector_cli`, `vector_result_to_cli_climate`) проецирует domain-native результат в grid-shaped climate dict для legacy writers (`field_export`/`state_export`/artifact writers). Помечено `NOT-COMPARABLE projection`.
- `planetgen/climate/pipeline.py:run_pipeline` — raster/grid orchestration (default `mesh_mode="grid"`). `planetgen/climate/mesh_pipeline.py:run_pipeline_mesh` + `mesh_map_report` — mesh/polygon orchestration и mesh->grid report projection.

## 2) Матрица зависимостей `planetgen.climate.*` (реальные импорты/использования)

Легенда ролей: **V** = vector_regions (живой default путь), **CLI** = `cli.py`, **EXP** = field/state export, **TEST** = tests, **BENCH** = bench, **CLIM-INT** = внутренние импорты внутри `planetgen/climate/*`.

| climate модуль / символ | Кто импортирует (file:symbol/контекст) | Роль | Вывод |
|---|---|---|---|
| `climate/__init__.py` (`CLIMATE_VERSION`) | `climate/classify.py`; `field_export.py` (`CLIMATE_VERSION`); `state_export.py` (косвенно версия) | shared константа | **KEEP** (или перенести константу при большом рефакторе; сейчас дешево оставить). |
| `climate/mesh.py` (`Mesh`, `build_mesh`, `Cell/Edge`) | V: `vector_regions/mesh_adapter.py` (`mesh_mod.Mesh`); V: `vector_regions/domain_wind.py` (тип/mesh контекст), `domain_*` косвенно через graph; TEST: `test_climate_mesh.py`, `test_climate_classify_mesh.py`, `test_climate_moisture_mesh.py`, `test_climate_ocean_mesh.py`, `test_climate_pointwise_mesh.py`, `test_climate_sampling.py`, `test_climate_solver.py`, `test_climate_weather_mesh.py`, `test_climate_wind_mesh.py`, `test_ebalance_seasonal.py`, `test_mesh_pipeline_ice_feedback.py`, `test_mesh_pipeline_orbit_season.py`, `test_moisture_ice.py`, `test_ocean_flow_mask.py`, `test_orbit_ice_e2e.py`, `test_orbit_ice_reports.py`, `test_surface_seasonal.py`, `test_vector_foundation.py`, `test_vector_parity.py` | **shared тип/геометрия mesh** | **KEEP/MIGRATE-NOT-NOW**. Используется vector mesh_adapter и многими тестами; удаление ломает vector. |
| `climate/polygons.py` (`_antimeridian_safe_pieces`, `write_climate_polygons*`) | V: `vector_regions/spherical_ops.py` (`_antimeridian_safe_pieces`), `vector_regions/vector_export.py` (`polygons as _polygons`); CLI: `cli.py` импортирует `write_climate_polygons` как `write_climate_polygon_layers`; TEST: `test_climate_polygons.py`, `test_vector_foundation.py`, `test_vector_climate_export.py` | shared геометрия antimeridian + polygon writers | **KEEP**. Для полного retire raster writer нужно разделить: оставить antimeridian/mesh-polygon util, решить судьбу grid polygon writer отдельно. |
| `climate/solver.py` (`project_flux`, `flux_to_velocity`, etc.) | V: `vector_regions/domain_wind.py` (`solver as _solver`), `vector_regions/transport.py` (`solver as _solver`); CLIM-INT: `climate/weather.py`; TEST: solver/wind/moisture/ocean mesh tests | **shared численный solver** | **KEEP**. Прямой runtime dependency vector. |
| `climate/sampling.py` (area weights/raster sampling) | V: `vector_regions/domain_aggregation.py` (`sampling as _sampling`), `vector_regions/domain_wind.py` (`sampling as _sampling`); CLIM-INT: `climate/classify.py`; TEST: sampling/classify/ebalance/moisture/ocean/weather/wind/parity tests | **shared sampling/weights** | **KEEP**. Vector aggregation/wind используют. |
| `climate/moisture.py` (`saturation_vapor_pressure`, `condensation_rates`, `evaporation_rate`, `relative_humidity`, `cloudiness`, `moisture_budget*`) | V: `vector_regions/domain_moisture.py`; CLIM-INT: `climate/classify.py`, `climate/pipeline.py`, `climate/mesh_pipeline.py`; TEST/BENCH: moisture tests, `bench_native.py`, `test_progress_checkpoint.py` | **shared physics** | **KEEP**. |
| `climate/ebalance.py` (energy balance, seasonal, transport diagnostics, belt index, constants) | V: `vector_regions/domain_energy.py` (`ebalance as _eb`); CLIM-INT: `climate/classify.py`, `climate/pipeline.py`, `climate/mesh_pipeline.py`; TEST: ebalance/parity/progress tests | **shared physics** | **KEEP**. |
| `climate/wind.py` (`thermal_wind_cells`, `apply_terrain_flow_mesh`, helpers) | V: `vector_regions/domain_wind.py` (`wind as _wind`); CLIM-INT: `climate/weather.py`, `climate/pipeline.py`, `climate/mesh_pipeline.py`; TEST: wind/terrain tests | **shared physics/helpers** | **KEEP**. |
| `climate/ocean.py` (`ocean_circulation_mesh`/raster, helpers) | V: `vector_regions/domain_ocean.py` (`ocean as _ocean`); CLIM-INT: `climate/pipeline.py`, `climate/mesh_pipeline.py`; TEST/BENCH: ocean tests, bench | **shared physics** | **KEEP**. |
| `climate/ice.py` (`SeaIceConfig`, ice model) | V: `vector_regions/domain_ocean.py` (`ice as _ice`, `SeaIceConfig`); CLIM-INT: `mesh_pipeline.py`; TEST: ice/mesh pipeline tests | **shared physics/config** | **KEEP**. |
| `climate/classify.py` (`classify_cells`, `classify_mesh`, koppen/biome helpers) | V: `vector_regions/domain_climate.py` (`classify as _classify`); CLIM-INT: `climate/weather.py`, `climate/pipeline.py`, `climate/mesh_pipeline.py`; EXP: `state_export.py` использует `koppen_str`; TEST: classify tests, vector parity/export tests | **shared classification** | **KEEP**. |
| `climate/insolation.py` (`annual_flux_cells/monthly_flux_cells`) | V: `vector_regions/domain_climate.py` (`insolation as _insolation`); CLIM-INT: `pipeline.py`, `mesh_pipeline.py`; TEST: insolation/parity tests | **shared physics** | **KEEP**. |
| `climate/albedo.py` (`albedo_cells` etc.) | V: косвенно не импортируется напрямую в vector_regions (но используется pipeline/mesh/classify tests); CLIM-INT: `classify.py`, `pipeline.py`, `mesh_pipeline.py`; EXP/TEST: `field_export.py` (`_albedo`), albedo tests, vector parity | **shared physics/util** | **KEEP** (пока используется classify/field export/legacy pipelines). |
| `climate/weather.py` (`build_weather_model`, `build_weather_model_mesh`) | V: `vector_regions/vector_cli.py` импортирует `weather` и вызывает `build_weather_model` для CLI-адаптера; CLIM-INT: `pipeline.py`, `mesh_pipeline.py`; TEST: weather tests, vector climate export tests | **shared weather model** | **KEEP** (но пометить: vector_cli зависит от legacy-grid weather builder API). |
| `climate/artifacts.py` (`write_pipeline_artifacts`) | CLI: `cli.py` импортирует и вызывает; TEST: `test_climate_integration.py` | legacy/grid artifact writer | **RETIRE CANDIDATE (after migration)**. Сейчас используется CLI для reference и, возможно, для vector projected outputs; требуется решение по artifact contract. |
| `climate/polygons.py` writer functions (`write_climate_polygons*`) | CLI: `cli.py` | legacy/grid+mesh polygon export | **SPLIT/MIGRATE**. Не удалять whole file (см. antimeridian dep). |
| `climate/currents_lines.py` (`write_currents_lines`) | CLI: `cli.py`; TEST: `test_currents_lines.py` | artifact writer (grid/mesh view) | **RETIRE CANDIDATE (after migration/contract decision)**. |
| `climate/pipeline.py` (`run_pipeline`, cache helpers) | CLI: `cli.py`; EXP: `field_export.py` (docstring reference), `state_export.py` (docstring reference); TEST: integration/pipeline/field export/progress/orbit-ice tests | raster/grid orchestration + cache helpers | **RETIRE CANDIDATE (orchestration)**, но cache helpers требуют проверки использования vector/CLI reference path перед удалением. |
| `climate/mesh_pipeline.py` (`run_pipeline_mesh`, `mesh_map_report`) | CLI: `cli.py` (`mesh_map_report`); TEST: mesh pipeline/orbit-ice/vector parity tests | mesh orchestration + projection | **RETIRE CANDIDATE (orchestration)**; `mesh_map_report` используется CLI reference polygon mode и тестами. |
| `climate/point.py` (`climate_at`) | TEST: `test_climate_polygons.py` | point query helper | **MIGRATE/DECIDE** (не vector dep; но может быть полезным API). |
| `climate/regions.py` | TEST: `test_climate_classify_mesh.py` | mesh regions support | **KEEP until mesh/classify mesh tests retired/migrated**. |
| `climate/surface.py` (`EARTH_RADIUS_M` etc.) | CLIM-INT: climate modules; TEST: moisture/ocean/weather/surface tests | shared constants/physics | **KEEP**. |
| `climate/terrain_flow.py` | TEST: `test_terrain_wind_registry.py` | terrain flow registry/impl | **LIKELY KEEP/MIGRATE with wind** (проверить runtime связи с wind). |
| `climate/common.py` | (не scan-импортирован напрямую выше; нужно считать потенциально внутренним) | shared util | **KEEP/REVIEW before delete**. |

## 3) Кандидаты на вывод из оборота (retire) — поэтапно

### A. Можно выводить после подтверждения владельца (оркестрация/режимы reference)

| Файл/область | Кандидат | Почему | Блокеры перед удалением |
|---|---|---|---|
| `planetgen/climate/pipeline.py` (`run_pipeline`) | RETIRE orchestration | raster/grid orchestration; default CLI уже vector | Убрать CLI reference branch (`engine==mesh/grid`), удалить/переписать тесты raster pipeline/orbit-ice/integration; решить судьбу `cache_climate_fields/cache_pipeline_fields` (используются CLI). |
| `planetgen/climate/mesh_pipeline.py` (`run_pipeline_mesh`, `mesh_map_report`) | RETIRE orchestration/projection | mesh reference orchestration; используется только reference CLI path + mesh tests + parity | Убрать reference mesh mode в CLI; мигрировать/удалить mesh pipeline tests и parity зависимости; заменить/удалить `mesh_map_report` использование в CLI. |
| `cli.py` ветка `engine in (mesh, grid)` + `--climate-mesh` selector semantics | RETIRE reference mode | После ownership switch это debug/reference | Нужна явная политика: оставить ли скрытый debug флаг. Если retire — почистить help/docs/tests `test_cli_orbit_ice.py` и CLI ветки. |
| `climate/artifacts.py` | RETIRE CANDIDATE | grid artifact writer | Подтвердить, что vector path больше не должен писать те же grid artifacts через этот writer; иначе перенести нужный минимальный writer в vector/export слой. |
| `climate/currents_lines.py` | RETIRE CANDIDATE | legacy currents lines export | Проверить контракт карт для мода; либо переписать на vector fields. |
| `climate/polygons.py` (только grid writer части) | SPLIT | файл смешивает shared antimeridian util и legacy writers | Сначала вынести/зафиксировать `_antimeridian_safe_pieces`/нужные mesh-safe утилиты; затем удалять только grid-specific writer. |

### B. Нельзя удалять сейчас (shared library / живые зависимости)

| Файл/область | Статус | Основание (file:symbol) |
|---|---|---|
| `planetgen/vector.py` | **KEEP (NOT legacy)** | Живая геометрия/утилита (по условию задачи: isobands/plates/temperature/capvector/cli/hillshade/test_plates; в CLI импортируется `from . import ... vector`). |
| `planetgen/climate/{solver,sampling,moisture,ebalance,wind,ocean,ice,classify,insolation,albedo,surface,weather,mesh,polygons(partial)}` | **KEEP (shared/reference library)** | Прямые импорты vector_regions (`domain_*.py`, `mesh_adapter.py`, `spherical_ops.py`, `transport.py`, `vector_cli.py`, `vector_export.py`) + `field_export.py`/tests. |
| `planetgen/vector_regions/*` | **KEEP** | Новый default путь. |
| `planetgen/field_export.py`, `planetgen/state_export.py` | **KEEP (migration surface)** | Экспорт/состояние; содержат ссылки на climate/pipeline semantics, но являются потребляемым контрактом. |
| `planetgen/cli.py` | **KEEP (но почистить reference ветки позже)** | Точка входа; vector default уже здесь. |

## 4) Точный список файлов на удаление для будущей задачи V4c-b (только после подтверждения владельца)

**Не выполнять в этой задаче.** Предлагаемый точный `git rm`-список (этап 2, после миграций) — минимальный и безопасный:

### Этап V4c-b1 (удаление reference orchestration, если владелец подтверждает отказ от mesh/grid climate engine)
1. `tools/planet-gen/planetgen/climate/pipeline.py`
2. `tools/planet-gen/planetgen/climate/mesh_pipeline.py`

**Но только вместе с обязательными правками (не удалением)** в тех же этапах:
- `tools/planet-gen/planetgen/cli.py` (убрать import/ветки `run_pipeline`, `mesh_pipeline.mesh_map_report`, reference args semantics по решению)
- `tools/planet-gen/planetgen/field_export.py` (обновить docstring/ссылки на pipeline)
- `tools/planet-gen/planetgen/state_export.py` (обновить docstring/ссылки на pipeline)
- `tools/planet-gen/tests/*` (см. §5)

### Этап V4c-b2 (writers, только после решения по контракту артефактов)
3. `tools/planet-gen/planetgen/climate/artifacts.py` — *только если* vector/export перестанет зависеть от grid artifact writer.
4. `tools/planet-gen/planetgen/climate/currents_lines.py` — *только если* контракт currents lines заменён/не нужен.

### Не удалять файлами целиком без split
- `tools/planet-gen/planetgen/climate/polygons.py` — **НЕ удалять целиком**: `vector_regions/spherical_ops.py` импортирует `_antimeridian_safe_pieces`; `vector_export.py` импортирует `polygons`.

## 5) Тесты: что обновить / удалить / переписать на vector (оценка)

Оценка грубо: **S** (<0.5 дня), **M** (0.5-1.5 дня), **L** (>1.5 дня), с риском регрессии.

| Тест/группа | Текущее покрытие | Действие при retire mesh/grid | Оценка |
|---|---|---|---|
| `tests/test_pipeline_*.py`, `test_climate_integration.py`, `test_progress_checkpoint.py` (raster pipeline path) | `climate.pipeline.run_pipeline` grid | Переписать на `run_pipeline_vector`/`run_pipeline_vector_cli` или удалить как legacy-only после подтверждения | L |
| `tests/test_mesh_pipeline_*.py`, `test_climate_pipeline_mesh.py`, `test_climate_outputs_mesh.py`, `test_climate_pointwise_mesh.py`, `test_mesh_landforms.py`, `test_orbit_ice_*` (mesh parts) | `mesh_pipeline.run_pipeline_mesh`/`mesh_map_report` | Переписать на vector domain outputs/экспорт; mesh_map_report-специфичные проверки удалить/заменить | L |
| `tests/test_cli_orbit_ice.py`, `tests/test_cli_vector_engine.py` | CLI engine selection / legacy mesh/grid flags | Обновить под финальную CLI-политику (если mesh/grid удалены — убрать ветки/ожидания) | M |
| `tests/test_climate_mesh.py`, `test_climate_sampling.py`, `test_climate_solver.py`, `test_climate_wind_mesh.py`, `test_climate_moisture_mesh.py`, `test_climate_ocean_mesh.py`, `test_climate_weather_mesh.py`, `test_climate_classify_mesh.py`, `test_vector_foundation.py` | shared mesh/solver/sampling primitives, используемые vector | **KEEP/перенести** (не удалять; это покрывает shared lib) | S-M (только если переезд модулей) |
| `tests/test_vector_*` | vector pipeline/domains/export | KEEP; расширить для покрытия удаляемых сценариев | M |
| `tests/test_climate_polygons.py`, `test_currents_lines.py` | writers/geometry | Разделить: geometry оставить, writer tests переписать под новый контракт | M |
| `tests/test_field_export.py`, `test_field_export_ice.py`, `test_state_export*.py` | export contract | KEEP, но обновить фикстуры/ожидания при смене writer/pipeline | M |
| `bench_native.py` | perf for moisture/ocean funcs | KEEP (shared funcs) | S |

## 6) Общие функции/модули, которые надо оставить или вынести перед retire

Обязательные shared зависимости vector (фактические импорты):
- `climate.mesh` — `vector_regions/mesh_adapter.py:Mesh`/mesh helpers (тип и построение mesh).
- `climate.polygons._antimeridian_safe_pieces` — `vector_regions/spherical_ops.py` (критично для antimeridian-safe геометрии).
- `climate.solver` — `vector_regions/domain_wind.py`, `vector_regions/transport.py`.
- `climate.sampling` — `vector_regions/domain_aggregation.py`, `vector_regions/domain_wind.py`.
- `climate.moisture/ebalance/wind/ocean/ice/classify/insolation` — соответствующие `vector_regions/domain_*.py`.
- `climate.weather.build_weather_model` — `vector_regions/vector_cli.py` (CLI adapter).
- `climate.albedo` — `field_export.py` и climate internals/tests (косвенно shared).

Рекомендация (для отдельной задачи, не сейчас): если цель — физически убрать `planetgen/climate/` как "legacy пакет", сначала выделить `planetgen/climate/shared/` или `planetgen/physics/` и перенести туда shared symbols при **нулевой смене формул/поведения** + массовом обновлении импортов. До этого удаление небезопасно.

## 7) Внешний потребитель: мод Riftfall-Topology-Planet

- В репозитории `Riftfall-SGM-clone` прямых ссылок на `Riftfall-Topology-Planet` поиском не найдено (только имя проекта в пути workspace не относится к коду мода).
- Риск: мод/внешний тулчейн может читать **экспортированные артефакты** (`maps/*`, `report.json`, `state/*.json`, cache fields) и полагаться на ключи/формат (`climateEngine`, `climateMesh`, `windField`, `temperatureField`, `currentsLines`, `climatePolygons`, state export shapes). Это контракт данных, не Python-импортов.
- Перед физическим удалением writer’ов/режимов нужен явный owner sign-off по контракту артефактов для мода.

## 8) Документация на правку (при V4c-b)

| Документ/область | Что править |
|---|---|
| `tools/planet-gen/README.md` | Убрать/пометить deprecated примеры `--climate-mesh`, описать `--climate-engine vector` default и статус mesh/grid reference (или их удаление). |
| `tools/planet-gen/docs/climate-spec7-plan.md` | Исторический план; пометить как historical/legacy spec, не источник текущего default. |
| `tools/planet-gen/docs/field-export-format.md` | Уточнить, какие поля пишет vector adapter vs legacy writers. |
| `tools/planet-gen/docs/progress-api.md` | Если меняются stage names/engine semantics. |
| `docs/plans/*` / `docs/reviews/*` (новые записи) | Зафиксировать факт удаления/контрактные изменения; не переписывать историю задним числом. |
| `planetgen/cli.py --help` strings (код, но user-facing docs) | Убрать противоречие "default polygon" в help (сейчас фактический default vector; help текст нужно сверить при правке). |

## 9) Пошаговый безопасный план V4c-b (предложение, выполнять только после подтверждения)

### Шаг 0 — подтверждения владельца (обязательные)
- Подтвердить: удаляем ли **только orchestration/reference modes** или также writers/форматы артефактов.
- Подтвердить: мод Riftfall-Topology-Planet не зависит от grid/mesh reference CLI режимов и от конкретных legacy артефактов.
- Подтвердить: `climate.mesh/polygons/sampling/solver/...` остаются shared library (не удаляем).

### Шаг 1 — подготовка shared-границ (без удаления)
- Явно пометить shared модули (docstring/README section) как "shared climate physics/library; not legacy orchestration".
- При необходимости вынести `cache_*` helpers из `pipeline.py` в neutral модуль (если vector/CLI будут их использовать после удаления orchestration).
- Тесты после шага: `W:\Python\Python311\python.exe -m pytest -q tools/planet-gen/tests/test_vector_foundation.py tools/planet-gen/tests/test_vector_pipeline.py tools/planet-gen/tests/test_cli_vector_engine.py` (ожид. rc=0).

### Шаг 2 — убрать reference CLI ветки (поведение меняется только для explicit legacy flags)
- В `cli.py` удалить/замкнуть ветки `engine in ("mesh","grid")` и `run_pipeline` import; оставить vector.
- Обновить help/argparse текст.
- Тесты: `pytest -q tools/planet-gen/tests/test_cli_vector_engine.py tools/planet-gen/tests/test_cli_orbit_ice.py` (обновить ожидания) — rc=0.

### Шаг 3 — удалить orchestration файлы
- `git rm tools/planet-gen/planetgen/climate/pipeline.py tools/planet-gen/planetgen/climate/mesh_pipeline.py` (после шага 2).
- Тесты: полный vector+export набор (`pytest -q tools/planet-gen/tests/test_vector_*.py tools/planet-gen/tests/test_field_export*.py tools/planet-gen/tests/test_state_export*.py`) — rc=0.

### Шаг 4 — миграция/удаление legacy tests
- Удалить/переписать тесты, завязанные на `run_pipeline`/`run_pipeline_mesh` raster-mesh orchestration.
- Тесты: `pytest -q tools/planet-gen/tests` (или согласованный CI-набор) — rc=0.

### Шаг 5 — writers (только по контракту)
- Решить судьбу `artifacts.py`, `currents_lines.py`, grid-части `polygons.py`.
- При удалении writers обновить CLI/export и контрактные тесты.
- Тесты: `pytest -q tools/planet-gen/tests/test_currents_lines.py tools/planet-gen/tests/test_climate_polygons.py` + vector/export набор — rc=0.

### Шаг 6 — docs/changelog
- Обновить README/docs, записать migration note.

## 10) Риски и блокеры

1. **Скрытая зависимость vector от "legacy" climate модулей** — высокая. Фактически vector использует climate physics/geometry как shared library; физическое удаление этих модулей сломает default path.
2. **`vector_cli.py` зависит от `climate.weather.build_weather_model`** — shared API coupling; при удалении weather-модуля сломается CLI vector adapter.
3. **Контракт экспортируемых артефактов для внешнего мода** — неизвестен в этом репо. Удаление writers/reference modes может сломать потребителя вне репозитория.
4. **Смешанный файл `climate/polygons.py`** — содержит и shared antimeridian util, и writer; удаление whole-file опасно.
5. **Большой объём legacy tests** (mesh/pipeline/orbit-ice/integration) — удаление orchestration без тестовой миграции даст массовый красный CI.
6. **CLI help/семантика уже частично смещены** (`default vector`, но старые описания mesh/grid местами остаются) — риск путаницы у операторов.
7. **Нет подтверждённого запуска тестов в этой задаче** — выводы основаны на статическом анализе импортов/кода.

## 11) Проверка, что сделано в V4c-a

- Прочитаны: `planetgen/cli.py`, `planetgen/vector_regions/*.py` (импорты/адаптер), `planetgen/climate/*.py` (список + ключевые entrypoints), `planetgen/field_export.py`, `planetgen/state_export.py`, `tests/*` имена и import-паттерны, docs list.
- Поиск зависимостей: `Select-String` по `planetgen.climate` и целевой Python-скан (`W:\Python\Python311\python.exe`, скрипт в `Q:\Temp\Multfinite\opencode\scan2.py`).
- Изменения в репозитории: только этот отчёт `docs/reviews/V4c-a-legacy-retirement-audit.md`.

## 12) Рекомендация владельцу (не решение)

Безопасный следующий шаг — **не удалять shared climate physics**, а ограничить V4c-b только выводом из оборота reference orchestration (`pipeline.py`, `mesh_pipeline.py`) и CLI reference веток после подтверждения контракта артефактов и миграции тестов. Удаление writers/geometry делать отдельным этапом после split shared utils. 

**Verdict этой задачи: AUDIT COMPLETE / NO DELETION / OWNER CONFIRMATION REQUIRED.**
