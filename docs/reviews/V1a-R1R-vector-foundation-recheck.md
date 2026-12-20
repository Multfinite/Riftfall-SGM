# Отчёт V1a-R1R: повторная проверка ревью VEC-V1a (коммиты 8a3965a, c000931)

Дата: 2026-12-20
Задача: VEC-V1a (task_mxvtxq4t_0000_hwvvmb), коммиты 3feed74, 8a3965a, c000931
Роль: Reviewer | Executor
Модель: commandcode/flint-v1.1:free

## Вход

- Артефакты: `docs/plans/vector-regions-design.md` (§2 Domain/BoundaryEdge TO-BE, §3 planet.vector-regions/1, §4 reuse), `docs/reviews/V1a-vector-foundation.md`, код `tools/planet-gen/planetgen/vector_regions/` (`domain_graph.py`, `vector_regions_schema.py`, `mesh_adapter.py`, `spherical_ops.py`, `__init__.py`), тест `tools/planet-gen/tests/test_vector_foundation.py`, код-опоры `tools/planet-gen/planetgen/climate/mesh.py`, `tools/planet-gen/planetgen/climate/polygons.py`, старый модуль `tools/planet-gen/planetgen/vector.py`.
- Метод: grep/read; числа, паритет и тесты — запуск через `W:/Python/Python311/python.exe` (spherely 0.1.1 глобально установлен); pip/сеть не использовались.

## Вердикт

`доработать`

## Проверка пунктов

| № | Пункт | Статус | Ключевые проверки |
|---|---|---|---|
| 1 | Коллизия имён `vector` | закрыта | `planetgen.vector` резолвится в `tools/planet-gen/planetgen/vector.py` (старый модуль); `planetgen.vector_regions` — в `tools/planet-gen/planetgen/vector_regions/__init__.py`; старый модуль имеет `simplify/densify_ring/level_polygons/segments_for_levels/chain/coast_statistics`; новых пакетов кроме `vector_regions` нет; оставшиеся ссылки на `planetgen.vector` (старый модуль, допустимо): `isobands.py:16`, `plates.py:459,527`, `temperature.py:311,335,350`, `capvector.py:24`, `cli.py:27`, `hillshade.py:15`, `tests/test_plates.py:17`; consumer-тесты зелёные (test_relief RC=0, test_plates RC=0) |
| 2 | `domain_graph.py` validate: NaN/inf, lon/lat вне диапазона, bad xyz | закрыта | `domain_graph.py:100-105`: NaN/inf centroid → `centroid-nonfinite:<id>`; lon>180/lat>90 → `centroid-out-of-range:<id>`; `domain_graph.py:106-114`: некорректный `representative_xyz` (len≠3, NaN/inf, не-числовые) → `representative-xyz-invalid:<id>`; в обоих случаях `ok=False`, `coords_ok=False`; валидный адаптированный граф даёт `ok=True`; негативный тест `test_validate_negative` (`tests/test_vector_foundation.py:151-168`) проходит |
| 3 | schema `planet.vector-regions/1`: anchors/provenance first-class, round-trip | закрыта | `to_dict` пишет top-level `anchors`/`provenance` (`vector_regions_schema.py:57-58`); `from_dict` читает их first-class (`vector_regions_schema.py:99-112`) с fallback на `params` для старых доков (строки 101, 104); `to_dict(from_dict(d)) == d`; тест `test_schema_anchors_round_trip` (`tests/test_vector_foundation.py:171-181`) с anchors+provenance+params проходит |
| 4 | MeshDomainAdapter read-only, parity | закрыта | mesh не мутирует (снапшоты клет/рёбер до/после равны); N/E parity (162/480 на `freq=4, refine_levels=0`); `validate()` ok; опциональные `is_water/landform_class/height_m` с длиновыми проверками (mismatch → `ValueError`); маппинг Cell→Domain (id, centroid, area_m2, polygon, neighbors) и Edge→BoundaryEdge (a<b, length_m, shared_length_m) верен |
| 5 | spherical_ops | закрыта | spherely 0.1.1 (`EARTH_RADIUS_METERS=6371010.0`); функции `polygon_from_piece`, `geography_from_pieces` (sequential union), `area_m2`, `union`, `intersection`, `centroid_lonlat`, `boundary`, `length_m`, `perimeter_m`, `shared_boundary_length_m`; `antimeridian_safe_pieces` делегирует `climate.polygons._antimeridian_safe_pieces`; finding `create_multipolygon` на touching-полигонах задокументирован (`spherical_ops.py:8-10`); dissolve в коде отсутствует; pip/urllib/socket/subprocess/Q:\ — отсутствуют в `vector_regions` |
| 6 | Границы | закрыты | `git diff 3feed74^ c000931` по production-модулям (`climate/`, `cli.py`, `hillshade.py`, `capvector.py`, `isobands.py`, `plates.py`, `temperature.py`) — пусто; `git show --name-only 3feed74` — только `docs/reviews/V1a-vector-foundation.md`, 5 файлов `vector/*`, `tests/test_vector_foundation.py`; `8a3965a` — R100 переименование `vector/*` → `vector_regions/*`; `c000931` — `domain_graph.py`, `mesh_adapter.py`, `vector_regions_schema.py`, `tests/test_vector_foundation.py` |
| 7 | Тесты | закрыты | `test_vector_foundation.py` → "ALL VEC-V1a TESTS OK" (RC=0; adapter parity, schema round-trip, spherely smoke, determinism, validate negative, anchors round-trip); `test_relief.py`, `test_plates.py`, `test_climate_mesh.py`, `test_mesh_landforms.py` — RC=0 |

