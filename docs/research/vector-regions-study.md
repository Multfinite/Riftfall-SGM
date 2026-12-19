---
id: research.vector-regions-study
title: "Исследование: vector-first климат по произвольным рельеф-полигонам (VEC-0)"
type: research
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-19"
question: "Что в текущем planet-gen уже является векторным/FVM и что мешает перейти от регулярных сеток/сот к произвольным полигонам, якоренным рельефом суши/океана?"
reader: "ПУО/КУО/КВУ, исполнители V1-V4, владелец"
source: "tools/planet-gen/planetgen/climate/mesh.py [И]; solver.py [И]; regions.py [И]; polygons.py [И]; wind.py/moisture.py/ocean.py [И]; sampling.py [И]; field.py/hydro.py/isobands.py/vector.py [И]; docs/contracts/climate-mesh-contract.md [А]; docs/contracts/climate-map-format.md [А]; docs/plans/landforms-design.md [А/проект]"
---

# VEC-0 исследование: vector-first климат

Метки: `[А]` контракт/док-решение, `[И]` факт кода, `[Г]` проектное предложение, `[?]` открытый вопрос.

## 1. Постановка владельца (норматив для VEC-0)

[Г/задача] Расчёт климата ведётся **не по регулярным сеткам/сотам**, а по **произвольным векторным полигонам**. Якоря полигонов — **рельеф суши и океана**: берег/вода, высотные пояса, хребты/бассейны/шельф как геометрия. **Без тектонической симуляции** (нет движения плит/генерации новых плит). Mesh/grid не удаляются, но перестают быть владельцами семантики.

Честная формулировка (обязательна для документов): «без регулярной сетки/сот» НЕ означает «без геометрической дискретизации». Консервативный перенос тепла/влаги/импульса/течений численно интегрируется как **FVM по произвольным доменам**: у каждого домена есть площадь, граница/соседи, нормальный поток через общую границу. Это vector-first дискретизация; регулярный lat/lon grid и геосеточный mesh — частные/адаптерные случаи `[Г]`.

## 2. Что уже есть (переиспользуемое)

### 2.1 Геометрия/граф меша (частично переиспользуется)
- `climate/mesh.py:61` (`Cell`), `:86` (`Edge`), `:102` (`Mesh`) — поля vector-first домена: `id`, `center_lon/lat`, `area_m2`, `neighbors`, `polygon (lon,lat)`; рёбра: `a<b`, `length_m`, `shared_length_m` `[И]`. Поля `normal_azimuth_deg_a_to_b`, `centroid_lon/lat`, `representative_xyz`, `kind`, `elevation_*`, `landform_class` в `Cell`/`Edge` отсутствуют (TO-BE V1).
- `climate/mesh.py:1136` (`build_mesh`) строит **только** икосаэдрическую геосетку (freq/subdivision, red-green refine) + дуальные полигоны Вороного/барицентрические (`Cell.polygon`, сериализация `_polygon_to_json`, `climate/mesh.py:1340`). Это владелец геометрии сегодня `[И]`.
- `climate/mesh.py:325` (`Mesh.validate`) проверяет площади (AREA_REL_TOL=1e-9, Σarea=4πR²), симметрию соседей, рёбра `a<b`, `length_m>0`/`shared_length_m>0` (строго >0), валидность полигонов; полезно как база валидации произвольных доменов `[И]`.
- `climate/mesh.py:148` (`cell_index`), `:181` (`nearest_center_index`), `:1404` (`_build_lookup_index`) — поиск/кэш; для нерегулярных полигонов нужен spatial index по bbox/point-in-polygon, nearest-center fallback уже есть `[И]`.

### 2.2 FVM/решатель (прямое переиспользование)
- `climate/solver.py:278` (`divergence`), `:290` (`edge_difference`), `:299` (`edge_gradient`), `:308` (`gradient`), `:322` (`weighted_laplacian`, алиас `laplacian` `:342`), `:381` (`poisson_solve`), `:517` (`project_flux`), `:578` (`_edge_geometry`), `:602` (`velocity_to_flux`), `:638` (`flux_to_velocity`), `:686` (`project_velocity`). `project_flux` возвращает flux/phi и диагностику residual/iterations, но не `div_before/after` (они собираются в wind) `[И]`.
- `solver.py:602` `velocity_to_flux`, `:638` `flux_to_velocity` (least-squares по рёбрам), `_edge_geometry` `:578` даёт нормаль/касательную на сфере `[И]`.
- `solver.py:322` (`weighted_laplacian`), `:381` (`poisson_solve`): Лапласиан на графе рёбер через mesh/ops-интерфейс; preconditioner `"jacobi"` (по умолчанию, `solver.py:393`) или `"none"`; собственный CG на numpy без scipy (`solver.py:5`, `:345`) `[И]`.
- `solver.py:517` `project_flux` / `:686` `project_velocity` — Helmholtz-проекция (бездивергентный поток), возвращает `phi` и диагностику residual/iterations `[И]`.
- `climate-mesh-contract.md`: `## 0` (строка 16), `## 1` (36), `## 2` (101), `## 3` (154); §0-§1 = 16-100, §3 = 154-280 (топ-уровневого §2.3 нет; подраздел `### 2.3` есть на 143). Фиксирует дуальный граф, FVM на сфере, CG/Jacobi. Утверждение «`phi` вместо `psi`» в контракте не содержится (LF-TD/E: phi — Helmholtz-потенциал в solver/wind; psi на mesh не вычисляется).

