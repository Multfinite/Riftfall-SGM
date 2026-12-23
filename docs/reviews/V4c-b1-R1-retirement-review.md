# V4c-b1 R1 — повторный ревью (independent review of 0e0be6c + c416358)

Task: независимая проверка коммита `0e0be6c` (удаление reference mesh/grid climate orchestration из CLI и удаление `planetgen/climate/pipeline.py`, `planetgen/climate/mesh_pipeline.py`) и отчёта `c416358` (`docs/reviews/V4c-b1-reference-retirement.md`). Требуемый артефакт ревью: `docs/reviews/V4c-b1-R1-retirement-review.md`.

## Вердикт

`fail` — доработать (4 блокирующих дефекта; миноры ниже).

## Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/field_export.py:_is_unavailable` (строки 1007-1055) | ICE-ветка удалена из `_is_unavailable` | Старый код (`0e0be6c^`, field_export.py:917-936) помечал `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask`, `ice.flow_mask` (+ month-варианты) недоступными, когда `climate["ice"]` отсутствует/None или соответствующее значение None. Новый код этого не делает: `tests/test_field_export_ice.py` падает (rc=1, 12 FAIL: «unavailable without ice: ...», «export_field_documents: no ice docs without ice», «unavailable_fields contains ice.sea_ice_fraction», «ice=None: unavailable», «annual None: unavailable»). | Вернуть в `_is_unavailable` ветку для ice-полей (ice_prefixes + ключи `ice_fraction_annual`/`ice_thickness_annual`/`ice_bridge_mask_annual`/`flow_mask_annual` и month-ключи). |
| `tools/planet-gen/planetgen/field_export.py:build_field_document` (строка 679, ранний return unavailable-doc) + `:export_field_documents` (848-861) | `export_field_documents` не пропускает недоступные поля | `build_field_document` теперь для недоступных полей возвращает unavailable-док (data null, `provenance.unavailable=True`) вместо raise; `export_field_documents` полагается на `except ValueError` → пропуск, поэтому недоступные поля попадают в результат экспорта. Проба на vector-климате: `unavailable_fields(ctx, "annual")` = ['precipitation.ls_annual', 'precipitation.conv_annual', 'precipitation.oro_annual', 'moisture.rh_annual', 'moisture.qsat_annual', 'moisture.wsat_annual', 'moisture.es_annual', 'wind.psi_annual', 'wind.geopotential_annual', 'wind.tAnomaly_annual', 'currents.psi_annual', 'currents.zetaTau_annual'], но `export_field_documents(ctx, "annual")` их включает; `cli.py:1268-1274` к тому же заносит их в `skipped_fields`, но записывает файлы для них (`write_field_document` вызывается для каждого doc). | В `export_field_documents` пропускать `field_id`, где `_is_unavailable(ctx, field_id)` истинно (до вызова `build_field_document`), либо вернуть прежнее поведение (build бросает ValueError для unavailable). |
| `tools/planet-gen/tests/test_currents_lines.py:478, 592-593, 748` | Тест использует удалённые параметры `mesh_mode`/`mesh_freq` | При вызове `_cli.generate(...)` передаётся удалённый kwarg → `TypeError: generate() got an unexpected keyword argument 'mesh_mode'`; скрипт падает (rc=1, traceback в `test_seed_step_option`, строка 476→478). | Мигрировать или удалить mesh-режим тесты (они покрывают удалённую mesh/polygon оркестрацию). |
| `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py:28` | Импорт из удалённого модуля | `from planetgen.climate.pipeline import run_pipeline` — модуль удалён в `0e0be6c`; тест падает с ImportError и не собирается. | Переписать на vector pipeline (`run_pipeline_vector_cli`/проекция vector_regions) с совместимыми ключами для `state_export`, либо удалить как legacy-only. |

## Неблокирующие замечания (миноры)

