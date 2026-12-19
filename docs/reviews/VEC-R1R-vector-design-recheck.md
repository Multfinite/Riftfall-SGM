# Отчёт VEC-R1R: повторная проверка закрытия блокеров VEC-R1

Дата: 2026-12-20
Задача: повторная проверка VEC-R1 (после VEC-F1)
Роль: Reviewer | Executor
Модель: commandcode/flint-v1.1:free

## Вход

- Проверяемые артефакты: `docs/reviews/VEC-R1-vector-design-review.md` (первоначальный отчёт), `docs/reviews/VEC-F1-fixes.md`, обновлённые `docs/research/vector-regions-study.md`, `docs/plans/vector-regions-design.md`, `docs/plans/vector-regions-journal.md`.
- Код (чтение): `tools/planet-gen/planetgen/climate/{mesh,solver,wind,moisture,ocean,regions,polygons,mesh_pipeline,sampling}.py`, `tools/planet-gen/planetgen/{field,hydro,isobands,vector}.py`, `docs/contracts/climate-mesh-contract.md`, `docs/plans/landforms-design.md`.
- Метод: независимая grep/read по коду; числа проверены на исходных geojson (json.load); символы/диапазоны сверены по фактическим границам функций/классов.

## Вердикт

`доработать`.

Блокеры VEC-R1 не все закрыты. В `docs/research/vector-regions-study.md` остались фантомные имена (`_cell_polygon`, `edges/edge_flux`, `wind._effective_belts`, `antimeridian_safe_pieces`), выдуманные/неверные ссылки «Neumann/discrete compatibility», неверные диапазоны (`mesh_pipeline.py:490-1068`, `sampling.py:70-206,335-590`, `mesh_pipeline.py:78-220`, `mesh_pipeline.py:222-260`, `wind.py:440-520`, `hydro.py:45-191`, `docs/plans/landforms-design.md:96-140,196-235`, диапазоны § контракта), противоречие в дизайне (рекомендация «Выбрать A» против выбранной по §11 стратегии B), устаревшая формулировка в design:95 и не задокументированные числа (biomes=12, precip=8, 5/63/779).

## Статус закрытия блокеров (проверка каждого пункта независимо)

