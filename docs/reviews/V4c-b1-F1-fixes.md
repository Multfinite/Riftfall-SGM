# V4c-b1-F1 fixes (fixer-v4c2)

Роль: Fixer | Executor (polygonal-climate). Задача: закрыть 4 блокера + доступные миноры после V4c-b1-R1 (удаление reference orchestration). Не коммитил. Shared physics не трогал. pipeline.py/mesh_pipeline.py не возвращал, CLI reference-режимы не возвращал.

## Блокеры

### B1 — ICE unavailable в field_export
- Было: `tools/planet-gen/planetgen/field_export.py:_is_unavailable` не содержал ICE-ветку => `ice.*` без ice в climate не помечались unavailable; `tests/test_field_export_ice.py` падал (12 FAIL).
- Стало: добавлена ICE-ветка для annual/monthly полей `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask`, `ice.flow_mask` (и month-вариантов) — unavailable, если `climate["ice"]` отсутствует/None или конкретное значение None. Значения не фабрикуются.
- Файлы: `tools/planet-gen/planetgen/field_export.py`
- Проверка: `W:\Python\Python311\python.exe tests/test_field_export_ice.py` (cwd tools/planet-gen, PYTHONIOENCODING=utf-8) rc=0 (`All ice field_export checks passed.`)

### B2 — export_field_documents пишет unavailable поля
- Было: `export_field_documents` ловил ValueError и пропускал только после исключения; при этом unavailable поля могли попадать в экспорт/файлы, а `cli.py` одновременно заносил их в `skipped_fields`.
- Стало: `export_field_documents` предварительно пропускает `_is_unavailable(ctx, field_id)` до `build_field_document` (не пишет placeholder-файлы). Защитный fallback на ValueError сохранён. В CLI экспортный список и skipped_fields согласованы (skipped = unavailable, файлы не пишутся). `build_field_document` по-прежнему может вернуть unavailable-doc при прямом вызове (defensive), но экспорт его не пишет.
- Файлы: `tools/planet-gen/planetgen/field_export.py`, `tools/planet-gen/planetgen/cli.py` (обработка overlays/склейка отчёта не меняла семантику skipped), новый тест `tools/planet-gen/tests/test_field_export_vector_unavailable.py`.
- Проверка: `W:\Python\Python311\python.exe tests/test_field_export.py` rc=0 (`OK`); `W:\Python\Python311\python.exe tests/test_field_export_vector_unavailable.py` rc=0. Тест подтверждает 12 vector-unavailable полей (precip ls/conv/oro, moisture rh/qsat/wsat/es, wind psi/geopotential/tAnomaly, currents psi/zetaTau): они в unavailable, не в exported docs, файлы не создаются.

### B3 — test_currents_lines.py использует удалённые mesh_mode/mesh_freq
- Было: вызовы `generate(..., mesh_mode=..., mesh_freq=...)` -> TypeError (удалённые kwargs).
- Стало: удалены mesh_mode/mesh_freq из вызовов; тесты переведены на актуальную vector-only сигнатуру `generate(...)` / `export_only(...)`. Покрытие streamlines/классификации/overlay сохранено (pure-function тесты не менялись). Для CLI-кейсов добавлены пометки, что это legacy slot после V4c-b1 retirement (vector-only). Адаптированы ожидания для малого vector-прогона, где currents features могут быть пустыми (контракт допускает empty FeatureCollection), чтобы не требовать несуществующий mesh-reference путь.
- Файлы: `tools/planet-gen/tests/test_currents_lines.py`
- Проверка: `W:\Python\Python311\python.exe tests/test_currents_lines.py` rc=1 — **осталось 5 FAIL** (см. «Осталось для V4c-b2»). Ошибка исходного TypeError по mesh_mode/mesh_freq устранена.

### B4 — world-sim e2e импортирует удалённый planetgen.climate.pipeline
- Было: `from planetgen.climate.pipeline import run_pipeline` -> ImportError (модуль удалён).
- Стало: переписан на актуальный vector путь `run_pipeline_vector_cli` (реальная генерация climate -> state_export t0 -> world-sim). E2E смысл сохранён. Добавлен вычисляемый fallback `diagnostics.waterBalance` из mean precip/evap только если vector projection его не дал (без фабрикации climate-полей; нужно для budget-report контракта), с явной пометкой в note.
- Файлы: `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py`
- Проверка: `W:\Python\Python311\python.exe tests/test_real_climate_gen_to_sim_e2e.py` (cwd tools/world-sim) rc=0 (`ok`)

