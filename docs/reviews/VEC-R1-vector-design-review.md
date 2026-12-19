# Отчёт VEC-R1: независимое ревью vector-first дизайна VEC-0

Дата: 2026-12-20
Задача: `task_mxuwdq13_003t_8uqgay`
Роль: Reviewer | Executor
Модель: Flint 1.1 (free) (≠ puo1 / glyph-cluster:free)
Ветка: основной репо `Riftfall-SGM-clone`, `worktree:false`

## Вход

- Результат: `docs/plans/vector-regions-design.md`, `docs/research/vector-regions-study.md`, `docs/plans/vector-regions-journal.md`.
- Контракты: `docs/contracts/climate-mesh-contract.md`, `docs/contracts/climate-map-format.md`, `docs/plans/landforms-design.md`.
- Код (только чтение): `tools/planet-gen/planetgen/climate/{mesh,solver,wind,moisture,ocean,regions,polygons,mesh_pipeline,sampling}.py`, `tools/planet-gen/planetgen/{field,hydro,isobands,vector}.py`.
- Проверка соответствия контрактам и наличие тестов не применима (VEC-0 — docs only, код не менялся).

## Вердикт

`fail` (доработать).

Главный блокер — неверные/нестабильные `file:line` ссылки: значительная часть якорей (mesh.py, solver.py, wind.py, regions.py, polygons.py, mesh_pipeline.py, sampling.py, isobands.py, field.py) указывает вне фактического диапазона или на несуществующие функции/имена. Плюс содержательные дефекты (Domain/BoundaryEdge перечислены как «переиспользуются», но отсутствует в коде; A1/A2 неверно сформулированы; §5 B противоречит §0/§11; неверные диапазоны `build_bands`, `build_regions`, `mesh_regions_collection`).

## Что подтверждено (положительные)

- Честная формулировка соблюдена: `docs/plans/vector-regions-design.md:35-44` и `docs/research/vector-regions-study.md:23` явно запрещают «без дискретизации вообще»; признаёт FVM-перенос по доменам («vector-first дискретизация»), регулярная сетка/соты не владелец смысла. Нет обещания полностью нулевой дискретизации.
- Отсутствие кода/контрактов/тектоники в VEC-0 подтверждено: `git status` чист (нет изменений кода); в дизайне (§0, design:22) запрещена тектоническая симуляция; mesh/grid не удаляются в VEC-0 (design:23).
- antimeridian-safe утилиты существуют: mesh.py `_ring_to_pieces` (844), `_split_ring_pieces` (1066); polygons.py `_clip_ring_half` (198), `_antimeridian_safe_pieces` (243).
- Риски перечислены полностью (сферическая геометрия, CFL/мелкие домены, antimeridian/полюса, dissolve неоднозначность, числовая сопоставимость, контрактный дрейф) — `docs/plans/vector-regions-design.md:119-126`.
- Стратегия A обоснована реалистично (низкий риск, переиспользование solver/transfer, mesh как адаптер/референс); риск A/B и рекомендация A корректны по сути; §11 (design:149-154) фиксирует решения владельца: D1 — стратегия B, удаление mesh/grid — финальный шаг V4 после parity.

## Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `docs/plans/vector-regions-design.md:67` + `docs/research/vector-regions-study.md:28` | `climate/mesh.py:106-185` для Cell/Edge/Mesh; study:28 называет поле `normal_azimuth_deg_a_to_b` | Фактически `class Cell` 61, `class Edge` 86, `class Mesh` 102 (`tools/planet-gen/planetgen/climate/mesh.py`); поля `normal_azimuth_deg_a_to_b` нет | Якорь: `climate/mesh.py:61-102` (Cell 61, Edge 86, Mesh 102) |
| `docs/plans/vector-regions-design.md:68` + `docs/research/vector-regions-study.md:29` | `climate/mesh.py:218-320` / `mesh.py:218-320` для `build_mesh` | `build_mesh` на 1136 (`mesh.py:1136`) | Якорь: `climate/mesh.py:1136` |
| `docs/plans/vector-regions-design.md:69` + `study:30,31,66` | `mesh.py:829-1155`, `829-940`, `994-1155` для Mesh.validate/index | `Mesh.validate` на 325; `_build_lookup_index` на 1404; `cell_index` 148; `nearest_center_index` 181; проверки на `> 0`, а не «неотрицательные» | Якорь: `climate/mesh.py:325`, `climate/mesh.py:1404` |
| `docs/plans/vector-regions-design.md:70` + `study:34-37` | `climate/solver.py:44-640` и поддиапазоны; неверные имена: `edge_geometry`, `edge_flux`, `solve_cg`, `solve_poisson`, «нормал/касательная», «диагностика div_before/after» | Реальные: `divergence` 278, `edge_difference` 290, `edge_gradient` 299, `gradient` 308, `weighted_laplacian` 322 (алиас `laplacian` 342), `poisson_solve` 381, `project_flux` 517, `_edge_geometry` 578, `velocity_to_flux` 602, `flux_to_velocity` 638, `project_velocity` 686; `project_flux` возвращает flux/phi + диагностику (`rel_residual` и т.п.), `div_before`/`div_after` не возвращаются (только в wind) | Якорь: `climate/solver.py:278-712` |
| `docs/plans/vector-regions-design.md:71` + `study:41` | `climate/wind.py:412-771` для thermal_wind_cells/thermal_wind_mesh | Факты: `zonal_mean_cells` 483, `apply_terrain_flow_mesh` 587, `_mesh_wind_core` 736, `thermal_wind_cells` 914, `thermal_wind_mesh` 984 | Якорь: `climate/wind.py:483,587,736,914,984` |
| `docs/plans/vector-regions-design.md:74` + `study:47` | `climate/regions.py:100-210` для `build_regions` | `build_regions` на 217-294 | Якорь: `climate/regions.py:217` |
| `docs/plans/vector-regions-design.md:75` + `study:48,49,68` | `climate/polygons.py:186-260`, `186-360`, `278-360` для mesh_koppen_regions/mesh_biome_regions/mesh_precipitation_regions/_region_feature | Эти функции не существуют; фактическая геометрия регионов — `mesh_regions_collection` 291-406, `_antimeridian_safe_pieces` 243, `_clip_ring_half` 198, `categorical_collection` 82, `banded_collection` 138, `_precip_band_step` 267 | Якорь: `climate/polygons.py:82,138,198,243,267,291` |
| `docs/plans/vector-regions-design.md:76` + `study:44` | `climate/mesh_pipeline.py:490-1068` | `run_pipeline_mesh` на 483-1411 | Якорь: `climate/mesh_pipeline.py:483` |
| `docs/plans/vector-regions-design.md:77` + `study:57` | `climate/sampling.py:335-590` (и `70-206`) | `sample_inputs` 545-591, `inverse_check` 592-725, `conservation_report` 765-...; `70-206` не соответствует перечисленным функциям | Якорь: `climate/sampling.py:545,592,765` |
| `docs/research/vector-regions-study.md:38` | Контракт `climate-mesh-contract.md:24-88,150-220` фиксирует FVM на сфере, CG/Jacobi, `phi` вместо `psi` | Контракт не содержит `phi`/`psi`; FVM/CG/Jacobi и phi/psi описаны в коде (solver.py), не в контракте | Уточнить/переписать цитату |
| `docs/research/vector-regions-study.md:88` | «стратегия=icosphere-hex-dual» | Реальная константа: `GRID_STRATEGY = "icosahedral_geodesic"` (`mesh.py:38`) | Заменить на `icosahedral_geodesic` |
| `docs/research/vector-regions-study.md:50,68` | Числа «12022 polygons / 155848 points», «koppen = 10 features» | В репозитории эти числа не найдены; источник не зафиксирован ([И/задача]) | Убрать или подкрепить ссылкой на источник |
| `docs/plans/vector-regions-design.md:42-44` + `study:78-82` | Domain/BoundaryEdge перечислены как «переиспользуются»: `kind`, `elevation_*`, `landform_class`, `centroid_lon/lat`, `representative_xyz`, `normal`/azimuth, `kind` у BoundaryEdge | В коде: `Cell` имеет `id, center_lon, center_lat, area_m2, polygon, neighbors`; `Edge` — только `a, b, length_m, shared_length_m`; нет `centroid_lon/lat`, `representative_xyz`, `kind`, `elevation_*`, `landform_class`, `normal`/azimuth | Переформулировать: reuse — только совпадающие поля; остальные поля — новые сущности VEC-0 |
| `docs/plans/vector-regions-design.md:130` (A1) | «edge lengths>=0»; «покрытие без дыр/перекрытий (кроме допустимых швов разреза)» | Код требует `length_m > 0`, `shared_length_m > 0` (`solver.py:198-199`); покрытие для произвольных доменов не определено | A1: `length_m > 0`, `shared_length_m > 0`; покрытие сформулировать как требование тирангулы/неперекрытия доменов |
| `docs/plans/vector-regions-design.md:131` (A2) | «`divergence(constant flux)` ~0 на внутренней области» | Верно: `divergence(F)_i = (1/A_i)*(B F)_i` (`solver.py:278-287`); для постоянного flux дивергенция не обязана быть ~0; инварианты — `Σ_i A_i div_i = 0` (`solver.py:282`) и `divergence(gradient(phi))` совпадает с `weighted_laplacian` (`solver.py:308-322`); project_flux даёт бездивергентный flux (div ≈ 0) | Переписать A2 на инварианты solver |
| `docs/plans/vector-regions-design.md:92` | Стратегия B: «mesh/grid оставить только как экспорт/отладку» | §0 (design:23) говорит mesh/grid остаются адаптерами/reference/comparison; §11 D1 (design:153-154) фиксирует vector — единственный целевой владелец, mesh/grid — debug/reference, физическое git-удаление — финальный шаг V4; формулировки должны быть согласованы одним языком ownership | Согласовать §0/§5/§11; в рамках VEC-0 удаление mesh/grid не выполняется |
| `docs/plans/vector-regions-design.md:133` (A4) | «mesh-adapter … даёт тот же результат на фиксированном кейсе» | Противоречит риску «климат не будет бит-в-бит» (`design:125`); A4 должно быть «эквивалент по инвариантам/распределениям, не по exact arrays» | Переспросить A4 формулировку |
| `docs/research/vector-regions-study.md:53` | `field.py:1-120,565-922` для build_field | Фактически `build_field` на 565-903 | Якорь: `tools/planet-gen/planetgen/field.py:565` |
| `docs/research/vector-regions-study.md:55` | `isobands.py:26-123` для build_bands | Фактически `build_bands` на 26-79 | Якорь: `tools/planet-gen/planetgen/isobands.py:26` |