| № | Пункт | Статус | Ключевые доказательства | Остаточные дефекты |
|---|---|---|---|---|
| 1 | file:line/symbol реальные и стабильные; фантомные имена устранены | частично закрыт | Все перечисленные символы существуют: Cell 61, Edge 86, Mesh 102, build_mesh 1136, Mesh.validate 325, _build_lookup_index 1404, cell_index 148 (метод Mesh), nearest_center_index 181 (метод Mesh), solver: divergence 278, edge_difference 290, edge_gradient 299, gradient 308, weighted_laplacian 322, poisson_solve 381, project_flux 517, _edge_geometry 578, velocity_to_flux 602, flux_to_velocity 638, project_velocity 686; wind: zonal_mean_cells 483, apply_terrain_flow_mesh 587, _mesh_wind_core 736, thermal_wind_cells 914, thermal_wind_mesh 984; regions.build_regions 217-294; polygons: categorical_collection 82, banded_collection 138, _clip_ring_half 198, _antimeridian_safe_pieces 243, _precip_band_step 267, mesh_regions_collection 291-406; sampling: sample_inputs 545-591, inverse_check 592-725, conservation_report 765-; field.build_field 565-903; isobands.build_bands 26-79; hydro: ocean_mask 49, priority_flood 84, find_lakes 117-192; moisture.moisture_budget_mesh 1037; ocean.ocean_circulation_mesh 1582 | `study.md` содержит фантомы `_cell_polygon` (L29), `edges/edge_flux` (L42), `wind._effective_belts` (L70), `antimeridian_safe_pieces` (L73); неверные диапазоны (L36, L38, L44, L54, L57, L60, L66, L70); `design.md:42/43/69` указывают неверный путь `mesh.py:61/86/325` (файл `climate/mesh.py`) |
| 2 | Domain/BoundaryEdge помечены TO-BE V1 | закрыт | design:42-43 «(TO-BE V1)»; design:67 «TO-BE V1»; study:28 «отсутствуют (TO-BE V1)»; поля Cell (id, center_lon, center_lat, area_m2, polygon, neighbors) и Edge (a, b, length_m, shared_length_m) сверены с mesh.py:61-99 | — |
| 3 | A1/A2 соответствуют реальным инвариантам | частично закрыт | AREA_REL_TOL=1e-9 (mesh.py:48); Σarea≈4πR², симметрия соседства, a<b, length_m>0, shared_length_m>0, валидность полигонов — Mesh.validate (mesh.py:325); Σ_i A_i div_i = 0 (solver.py:278-287, docstring divergence); divergence(gradient(phi)) = weighted_laplacian (solver.py:308-322); project_flux бездивергентный (project_flux, solver.py:517) | design:131 «global conservation для moisture/heat при нулевых источников» не подтверждено (grep "conserv" в moisture.py/ocean.py пуст; Python-тестов в репо нет) |
| 4 | стратегии согласованы с §11 (B выбрана) | не закрыт | design:23, §5 B (design:90-92), §11 D1 (design:153-154) согласованы; но design:83 «Стратегия A — эволюция (рекомендуемая)» и design:99 «**Выбрать A (эволюция)**» противоречат B; design:95 устарела | — |
| 5 | числа 12022/155848/10/12/8 и 5/63/779 с source | частично закрыт | Verified по geojson: koppen 10 features, biomes 12, precip 8; rings=12022; points=155848 (~3.0 MB) из `Q:\Temp\Multfinite\riftfall_export_1440_orbit_ice\maps\climate\{koppen,biomes,precipitation-annual}.geojson`; 5 features / 63 rings / 779 points из `Q:\Temp\Multfinite\climate-cli-full-29i94sdq\planet\maps\climate\koppen.geojson | Доки упоминают только koppen=10, 12022, 155848 (study:50, study:68); 12/8 и 5/63/779 не задокументированы с source |
| 6 | цитата phi/psi точна | закрыт | contract `docs/contracts/climate-mesh-contract.md` не содержит phi/psi (grep); phi — Helmholtz-потенциаль в solver/wind (wind.py:844,868,908 «pre-terrain-helmholtz», «solver=helmholtz-phi»); psi на mesh не вычисляется (thermal_wind_mesh возвращает phi_month) | — |

## Закрыто (список)

- Domain/BoundaryEdge как TO-BE V1: `docs/plans/vector-regions-design.md:42-43`, `:67`; `docs/research/vector-regions-study.md:28`.
- A1/A2 ключевые инварианты (без выдуманных порогов): `docs/plans/vector-regions-design.md:130-131`; AREA_REL_TOL=1e-9 подтверждён (`tools/planet-gen/planetgen/climate/mesh.py:48`); Σ_i A_i div_i = 0 (`solver.py:278-287`); divergence(gradient(phi)) = weighted_laplacian (`solver.py:308-322`); project_flux бездивергентный (`project_flux`, solver.py:517).
- Цитата phi/psi: `docs/research/vector-regions-study.md:38`; `docs/plans/vector-regions-design.md:71`.

## Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `docs/research/vector-regions-study.md:29` | `_cell_polygon 480+` — фантомное имя | В `tools/planet-gen/planetgen/climate/mesh.py` нет `_cell_polygon` (grep); полигоны ячеек берутся из `Cell.polygon` | Убрать упоминание; при необходимости указать реальный источник `Cell.polygon` |
| `docs/research/vector-regions-study.md:36` | «diag preconditioner» неверно; «Neumann/discrete compatibility» вымысел | `poisson_solve` preconditioner — `"jacobi"` (по умолчанию) или `"none"` (`solver.py:393`); слова Neumann в `solver.py` отсутствуют (grep) | Заменить «diag preconditioner» на «jacobi preconditioner»; убрать «Neumann/discrete compatibility» |
| `docs/research/vector-regions-study.md:38` | Диапазоны контракта неверны: «§0-§1 (24-88)», «§2.3/§3 (150-220)» | Контракт: `## 0` на 16, `## 1` на 36, `## 2` на 101, `## 3` на 154; раздела `§2.3` нет; `§0-§1` = 16-100, `§3` = 154-280 | Перечислить разделы с реальными строками или убрать диапазоны |
| `docs/research/vector-regions-study.md:42` | `` `edges/edge_flux` `` — фантомное имя | В коде нет `edge_flux`; moisture принимает flux массив `(E,)`, знак «от a к b» (`moisture.py:793-797`) | Заменить на «per-edge flux (массив `(E,)`)» |
| `docs/research/vector-regions-study.md:44` | `climate/mesh_pipeline.py:490-1068` — неверный диапазон | Фактический `run_pipeline_mesh` на 483-1411 | Якорь: `climate/mesh_pipeline.py:483` (483-1411) |
| `docs/research/vector-regions-study.md:54` | `hydro.py:45-191` — неверный диапазон | Фактические: `ocean_mask` 49, `priority_flood` 84, `find_lakes` 117-192 | Якорь: `tools/planet-gen/planetgen/hydro.py:49`, `:84`, `:117` (117-192) |
| `docs/research/vector-regions-study.md:57` | `sampling.py:70-206,335-590` — неверный диапазон | Фактические: `sample_inputs` 545-591, `inverse_check` 592-725, `conservation_report` 765- | Якорь: `climate/sampling.py:545`, `:592`, `:765` |
| `docs/research/vector-regions-study.md:60` | `docs/plans/landforms-design.md:96-140,196-235` — неверные диапазоны | Разделы: `## 0` 17, `## 1` 25, `## 2` 34, `## 3` 60, `## 4` 88, `## 5` 113, `## 6` 132, `## 7` 140, `## 8` 147, `## 9` 162, `## 10` 179, `## 11` 190, `## 12` 196, `## 13` 204; файл длиннее 235 | Перечислить разделы с реальными границами |
| `docs/research/vector-regions-study.md:66` | `mesh_pipeline.py:78-220` — неверный диапазон | Фактические: `_refine_score_raster` 78, `_make_refine_field` 111, `_build_pipeline_mesh` 129 (диапазон до 222) | Якорь: `climate/mesh_pipeline.py:78`, `:111`, `:129` (диапазон 78-222) |
| `docs/research/vector-regions-study.md:70` | `wind._effective_belts` — фантомное имя; `wind.py:440-520` — неверный диапазон; `mesh_pipeline.py:222-260` — неверный диапазон | `_effective_belts` определена в `climate/mesh_pipeline.py:310`; wind-функции начинаются с `:483` (`zonal_mean_cells`) | Заменить на `mesh_pipeline.py:310`; `wind.py:483`; `mesh_pipeline.py:223` (223-282) |
| `docs/research/vector-regions-study.md:73` | `antimeridian_safe_pieces` — фантомное имя | В `tools/planet-gen/planetgen/climate/polygons.py` функция `_antimeridian_safe_pieces` (строка 243) | Заменить на `` `_antimeridian_safe_pieces` `` |
| `docs/plans/vector-regions-design.md:42`, `:43`, `:69` | Пути `mesh.py:61/86/325` — неверные | Файл — `tools/planet-gen/planetgen/climate/mesh.py` | Пути привести к `climate/mesh.py:61/86/325` |
| `docs/plans/vector-regions-design.md:83`, `:99` | «Стратегия A — эволюция (рекомендуется)»; «**Выбрать A (эволюция)**» | Противоречат §11 D1 и §5 B (B выбрана; A — историческая альтернатива) | Рекомендация: выбрать B; A оставить как не выбранная альтернатива |
| `docs/plans/vector-regions-design.md:95` | «конфликт с «mesh/grid не удалять/оставить адаптером»» — устарела | design:23 и §11 D1 фиксируют read-only baseline до V4 | Удалить/переписать в соответствии с design:23 и §11 D1 |
| `docs/plans/vector-regions-design.md:131` | «global conservation для moisture/heat при нулевых источников» | Не подтверждено: grep "conserv" в `moisture.py`/`ocean.py` пуст; Python-тестов в репо нет | Убрать или подтвердить ссылкой на тест/докstring |
| числа 12/8/5/63/779 не задокументированы | study:50, study:68, design:134 упоминают только 10/12022/155848 | Verified: koppen=10, biomes=12, precip=8; rings=12022; points=155848; и 5/63/779 (source: lead-зонд 2026-12-20, geojson) | Добавить с source в study/design (biomes=12, precip=8, и отдельный koppen: 5 features / 63 rings / 779 points) |

