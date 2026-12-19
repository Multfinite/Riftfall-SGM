---
id: plans.vector-regions-journal
title: "Журнал: VEC-0 vector-first климат (смысловая карта + дизайн)"
type: journal
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-19"
question: "Что сделано в VEC-0, какие файлы изучены, какие риски/вопросы зафиксированы?"
reader: "КУО/КВУ/ПУО, ревьюер"
source: "task_mxuvzj8f_003p_m4ejph; docs/research/vector-regions-study.md; docs/plans/vector-regions-design.md"
---

# VEC-0 журнал

## Сессия 2026-12-19 (Planner/Department, puo1)

- Взята задача `task_mxuvzj8f_003p_m4ejph` (claim, high, in_progress).
- Прочитаны контракты/план/код (read-only):
  - `docs/contracts/climate-mesh-contract.md` (planet.climate-mesh/1, FVM/CG/phi).
  - `docs/contracts/climate-map-format.md` (mesh layers, points-table, antimeridian/region semantics).
  - `docs/plans/landforms-design.md` (landform class/slope/height как сущности).
  - `tools/planet-gen/planetgen/climate/mesh.py` (Cell/Edge/Mesh, icosphere builder, validate/index).
  - `tools/planet-gen/planetgen/climate/solver.py` (FVM edge flux/gradient/divergence/CG/Helmholtz projection).
  - `tools/planet-gen/planetgen/climate/regions.py` (connected components by mesh.neighbors, min_cells, piece geometry).
  - `tools/planet-gen/planetgen/climate/polygons.py` (region pieces export, antimeridian split, no dissolve; precip bands).
  - `tools/planet-gen/planetgen/climate/wind.py` (thermal_wind_cells/mesh: zonal mean, gradient/flux_to_velocity, projection, phi/flux).
  - `tools/planet-gen/planetgen/climate/moisture.py` (edge-flux transport, CFL, sources).
  - `tools/planet-gen/planetgen/climate/ocean.py` (edge-flux transport/diffusion, masks).
  - `tools/planet-gen/planetgen/climate/mesh_pipeline.py` (sampling->mesh, stage orchestration, wind flux into moisture/ocean).
  - `tools/planet-gen/planetgen/climate/sampling.py` (raster->mesh centers, nearest/bilinear, inverse/conservation checks).
  - `tools/planet-gen/planetgen/field.py` (height field generation, cont/ocean base; uses plates for relief generation only).
  - `tools/planet-gen/planetgen/hydro.py` (ocean_mask, priority_flood, lakes, flow directions).
  - `tools/planet-gen/planetgen/isobands.py` (marching-squares height bands polygons).
  - `tools/planet-gen/planetgen/vector.py` (level segments/polygons support).
- Созданы артефакты VEC-0 (docs only):
  - `docs/research/vector-regions-study.md`
  - `docs/plans/vector-regions-design.md`
  - `docs/plans/vector-regions-journal.md`
- Ключевые выводы:
  - FVM/solver/edge-flux transport уже vector-ready по графу (`solver.py`, wind/moisture/ocean) и переиспользуемы.
  - Владелец смысла сейчас — mesh tessellation (`build_mesh`) и mesh-cell-piece export (`regions/polygons`), отсюда 12k polygons/155k points.
  - Vector-first = произвольные рельеф-якорные домены + тот же FVM по area/shared boundary/neighbors; регулярные grid/mesh становятся адаптерами.
- Ограничения соблюдены: no code, no contract changes, no mesh/grid deletion, no tectonic simulation.
- Открытые вопросы владельцу: якоря MVP (берег+изопояса vs +хребты/бассейны/шельф), допуск упрощения, default режим после V4, обязательность climate-points grid, озёра как домены, строгий spherical topology backend.

## Самопроверка
- [x] Три требуемых файла созданы.
- [x] Есть FVM/vector-first честная формулировка.
- [x] Есть reuse/adapt/replace map с file:line.
- [x] Есть стратегии A/B + рекомендация.
- [x] Есть волны V1-V4, риски, acceptance/tests, owner questions.
- [x] Код/контракты не менялись.

## VEC-F1 (2026-12-20) — исправление блокеров VEC-R1 в документации
- Исправлены file:line якоря и несуществующие имена (edge_geometry/edge_flux/solve_cg/solve_poisson/mesh_koppen_regions и др.) на реальные из mesh.py/solver.py/wind.py/regions.py/polygons.py/mesh_pipeline.py/sampling.py/field.py/isobands.py.
- Domain/BoundaryEdge помечены как TO-BE V1; A1/A2/A4 приведены к инвариантам solver/mesh.validate; стратегия согласована с §11 D1 (B целевой, mesh/grid read-only baseline до V4).
- phi/psi уточнены по LF-TD/E; числа 12022/155848/10 помечены источником lead-зонд 2026-12-20.

## VEC-F2 (2026-12-20) — повторная точная правка vector-first документов

- Роль: Fixer | Executor. Вход: `docs/reviews/VEC-R1R-vector-design-recheck.md` (answer-key).
- Изменены только: `docs/research/vector-regions-study.md`, `docs/plans/vector-regions-design.md`, append `docs/plans/vector-regions-journal.md`; создан `docs/reviews/VEC-F2-fixes.md`.
- Код planetgen не менялся; коммит не выполнялся; `approved` не ставился.

### Применённые исправления (кратко)

- STUDY: `_cell_polygon` -> `Cell.polygon`/`_polygon_to_json`; `edges/edge_flux` -> per-edge flux `(E,)`; `wind._effective_belts` -> `mesh_pipeline._effective_belts` (310); `antimeridian_safe_pieces` -> `_antimeridian_safe_pieces` (polygons.py:243); L36 preconditioner `jacobi`/`none`, CG numpy без scipy, без "Neumann/discrete compatibility"; диапазоны study:38 (контракт §0-§1=16-100, §3=154-280, нет §2.3), :44 (mesh_pipeline 483-1411), :54 (hydro 49/84/117-192), :57 (sampling 545-591/592-725/765+), :60 (landforms-design headings), :66 (mesh_pipeline 78-222), :70 (wind.py:483+, mesh_pipeline 223-282); числа 12/8 и 5/63/779 задокументированы с source.
- DESIGN: пути `mesh.py:42/43/69` -> `climate/mesh.py` и реальные `file::symbol`; стратегия примирена с §11 D1 (B выбрана; A — историческая альтернатива, убрано "Выбрать A"/"mesh не удалять"/равноправный production); design:131 global conservation moisture/heat смягчена до реально существующих инвариантов solver; числа 12/8/5/63/779 задокументированы с source.

### Самопроверка

- grep по фантомным именам `_cell_polygon`, `edges/edge_flux`, `wind._effective_belts`, `antimeridian_safe_pieces`, `Neumann/discrete compatibility` в изменённых файлах — только реальные `_antimeridian_safe_pieces`/`_effective_belts` с корректными путями.
- Все backticked API-имена в изменённых абзацах резолвятся в `def`/`class` или помечены TO-BE/предлагаемое; line-диапазоны заменены на `file.py::symbol`/проверенные диапазоны.
- Код не менялся.