## Неблокирующие замечания (рекомендации)

| Ид | Тема | Место | Комментарий |
|---|---|---|---|
| VEC-R1-M1 | Несогласованность путей в доках | `docs/plans/vector-regions-design.md:67,68,69` | В одном документе смешиваются `climate/mesh.py`, `mesh.py` (без префикса `climate/`) |
| VEC-R1-M2 | Отсутствие line для field/hydro/isobands/vector | `docs/plans/vector-regions-design.md:78` | Дизайн даёт только имена без строк; факты соблюдены (см. сводку) |
| VEC-R1-M5 | V2 MVP размыт | `docs/plans/vector-regions-design.md:106`, `:140` | Уточнить якорь MVP |

## Сводка file:line (фактические строки)

| Файл | Что цитируется в доках | Факт (фактическая строка) | Статус |
|---|---|---|---|
| `tools/planet-gen/planetgen/climate/mesh.py` | `106-185` (Cell/Edge/Mesh), `218-320` (build_mesh), `829-1155`/`829-940`/`994-1155` (validate/index) | Cell 61, Edge 86, Mesh 102; `build_mesh` 1136; `Mesh.validate` 325; `_build_lookup_index` 1404; `cell_index` 148, `nearest_center_index` 181 | неверно |
| `tools/planet-gen/planetgen/climate/solver.py` | `44-129`, `166-260`, `285-420`, `503-640` | divergence 278, edge_difference 290, edge_gradient 299, gradient 308, weighted_laplacian 322 (alias laplacian 342), poisson_solve 381, project_flux 517, _edge_geometry 578, velocity_to_flux 602, flux_to_velocity 638, project_velocity 686 | частично неверно (имена solve_cg/solve_poisson отсутствуют; project_velocity вне 640) |
| `tools/planet-gen/planetgen/climate/wind.py` | `412-771`, `440-520` | zonal_mean_cells 483, apply_terrain_flow_mesh 587, _mesh_wind_core 736, thermal_wind_cells 914, thermal_wind_mesh 984 | неверно / частично |
| `tools/planet-gen/planetgen/climate/moisture.py` | (диапазонов нет) | moisture_budget 352, moisture_budget_cells 960, moisture_budget_mesh 1037; CFL_LIMIT 655; substep-логика ~816-823 | диапазонов нет — частично |
| `tools/planet-gen/planetgen/climate/ocean.py` | (без диапазона) | water_components 781, ocean_circulation 461, ocean_circulation_cells 1491, ocean_circulation_mesh 1582 | корректно по имени |
| `tools/planet-gen/planetgen/climate/regions.py` | `100-210`, `100+` | build_regions 217-294 | неверно |
| `tools/planet-gen/planetgen/climate/polygons.py` | `186-260`, `278-360` | categorical_collection 82, banded_collection 138, _ring_jumps 190, _clip_ring_half 198, _antimeridian_safe_pieces 243, _precip_band_step 267, mesh_regions_collection 291-406 | неверно (имена не существуют) |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py` | `490-1068`, `110-220`, `604-617`, `222-260` | _refine_score_raster 78, _make_refine_field 111, _build_pipeline_mesh 129, sample_landform_fields_mesh 223, _effective_belts 310, _chain_to_cloudiness_mesh 390, run_pipeline_mesh 483-1411 | неверно |
| `tools/planet-gen/planetgen/climate/sampling.py` | `70-206,335-590` | raster_values_at 304, _mesh_cells 343, mesh_center_latlon 353, nearest_cell_indices 386, sample_raster 429, sample_nearest 451, sample_bilinear 465, sample_water_mask 479, sample_inputs 545-591, inverse_check 592-725, conservation_report 765- | частично |
| `tools/planet-gen/planetgen/field.py` | `1-120,565-922` | build_field 565-903 | частично |
| `tools/planet-gen/planetgen/hydro.py` | `45-191` | ocean_mask 49, priority_flood 84, find_lakes 117 | корректно |
| `tools/planet-gen/planetgen/isobands.py` | `26-123` | build_bands 26-79 | неверно (диапазон) |
| `tools/planet-gen/planetgen/vector.py` | (без ссылок) | contour_segments 13, chain 69, segments_for_levels 192, level_polygons 268 | нет ссылок в дизайне |
| `docs/contracts/climate-mesh-contract.md` | `24-88,150-220` | §0–§1 (24-88), конец §2.3 и §3 (150-220) | диапазон частично |

## Стратегии, волны, риски (кратко)

- Стратегия A реалистична; стратегия B внутренне противоречит §0 (см. блок B16) и разрешён §11 D1 (design:153-154).
- Волны V1–V4: зависимости/риски согласованы; V2 MVP размыт (см. VEC-R1-M5).

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-0 (пусть `puo1` / Planner) и владельцу (КВУ/ПУО). Не выставлен `approved`; отчёт не подписан владельцем.
