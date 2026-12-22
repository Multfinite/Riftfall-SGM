# Отчёт V3b-4-F2: закрытие остатков V3b-4-R1R

Дата: 2026-12-22
Задача: V3b-4-F2
Роль: Fixer | Executor

## Изменения

### B6 silent fallback
- Убраны `if not merged_pieces: merged_pieces = list(all_pieces)` и `if not safe_pieces: safe_pieces = list(all_pieces)`.
- Вместо них raise ValueError с контекстом (dissolve/antimeridian produced no pieces for code {k}); пустой all_pieces -> skip.

### B8 7 новых тестов
- aridity scheme, units parameter, 2D water mask, 2D raster failure, antimeridian crossing, polygon count, area coverage land-only.

### M1 sea_level
- Использован функционально: домены с height_mean < sea_level получают water=True.

### M4 неиспользуемые импорты
- Убраны Sequence (domain_climate/vector_export), Domain (vector_export) — grep подтвердил неиспользование; height_arr уже удалён в F1.

### _precip_list silent None
- При переданном precip, который нельзя привести к per-domain списку, raise ValueError с контекстом.

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_climate_export.py      # rc=0
python tests/test_vector_foundation.py          # rc=0
python tests/test_vector_relief_builder.py      # rc=0
python tests/test_vector_domain_aggregation.py  # rc=0
python tests/test_vector_water_transport.py     # rc=0
python tests/test_vector_transport_bridge.py    # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.