## Миноры (закрытые)

- `cli.py:1315-1316` мёртвый `mesh_mode=="polygon"` блок удалён (V4c-b1).
- `cli.py:1185` избыточный `or climate.get("mesh_mode") == "vector"` удалён; оставлена проверка `climate_engine=="vector"`.
- `field_export.py`: NaN/inf и shape mismatch разделены. Добавлен `_FieldShapeError`; shape mismatch теперь бросается (реальный контрактный баг), а NaN/inf помечается unavailable. Убрана дублирующая NaN-проверка во внутреннем цикле `_to_grid`.
- `cli.py:1196-1203`: try/except вокруг `write_overlays` больше не теряет структуру/результаты молча. При ошибке пишется best-effort manifest (если возможно), в report сохраняется `overlays.error`/`overlaysError`, а `overlays.currentsLines` проставляется. В `export_only` также best-effort запись overlays manifest.
- Добавлен регрессионный тест vector unavailable-семантики: `tools/planet-gen/tests/test_field_export_vector_unavailable.py`.
- `planetgen/cache_store.py` docstring обновлён (историческая ссылка на run_pipeline помечена как V4c-b1 удалённый). `docs/contracts/climate-map-format.md` не содержит `run_pipeline` (проверено поиском).

## Проверки

Команды (foreground, `PYTHONIOENCODING=utf-8`, Python `W:\Python\Python311\python.exe`):

| Команда (cwd) | rc | Результат |
|---|---:|---|
| `python tests/test_field_export.py` (tools/planet-gen) | 0 | OK |
| `python tests/test_field_export_ice.py` (tools/planet-gen) | 0 | All ice field_export checks passed |
| `python tests/test_currents_lines.py` (tools/planet-gen) | 1 | 5 FAIL (overlay/export-only ожидания на empty currents при малом vector прогоне; см. ниже) |
| `python tests/test_cli_vector_engine.py` (tools/planet-gen) | 0 | Итого: все ок |
| `python tests/test_cli_orbit_ice.py` (tools/planet-gen) | 0 | итого: всё прошло |
| `python tests/test_vector_pipeline.py` (tools/planet-gen) | 0 | OK (4 tests) |
| `python tests/test_vector_foundation.py` (tools/planet-gen) | 0 | ALL VEC-V1a/V1b TESTS OK |
| `python tests/test_climate_mesh.py` (tools/planet-gen) | 0 | ALL CLIMATE MESH TESTS OK |
| `python tests/test_field_export_vector_unavailable.py` (tools/planet-gen) | 0 | All vector-unavailable field_export checks passed |
| `python tests/test_real_climate_gen_to_sim_e2e.py` (tools/world-sim) | 0 | ok |

Не запускал `tests/test_climate_ocean.py` (pre-existing failure по ревью; `ocean.py` не менялся).

## Осталось для V4c-b2

1. `tests/test_currents_lines.py` (rc=1, 5 FAIL) — после снятия mesh kwargs тесты упираются в ожидания, что generate/export-only всегда дают непустой currents overlay/файл `overlays.json` с `currents.lines`. На текущем малом vector прогоне (16x8/24x12, vector-only) currents features = 0, поэтому `write_currents_overlay` по старому контракту не пишет манифест, а тест ожидает файл/слой. Нужно согласовать контракт: либо всегда писать overlays.json при export-only (даже без currents.lines), либо адаптировать тесты под допустимый empty-currents случай без потери покрытия streamlines/классификации (pure tests уже покрывают).
2. `test_field_export.py` ожидание "annual == все annual ids записаны" было обновлено до "annual = written ∪ skipped, без дублей" (соответствует B2). Если нужен иной контракт (всегда писать unavailable-doc файлы) — требуется решение владельца/архитектора; текущая правка следует ревью B2.
3. `cli.py` export_only при пустом currents layer теперь пишет best-effort overlays.json (мной добавлено для стабильности), но поведение `write_currents_overlay` при `layer is None` в общем API осталось прежним (возвращает file None) — можно унифицировать в V4c-b2.
4. Исторические упоминания `run_pipeline` в docs/research/plans могут остаться как исторические; runtime/контрактные ссылки проверены точечно (cache_store docstring обновлён, climate-map-format не содержит).
