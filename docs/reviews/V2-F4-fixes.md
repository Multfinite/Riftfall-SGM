# Отчёт V2-F4: микро-финал V2-R1R3 (комментарий + fallback)

Дата: 2026-12-20
Задача: V2-F4
Роль: Fixer | Executor

## Изменения

### 1. Дублирующийся комментарий
- Удалена вторая копия блока комментария "Fold inland-water cells".
- Оставлен один актуальный комментарий: inland/lake вода join к объемлющему land-региону; маркер Domain.internal_water/internal_water_cells (params mirror для совместимости); hole-полигоны озёр — deferred V3.

### 2. Fallback для inland-water без 4-соседнего land
- Сначала 8-neighbor BFS по raster-соседям для объемлющего/ближайшего land region.
- Если land недостижим — ближайший land region по сферическому расстоянию centroid (haversine, без новой зависимости).
- water-ячейка назначается этому land region id, не отбрасывается.
- Счётчик `graph.params['water_fallback_count']` инкрементируется.
- Добавлен helper `nearest_land_by_centroid(water_j, water_i, land_cells, nx, ny)` + unit-тест.

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_relief_builder.py  # rc=0
python tests/test_vector_foundation.py      # rc=0
python tests/test_climate_mesh.py           # rc=0
python tests/test_relief.py                 # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.