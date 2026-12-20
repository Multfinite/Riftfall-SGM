# Отчёт V2-F1: закрытие блокеров V2-R1 relief-anchored vector builder

Дата: 2026-12-20
Задача: V2-F1 (task_mxw1eqxc_000f_ftvf7p), база 4c8cc74
Роль: Fixer | Executor

## Изменения (только relief_builder.py + test)

### 1. _infer_dims off-by-one для cell-grid
Было: nx=cols-1, ny=rows-1 для любого grid с >1 строкой/столбцом.
Стало: nx=cols, ny=rows по умолчанию (cell-grid); node-grid требует явных nx/ny.
Тест: `_infer_dims(field, None, None)` на 2x3 -> (3, 2).

### 2. land/ocean гарантия + lower-bound clamp
- ocean = water_mask OR height<sea_level OR lake_member; shelf = shallow ocean (ниже sea_level, но >= sea_level-shelf_depth); land/highland только не-water и height>=sea_level.
- `land_band_index`: при h < thresholds[0] возвращает 0 вместо верхней полосы.
- Регрессия `[[-50,-10,5,100]]` все mask False -> -50/-10 ocean/shelf, 5/100 land/highland; ни один домен не пересекает sea_level.
- shelf разделён на below/above sea_level группы, чтобы не было straddle.

### 3. isobands/vector неиспользуемые импорты
- Удалены `from planetgen import hydro, isobands, vector` -> `from planetgen import hydro`.
- Docstring и anchors/provenance обновлены: реальный метод "raster cell -> antimeridian-safe pieces -> spherely dissolve"; contour sources (isobands/level_polygons) отложены на V3.
Grep: `isobands`/`vector.level_polygons` остались только в комментариях/anchors.

### 4. Озёра не отдельные домены
- Удалено создание групп kind="lake" и мёртвая ветка `... if False else ...`.
- Lake-ячейки остаются water-маской (ocean/shelf группы), не отдельные узлы.
- Тест: "lake" не в kinds.

### Миноры
- Удалён мёртвый `pass` ~302.
- Комментарий corners синхронизирован: "at least 2 of 4" (код w>=2).
- `__init__.py` не тронут (алиасы остаются в relief_builder).

## Проверки
```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_relief_builder.py  # rc=0
python tests/test_vector_foundation.py      # rc=0
python tests/test_climate_mesh.py           # rc=0
python tests/test_relief.py                 # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.