# Отчёт V3a-F1: закрытие блокеров V3a-R1 (domain_aggregation)

Дата: 2026-12-21
Задача: V3a-F1
Роль: Fixer | Executor

## Изменения

### B1 no-mutation входного graph
- Убрано `graph.radius_m = ...`.
- Локальный `radius` передаётся в `_assign_cells_to_domains` и `_area_weighted_aggregate`.
- Тест `test_no_mutation_graph`.

### B2 пустой граф -> ValueError
- В `sample_inputs_to_domains` после `_as_graph`: `if not graph.domains: raise ValueError("domain graph has no domains")`.
- Тест `test_empty_graph_raises` использует валидный 2x2 растр.

### B3 unassigned cells
- Убран молчащий nearest-centroid fallback в `_assign_cells_to_domains`.
- Ячейки вне всех полигонов остаются -1; `unassigned_raster_cells` отражает реальное число.
- Диагностика `unassigned_raster_cells=N`; опциональный `fallback="nearest"` помечается `fallback=nearest`.
- Тест `test_unassigned_cells`.

### M1 неизвестные inputs/kwargs
- Неизвестные ключи в контейнерах и kwargs -> `ValueError("unknown raster field"/"unknown argument(s)")`.
- Тест `test_unknown_input_raises`.

### M2 мёртвые опции
- Удалены `on_empty`, `return_diagnostics`, `include_minmax`, `mode`, `strategy` из opts.
- `fallback` добавлен как живая опция.

### M3 conservation_report веса
- Веса по `area_weight_sum` (fallback `area_m2`).

### M4 тесты
- Добавлены no-mutation, empty graph, unassigned, unknown input, strict empty domain.

### M5 __init__ алиасы
- Добавлены `conservation_report`, `conservation_report_domains`, `sample_inputs_to_domain_graph`, `aggregate_domain_inputs`, `build_domain_attributes`.

### M6 отчёт V3a
- Обновлены утверждения про fallback/unassigned, empty graph, heavy tests.

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_domain_aggregation.py  # rc=0
python tests/test_vector_foundation.py          # rc=0
python tests/test_vector_relief_builder.py      # rc=0
python tests/test_climate_mesh.py               # rc=0
python tests/test_relief.py                     # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.