### 2.3 Перенос по рёбрам/flux (прямое переиспользование после абстракции домена)
- `climate/wind.py:483` `zonal_mean_cells`, `:587` `apply_terrain_flow_mesh`, `:736` `_mesh_wind_core`, `:914` `thermal_wind_cells`, `:984` `thermal_wind_mesh`: zonal mean по широтным поясам, градиент через `solver.gradient/flux_to_velocity`, геострофика+Экман, затем **бездивергентная проекция** через `solver.velocity_to_flux/project_flux/flux_to_velocity`; выход `u,v,velocity,flux,phi,...` на ячейках/рёбрах `[И]`.
- `climate/moisture.py` (`moisture_budget_mesh`): использует per-edge flux (массив `(E,)`, знак «от a к b»), явный апвинд по потоку, CFL substeps, источники E−P, влагоёмкость; вход `flux` с рёбер (может прийти из WIND) `[И]`.
- `climate/ocean.py` (`ocean_circulation_mesh`): перенос/диффузия по графу рёбер+flux, береговая маска по ячейкам `[И]`.
- `climate/mesh_pipeline.py:483` (`run_pipeline_mesh`, 483-1411) оркестрация стадий mesh: sampling raster→mesh, insolation/albedo/EBM/surface/wind/moisture/ocean/classify/weather; уже передаёт `flux` WIND в MOISTURE/OCEAN `[И]`.

### 2.4 Регионы/полигоны (переиспользовать идею, переписать геометрию)
- `climate/regions.py:217` `build_regions`: связные компоненты по `mesh.neighbors` с одинаковым `code` (BFS/DFS, порядок по min cell_id), min_cells merge, геометрия региона = список `Cell.polygon` кусочков `[И]`.
- `climate/polygons.py:82` `categorical_collection`, `:138` `banded_collection`, `:267` `_precip_band_step`, `:291` `mesh_regions_collection` строят MultiPolygon регионов; precipitation бьётся по полосам значений `[И]`.
- `climate/polygons.py:291` `mesh_regions_collection`: **каждая ячейка региона отдаётся отдельным polygon piece** (`pieces.extend(_antimeridian_safe_pieces(poly))`), dissolve не выполняется; комментарий прямо признаёт стоимость и шов antimeridian `[И]`.
- Известный факт задачи/lead-зонд 2026-12-20: koppen = 10 features, biomes = 12, precip = 8; 12022 polygons (rings) / 155848 points / ~3MB из `Q:/Temp/Multfinite/riftfall_export_1440_orbit_ice/maps/climate/{koppen,biomes,precipitation-annual}.geojson`; отдельный koppen: 5 features / 63 rings / 779 points из `Q:/Temp/Multfinite/climate-cli-full-29i94sdq/planet/maps/climate/koppen.geojson` — подтверждает, что «одна feature = много кусочков ячеек» `[И/задача/зонд]`.

### 2.5 Якоря рельефа (источник будущих доменов)
- `field.py:565` `build_field` (565-903) строит непрерывное поле высот по плитам/шуму/границам; выход — raster-like grid высот плюс `contGrid`/labels; тектоническая кинематика плит здесь — **генератор рельефа**, не климатическая транспортная симуляция `[И]`. Для vector-first климата это входная геометрия/высота, а не то, что надо симулировать во времени.
- `hydro.py:49` `ocean_mask`, `:84` `priority_flood`, `:117` `find_lakes` (117-192) — даёт берег/воду/бассейны/озёра как смысловые маски `[И]`.
- `isobands.py:26` `build_bands` (26-79) строит пояса высот как полигоны marching-squares из raster height, с `fine_levels` для уровня моря и clip по широте `[И]`.
- `vector.py` (существует) содержит сегментацию/сборку полигонов уровня для isobands `[И]`.
- `climate/sampling.py:545` (`sample_inputs`, 545-591), `:592` (`inverse_check`, 592-725), `:765` (`conservation_report`) переносят raster height/water/lat/lon на центры mesh-ячеек; обратная проверка `inverse_check/conservation_report` `[И]`.

