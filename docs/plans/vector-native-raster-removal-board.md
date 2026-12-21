# Доска: удаление legacy-растра, vector-native тектоническое ядро

Статус: правление владельца 2026-12-21 — растр не остаётся ни фолбэком, ни постоянным кэшем; цель — чистые векторные плиты, дуги границ, фаулты и производные. Исполнение — максимальной декомпозицией, волнами по DAG и владению файлами (один файл — один исполнитель в момент; пересекающиеся файлы — последовательно). Гейт каждой задачи: зелёные тесты своего слоя; волна закрывается регрессией сида `0x5eed` (плиты 114, дуги, SVG/GeoJSON, state без растровых полей границ/фаултов).

Обозначения: ✅ уже в коде (ветка `agent/l1-l3-work`); ⛔ зависит; 🔀 можно параллелить (файл не пересекается с другими).

## WS-A. Векторное происхождение покрытия (замена Voronoi-растра)
| ID | Задача | Файлы (владелец) | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| A1 | Сферические взвешенные биссекторные дуги `dot(seed,r)+w` | `vector_voronoi.py` | — | ✅ | big/small circle, тесты |
| A2 | Разрыв дуг по шву ±180 и полярным крышкам; antimeridian split для spherical arcs | `vector_voronoi.py` | A1 | 🔀 | wrap-тесты, нет перелётов через карту |
| A3 | Сборка общих дуг в покрытие: замкнутые ячейки + точные пары `(i,j)`, дедуп P<Q, топология швов/тройных стыков | `vector_voronoi.py` | A2 | — | покрытие без дыр/дублей, тесты пар |
| A4 | Веса/радиусы площадок + векторный small-plate rescue/areas (паритет `_rescue_small_plates`, `_areas`) | `vector_voronoi.py`, `plates.py` (rescue-порт) | A3 | — | паритет площадей/числа плит |
| A5 | Векторные площади ячеек и замена растровых `cells` | `plates.py` | A3 | — | `_cells_from_labels` не вызывается для геометрии |
| A6 | `build_plates` переключить на векторное coverage: удалить `_label_grid`/`trace_outlines`/`_cells_from_labels` растровый путь | `plates.py`, `tectonics.py` | A4,A5 | ⛔ | генерация `0x5eed` без label-сетки, outline/дуги совпадают |
| A7 | Векторная тектоническая эволюция `advance_plates`: движение дуг/полюсов Эйлера с сохранением shared topology; перестроение только на швах/стыках (НЕ перерастеризация) | `tectonics.py`, `plates.py` | A6 | ⛔ | чекпойнты `tectonic-step` паритет, нет `_label_grid` на шаге |

## WS-B. Движение, границы, фаулты (wave 1 ядро)
| ID | Задача | Файлы | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| B1 | `motion_components`: normal + tangential strike | `field.py` | — | ✅ | тесты скоростей |
| B2 | Эйлеров классификатор дуг: ridge/rift/subduction/suture/transform/fracture + crust + slip | `state_export.py` (classify_boundary) | B1,A3 | ✅/🔀 | v16 дуги + Transform MultiLineString, тесты |
| B3 | Векторная таблица фаултов со slip; удалить ny×nx `fault_id/type/strain/slip` классификацию как источник; поля state — из дуг | `state_export.py` | A6,B2 | ⛔ | нет растрового цикла границ/фаултов; faults из дуг |
| B4 | Внутриплитные векторные источники (НЕ Эйлер): volcano/LIP/hotspot/seamount/basin/passive-margin/transitional/extended/terrane/arc/slab/ophiolite/pluton — точки/полигоны коры и мантии | новый `intraplate_sources.py`, `vector_features.py` | — | 🔀 (новый файл) | каждая маска имеет векторный источник; тесты |

## WS-C. State и экспорт без растра
| ID | Задача | Файлы | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| C1 | override-only векторных записей; удалить line mask fallback | `vector_features.py` | — | ✅ | нет mask→line/arc подмены |
| C2 | Удалить point/polygon mask proxy после появления B4 векторных источников | `vector_features.py` | B4 | ⛔ | записи только из векторных геометрий |
| C3 | Удалить растровые `boundary_type/fault/strain/slip/crust/province` из `_plate_geo_inputs`/`build_geology_scaffold`; canonical — дуги/атрибуты/таблицы | `state_export.py` | B3,A6 | ⛔ | state без живых растровых полей границ; контракты обновлены |

