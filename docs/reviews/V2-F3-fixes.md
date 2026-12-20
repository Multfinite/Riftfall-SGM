# Отчёт V2-F3: финальный хвост V2-R1R2 (internal-water marker на Domain)

Дата: 2026-12-20
Задача: V2-F3, база b9697e1
Роль: Fixer | Executor

## Изменения

### 1. internal_water/water_cells поля в Domain
- `domain_graph.py`: добавлены `internal_water: bool=False`, `internal_water_cells: list` (default_factory) в `Domain`.
- `relief_builder.py`: при join inland-water к land-региону заполняются `internal_water=True` и `internal_water_cells`.
- `params`-зеркало (`internal_water_domains`, `internal_water_cells`, `water_fallback_count`) сохранено.
- `vector_regions_schema.py`: to_dict/from_dict сериализуют новые optional поля с дефолтами; старые dict читаются; round-trip не падает.
- Тест: маркер и клетки на land domain и переживают round-trip.

### 2. Дублирующий блок land_groups
- Удалён первый дублирующий блок построения `land_groups` (оставлен один).

### 3. Устаревший комментарий
- Обновлён: inland/lake вода присоединяется к land-региону с internal-water маркером; настоящие hole-полигоны озёр отложены на V3.

### 4. Фолбэк для inland-water без объемлющего land
- Если нет 4-соседа land, используется ближайший land по Манхэттен-расстоянию.
- Счётчик `graph.params['water_fallback_count']` инкрементируется при fallback/отсутствии land.
- Тест: high inland water -> fallback_count > 0, ячейка не теряется.

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_relief_builder.py  # rc=0
python tests/test_vector_foundation.py      # rc=0
python tests/test_climate_mesh.py           # rc=0
python tests/test_relief.py                 # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.