# Отчёт V1a-F1: закрытие блокеров код-ревью V1a-R1 vector foundation

Дата: 2026-12-20
Задача: V1a-F1 (task_mxvvpqye_0004_9ffmw0), коммит-база 3feed74
Роль: Fixer | Executor

## 1. Критическая коллизия имён (пакет vector/ vs модуль vector.py)

Действие: `git mv tools/planet-gen/planetgen/vector tools/planet-gen/planetgen/vector_regions`.

Обновлены абсолютные импорты:
- `tools/planet-gen/tests/test_vector_foundation.py`: `planetgen.vector` -> `planetgen.vector_regions`.

Относительные импорты внутри пакета (`from .domain_graph import ...`) пережили переезд.
`__init__.py` re-export проверен (BoundaryEdge, Domain, DomainGraph, AREA_REL_TOL, mesh_to_domain_graph, SCHEMA, VERSION, to_dict, from_dict).

До:
```
cd tools/planet-gen && python tests/test_relief.py
# rc=1, AttributeError: module 'planetgen.vector' has no attribute 'chain'
```
После:
```
cd tools/planet-gen && python tests/test_relief.py   # rc=0
python tests/test_plates.py                         # rc=0
python -c "import planetgen.cli, planetgen.isobands, planetgen.hillshade, planetgen.plates, planetgen.temperature, planetgen.capvector"  # ok
python -c "from planetgen.vector import simplify, level_polygons"  # ok (старый модуль снова виден)
```

## 2. domain_graph.validate(): NaN/inf/out-of-range -> errors + ok=False

Файл: `tools/planet-gen/planetgen/vector_regions/domain_graph.py`.

- centroid lon/lat: проверка `math.isfinite` и диапазона [-180,180]/[-90,90]; при нарушении добавляется `centroid-nonfinite:<id>` / `centroid-out-of-range:<id>` и `coords_ok=False`.
- `representative_xyz`: проверка длины 3 и finite; при нарушении `representative-xyz-invalid:<id>`.

Негативный тест добавлен в `test_vector_foundation.py::test_validate_negative` (NaN centroid + inf xyz -> errors не пуст, ok False, coords_ok False); валидный граф (адаптированный mesh) -> ok True.

## 3. vector_regions_schema from_dict/to_dict: anchors/provenance first-class

Файл: `tools/planet-gen/planetgen/vector_regions/vector_regions_schema.py`.

- Добавлены first-class поля `anchors` и `provenance` в `DomainGraph` (с дефолтами).
- `to_dict` читает `graph.anchors` / `graph.provenance`, а не `params`.
- `from_dict` читает top-level `anchors`/`provenance` (fallback на `params` для старых доков), `params` больше не мутируется setdefault.
- Round-trip `to_dict(from_dict(d)) == d` по содержимому (включая anchors+provenance+params) подтверждён тестом `test_schema_anchors_round_trip`.

## Попутные (M-замечания)

- Убран мёртвый код `mesh_adapter.py` (первая перезапись `params`); SCHEMA читается напрямую из `planetgen.climate.mesh`.
- Согласован default strategy: `DomainGraph.strategy` теперь `"relief-anchored"` (как `DEFAULT_STRATEGY` в схеме), вместо `"vector-relief-anchored"`.
- `BoundaryEdge.kind='internal'` в адаптере не тронут (классификация границ V2).
- spherely в requirements не добавлялся (глобальный `W:\Python311`).

## Проверки

```
cd tools/planet-gen && PYTHONIOENCODING=utf-8
python tests/test_vector_foundation.py  # rc=0
python tests/test_relief.py             # rc=0
python tests/test_plates.py             # rc=0
python tests/test_climate_mesh.py       # rc=0
python -c "import planetgen.cli, planetgen.isobands, planetgen.hillshade, planetgen.plates, planetgen.temperature, planetgen.capvector"  # ok
python -c "from planetgen.vector import simplify, level_polygons"  # ok
```

Production climate (mesh/solver/wind/moisture/ocean/mesh_pipeline/sampling/regions/polygons/field) поведенчески не изменялся. `planetgen/vector.py` сохранён. Коммит не выполнялся.