| Место | Дефект | Основание |
|---|---|---|
| `tools/planet-gen/planetgen/cli.py:1315-1316` | Мёртвый код `if climate.get("mesh_mode") == "polygon": run_manifest["climateOutputs"] = report.get("climateMesh")` | Ветка невозможна (vector-проекция задаёт `mesh_mode="vector"`), `climateMesh` больше не существует; блок не влияет на результат. |
| `tools/planet-gen/planetgen/cli.py:1185` | Избыточный `or climate.get("mesh_mode") == "vector"` в условии `climateVector` | vector-выход задаёт `climate_engine="vector"` (`vector_cli.py:92`), поэтому первое сравнение уже истинно; `mesh_mode="vector"` — vestigial. |
| `tools/planet-gen/planetgen/vector_regions/vector_cli.py:91` | В vestigial `"mesh_mode": "vector"` в проекции | Остался после удаления mesh-режима; используется только cli.py:1185. Рекомендуется удалить вместе с M2 или явно зафиксировать как совместимый маркер. |
| `tools/planet-gen/planetgen/field_export.py:739` | Широкий `except ValueError` вокруг `_to_grid` (строки 735-745) | Перехватывает не только NaN/inf, но и ошибку формы (`_to_grid` строка 658: «форма источника ... не совпадает с сеткой»), помечая shape mismatch как unavailable. Сообщение-сниппинг в первом `except` (строки ~710-727) хрупок (проверка по подстроке). |
| `tools/planet-gen/planetgen/field_export.py:_to_grid` (строки ~663-669) | Дублирующая проверка NaN/inf в цикле | После `np.all(np.isfinite(array))` повторная проверка `value != value or value in (inf, -inf)` невозможна (dead code). |
| `tools/planet-gen/planetgen/cli.py:1196-1203` | try/except вокруг `write_overlays` глушит реальные ошибки записи | При ошибке `report["overlays"]` заменяется на `{"error": ..., "layers": []}`, теряются `file`/`bytes`/`layers` из возвращаемого блока и `currentsLines` overlay; run продолжается. Рекомендация: не подавлять ошибку или сохранять структуру блока. |
| Отсутствие тестовой покрытия новых семантик unavailable для vector-проекции | Нет тестов на отсутствующие в vector-проекции поля: precipitation.ls_annual, precipitation.conv_annual, precipitation.oro_annual, moisture.rh_annual, moisture.qsat_annual, moisture.wsat_annual, moisture.es_annual, wind.psi_annual, wind.geopotential_annual, wind.tAnomaly_annual, currents.psi_annual, currents.zetaTau_annual | Проба показала корректное поведение `build_field_document`/`unavailable_fields` (unavailable doc, data null), но ни один тест это не фиксирует; вместе с B2 экспорт не пропускает их. |
| Остаточные упоминания `run_pipeline` | `tools/planet-gen/planetgen/cache_store.py:3`, `docs/contracts/climate-map-format.md`, `docs/plans/vector-regions-design.md`, `docs/research/vector-regions-study.md` | Докстринги/исторические документы; нет runtime-зависимости, но текст устарел. |
| CLI `--climate-engine mesh` | argparse отклоняет с `invalid choice: 'mesh' (choose from 'auto', 'vector')` (SystemExit 2), а не ValueError | Значение `ValueError` доступно только через API: `generate(climate_engine="mesh")` → ValueError «...retired in V4c-b1...». Решение согласовано с `tests/test_cli_vector_engine.py` (проверяет только API-путь). Нюанс. |
| `tests/test_climate_ocean.py` | rc=1 — pre-existing | Один численный assertion: «ветровая составляющая бездивергентна (∇·U_ветр ≈ 0) — max |div| = 1.12e-06, шкала 4.3e-06». `ocean.py` не изменялся в `0e0be6c`. Не связано с ревью. |

## Проверено без замечаний

