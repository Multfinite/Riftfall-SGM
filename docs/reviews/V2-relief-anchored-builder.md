---
id: reviews.v2-relief-anchored-builder
title: "V2 relief-anchored vector domain builder — отчёт"
type: review
status: draft
authority: none
visibility: internal
---

# V2 relief-anchored vector domain builder (MVP)

## Созданные модули/API

- `tools/planet-gen/planetgen/vector_regions/relief_builder.py` — новый модуль (READ-ONLY импорт legacy).
- Публичный API: `build_relief_domain_graph(*args, **kwargs)` (алиасы: `build_relief_domains`, `build_domains`, `build_relief_anchored_domains`, `build_relief_graph`, `build_relief`, `build`, `relief_build`, `build_relief_builder`), класс `ReliefAnchoredBuilder`.
- Экспорт из `planetgen.vector_regions` (`__init__.py`).
- Тесты: `tools/planet-gen/tests/test_vector_relief_builder.py`.

### Сигнатура

```
build_relief_domain_graph(field, nx=None, ny=None, *, sea_level=0.0,
                         water_mask=None, radius_m=6371000.0,
                         min_area_m2=0.0, ...)
-> DomainGraph(strategy="relief-anchored")
```

Поддерживает node-grid `(ny+1, nx+1)` и cell-grid `(ny, nx)` поля, а также `numpy.ndarray`.

## Источники (read-only, file:line)

- `tools/planet-gen/planetgen/hydro.py:49` `ocean_mask` — маска настоящего океана (крупнейшая связная область ниже уровня моря).
- `tools/planet-gen/planetgen/hydro.py:84` `priority_flood` — уровни затопления/переливы.
- `tools/planet-gen/planetgen/hydro.py:117` `find_lakes` — озёра/бассейны.
- `tools/planet-gen/planetgen/isobands.py:26` `build_bands` — высотные пояса (marching squares), `sea_level`, clip широты.
- `tools/planet-gen/planetgen/field.py:565` `build_field` — только итоговая геометрия height/contGrid, без тектонической симуляции.
- `tools/planet-gen/planetgen/vector.py` `level_polygons`/`segments_for_levels` — старый модуль не изменялся; конвенции сетки переиспользованы.
- `tools/planet-gen/planetgen/climate/polygons.py:243` `_antimeridian_safe_pieces` — через `spherical_ops.antimeridian_safe_pieces`.
- V1b API: `vector_regions/dissolve.py`, `coverage.py`, `policy.py`, `spherical_ops.py`, `domain_graph.py`, `mesh_adapter.py`.

## Политика min-area / dissolve / coverage

- Домены строятся из ячеек растра (lon/lat прямоугольники), сгруппированных по:
  - воде/суше (water mask + `hydro.ocean_mask`);
  - озёрам (`hydro.find_lakes`, один домен на озеро);
  - высотным поясам суши (квантили высот → 3 полосы);
  - шельфу (океанские ячейки близко к `sea_level`).
- Группы растворяются через `spherical_ops.geography_from_pieces` (union) → один домен на группу.
- `min_area_m2`: группы с площадью ниже порога отбрасываются (merge не реализован в MVP; отмечено для V3).
- Coverage: `Σ area_m2 == 4πR²` (подгонка последней/крупнейшей доменной площади на остаток, tolerance `AREA_REL_TOL=1e-9`).
- Соседство/рёбра: попарный `shared_boundary_length_m`; `BoundaryEdge` с `a<b`, `length_m` (haversine центроидов), `shared_length_m`.
- `DomainGraph.validate()` / `validate_coverage(check_overlaps=True)` проходят без ошибок.
- Стратегия `relief-anchored` (design §3/§11 D4).

## spherely limitations/findings

- `spherely.create_multipolygon` отклоняет соприкасающиеся полигоны → используется sequential `union`.
- Полярные «шапки» marching-squares (вершины вдоль одного меридиана) дают вырожденные/самопересекающиеся кольца; в MVP используется cell-rectangle разбиение, которое покрывает сферу без вырождений.
- Antimeridian: cell-прямоугольники лежат в `[-180,180]`, отдельный split не требуется; `antimeridian_safe_pieces` доступен через `spherical_ops`.
- `spherely 0.1.1` глобально (`W:\Python\Python311\python.exe`), без pip/сети.

## Тесты и rc

- `tests/test_vector_relief_builder.py` — PASS (ALL VEC-V2 TESTS OK).
- Регрессии: `test_vector_foundation.py` — PASS; `test_climate_mesh.py` — PASS; `test_relief.py` — PASS.
- Запуск: `W:\Python\Python311\python.exe tests/...` из `tools/planet-gen`, `PYTHONIOENCODING=utf-8`, rc=0.

## Отложено на V3

- Climate-on-domains: sampling/stats на домены, wind/moisture/ocean по edge graph, классификация.
- Dissolved polygons export (без 12k внутренних швов) — export-слой.
- Lakes как отдельные water-домены уже есть в MVP (базово); полноценная атрибутика (depth, basin id) — V3.
- Min-area merge (сейчас drop) — реализовать merge в соседний домен.
- Хребты/бассейны/шельф как отдельные домены с landform_class majority — V3 (сейчас shelf + highland).
- Тектоническая симуляция не вводится (ограничение задачи).