## WS-D. Просмотрщик
| ID | Задача | Файлы | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| D1 | Arc-панели только вектор, без mask/dot отката (`MOTION_ARC_LITOFORMS`) | `litoform_view.py` | — | ✅ | тест вьювера |
| D2 | Внутриплитные панели на векторных точках/полигонах B4; удалить `_mask_paths/_dot_paths` и `derive_litoform_masks` растровые чтения | `litoform_view.py` | B4,C2 | ⛔ | SVG без mask-рендера; тесты |
| D3 | Паритет SVG/GeoJSON/L1 на сиде `0x5eed` после переключения | `litoform_view.py`, `vector_features.py` | A6,C3,D2 | ⛔ | 29 панелей, дуги/точки, нет MultiPolygon-фолбэка |

## WS-E. Потребители: world-sim, L2/L3, контракты, БД
| ID | Задача | Файлы | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| E1 | world-sim плагины: читать дуги/атрибуты фаултов вместо boundary/fault/strain сеток | `tools/world-sim/plugins/**` | C3 | 🔀 (свой каталог) | sim тесты без растровых полей |
| E2 | Удалить sim raster-контракт; при необходимости явная однонаправленная растеризация УЖЕ векторных дуг как кэш (не источник, не фолбэк) | `tools/world-sim`, контракты | E1 | ⛔ | нет обратной зависимости sim→растр как правды |
| E3 | L2 map-plan / L3 projection / importer: геология из векторных фич/дуг | `planet-map-l1-l2-l3.md`, importer, mod bridge | C3 | 🔀 (другой каталог) | L1/L2/L3 тесты |
| E4 | PostgreSQL deltas/контракты: векторные feature/arc таблицы canonical; миграция geology-data-contract полей | `docs/contracts/*`, storage | C3,E1 | 🔀 (доки/схема) | контракты и БД-схема согласованы |

## WS-F. Тесты, паритет, очистка
| ID | Задача | Файлы | Зависимости | Паралл. | Приёмка |
|---|---|---|---|---|---|
| F1 | Юнит-тесты spherical/wrap/сборки/пар coverage | `tests/test_vector_voronoi.py` | A2,A3 | 🔀 | зелёные |
| F2 | Регенерация `0x5eed` v-final: плиты 114, дуги/фаулты, SVG/GeoJSON, state без растра границ; чекпойнты tectonic | out-артефакты, `tools/run_tests.py` | A6,A7,C3,D3 | ⛔ | паритет/расхождения задокументированы, зелёный прогон |
| F3 | Удалить мёртвые grid-хелперы после всех вызовов: `_label_grid`, `trace_outlines`, `_cells_from_labels`, `mask_grid_to_lines/geometry/points`, `_resample_labels`, `_nearest_plate_index`, viewer mask-функции | `plates.py`,`tectonics.py`,`state_export.py`,`vector_features.py`,`litoform_view.py` | A7,C2,C3,D2,E1 | ⛔ | нет вызовов; полный planet-gen + world-sim + mod build зелёные |
| F4 | Обновить UML/контракты/план под фактический vector-native контур; аудит АВУ | `docs/architecture/*`, `docs/contracts/*` | F2,E2,E3 | 🔀 | доки соответствуют коду; аудит пройден |

## Волны исполнения (DAG)
- Волна 0 (готово): B1, B2, C1, D1 + vector_voronoi planar/spherical ядра и тесты.
- Волна 1 (параллельно, файл-раздельно): A2→A3 (voronoi), B4 (новый intraplate-источник), F1 (тесты coverage), E4-доки.
- Волна 2 (последовательно в core-генерации): A4→A5→A6; затем B3/C3; A7 — отдельным spike после A6 (риск топологии).
- Волна 3: C2/D2 (после B4), E1 (после C3), D3.
- Волна 4: E2/E3, F2 паритет.
- Волна 5: F3 удаление мёртвого растра, F4 аудит/доки.

Правило владения: один исполнитель на пересекающиеся файлы; `vector_voronoi.py` — WS-A/F1; `plates.py`+`tectonics.py` — WS-A core (один исполнитель, последовательно); `state_export.py` — WS-B3/C3 (один); `vector_features.py`+`litoform_view.py` — WS-C/D (один); `tools/world-sim/**` и L2/L3 — отдельные исполнители. Ревьюер — на модели, отличной от исполнителя; гейт волны — зелёные тесты своего слоя + паритет сида для генерации.
