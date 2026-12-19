# Отчёт VEC-F2: повторная точная правка vector-first документов

Дата: 2026-12-20
Задача: VEC-F2 (task_mxv16e7b_0041_sfbuqz)
Роль: Fixer | Executor
Модель: commandcode/beam-contributor:free
Вход: `docs/reviews/VEC-R1R-vector-design-recheck.md`

## Изменённые артефакты

- `docs/research/vector-regions-study.md` — исправлены фантомные имена и диапазоны.
- `docs/plans/vector-regions-design.md` — исправлены пути/стратегия/инварианты/числа.
- `docs/plans/vector-regions-journal.md` — добавлена запись VEC-F2.
- `docs/reviews/VEC-F2-fixes.md` — этот отчёт.

Код `tools/planet-gen` не менялся. Коммит не выполнялся. `approved` не ставился.

## Таблица: было -> стало -> проверка

| # | Было (VEC-R1R) | Стало | Проверка |
|---|---|---|---|
| 1 | study:29 `_cell_polygon 480+` (фантом) | `Cell.polygon`, сериализация `_polygon_to_json` (`climate/mesh.py:1340`) | grep `_cell_polygon` в study/design -> нет; grep `_polygon_to_json` в mesh.py -> строка 1340 |
| 2 | study:36 «diag preconditioner», «Neumann/discrete compatibility» | `weighted_laplacian` (`solver.py:322`), `poisson_solve` (`:381`): preconditioner `"jacobi"`/`"none"`, собственный CG на numpy без scipy; слов Neumann в solver.py нет | grep "Neumann" solver.py -> 0; read solver.py:381-395 |
| 3 | study:38 «§0-§1 (24-88)», «§2.3/§3 (150-220)» | `## 0` (16), `## 1` (36), `## 2` (101), `## 3` (154); §0-§1 = 16-100, §3 = 154-280; топ-уровневого §2.3 нет (`### 2.3` на 143) | read climate-mesh-contract.md headings |
| 4 | study:42 `` `edges/edge_flux` `` (фантом) | per-edge flux (массив `(E,)`, знак «от a к b») | grep `edge_flux` в repo -> 0 (кроме docs упоминаний) |
| 5 | study:44 `mesh_pipeline.py:490-1068` | `climate/mesh_pipeline.py:483` (`run_pipeline_mesh`, 483-1411) | read mesh_pipeline.py:483 |
| 6 | study:54 `hydro.py:45-191` | `hydro.py:49` `ocean_mask`, `:84` `priority_flood`, `:117` `find_lakes` (117-192) | read hydro.py:49/84/117 |
| 7 | study:57 `sampling.py:70-206,335-590` | `climate/sampling.py:545` (`sample_inputs`, 545-591), `:592` (`inverse_check`, 592-725), `:765` (`conservation_report`) | read sampling.py:545/592/765 |
| 8 | study:60 `landforms-design.md:96-140,196-235` | headings `## 4` (88), `### 4.1` (90), `### 4.2` (103), `### 4.3` (107), `## 5` (113), `## 6` (132), `## 7` (140), `## 8` (147), `## 9` (162), `## 10` (179), `## 11` (190), `## 12` (196), `## 13` (204) | read landforms-design.md headings |
| 9 | study:66 `mesh_pipeline.py:78-220` | `climate/mesh_pipeline.py:78`, `:111`, `:129` (диапазон 78-222) | read mesh_pipeline.py:78/111/129 |
| 10 | study:70 `wind._effective_belts` (фантом); `wind.py:440-520`; `mesh_pipeline.py:222-260` | `mesh_pipeline._effective_belts` (`climate/mesh_pipeline.py:310`); wind-функции с `climate/wind.py:483` (`zonal_mean_cells`); helper `climate/mesh_pipeline.py:223` (223-282) | read mesh_pipeline.py:310; wind.py:483 |
| 11 | study:73 `antimeridian_safe_pieces` (фантом) | `_antimeridian_safe_pieces` (`climate/polygons.py:243`) | read polygons.py:243 |
| 12 | design:42/43/69 пути `mesh.py:61/86/325` | `climate/mesh.py:61` (Cell), `:86` (Edge), `:325` (Mesh.validate) | read mesh.py:61/86/325 |
| 13 | design:83/99 «Стратегия A — эволюция (рекомендуемая)»; «**Выбрать A (эволюция)**» | заголовок A = «историческая альтернатива, не выбрана»; рекомендация = «Выбрана стратегия B (§11 D1)»; A не production-путь | read design.md:83,97-99 |
| 14 | design:95 «конфликт с mesh/grid не удалять/оставить адаптером» | удалён устаревший пункт; mesh/grid = debug/reference + read-only baseline до V4 | read design.md:90-95 |
| 15 | design:131 «global conservation для moisture/heat при нулевых источников» | смягчено: цель V3/V4, не существующий факт; grep "conserv" в moisture.py/ocean.py пуст; тестов нет | grep "conserv" moisture.py/ocean.py -> 0 |
| 16 | числа 12 (biomes) / 8 (precip) и 5/63/779 не задокументированы | study:50 и design:A5 содержат koppen=10, biomes=12, precip=8; 12022 rings/155848 points; отдельный koppen 5/63/779 с путями geojson (lead-зонд 2026-12-20) | read study.md:50; design.md:134 |

## Самопроверка backticked API

- Все backticked имена в изменённых абзацах резолвятся в `def`/`class` или помечены TO-BE/предлагаемое: `Cell`, `Edge`, `Mesh`, `build_mesh`, `Mesh.validate`, `_polygon_to_json`, `weighted_laplacian`, `poisson_solve`, `run_pipeline_mesh`, `ocean_mask`, `priority_flood`, `find_lakes`, `sample_inputs`, `inverse_check`, `conservation_report`, `_effective_belts`, `zonal_mean_cells`, `_antimeridian_safe_pieces`, `moisture_budget_mesh`.
- Фантомные имена (`_cell_polygon`, `edges/edge_flux`, `wind._effective_belts`, `antimeridian_safe_pieces`) устранены или заменены на реальные.
- Неподтверждённые line-диапазоны заменены на `file.py::symbol` или проверенные диапазоны.

## Подтверждение соседнего функционала

- Код `tools/planet-gen` не изменялся.
- Изменения ограничены документами согласно задаче.
EOF
echo done