### 2.6 Landforms-контракт процесса
- `docs/plans/landforms-design.md`: `## 4` (строка 88), `### 4.1` (90), `### 4.2` (103), `### 4.3` (107), `## 5` (113), `## 6` (132), `## 7` (140), `## 8` (147), `## 9` (162), `## 10` (179), `## 11` (190), `## 12` (196), `## 13` (204) фиксирует целевую нормализацию: `topography.height_m/slope/landform_class/landform_id` на grid+mesh, landforms как отдельные сущности/модули, wind/moisture читают height/slope/class а не ad-hoc формы `[А/Г]`.

## 3. Ограничения и где «сетка владеет смыслом»

| Узел | Сейчас | Ограничение для vector-first |
|---|---|---|
| Генератор доменов | `build_mesh` = икосаэдр/hex-dual + refine по raster score (`climate/mesh.py:1136`, `climate/mesh_pipeline.py:78`, `:111`, `:129`, диапазон 78-222) | Геометрия домена задана тесселяцией, не рельефом/берегом/бассейном `[И]` |
| Смысл региона | `regions.build_regions` = связные компоненты mesh-ячеек одинакового кода (`regions.py:217`) | «Регион» = агрегат тесселяции, а не физико-географический полигон `[И]` |
| Экспорт полигонов | `polygons.py` собирает region pieces из `Cell.polygon` без dissolve (`polygons.py:291-406`) | Швы внутренних ячеек → раздувание (12022 polygons/155848 points, lead-зонд 2026-12-20) `[И/зонд]` |
| Входы климата | `sampling.sample_inputs` берёт raster height/water и сэмплит в mesh centers (`climate/sampling.py:545-591`, `climate/mesh_pipeline.py:223`, диапазон 223-281) | Raster — обязательный посредник; нет прямого пути «рельеф-полигоны → домены» `[И]` |
| Zonal mean | `mesh_pipeline._effective_belts` (`climate/mesh_pipeline.py:310`); wind-функции начинаются с `climate/wind.py:483` (`zonal_mean_cells`); mesh_pipeline sampling helper `climate/mesh_pipeline.py:223` (223-281) | Широтные пояса — географическая сетка по широте; допустимо как климатическая агрегация, но не как владелец домена `[И]` |
| CFL/стоимость | MOISTURE CFL зависит от min cell size (`moisture.py`, mesh_pipeline диагностирует) | Мелкие рельеф-ячейки/узкие полигоны могут потребовать substeps/лимитов упрощения `[И]` |
| Сферическая геометрия | `shared_length_m`/нормали/площади в mesh/solver (`mesh.py`, `solver.py`) | Для произвольных полигонов нужны устойчивые spherical area/length/intersection/boundary orientation `[?]` |
| Antimeridian/полюса | есть `_antimeridian_safe_pieces` для экспортных polygons (`climate/polygons.py:243`) | Для доменов-якорей тоже нужен канон разреза/нормализации `[И]` |
| Тектоника | `field.py` использует plates/motion для генерации рельефа | Нельзя переносить как «симуляцию» в климат; использовать только итоговую геометрию/высоту `[И/ограничение]` |

## 4. Что означает «FVM по произвольным доменам» здесь

Минимальный инвариант домена (для solver/transfer):
- домен `i`: `area_m2 > 0`, representative point/centroid (lat/lon, xyz), скалярные/векторные состояния `[Г]`.
- интерфейс `e` между `a,b`: `shared_length_m >= 0`, `length_m` (distance between representatives), ориентированная нормаль/знак потока a→b `[И: Edge/solver]`.
- граф соседства: симметричный, без self-loops `[И: mesh.validate]`.
- консервативный flux-form: `dX_i/dt = (1/A_i) * Σ_e sign(i,e)*F_e + sources_i` (уже реализовано в solver/divergence/gradient) `[И]`.

Следствие: можно заменить «ячейка геосетки» на «рельеф-полигон» **без замены математики FVM**, если построить корректные area/edge/neighborhood.

## 5. Риск несоответствия текущим контрактам

- `climate-mesh-contract.md` жёстко задаёт `strategy=icosphere-hex-dual (GRID_STRATEGY=icosahedral_geodesic, mesh.py:38)`, `freq/refine_levels`, `build_mesh` и схему `planet.climate-mesh/1` `[А]`. Vector-first домены не помещаются в этот контракт как «тот же mesh» без версии/адаптера.
- `climate-map-format.md` уже допускает `mesh` и grid compatibility slices `[А]`; но vector-regions потребуют явного источника доменов и семантики `region polygon = anchor geometry`, не «кусочки mesh-ячеек».
- Любая правка контрактов — cross-scope; в VEC-0 не делаем `[А/процесс]`.

## 6. Вывод исследования

Переиспользовать напрямую: `solver.py` FVM/CG/Helmholtz, transfer-ядра moisture/ocean/wind по edge flux, диагностики, sampling/inverse-check паттерн, antimeridian-safe export утилиты. Заменить/надстроить: генератор доменов (relief anchors → polygons), ownership региона (домен=полигон, dissolve), контракт-адаптер `vector-regions` поверх/рядом с mesh, pipeline wiring.