- `import planetgen.cli` — OK.
- CLI vector-only: `--climate-engine` choices `["auto", "vector"]`; флаги `--climate-mesh`, `--mesh-freq`, `--mesh-refine-levels`, `--mesh-refine-threshold` удалены; vector — default.
- API: `generate(climate_engine="mesh"|"grid")` → ValueError («...retired in V4c-b1...»); `mesh_mode`/`mesh_freq`/`mesh_refine_*` kwargs удалены из `generate()` (TypeError при передаче).
- `tools/planet-gen/planetgen/climate/pipeline.py`, `mesh_pipeline.py` удалены; grep по `planetgen/**/*.py`, `tests/*.py` — единственный residual: `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py:28` (B4).
- Shared physics: `ebalance.py`, `sampling.py`, `currents_lines.py` — только docstring; `mesh.py`, `solver.py`, `wind.py`, `moisture.py`, `ocean.py`, `ice.py`, `classify.py`, `insolation.py`, `albedo.py`, `surface.py`, `weather.py`, `vector.py` — без изменений.
- `field_export.py`: `PIPELINE_VERSION = CLIMATE_VERSION`; отсутствующие/NaN legacy-поля для direct `build_field_document` → unavailable doc (data null, `provenance.unavailable=True`) вместо KeyError/фабрикации.
- Удалённые тесты (test_climate_integration, test_pipeline_ice_feedback, test_pipeline_orbit_season, test_mesh_pipeline_ice_feedback, test_mesh_pipeline_orbit_season, test_climate_outputs_mesh, test_climate_pipeline_mesh, test_mesh_landforms, test_orbit_ice_e2e, test_orbit_ice_reports, test_vector_parity) — по импортам только legacy-модули (`climate.pipeline`, `climate.mesh_pipeline`, `mesh`, `terrain_flow`, `landforms.schema`) и legacy CLI-пути; общее покрытие shared-модулей сохранено kept-тестами.
- Сверка удалённых файлов выполнена по git-версиям (`git show 0e0be6c^:<path>`), т.к. scratch-каталог `.review_tmp/` удалён. Подтверждено: в `0e0be6c^` `field_export.py:_is_unavailable` содержала ICE-ветку (ice_prefixes + ключи `ice_fraction_annual`/`ice_thickness_annual`/`ice_bridge_mask_annual`/`flow_mask_annual` и month-ключи), а `build_field_document` не имела раннего `if _is_unavailable(...): return unavailable-doc` — unavailable поля приводили к raise из `_field_source`, что `export_field_documents` корректно пропускал.

## Тестовая матрица (cwd `tools/planet-gen`)

| Тест | rc | Примечание |
|---|---|---|
| `tests/test_cli_vector_engine.py` | 0 | OK |
| `tests/test_cli_orbit_ice.py` | 0 | OK |
| `tests/test_field_export.py` | 0 | OK |
| `tests/test_vector_pipeline.py` | 0 | OK |
| `tests/test_vector_foundation.py` | 0 | OK |
| `tests/test_climate_mesh.py` | 0 | OK |
| `tests/test_climate_sampling.py` | 0 | OK |
| `tests/test_climate_solver.py` | 0 | OK |
| `tests/test_climate_ocean.py` | 1 | Pre-existing (ветровая дивергенция: max \|div\| = 1.12e-06, шкала 4.3e-06) |
| `tests/test_field_export_ice.py` | 0 | OK после fec6802 (B1 закрыт; «All ice field_export checks passed») |
| `tests/test_currents_lines.py` | 0 | OK после fec6802 (B3 закрыт; 58 ok, 0 FAIL) |
| `tests/test_state_export.py`, `tests/test_state_export_ice.py`, `tests/test_geology_scaffold.py` | 0 | OK |

## Замечания по отчёту исполнителя (`docs/reviews/V4c-b1-reference-retirement.md`)