## Незакрытые замечания

### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/mesh_adapter.py:42` | default `strategy: str = "mesh-adapter"` | Дизайн §3 (`docs/plans/vector-regions-design.md:53`): `strategy` \| str \| `relief-anchored` (не `icosphere-hex-dual`); `DomainGraph` default (`domain_graph.py:59`) и `DEFAULT_STRATEGY` (`vector_regions_schema.py:14`) — `"relief-anchored"`; тест `tests/test_vector_foundation.py:82` закрепляет `"mesh-adapter"` | Изменить default на `"relief-anchored"` и обновить тест |

### Неблокирующие замечания (рекомендации)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/mesh_adapter.py:95-99` | Мёртвый код `mesh_mod_schema()` | Единственное вхождение — определение; `mesh_mod` уже импортирован (строка 13) | Удалить функцию |
| `tools/planet-gen/planetgen/vector_regions/domain_graph.py:11` | Неиспользуемые импорты `Any, Iterable, Mapping` | Нигде не используются в файле | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/vector_regions_schema.py:7` | Неиспользуемый импорт `asdict` | Нигде не используется в файле | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/mesh_adapter.py:9,11` | Неиспользуемые импорты `Any` (строка 9), `numpy` (строка 11) | Нигде не используются в файле | Убрать из импорта |
| `tools/planet-gen/planetgen/vector_regions/spherical_ops.py:17,18` | Неиспользуемые импорты `math`, `Any`, `Iterable` | Нигде не используются в файле (`Sequence` используется) | Убрать из импорта |

Замечания, не считающиеся дефектами (TO-BE / допуски):
- `BoundaryEdge.kind` из адаптера всегда `"internal"` (`mesh_adapter.py:83`); дизайн допускает kind (coast/ridge/isoband/internal); классификация отложена на V2 — не блокер.
- spherely не зафиксирован в requirements/manifest репозитория (в репозитории нет pyproject/requirements); в окружении установлен spherely 0.1.1; D3 разрешает новую внешнюю зависимость по решению владельца.

## Проверенные факты

- Импорт-резолюция: `import planetgen.vector` → `tools/planet-gen/planetgen/vector.py`; `import planetgen.vector_regions` → `tools/planet-gen/planetgen/vector_regions/__init__.py`; старая функция-коллизия отсутствует в новом пакете.
- validate (прямой запуск): Domain с `centroid_lon=nan` → `errors=['centroid-nonfinite:0', ...]`, `ok=False`, `coords_ok=False`; `centroid_lon=200, centroid_lat=100` → `centroid-out-of-range:0`; `representative_xyz=(1.0, 2.0)` → `representative-xyz-invalid:0`; `representative_xyz=(nan, 0.0, 0.0)` → `representative-xyz-invalid:0`.
- schema round-trip на данных mesh-адаптера: `to_dict(from_dict(d)) == d` → `True`; anchors/provenance first-class; старый формат (anchors/provenance внутри params) корректно восстанавливается (`g3.anchors == {'a': 1}`).
- Adapter: mesh не изменён (`mesh unchanged: True`); N/E = 162/480; `is_water=[True]` (длина 1 ≠ 162) → `ValueError: is_water length mismatch`; опциональные аргументы корректно проставляют `kind` (`land`/`ocean`), `landform_class`, `elevation_min_m`, `is_water`.
- spherely smoke (тест): area ≈ 1.24e10 м², union ≈ 2.47e10 м², shared boundary ≈ 2.22e5 м; dateline-crossing кольцо → split на ≥2 куска; touching-полигоны через sequential union дают непересекающийся результат.
- git: 3feed74 — 7 файлов (report, 5 файлов `vector/*`, тест); 8a3965a — R100 переименование `vector/*` → `vector_regions/*`; c000931 — `domain_graph.py`, `mesh_adapter.py`, `vector_regions_schema.py`, `tests/test_vector_foundation.py` (+ отчёты).

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-V1a (vector_regions) и владельцу (КВУ/ПУО).
