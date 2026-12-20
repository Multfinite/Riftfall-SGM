# Отчёт V1a-R1: код-ревью vector-first фундамента

Дата: 2026-12-20
Задача: VEC-V1a (task_mxvtxq4t_0000_hwvvmb), коммит 3feed74
Роль: Reviewer | Executor
Модель: commandcode/flint-v1.1:free

## Вход

- Артефакты: `docs/plans/vector-regions-design.md` (§2 Domain/BoundaryEdge TO-BE, §3 planet.vector-regions/1, §4 reuse), `docs/reviews/V1a-vector-foundation.md`, новый код `tools/planet-gen/planetgen/vector/` (`domain_graph.py`, `vector_regions_schema.py`, `mesh_adapter.py`, `spherical_ops.py`, `__init__.py`), тест `tools/planet-gen/tests/test_vector_foundation.py`.
- Код-опоры: `tools/planet-gen/planetgen/climate/mesh.py` (Cell/Edge/Mesh, `Mesh.validate`), `tools/planet-gen/planetgen/climate/polygons.py` (`_antimeridian_safe_pieces`), `tools/planet-gen/planetgen/vector.py` (старый модуль, всё ещё на диске).
- Метод: независимая grep/read по коду; числа/паритет проверены запуском `test_climate_mesh.py` и `test_mesh_landforms.py` (обе зелёные); `test_vector_foundation.py` в текущем окружении не запускался (spherely отсутствует).

## Вердикт

`доработать`.

## Проверка пунктов

| № | Пункт | Статус | Ключевые проверки |
|---|---|---|---|
| 1 | Domain/BoundaryEdge/DomainGraph валидация | частично закрыто | Σarea≈4πR² (AREA_REL_TOL=1e-9), симметрия соседства, a<b, length/shared>0, edge-пары = neighbor-пары — реализованы; НО NaN/выход lon/lat не попадают в `errors` (coords_ok=False без ошибки) |
| 2 | MeshDomainAdapter read-only | закрыто | маппинг Cell/Edge верен (center_lon/lat, area_m2, neighbors, polygon; edges a,b,length_m,shared_length_m); mesh не мутируется; is_water/landform_class/height_m с длиновой проверкой; N/E/area parity подтверждены запуском; минор: мёртвый код в params (mesh_adapter.py:85-90) |
| 3 | spherical_ops | частично закрыто | обёртка над spherely (area/union/intersection/centroid/boundary/length/perimeter, shared_boundary_length_m); `antimeridian_safe_pieces()` переиспользует `_antimeridian_safe_pieces`; finding про create_multipolygon на touching-полигонах задокументирован (spherical_ops.py:8-10); нет dissolve в обход spherely; но spherely не найден в любой requirements/manifest репозитория, в текущем окружении не установлен (проверка невозможна) |
| 4 | schema planet.vector-regions/1 | частично закрыто | to_dict/from_dict, strategy default `relief-anchored` (vector_regions_schema.py:14), не подключено к CLI/экспорту; но to_dict(from_dict(d)) != d (from_dict добавляет `anchors`/`provenance` в params) |
| 5 | Границы | не закрыто | git show --stat 3feed74: изменены только report, vector/-пакет, test_vector_foundation.py; НО новый пакет `tools/planet-gen/planetgen/vector/` тендирует старый модуль `tools/planet-gen/planetgen/vector.py`, ломая isobands.py, plates.py, temperature.py, capvector.py, cli.py, hillshade.py и тесты test_plates.py/test_relief.py |
| 6 | Тесты | частично закрыто | test_climate_mesh.py и test_mesh_landforms.py зелёные (прогнаны); test_vector_foundation.py не запускался здесь (spherely отсутствует); в нём нет негативных тестов для validate (NaN centroid, a>=b, area mismatch) |

## Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector/` vs `tools/planet-gen/planetgen/vector.py` | Пакет `vector/` (новый, `vector/__init__.py`) перекрывает старый модуль `vector.py`; `import planetgen.vector` теперь резолвится в пакет, у которого нет функций `simplify`, `densify_ring`, `level_polygons`, `segments_for_levels`, `chain`, `coast_statistics` | В обоих файлах присутствуют; пакет выигрывает импорт; вызывающие код ломаются: `isobands.py:16` (vector.segments_for_levels/densify_ring/level_polygons), `plates.py:459,527` (vector.chain/vector.simplify), `temperature.py:311,335,350` (_vector.densify_ring/level_polygons/segments_for_levels), `capvector.py:24`, `cli.py:27`, `hillshade.py:15`; тесты `test_plates.py:17`, `test_relief.py` тоже | Убрать конфликт имён: переименовать новый пакет (например, `vector_foundation`) или удалить `vector.py` и перенести его публичные функции в новый пакет `__init__`; обновить все импорты |
| `tools/planet-gen/planetgen/vector/domain_graph.py:98-100` | При lon/lat вне [-180,180] или NaN `coords_ok` ставится в False, но в `errors` ничего не добавляется; `validate()` может вернуть `ok: True` для некорректных координат | Задача требует «нет NaN» и корректных координат как инвариантов; сейчас NaN centroid проходит незамеченным | Добавить в `errors` (и тем самым повлиять на `ok`) проверку: `math.isfinite(lon/lat)` и диапазон lon∈[-180,180], lat∈[-90,90] |
| `tools/planet-gen/planetgen/vector/vector_regions_schema.py:98-100` | `from_dict` через `params.setdefault("anchors"/"provenance", ...)` добавляет эти ключи в `params`; `to_dict(from_dict(d)) != d` (key `params` отличается) | Критерий round-trip нарушен; тест сравнивает только отдельные поля, поэтому не ловит | Не мутировать `params`: восстанавливать `anchors`/`provenance` только в отчёт (top-level), либо не добавлять их в `params` |

## Неблокирующие замечания (рекомендации)

| Ид | Тема | Место | Комментарий |
|---|---|---|---|
| VEC-V1a-R1-M1 | Мёртвый код в `mesh_adapter.py:85-90` | `mesh_adapter.py:85-86` | `params = dict(...)` перезаписывается сразу; `mesh_mod_schema()` (строки 95-99) — лишняя индirection для чтения `SCHEMA` | Убрать первую строку; читать `SCHEMA` напрямую из `planetgen.climate.mesh` |
| VEC-V1a-R1-M2 | Расхождение default strategy | `domain_graph.py:59` (`"vector-relief-anchored"`) vs `vector_regions_schema.py:14` (`"relief-anchored"`) | Два defaults не совпадают; единый default должен быть задокументирован |
| VEC-V1a-R1-M3 | `BoundaryEdge.kind` всегда `"internal"` из адаптера | `mesh_adapter.py:82` | design допускает kind (coast/ridge/isoband/internal); адаптер не определяет по клеткам |
| VEC-V1a-R1-M4 | spherely не зафиксирован в requirements/manifest | `tools/planet-gen/planetgen/vector/spherical_ops.py:20` | В репозитории нет pyproject/requirements; зависимость не зафиксирована (зависимость не доказана в этой среде) |
| VEC-V1a-R1-M5 | Тесты без негативных случаев для `DomainGraph.validate` | `tools/planet-gen/tests/test_vector_foundation.py` | Добавить тесты: NaN/out-of-range centroid, a>=b, area mismatch, neighbor asym, edge/length<=0 |

## Проверенные факты

- `git show --stat 3feed74`: изменены только `docs/reviews/V1a-vector-foundation.md`, `tools/planet-gen/planetgen/vector/*` (5 файлов), `tools/planet-gen/tests/test_vector_foundation.py`; production climate-модули не изменялись (кроме эффекта тенденции имен).
- `python tests/test_climate_mesh.py` → ALL CLIMATE MESH TESTS OK; `python tests/test_mesh_landforms.py` → ALL OK.
- Adapter parity (запуск): N/E совпадают с mesh; mesh не мутирует; `validate()` ok, `area_rel_error ≈ 1.5e-15 ≤ 1e-9`; опциональные is_water/landform_class/height_m с длиновой проверкой (mismatch → ValueError); round-trip to_dict/from_dict не идентичен (params polluted).
- Негативный контрт: Domain с NaN centroid → `ok: True`, `coords_ok: False`, `errors: []`.

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-V1a (exec-vec1) и владельцу (КВУ/ПУО).
