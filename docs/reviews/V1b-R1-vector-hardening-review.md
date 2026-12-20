# Отчёт V1b-R1: код-ревью spherical hardening vector_regions (коммит df59289, плюс a4c31fa)

Дата: 2026-12-20
Задача: VEC-V1b (task_mxvynppu_0008_jr5kda), коммит df59289 (в работе также a4c31fa — закрытие замечаний V1a-R1R)
Роль: Reviewer | Executor
Модель: commandcode/flint-v1.1:free

## Вход

- Артефакты: `docs/plans/vector-regions-design.md` (§2 Domain/BoundaryEdge TO-BE, §3 planet.vector-regions/1, §4 reuse, §8 риски, §9 acceptance), `docs/reviews/V1b-vector-hardening.md` (отчёт исполнителя), код `tools/planet-gen/planetgen/vector_regions/` (`policy.py`, `dissolve.py`, `coverage.py`, `spherical_ops.py`, `domain_graph.py`, `vector_regions_schema.py`, `__init__.py`, `mesh_adapter.py`), тест `tools/planet-gen/tests/test_vector_foundation.py`, код-опоры `tools/planet-gen/planetgen/climate/mesh.py`, `tools/planet-gen/planetgen/climate/polygons.py`, spherely 0.1.1.
- Метод: grep/read; числа, паритет и тесты — запуск через `W:/Python/Python311/python.exe`; pip/сеть не использовались.

## Вердикт

`доработать`

## Проверка пунктов