## Неблокирующие рекомендации

| Ид | Тема | Место | Комментарий |
|---|---|---|---|
| VEC-R1R-M1 | Несогласованность путей (`mesh.py` vs `climate/mesh.py`) | `docs/plans/vector-regions-design.md:42-43`, `:69`; `docs/research/vector-regions-study.md:28-31` | Пути не едины; не блокер целины, но мешает проверке (см. также строкой дизайн:42/43/69 в блокерах) |
| VEC-R1R-M2 | `hydro.py:45-191` (off by one) | `docs/research/vector-regions-study.md:54` | Сюда отнесена к блокерам (диапазон неверный) |

## Проверенные факты (кратко)

- mesh.py: `AREA_REL_TOL = 1e-9` (line 48); Cell (61) имеет `id, center_lon, center_lat, area_m2, polygon, neighbors`; Edge (86) имеет `a, b, length_m, shared_length_m`; `Mesh.validate` (325) проверяет симметрию соседства, a<b, длины > 0, площади (Σarea ≈ 4πR² в допуске), валидность полигонов.
- solver.py: `divergence(F)_i = (1/A_i)*(B F)_i`; «Сумма Σ A_i * div_i = 0» (docstring); gradient/weighted_laplacian; poisson_solve preconditioner — `"jacobi"` (default) или `"none"`; project_flux возвращает flux/phi + диагностику, div не возвращаются.
- wind.py: mesh-путь использует phi (Helmholtz); psi не вычисляется.
- geojson (lead-зонд 2026-12-20): koppen 10 features / biomes 12 / precip 8; rings=12022; points=155848 (~3.0 MB); отдельный koppen: 5 features / 63 rings / 779 points.

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-0 (puo1 / Planner) и владельцу (КВУ/ПУО).

