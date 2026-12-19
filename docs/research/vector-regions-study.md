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
- `climate/mesh.py:106-185` (`Cell`/`Edge`/`Mesh`) — уже есть поля vector-first домена: `id`, `center_lon/lat`, `area_m2`, `neighbors`, `polygon (lon,lat)`, рёбра `a<b`, `length_m`, `shared_length_m`, `normal_azimuth_deg_a_to_b` `[И]`.
- `mesh.py:218-320` (`build_mesh`) строит **только** икосаэдрическую геосетку (freq/subdivision, red-green refine) + дуальные полигоны Вороного/барицентрические (`_cell_polygon` 480+). Это владелец геометрии сегодня `[И]`.
- `mesh.py:829-940` (`Mesh.validate`) проверяет площади≈4πR², симметрию соседей, рёбра `a<b`, неотрицательные длины/площади, bbox полигонов; полезно как база валидации произвольных доменов `[И]`.
- `mesh.py:994-1155` поиск/кэш (`cell_index/nearest_center_index/_build_spatial_index`) — для нерегулярных полигонов нужен spatial index по bbox/point-in-polygon, nearest-center fallback уже есть `[И]`.

### 2.2 FVM/решатель (прямое переиспользование)
- `climate/solver.py:44-129` рёберная геометрия/поток: `edge_geometry`, `edge_flux` (знак a→b), `gradient` (finite-volume), `divergence` (∑F_e/A_i) `[И]`.
- `solver.py:166-260` нормаль/касательная на сфере, `flux_to_velocity` (least-squares по рёбрам), `velocity_to_flux` `[И]`.
- `solver.py:285-420` Лапласиан по спискам рёбер, diag preconditioner, Jacobi/CG (`solve_cg`), `solve_poisson` (Neumann/discrete compatibility) `[И]`.
- `solver.py:503-640` `project_flux`/`project_velocity` — Helmholtz-проекция (бездивергентный поток), возвращает `phi`, диагностику `div_before/after`, residual `[И]`.
- Контракт `climate-mesh-contract.md:24-88,150-220` фиксирует ту же модель: дуальный граф, FVM на сфере, CG/Jacobi, `phi` вместо `psi` `[А]`.

### 2.3 Перенос по рёбрам/flux (прямое переиспользование после абстракции домена)
- `climate/wind.py:412-771` `thermal_wind_cells/mesh`: zonal mean по широтным поясам, градиент через `solver.gradient/flux_to_velocity`, геострофика+Экман, затем **бездивергентная проекция** через `solver.velocity_to_flux/project_flux/flux_to_velocity`; выход `u,v,velocity,flux,phi,...` на ячейках/рёбрах `[И]`.
- `climate/moisture.py` (`moisture_budget_mesh`, по модулю): использует `edges/edge_flux`, явный апвинд по потоку, CFL substeps, источники E−P, влагоёмкость; вход `flux` с рёбер (может прийти из WIND) `[И]`.
- `climate/ocean.py` (`ocean_circulation_mesh`): перенос/диффузия по графу рёбер+flux, береговая маска по ячейкам `[И]`.
- `climate/mesh_pipeline.py:490-1068` оркестрация стадий mesh: sampling raster→mesh, insolation/albedo/EBM/surface/wind/moisture/ocean/classify/weather; уже передаёт `flux` WIND в MOISTURE/OCEAN `[И]`.

### 2.4 Регионы/полигоны (переиспользовать идею, переписать геометрию)
- `climate/regions.py:100-210` `build_regions`: связные компоненты по `mesh.neighbors` с одинаковым `code` (BFS/DFS, порядок по min cell_id), min_cells merge, геометрия региона = список `Cell.polygon` кусочков `[И]`.
- `climate/polygons.py:186-260` `mesh_koppen_regions/mesh_biome_regions/mesh_precipitation_regions` строят MultiPolygon регионов; precipitation бьётся по полосам значений `[И]`.
- `climate/polygons.py:278-360` `_region_feature`/`mesh_categorical_collection`: **каждая ячейка региона отдаётся отдельным polygon piece** (`pieces.extend(_antimeridian_safe_pieces(poly))`), dissolve не выполняется; комментарий прямо признаёт стоимость и шов antimeridian `[И]`.
- Известный факт задачи: koppen = 10 features, но 12022 polygons / 155848 points / ~3MB — подтверждает, что «одна feature = много кусочков ячеек» `[И/задача]`.

### 2.5 Якоря рельефа (источник будущих доменов)
- `field.py:1-120,565-922` строит непрерывное поле высот по плитам/шуму/границам; выход — raster-like grid высот (`build_field`) плюс `contGrid`/labels; тектоническая кинематика плит здесь — **генератор рельефа**, не климатическая транспортная симуляция `[И]`. Для vector-first климата это входная геометрия/высота, а не то, что надо симулировать во времени.
- `hydro.py:45-191` `ocean_mask` (крупнейшая связная область ниже уровня моря), `priority_flood` (уровень затопления/перелив), `find_lakes` — даёт берег/воду/бассейны/озёра как смысловые маски `[И]`.
- `isobands.py:26-123` строит пояса высот как полигоны marching-squares из raster height (`build_bands`), с `fine_levels` для уровня моря и clip по широте `[И]`.
- `vector.py` (существует) содержит сегментацию/сборку полигонов уровня для isobands `[И]`.
- `sampling.py:70-206,335-590` переносит raster height/water/lat/lon на центры mesh-ячеек (`sample_inputs`); обратная проверка `inverse_check/conservation_report` `[И]`.