| № | Пункт | Статус | Ключевые проверки |
|---|---|---|---|
| 1 | dissolve: sequential union, antimeridian-safe, duplicate-edge cleanup, area conservation | частично закрыто | sequential union через `_so.union` → `spherely.union` (dissolve.py:179-181, dissolve_geographies:197-199, spherical_ops.geography_from_pieces:46-48); `create_multipolygon` на touching-полигонов падает (подтверждено: `ValueError: polygon is not valid: Loop 0 edge 1 has duplicate`); antimeridian split через `climate.polygons._antimeridian_safe_pieces`; `remove_duplicate_edges`/`clean_edges` удаляют дубли и `a==b`, канонизируют ориентацию; area_conservation rel ≈ 1.7e-12 (< 1e-5 ok) для соседних ячеек; минус: min_area-фильтр не работает, когда все pieces ниже порога (см. блокеры) |
| 2 | coverage/topology: optional small-mesh check, не сломаны инварианты validate | закрыто | `validate_coverage` запускает базовый `graph.validate()` (area-sum/симметрия/a<b/coords errors) и pairwise intersection только при `check_overlaps/small_mesh/policy.check_overlaps`; на mesh graph (freq=2) с `small_mesh=True`: ok=True, overlaps_checked=True, overlap_pairs=[] (sliver соседних ячеек ~1e-2 м² < tol=1 м² по данным отчёта V1b; не считаются overlap); NaN-centroid graph → ok=False; `remove_duplicate_edges`/`clean_edges` работают (dedupe, skip a==b, каноническая ориентация, значения сохраняются) |
| 3 | centroid/representative для dissolve-домена | закрыто | `dissolve_centroid` берёт spherely centroid (`centroid_lonlat(geog)`), fallback `_area_weighted_xyz` только при non-finite lon/lat; xyz из `_xyz_from_lonlat` нормирован (|xyz|=1.0), конечность проверяется; `build_dissolved_domain` собирает Domain (centroid/area/polygon/representative_xyz); normal/azimuth — только mesh adapter (approximate, mesh_adapter.py:25-36), BoundaryEdge.kind='internal' — TO-BE, не блокер |
| 4 | policy: defaults, синхронизация альтернативных имён | частично закрыто | CoveragePolicy/DissolvePolicy defaults согласны с отчётом (touching_pieces=True, min_area/min_area_m2=0.0, snap=1e-9, antimeridian_safe=True, check_overlaps=False, overlap_tolerance=1.0); `__post_init__` синхронизирует min_area/min_area_m2, snap_tolerance/snap_tolerance_deg, overlap_tolerance/overlap_tolerance_m2 (проверено); но `touching_pieces` и `min_area_fraction` объявлены и не используются в коде (см. миноры) |
| 5 | Границы | закрыты | `git show --name-only df59289` — только report, vector_regions/* (7 файлов), test; production climate/cli/hillshade/capvector/isobands/plates/temperature + старый vector.py не изменены; нет pip/urllib/socket/subprocess/Q:\ в vector_regions и тесте |
| 6 | Тесты | частично закрыто | test_vector_foundation (весь набор, RC=0): adapter parity, schema round-trip, spherely smoke, determinism, validate negative, dissolve adjacent (area ≈ sum, polygon_count 2 ≤ 3, конечный centroid/xyz, детерминизм), area conservation (rel 1.9e-12), antimeridian split (≥2 куска, площадь >0), coverage small (ok), validate negative v1b; регрессии test_climate_mesh/test_mesh_landforms/test_relief RC=0 |

Примечание: замечание из предыдущего recheck по strategy (mesh_adapter default "mesh-adapter") закрыто коммитом a4c31fa — явный констант `MESH_ADAPTER_STRATEGY = "mesh-adapter"` с обоснованием в комментарии (mesh-диагностический граф не должен claim relief origin).

## Незакрытые замечания

### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/dissolve.py:175` | min_area-фильтр не срабатывает, когда все pieces ниже порога | Логика: `filtered` остаётся пустым, но из-за `if filtered:` `polys` не обновляется — dissolve молча возвращает объединённую геометрию вместо того, что все pieces отфильтрованы (ожидалось: `polys = filtered`, затем `ValueError("dissolve_pieces: no valid polygons"` при пустом списке) | Убрать `if filtered:` — присвоить `polys = filtered` всегда; при пустом `filtered` последующее `if not polys: raise ValueError(...)` сработает |

### Неблокирующие замечания (рекомендации)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/policy.py:4` | Неиспользуемый импорт `field` | Нигде не используется в policy.py | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/dissolve.py:11` | Неиспользуемые импорты `Any, Sequence` | В dissolve.py нет аннотаций этих типов | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/dissolve.py:17` | Неиспользуемый импорт `AREA_REL_TOL` (и `DissolvePolicy` — только упомянут в `__all__` строкой) | Нигде не используется в коде dissolve.py | Убрать `AREA_REL_TOL` из импорта; `DissolvePolicy` оставить только в `__all__` строке или импортировать явно, если нужен публичный re-export |
| `tools/planet-gen/planetgen/vector_regions/coverage.py:4` | Неиспользуемый импорт `math` | Нигде не используется в coverage.py | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/coverage.py:5` | Неисполезуемый импорт `Any` | Нигде не используется | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/coverage.py:10` | Неиспользуемые импорты `dissolve_pieces, _flatten_if_needed` | В validate_coverage/remove_duplicate_edges этих функций нет | Удалить из импорта |
| `tools/planet-gen/planetgen/vector_regions/dissolve.py:328` | Параметр `radius_m` у `build_dissolved_domain` не используется | Поиск `radius_m` в dissolve.py: только в сигнатуре | Удалить параметр или использовать (например, для area_m2 через `area_m2(geog, radius=radius_m)`) |
| `tools/planet-gen/planetgen/vector_regions/coverage.py:87-89` | Переуполнимое присваивание `report["ok"]` (строка 87 результирует сразу переопределяется строкой 89) | Код мёртвый | Оставить только `report["ok"] = (len(errors) == 0)` |
| `tools/planet-gen/planetgen/vector_regions/policy.py:14,17` | Поля `touching_pieces` и `min_area_fraction` объявлены, но нигде не читаются | Влиня не даёт поведения | Либо убрать поля, либо реализовать (требуется решение V2: пороги min-area/snap и политика касающихся pieces) |
| Тесты `tools/planet-gen/tests/test_vector_foundation.py` | Не покрыты: `remove_duplicate_edges`/`clean_edges`, `validate_topology`, `build_dissolved_domain`, `geography_to_pieces` | Эти новые API не проверяются тестами | Добавить точечные тесты (dedupe рёбер, build_dissolved_domain, geography_to_pieces) |

Замечания, не считающиеся дефектами (TO-BE / допуски):
- `BoundaryEdge.kind` из адаптера всегда `"internal"`; дизайн допускает kind (coast/ridge/isoband/internal); классификация отложена на V2 — не блокер.
- `geography_to_pieces` — best-effort парсинг WKT; holes не сохраняются как отдельные кольца (лимит задокументирован в отчёте V1b).
- sliver-пересечения соседних ячеек (~1e-2 м²) не считаются overlap из-за tolerance=1 m² (по умолчанию) — задокументировано.

## Проверенные факты

- `create_multipolygon` на двух касающихся квадратах: `ValueError: polygon is not valid: Loop 0 edge 1 has duplicate near loop 1 edge 2` — подтверждает находку; dissolve работает только через последовательный `spherely.union()`.
- min_area частичный фильтр работает (small piece 12364 м² отфильтрован при min_area=1e6; big остался, polycount=1); min_area=1e15 (все pieces ниже) — no-op (дефект выше).
- policy-алиасы синхронизируются (min_area/min_area_m2, snap_tolerance/snap_tolerance_deg, overlap_tolerance/overlap_tolerance_m2).
- remove_duplicate_edges: вход [(1,0), (0,1), (0,0)] → [(0,1)] с сохранением length_m/shared_length_m/normal/kind; дубли и вырожденные ребра удалены.
- overlap detection: два идентичных домена → overlap_pairs=[(0,1,1.24e10)], ok=False; без включения проверки overlaps_checked=False.
- antimeridian: dateline-crossing кольцо → split ≥2, dissolve merged area >0; polygon_count после merge = 1; два разделитых квадрата → polygon_count=2, geography_to_pieces → 2 pieces.
- build_dissolved_domain: area совпадает с merged (rel ~1.7e-12), |representative_xyz|=1.0, конечный centroid.
- git: df59289 — только `docs/reviews/V1b-vector-hardening.md`, 7 файлов `vector_regions/*`, `tests/test_vector_foundation.py`; production-дифф пуст.

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-V1b (vector_regions) и владельцу (КВУ/ПУО).
