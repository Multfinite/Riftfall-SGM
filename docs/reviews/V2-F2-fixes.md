# Отчёт V2-F2: закрытие остатков V2-R1R relief_builder

Дата: 2026-12-20
Задача: V2-F2 (V2-R1R), база 4a7121e
Роль: Fixer | Executor

## Изменения

### A. Водная классификация
- shelf/ocean только океанские воды: `oceanic = om[j][i] or cell_h < sea_level`.
- inland water (water_mask True или lake_member, но не oceanic) не shelf/ocean.
- shelf только `abs(h-sea_level) <= shelf_depth` (мелкий океан); глубокий -> ocean.
- Высокая внутренняя вода (5000 м) не создаёт shelf/ocean домен.

### B. Озёра присоединяются к land-региону
- inland water cells исключены из ocean/shelf групп.
- Каждая inland water cell присоединяется к enclosing/neighbouring land group (4-соседство, fallback nearest land).
- Land domain получает `params['internal_water_cells']` и `params['internal_water_domains']`.
- Геометрия lake-ячеек включена в cell-набор land домена; настоящие lake holes отложены на V3 (явный комментарий).
- Нет отдельного Domain kind="lake" и BoundaryEdges для озёр.

### C. Vestigial 'lake'
- `is_water=gd["kind"] in ("ocean", "shelf")` (убран "lake").

### D. __init__.py экспорт
- Добавлены `build_relief`, `relief_build`, `build_relief_builder` в импорт и `__all__`.

## Тесты
Добавлены:
- `test_inland_water_joined_to_land`
- `test_deep_shallow_classification`
- `test_high_inland_water_not_shelf`

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_relief_builder.py  # rc=0
python tests/test_vector_foundation.py      # rc=0
python tests/test_climate_mesh.py           # rc=0
python tests/test_relief.py                 # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.