# VEC-V1a vector-foundation (отчёт исполнителя)

Дата: 2026-12-20  
Роль: Executor | Executor (`exec-vec1`, команда `polygonal-climate`)  
Задача: `task_mxvtxq4t_0000_hwvvmb` (VEC-V1a, high)  
Scope: vector-first фундамент, аддитивно, без изменения production-климата.

## Инициализация / ограничения

- Прочитаны: `docs/plans/vector-regions-design.md` (§2, §3, §4, V1), `docs/research/vector-regions-study.md`, `docs/reviews/VEC-R1R-vector-design-recheck.md`.
- Прочитаны HYAI правила/контекст: `W:\Repositories\HYAI\AGENTS.md`, `W:\Repositories\HYAI\HYAI\core\agents\RELATIONS.md` (существует) + role-политики из контракта задачи (read-order, cross-department, coordinator-access, readiness-gates).
- Ограничения соблюдены: без pip/сети/рекурсивных сканов `Q:\`, без `git commit/push`, без правок production climate-модулей (`mesh.py`, `solver.py`, `wind.py`, `moisture.py`, `ocean.py`, `mesh_pipeline.py`, `sampling.py`, `regions.py`, `polygons.py` не менялись). `approved` не ставился.

## Созданные файлы

Новый пакет `tools/planet-gen/planetgen/vector/`:
- `__init__.py` — экспорт публичного API пакета.
- `domain_graph.py` — TO-BE dataclasses `Domain`, `BoundaryEdge`, `DomainGraph`; `validate()` с инвариантами: `Σarea ≈ 4πR²` (`AREA_REL_TOL=1e-9`), симметрия соседства, `a < b`, `length_m > 0`, `shared_length_m > 0`, ids/coords/edge-neighbor соответствие.
- `vector_regions_schema.py` — draft schema `planet.vector-regions/1` (`VERSION=1`, `strategy` default `relief-anchored`), `to_dict()`/`from_dict()`; без CLI/экспорта; validate включён в `to_dict()`.
- `mesh_adapter.py` — read-only `mesh_to_domain_graph(mesh, ...)`: mapping `climate.mesh.Mesh Cell/Edge -> DomainGraph`; опционально принимает `is_water/landform_class/height_m`; production mesh не модифицируется.
- `spherical_ops.py` — тонкая обёртка над установленным `spherely 0.1.1`: `area_m2`, `union`, `intersection`, `centroid_lonlat`, `boundary`, `length_m/perimeter_m`, `shared_boundary_length_m`; helper `antimeridian_safe_pieces()` переиспользует `climate.polygons._antimeridian_safe_pieces` (без копирования dissolve-логики).

Тест:
- `tools/planet-gen/tests/test_vector_foundation.py` — parity/validate/schema round-trip/spherely smoke/determinism.

## Spherely API (проверено локально, spherely 0.1.1)

Доступные релевантные функции: `area`, `boundary`, `centroid`, `create_polygon`, `create_multipolygon`, `intersection`, `union`, `length`, `perimeter`, `to_wkt`, `get_x/get_y`, `is_empty`.

Проверенные факты:
- `area(geog, radius=spherely.EARTH_RADIUS_METERS)` возвращает м²; default radius = 6,371,010 m.
- `centroid()` даёт Geography POINT; координаты читаются `get_x/get_y` (lon/lat deg).
- `union()`/`intersection()` работают для сферических полигонов.
- `boundary()` + `intersection()` + `length()` дают длину общей границы (smoke: ~111.2 km для 1° меридионального контакта).
- `create_polygon(shell=[(lon,lat)...], holes=None, oriented=False)`.

Finding (API/поведение, не блокер V1a): `create_multipolygon([touching_polygons])` падает с `ValueError: polygon is not valid: Loop ... has duplicate ...` для касающихся полигонов. Обёртка использует последовательный `union()` для нескольких pieces; для V2 dissolve всё равно нужен backend-алгоритм dissolve/coverage поверх spherely, не только multipolygon-конструктор.

## Тесты / запуск

Рабочая директория: `tools/planet-gen` (как требовалось). `PYTHONIOENCODING=utf-8`.

| Команда | Результат | RC |
|---|---|---:|
| `python tests/test_vector_foundation.py` | `ALL VEC-V1a TESTS OK` (adapter parity 162/480, schema round-trip, spherely smoke, determinism) | 0 |
| `python tests/test_climate_mesh.py` | `ALL CLIMATE MESH TESTS OK` (регрессия mesh) | 0 |
| `python tests/test_mesh_landforms.py` | `T-LF-05/06 (Mesh) результат: ALL OK` (регрессия landforms/mesh wind) | 0 |

## Findings / риски

1. **Spherely multipolygon touching pieces**: прямой `create_multipolygon` не подходит для соседних mesh pieces; нужен union/dissolve-стратегия (зафиксировано в `spherical_ops.py`).
2. **Centroid representative**: для mesh-adapter centroid берётся из `Cell.center_lon/lat` (как в mesh), representative_xyz пересчитан из lon/lat; это адаптерный parity-режим, не финальный сферический centroid для произвольных dissolve-доменов V2.
3. **Boundary normal**: `normal_azimuth_deg_a_to_b` вычисляется геодезическим азимутом от centroid A к B (аппроксимация, достаточная для V1 data shape); для V2 нужен нормальный вектор/ориентация по общей границе.
4. **Schema draft only**: нет CLI/экспорта/интеграции в pipeline; `kind/elevation/landform` заполняются только если переданы в adapter.
5. **Покрытие без дыр/перекрытий**: validate проверяет area-sum/symmetry/edges-match-neighbors; полноту покрытия без дыр/перекрытий для произвольных полигонов нужно усилить в V2 (topology/dissolve checks, см. design A1).

## Что нужно V1b / V2

- **V1b**: зафиксировать DomainGraph как thin input adapter для solver/wind/moisture/ocean (без смены математики), добавить тест эквивалентности mesh-adapter path.
- **V2**: relief-anchored builder (берег/sea_level/ocean_mask/lakes + изопояса + хребты/бассейны/шельф/склоны), сферический dissolve/coverage с spherely backend, antimeridian/pole канонизация до graph build, min-area merge policy, area-weighted domain attributes.
- **V2 risk**: нужен явный dissolve/union-план для больших наборов (performance) и policy для touching/invalid rings; spherely 0.1.1 API ограничен (нет готового polygonize/coverage normalize в проверенном наборе).

## Статус

VEC-V1a foundation реализован аддитивно, тесты зелёные, production climate не менялся. `approved` не ставился.