## VEC-R1R2 — финальная повторная проверка (2026-12-20)

Вход: `docs/reviews/VEC-F2-fixes.md`, обновлённые `docs/research/vector-regions-study.md`, `docs/plans/vector-regions-design.md`, `docs/plans/vector-regions-journal.md`.

### Проверка пунктов VEC-R1R (grep/read по коду)

| № | Пункт | Статус | Доказательства |
|---|---|---|---|
| 1 | фантомы study | закрыто | grep по study/design: нет `_cell_polygon`, `edge_flux`, `wind._effective_belts`, bare `antimeridian_safe_pieces`; замены корректны: `Cell.polygon` + `_polygon_to_json` (`climate/mesh.py:1340`), per-edge flux `(E,)` (знак «от a к b»), `mesh_pipeline._effective_belts` (`climate/mesh_pipeline.py:310`), `_antimeridian_safe_pieces` (`climate/polygons.py:243`) |
| 2 | study:36 | не закрыто | preconditioner `"jacobi"` (по умолчанию) или `"none"` (`solver.py:393`) ✓; собственный CG на numpy без scipy ✓ (`solver.py:5`, `solver.py:345`); но фраза «Neumann/discrete compatibility» всё ещё присутствует в study:36 (последнее предложение: «Слова «Neumann/discrete compatibility» в коде отсутствуют») — не удалена |
| 3 | диапазоны study:38/44/54/57/60/66/70 | закрыто, к минору | 38 ✓ (`## 0` 16, `## 1` 36, `## 2` 101, `### 2.3` 143, `## 3` 154; §0-§1 = 16-100, §3 = 154-280); 44 ✓ (483-1411; следующая top-level def на 1412); 54 ✓ (ocean_mask 49, priority_flood 84, find_lakes 117-192; следующая def на 193); 57 ✓ (545-591, 592-725, conservation_report с 765); 60 ✓ (заголовки `## 4` 88, `### 4.1` 90, `### 4.2` 103, `### 4.3` 107, `## 5` 113, `## 6` 132, `## 7` 140, `## 8` 147, `## 9` 162, `## 10` 179, `## 11` 190, `## 12` 196, `## 13` 204); 66 ✓ (78, 111, 129; диапазон 78-222; следующая def на 223); 70 ✓ (310, wind.py:483, 223) — но «диапазон 223-282» off-by-one: фактически 223-281 (следующая top-level def на 282) |
| 4 | design пути/стратегии | закрыто | design:42/43/67/69 пути `climate/mesh.py:61/86/102/325/1404/148/181` ✓; design:83 «Стратегия A — эволюция (историческая альтернатива, не выбрана)»; design:99 «Выбрана стратегия B (§11 D1)»; «Выбрать A» отсутствует; дизайн:95 устарелая формулировка удалена; равноправие mesh production отсутствует (design:99, design:153) |
| 5 | design:131 | закрыто | global conservation moisture/heat смягчен: цель V3/V4, не существующий факт (grep "conserv" в moisture.py/ocean.py пуст; тестов нет); реальные инварианты сохранены: Σ_i A_i div_i = 0 (solver.py:278-287), divergence(gradient(phi)) = weighted_laplacian (solver.py:308-322), project_flux бездивергентный (div ≈ 0) |
| 6 | числа | закрыто | study:50 и design:134 содержат koppen=10, biomes=12, precip=8; 12022 rings/155848 points; отдельный koppen 5/63/779 с source (lead-зонд 2026-12-20; geojson) |

### Вердикт

`доработать`.

### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `docs/research/vector-regions-study.md:36` | Фраза «Neumann/discrete compatibility» всё ещё присутствует (в последнем предложении: «Слова «Neumann/discrete compatibility» в коде отсутствуют») | Задача VEC-R1R2 требует её удаления; grep подтверждает, что в `solver.py` слово Neumann отсутствует | Убрать это последнее предложение из study:36 |

### Неблокирующие замечания

| Ид | Тема | Место | Комментарий |
|---|---|---|---|
| VEC-R1R2-M1 | описание «по спискам рёдей» неточное | `docs/research/vector-regions-study.md:36` | `weighted_laplacian` принимает graph через `mesh_or_ops`, а не «список рёдей» |
| VEC-R1R2-M2 | off-by-one «диапазон 223-282» | `docs/research/vector-regions-study.md:69`, `:70` | `sample_landform_fields_mesh`: 223-281 (следующая top-level def на 282) |