### 2.6 Landforms-контракт процесса
- `docs/plans/landforms-design.md:96-140,196-235` фиксирует целевую нормализацию: `topography.height_m/slope/landform_class/landform_id` на grid+mesh, landforms как отдельные сущности/модули, wind/moisture читают height/slope/class а не ad-hoc формы `[А/Г]`.

## 3. Ограничения и где «сетка владеет смыслом»

| Узел | Сейчас | Ограничение для vector-first |
|---|---|---|
| Генератор доменов | `build_mesh` = икосаэдр/hex-dual + refine по raster score (`mesh.py:218+`, `mesh_pipeline.py:110-220`) | Геометрия домена задана тесселяцией, не рельефом/берегом/бассейном `[И]` |
| Смысл региона | `regions.build_regions` = связные компоненты mesh-ячеек одинакового кода (`regions.py:100+`) | «Регион» = агрегат тесселяции, а не физико-географический полигон `[И]` |
| Экспорт полигонов | `polygons.py` собирает region pieces из `Cell.polygon` без dissolve (`polygons.py:278-360`) | Швы внутренних ячеек → раздувание (12022 polygons/155848 points) `[И/задача]` |
| Входы климата | `sampling.sample_inputs` берёт raster height/water и сэмплит в mesh centers (`mesh_pipeline.py:604-617`) | Raster — обязательный посредник; нет прямого пути «рельеф-полигоны → домены» `[И]` |
| Zonal mean | `wind._effective_belts`/zonal bins по широте (`wind.py:440-520`, `mesh_pipeline.py:222-260`) | Широтные пояса — географическая сетка по широте; допустимо как климатическая агрегация, но не как владелец домена `[И]` |
| CFL/стоимость | MOISTURE CFL зависит от min cell size (`moisture.py`, mesh_pipeline диагностирует) | Мелкие рельеф-ячейки/узкие полигоны могут потребовать substeps/лимитов упрощения `[И]` |
| Сферическая геометрия | `shared_length_m`/нормали/площади в mesh/solver (`mesh.py`, `solver.py`) | Для произвольных полигонов нужны устойчивые spherical area/length/intersection/boundary orientation `[?]` |
| Antimeridian/полюса | есть `antimeridian_safe_pieces` для экспортных polygons (`polygons.py`) | Для доменов-якорей тоже нужен канон разреза/нормализации `[И]` |
| Тектоника | `field.py` использует plates/motion для генерации рельефа | Нельзя переносить как «симуляцию» в климат; использовать только итоговую геометрию/высоту `[И/ограничение]` |

## 4. Что означает «FVM по произвольным доменам» здесь

Минимальный инвариант домена (для solver/transfer):
- домен `i`: `area_m2 > 0`, representative point/centroid (lat/lon, xyz), скалярные/векторные состояния `[Г]`.
- интерфейс `e` между `a,b`: `shared_length_m >= 0`, `length_m` (distance between representatives), ориентированная нормаль/знак потока a→b `[И: Edge/solver]`.
- граф соседства: симметричный, без self-loops `[И: mesh.validate]`.
- консервативный flux-form: `dX_i/dt = (1/A_i) * Σ_e sign(i,e)*F_e + sources_i` (уже реализовано в solver/divergence/gradient) `[И]`.

Следствие: можно заменить «ячейка геосетки» на «рельеф-полигон» **без замены математики FVM**, если построить корректные area/edge/neighborhood.

## 5. Риск несоответствия текущим контрактам

- `climate-mesh-contract.md` жёстко задаёт `strategy=icosphere-hex-dual`, `freq/refine_levels`, `build_mesh` и схему `planet.climate-mesh/1` `[А]`. Vector-first домены не помещаются в этот контракт как «тот же mesh» без версии/адаптера.
- `climate-map-format.md` уже допускает `mesh` и grid compatibility slices `[А]`; но vector-regions потребуют явного источника доменов и семантики `region polygon = anchor geometry`, не «кусочки mesh-ячеек».
- Любая правка контрактов — cross-scope; в VEC-0 не делаем `[А/процесс]`.

## 6. Вывод исследования

Переиспользовать напрямую: `solver.py` FVM/CG/Helmholtz, transfer-ядра moisture/ocean/wind по edge flux, диагностики, sampling/inverse-check паттерн, antimeridian-safe export утилиты. Заменить/надстроить: генератор доменов (relief anchors → polygons), ownership региона (домен=полигон, dissolve), контракт-адаптер `vector-regions` поверх/рядом с mesh, pipeline wiring.
