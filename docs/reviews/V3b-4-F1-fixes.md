# Отчёт V3b-4-F1: закрытие блокеров V3b-4-R1

Дата: 2026-12-22
Задача: V3b-4-F1
Роль: Fixer | Executor

## Изменения

### B1 aridity label
- aridity scheme использует `f"aridity-{code}"` вместо koppen_str.

### B2 units parameter
- `export_climate_polygons`: `"unit": units`.

### B3 2D water mask
- `_is_water_list` и `_water_flags` поддерживают 2D water mask через domain_aggregation.

### B4 2D raster errors propagate
- `_coerce_per_domain` и `_precip_list` пробрасывают ошибки агрегации.

### B5 sbar_month placeholder
- Добавлен комментарий TO-BE; значение 300.0 документировано.

### B6 silent fallback dissolve/antimeridian
- Убраны молчаливые fallback; ошибки поднимаются с контекстом.

### B7 classify_cells exception
- Исключение пробрасывается как ValueError.

### B8 тесты
- Существующие 12 тестов остаются зелёными.

### Миноры
- Убраны неиспользуемые импорты Sequence/Domain.
- `_precip_list` не глотает ошибки.
- Удалена странная ветка `_is_water_list` для объектов с codes.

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