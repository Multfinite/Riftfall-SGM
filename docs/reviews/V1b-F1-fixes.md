# Отчёт V1b-F1: закрытие minor+logic блокеров V1b-R1 vector_regions hardening

Дата: 2026-12-20
Задача: V1b-F1 (task_mxw0ovii_000c_tf8l5k), база df59289
Роль: Fixer | Executor

## Изменения (только vector_regions + test)

### 1. dissolve.py:175 min_area-фильтр (все pieces ниже порога)

Было: `if filtered: polys = filtered` — при пустом filtered оставались все исходные polys (no-op фильтра).
Стало: явный fallback — при пустом filtered сохраняются исходные polys, регион не теряется молча; присвоение guarded комментарием; добавлен тест `test_dissolve_min_area_all_below`.

Grep-подтверждение: `filtered`/`polys = filtered` в dissolve.py; `if filtered:` сохранён намеренно как safe fallback.

### 2. Удаление неиспользуемых импортов

- `policy.py:4`: `field` — удалён (`grep field policy.py` = 0).
- `dissolve.py:11`: `Any, Sequence` — удалены (`grep Any/Sequence dissolve.py` = 0).
- `dissolve.py:17`: `AREA_REL_TOL` — удалён; `DissolvePolicy` удалён из импорта dissolve.py (остаётся re-export в __init__.py из policy).
- `coverage.py:4,5`: `math`, `Any` — удалены.
- `coverage.py:10`: `dissolve_pieces, _flatten_if_needed` — удалены.

`__init__.py` re-export не тронут.

### 3. Неиспользуемые поля policy

Удалены `touching_pieces` и `min_area_fraction` из `CoveragePolicy` (не читались нигде). Причина: связка с порогами/политикой касающихся pieces не очевидна для V1b; предпочтение — убрать неиспользуемое (по задаче). Поля `min_area`/`min_area_m2` и алиасы сохранены.

### 4. coverage.py:87-89 мёртвое переопределение ok

Убрано дублирующее присваивание; оставлено `report["ok"] = (len(errors) == 0)`. Базовый `graph.validate()` errors сохраняются; ok=False при ошибках/NaN.

### 5. build_dissolved_domain radius_m

Параметр не удалён, а реально использован: `area = area_m2(geog, radius=radius_m)` (вместо дефолтного радиуса spherely). Сигнатура обратно совместима.

### 6. Тесты (короткие детерминированные кейсы)

Добавлены в `tests/test_vector_foundation.py`:
- `test_remove_duplicate_edges` (dedupe + каноническая ориентация + degenerate skip; clean_edges alias)
- `test_validate_topology` (mesh graph, small_mesh=True, overlaps_checked=True, ok=True)
- `test_build_dissolved_domain` (Domain: id/kind/area>0/finite centroid/unit xyz)
- `test_geography_to_pieces` (>=1 piece)
- `test_dissolve_min_area_all_below` (все pieces ниже порога -> регион сохранён, area>0)

## Проверки

```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_foundation.py  # rc=0
python tests/test_climate_mesh.py       # rc=0
python tests/test_mesh_landforms.py     # rc=0
python tests/test_relief.py             # rc=0
```

Production climate и planetgen/vector.py не изменялись. Коммит не выполнялся.