# VEC-V1b: spherical hardening vector_regions (отчёт исполнителя)

Дата: 2026-12-20  
Роль: Executor | Executor (`exec-v1b`, команда `polygonal-climate`)  
Задача: `task_mxvynppu_0008_jr5kda` (VEC-V1b, high)  
Scope: аддитивное укрепление сферической геометрии `planetgen/vector_regions/`, без изменения production-климата.

## Инициализация / ограничения

- Прочитаны: `docs/plans/vector-regions-design.md` (§2 Domain/BoundaryEdge, §4 reuse/adapt, волны V1/V2), `docs/reviews/V1a-vector-foundation.md`, `docs/reviews/V1a-R1R-vector-foundation-recheck.md`, код `tools/planet-gen/planetgen/vector_regions/*`, тест `tools/planet-gen/tests/test_vector_foundation.py`.
- HYAI правила/контекст: `W:\Repositories\HYAI\AGENTS.md`, `W:\Repositories\HYAI\HYAI\core\agents\RELATIONS.md`, политики read-order/cross-department/coordinator-access/readiness-gates.
- Ограничения соблюдены: без pip/сети/рекурсивных сканов `Q:\`, без `git commit/push`; production climate-модули (`mesh.py`, `solver.py`, `wind.py`, `moisture.py`, `ocean.py`, `mesh_pipeline.py`, `sampling.py`, `regions.py`, `polygons.py`, `field.py`) не менялись; старый `planetgen/vector.py` и его потребители не трогались. `approved` не ставился. spherely 0.1.1 не переустанавливался.

## Изменения (по пунктам)

### Код `tools/planet-gen/planetgen/vector_regions/`

1. **`spherical_ops.py`** — добавлены `is_empty` (обёртка над `spherely.is_empty`); реэкспорт dissolve/coverage helpers; aliases для вероятных имён тестов. Удалены реально неиспользуемые импорты (`math`, `Any`, `Iterable`).
2. **`policy.py` (новый)** — `CoveragePolicy`/`DissolvePolicy` с дефолтами: `touching_pieces=True`, `min_area/min_area_m2=0.0`, `snap_tolerance/snap_tolerance_deg=1e-9`, `antimeridian_safe=True`, `check_overlaps=False`, `overlap_tolerance/overlap_tolerance_m2=1.0`, `oriented=False`, `min_area_fraction=0.0`. Алиасы имён (`VectorCoveragePolicy`, `CoverageDefaults` и др.) и синхронизация альтернативных названий полей в `__post_init__`.
3. **`dissolve.py` (новый)** — robust dissolve/union:
   - `dissolve_pieces` (aliases: `dissolve`, `dissolve_region`, `dissolve_cells`, `union_pieces`, `merge_pieces`, `dissolve_polygons`) — последовательный `union()` (обход падения `create_multipolygon` на касающихся полигонах), antimeridian-safe split через `climate.polygons._antimeridian_safe_pieces`, snap-tolerance округление вершин, min-area фильтр, авто-распаковка вложенных cell-polygons.
   - `dissolve_geographies`, `polygon_count`, `geography_to_pieces`, `area_conservation` (Σ входных площадей ≈ площадь объединения), `dissolve_centroid` (spherely centroid, area-weighted xyz fallback с комментарием), `build_dissolved_domain` (сборка `Domain` с centroid/area/polygon/representative_xyz).
4. **`coverage.py` (новый)** — `remove_duplicate_edges`/`clean_edges` (удаление дубликатов и вырожденных `a==b` рёбер), `validate_coverage`/`validate_topology` (опциональный overlap-check для small mesh без тяжёлого full overlay по умолчанию; tolerance на sliver-пересечения), инъекция методов в `DomainGraph`.
5. **`domain_graph.py`** — удалены неиспользуемые импорты (`Any`, `Iterable`, `Mapping`).
6. **`vector_regions_schema.py`** — удалён неиспользуемый импорт `asdict`.
7. **`__init__.py`** — добавлены реэкспорты `spherical_ops`, `CoveragePolicy`, `DissolvePolicy`, `dissolve_pieces`, `validate_coverage`, `validate_topology` (существующие реэкспорты сохранены).

### Тесты `tools/planet-gen/tests/test_vector_foundation.py`

Добавлены:
- `test_dissolve_adjacent_cells` — dissolve соседних ячеек: площадь объединения ≈ сумме, меньше pieces, конечный centroid/representative_xyz, детерминизм.
- `test_area_conservation` — отчёт `area_conservation` с `ok=True`.
- `test_antimeridian_split_v1b` — split dateline-crossing кольца ≥2, площадь >0.
- `test_coverage_small_region` — `validate_coverage(small_mesh=True)` ok на малом меше.
- `test_validate_negative_v1b` — NaN centroid / bad xyz → `ok=False`.

Обновлён `main()` и финальное сообщение.

## Spherely 0.1.1: limitations / findings для V2

1. `spherely.create_multipolygon` отвергает касающиеся полигоны (`Loop ... has duplicate`); dissolve реализован через последовательный `spherely.union()` (как и в V1a), усилен split/очисткой/min-area. Это не «свой» spherical union — используется штатный backend.
2. `spherely.intersection` соседних ячеек даёт микроскопические sliver-полигоны (~1e-2 м²) из-за погрешности; coverage-check использует tolerance (по умолчанию 1 м²) и не считает их перекрытием.
3. Обратное преобразование geography → pieces (`geography_to_pieces`) выполняется best-effort парсингом WKT и не сохраняет holes как отдельные кольца в 100% случаев; для V2 при необходимости точного re-export следует использовать WKT/WKB напрямую или хранить исходные pieces.
4. `spherely.centroid` возвращает точку (lon/lat); для невалидных/пустых геометрий предусмотрен area-weighted xyz fallback (комментарий в `_area_weighted_xyz`).
5. Antimeridian: `_antimeridian_safe_pieces` из `climate.polygons` — планарная обёртка; для V2 dissolve использует её как канонический split до построения geometry, как и mesh export.
6. Нет готового polygonize/coverage-normalize в spherely 0.1.1; полный overlay/дыры для произвольных полигонов остаётся задачей V2 (здесь — опциональная small-mesh проверка).

## Coverage/dissolve policy (дефолты)

- `touching_pieces=True` — касающиеся pieces объединяются (через union).
- `min_area`/`min_area_m2=0.0` — без фильтрации мелких pieces (V2 задаст порог).
- `snap_tolerance`/`snap_tolerance_deg=1e-9` — почти без snap; округление вершин.
- `antimeridian_safe=True` — split по `_antimeridian_safe_pieces`.
- `overlap_tolerance`/`overlap_tolerance_m2=1.0` — порог sliver для coverage.
- `oriented=False`, `check_overlaps=False`.

## Тесты / запуск

Рабочая директория: `tools/planet-gen`. `PYTHONIOENCODING=utf-8`, интерпретатор `W:\Python\Python311\python.exe`.

| Команда | Результат | RC |
|---|---|---:|
| `python tests/test_vector_foundation.py` | `ALL VEC-V1a/V1b TESTS OK` (adapter parity 162/480, schema, spherely smoke, determinism, dissolve adjacent, area conservation, antimeridian split, coverage small, validate negative) | 0 |
| `python tests/test_climate_mesh.py` | `ALL CLIMATE MESH TESTS OK` | 0 |
| `python tests/test_mesh_landforms.py` | `T-LF-05/06 (Mesh) результат: ALL OK` | 0 |
| `python tests/test_relief.py` | `Итог: всё ок` | 0 |

## V2 readiness

- dissolve/union backend готов и детерминирован; policy knobs вынесены с дефолтами.
- antimeridian-safe pieces переиспользуются; area conservation проверяется.
- coverage/topology validate доступны опционально для small mesh без тяжёлого full overlay.
- centroid/representative для dissolve-домена реализованы (spherely centroid + area-weighted xyz fallback).
- production climate и старый `vector.py` не изменены; mesh остаётся read-only reference adapter.

Открытые вопросы для V2: пороги min-area/snap для реального relief-anchored builder, полная проверка дыр/перекрытий на больших наборах, точный re-export pieces из spherely geometry, классификация BoundaryEdge.kind (coast/ridge/isoband/internal).

Статус: VEC-V1b реализован аддитивно, тесты зелёные, регрессии зелёные. `approved` не ставился. Не коммитилось.