- Утверждение «Residual code grep (planetgen/**/*.py, tests/*.py) = 0 matches» неверно: единственный residual — `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py:28` (B4).
- В таблице rc отсутствуют `tests/test_field_export_ice.py` и `tests/test_currents_lines.py`, которые падают (B1, B3).
- Утверждение «field_export.py now marks missing/NaN legacy fields as unavailable» частично верно для direct `build_field_document`, но export-путь (`export_field_documents`) не пропускает недоступные поля (B2).

## Что исправить (чек-лист для доработки)

1. Вернуть ice-ветку в `field_export._is_unavailable`; прогнать `tests/test_field_export_ice.py` (rc=0).
2. Сделать `export_field_documents` пропускать недоступные поля; прогнать `tests/test_field_export_ice.py` и проверить probe-сценарий (unavailable_fields == экспортный skip).
3. Мигрировать/удалить mesh-нагрузки в `tests/test_currents_lines.py` (удалить `mesh_mode`/`mesh_freq` из вызовов generate).
4. Переписать `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py` на vector pipeline или удалить.
5. Убрать мёртвый код cli.py:1315-1316 и избыточный `or climate.get("mesh_mode") == "vector"` (cli.py:1185); решить вопрос с `"mesh_mode": "vector"` в vector_cli.py:91.
6. Разделить в `field_export.build_field_document` ошибку shape mismatch (line 658) от NaN/inf; убрать дублирующую проверку в `_to_grid`.
7. По желанию: сохранить структуру блока `report["overlays"]` при ошибке write_overlays (cli.py:1196-1203).

## V4c-b1-R1R — подтверждение закрытия (fec6802)

Verdict: pass.

Required line: `V4c-b1 reference retirement ACCEPTED (V4c-b2 writers remains after artifact-contract decision).`

### Проверка закрытия блокеров

1. **B1 (ICE unavailable)** — закрыто. `tools/planet-gen/planetgen/field_export.py:_is_unavailable` снова содержит ICE-ветку (annual/monthly для `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask`, `ice.flow_mask`): unavailable, если `climate["ice"]` отсутствует/None или конкретное значение None; фабрикации нет. `tests/test_field_export_ice.py` rc=0 (0 FAIL; «All ice field_export checks passed»). `pipeline.py`/`mesh_pipeline.py` не восстановлены (нет файлов, нет импортов).
2. **B2 (export_field_documents пропускает недоступные поля)** — закрыто. `export_field_documents` теперь пропускает `field_id`, где `_is_unavailable(ctx, field_id)` истинно, до `build_field_document` (нет placeholder-файлов). Новый тест `tests/test_field_export_vector_unavailable.py` rc=0: 12 vector-missing полей (precip ls/conv/oro, moisture rh/qsat/wsat/es, wind psi/geopotential/tAnomaly, currents psi/zetaTau) отсутствуют в exported docs и файлов; shape mismatch по-прежнему бросает ошибку («форма ... не совпадает с сеткой») и не маскируется недоступностью. `tests/test_field_export.py` rc=0 (annual = written ∪ skipped, без дублей).
3. **B3 (mesh_mode/mesh_freq в test_currents_lines)** — закрыто. `mesh_mode=`/`mesh_freq=` отсутствуют в `tests/test_currents_lines.py`; тест rc=0 (0 FAIL). Контракт V4c-b1-F1: `currents_layer_entry` всегда возвращает запись слоя `currents.lines` при успешной стадии (даже при 0 features), GeoJSON остаётся пустой FeatureCollection; `validate_manifest`/`write_currents_overlay` допускают пустые features только для `currents.lines` (фильтр ошибки «currents.lines: пустые features» в `write_currents_overlay`); непустые проверки сохранены.
4. **B4 (world-sim e2e импорт удалённого pipeline)** — закрыто. `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py` переписан на `run_pipeline_vector_cli`; fallback `diagnostics.waterBalance` вычисляется из mean precip/evap с явной пометкой в `note` (без фабрикации climate-полей); тест rc=0 (`ok`).

### Миноры

- Мёртвая `mesh_mode=="polygon"` ветка cli.py:1315-1316 удалена (заменена комментарием).
- Избыточный `or climate.get("mesh_mode") == "vector"` в cli.py:1185 удалён.
- Shape mismatch отделён от NaN/inf (`_FieldShapeError`; shape бросает, NaN/inf помечает unavailable); дублирующая NaN-проверка в `_to_grid` удалена.
- Overlays best-effort: при ошибке `write_overlays` пишется best-effort manifest (build_manifest), в `report["overlays"]` сохраняются file/bytes/layers/error, `overlaysError` и `currentsLines` проставляются.
- Осталось не закрыто (V4c-b2-deferred): `tools/planet-gen/planetgen/cache_store.py:3` — docstring всё ещё упоминает `run_pipeline` («результат run_pipeline»). `docs/contracts/climate-map-format.md` run_pipeline не содержит (проверено).
- Также vestigial: `tools/planet-gen/planetgen/vector_regions/vector_cli.py:91` по-прежнему задаёт `"mesh_mode": "vector"` в проекции (cli.py уже не читает mesh_mode).
- В `tests/test_currents_lines.py` некоторые ordering-проверки ослаблены с явным allowance на empty-currents case (контракт V4c-b1-F1 допускает 0 features при малом vector-прогоне; слой currents.lines при этом присутствует).

### Не регрессия

- `fec6802` затрагивает только: `cli.py`, `climate/currents_lines.py`, `planetgen/field_export.py`, `planetgen/overlays.py`, тесты (`test_currents_lines.py`, `test_field_export.py`, новый `test_field_export_vector_unavailable.py`), world-sim e2e, доки (`docs/reviews/V4c-b1-F1-fixes.md`, `docs/reviews/V4c-b1-R1-retirement-review.md`).
- Shared physics (mesh/solver/wind/moisture/ocean/ebalance/ice/classify/insolation/albedo/surface/weather/sampling), `planetgen/vector.py`, `vector_regions/*` — без изменений.
- `tests/test_climate_ocean.py` — pre-existing (rc=1, max |div| = 1.12e-06, шкала 4.3e-06); `ocean.py` не менялся.

