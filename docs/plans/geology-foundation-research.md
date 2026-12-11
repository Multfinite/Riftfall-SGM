---
id: plans.geology-foundation-research
title: "Исследование: фундамент геологии/гидрологии/руд/сейсмики/бассейнов и истории литосферных плит в Riftfall-SGM"
type: report
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-11"
question: "Что уже реализовано в GEN-0/SIM-0 по геологии и воде, какие разрывы по рудам/сейсмике/бассейнам/правдоподобным рекам и как заложить основу чтения истории литосферных плит без симуляции движения плит в SIM"
reader: "Разработчики GEN-0/SIM-0, координатор работ по геологии"
source: "Обзор репозитория E:/Sessions/service_sim_topology/repos/Riftfall-SGM (read-only); перечень Must/Should/Could передан лидом от владельца [?]"
---

# Исследование: геологический фундамент Riftfall-SGM

## 0. Границы и легенда

- Обзор выполнен **только чтением**; код не менялся, `approved` не выставлялся, коммиты/пуш не выполнялись.
- `[И]` — факт зафиксирован в репозитории, указан путь и строка; `[В]` — измерено/выведено из артефактов прогона или подсчётом по файлам; `[?]` — открытый вопрос или нет источника.
- Перечень requested-фич (`руда`, `сейсмика`, `бассейны`, `правдоподобные реки`, `история плит как внешний ресурс`) пришёл в задаче лида; **в `docs/` этого ранжирования нет** `[?]`. Ниже дана оценка готовности, а не утверждённая классификация Must/Should/Could; ранг каждой позиции должен подтвердить лид/владелец.
- Пути указаны от корня репозитория `Riftfall-SGM`.

## 1. Текущее состояние — что уже есть

### 1.1 GEN-0: тектоника и рельеф

| Возможность | Факт |
| --- | --- |
| Плиты как сущности | `plates.py:34-58` — dataclass `Plate`: `plate_id`, `seed_point`, `crust` (`continental|oceanic|mixed`), `pole_lat/pole_lon`, `omega_deg_my`, `cells`, `outline`, `weight`, `target_points`, `radius_deg`, `area_value`, `mean_height_m`, `age` (псевдовозраст коры 0..1). `[И]` |
| Сферическая геометрия | `build_plates` (`plates.py:84-280`) строит взвешенный сферический Вороной, площади с весом `cos(lat)`, опциональные полярные шапки; число плит по умолчанию 67..123 (`params.py:28-29`) — в снимке прогона 114 `[В]`. `[И]` |
| Скорости | `OMEGA_RANGE = (0.05, 0.60)` °/Myr (`plates.py:25`), переопределяется `omega_min/omega_max/omega_explicit` (`params.py:47-51`); знак — направление вращения (`plates.py:251-258`). `[И]` |
| Границы плит | `field.py:68-99` — `PlateMotion` (`v = ω × r`, мм/год) и `_boundary_kind`: `convergent` / `divergent` / `transform` с порогом 5 мм/год; `field.py:388-466` строит сетки `converge/ridge/trench/rift/transform`. `[И]` |
| Рельеф из границ | `field.py:565-903` — асимметричные пояса: субдукция даёт жёлоб + горы, коллизия — горы с двух сторон, спрединг — хребет; параметры `uplift_per_mm_yr`, `trench_depth_m`, `ridge_axis_m`, `rift_valley_m` (`params.py:111-122`). `[И]` |
| Формы рельефа | GEN-плагины `plugins/volcano.py` (конусы на суше, собственный RNG) и `plugins/plateau.py`, применяются в `field.py:1006-1008,1042-1062`. `[И]` |
| Ограничение | `ALGORITHMS.md:101-109`: нет эрозии, изостазии, термической субсиденции в коде; **«Тектоническая история — плиты статичны, реконструкций во времени нет»**. GPlates/GPML отклонён для GEN (`ALGORITHMS.md:117`). `[И]` |

### 1.2 GEN-0: гидрология

- `hydro.py` реализует полный статический конвейер: `ocean_mask` (крупнейшая связная область ниже уровня моря), `priority_flood` (уровень = седловина перелива), `find_lakes` (озеро = связная область, где уровень выше дна; поля `level/spill/bottom/depth/cells/area_cells/center`), `flow_directions` (получатель стока + площадь водосбора), `trace_rivers` (цепочки от истока до моря/озера). `[И]` `hydro.py:49-274`
- Реки не рисуются «на глаз»: порог водосбора `MIN_RIVER_AREA_KM2 = 60_000`, ширина ~ `2·√A`, глубина от ширины, максимум 4000 узлов (`hydro.py:25-37`); параметры вынесены в `PlanetParams` (`params.py:233-246`). `[И]`
- Вызов и результаты: `cli.py:238-316` (`build_water_svg`) считает озёра/реки и пишет их **только в SVG/GeoJSON и счётчики `report.water`** (`lakes`, `lakesTotal`, `rivers`, `largestLakeCells`). `[И]`
- Измерено в снимке `snapshots/seed-5eed-geojson/report.json`: `lakes=44` (крупных), `lakesTotal=9094`, `rivers=12`, `largestLakeCells=15504` `[В]`. Геометрия рек/озёр доступна в `maps/water.geojson`, плит — в `maps/plates.geojson`, полюсов — в `maps/plate-poles.geojson`, скоростей — в `maps/velocity-field.json` `[И/В]`.

### 1.3 GEN-0: климат и рельеф в переносах

- `climate/terrain_flow.py` — плагины `mountain_barrier`, `hill_slope_drag`, `depression_channeling`, `low_level_blocking`, `orographic_gwd`; используют `height_m`, `slope`, `dh_dx/dh_dy`, `lat_deg` (`terrain_flow.py:20-170`). `[И]`
- В реестре полей экспорта есть `precipitation.oro_annual` и `precipitation.ls_annual/conv_annual` (`field_export.py:95-100`) — орографическая составляющая осадков уже считается в GEN. `[И]`

### 1.4 GEN-0 → SIM-0: `planet.state/1`

- `state_export.py:40-194` (`build_t0_state`) формирует снимок `t=0`: `schema=planet.state/1`, `meta`, `grid` (nx/ny, originLon/Lat, cellDeg), слои:
  - `static`: `elevation_m` (**node-сетка `[ny+1][nx+1]`**, `nodeGrid: True`), `land_mask`, `ocean_mask`, опционально `lake_mask` (`state_export.py:145-149,192-193`);
  - `initial`: `atmosphere.surface_temp_c`, `cloud_fraction`, `precipitable_water_mm`, `wind_u/v_ms`, `ocean.sst_c`, `ocean.salinity_psu`, `cryosphere.sea_ice_fraction` (`proxy: true`), `snow_swe_m` (`proxy: true`), `hydrology.soil_moisture_m` (`proxy: true`);
  - `diagnostic`: `surface.albedo` (иногда proxy), `atmosphere.precipitation_mm_year`, `evaporation_mm_year`. `[И]`
- Запись: `state.t000000.json` + `state.latest.json`, плюс `budget-report.json` (`cli.py:969-994`, второй путь `cli.py:1143-1166`). `[И]`
- GEN-фаза плагинов явлений уже подключена: `cli.py:968-989` грузит `tools/planet-gen/phenomenon_plugins/` и пишет `provenance.phenomenonPlugins/Results`; там есть `hydrosphere_initial_state.py` (небольшой proxy для soil moisture). `[И]`
- **Контракт шире реализации:** `planet-state-contract.md:63-72` перечисляет в `static` `bathymetry_m`, `ocean_basin_id`, `lake_basin_id`, `river_network`, `area_m2`, `soil_type`, а в state-слоях SIM — `hydrology.lake_level_m`, `hydrology.river_discharge_m3s`, `groundwater_m`; в `build_t0_state` этих полей нет `[И]`. `FIELD_REGISTRY` (`field_export.py:77-168`) содержит климатические/океанические/биомные поля, но **не содержит** плит, озёр, рек, руд или сейсмики `[И]`.

### 1.5 SIM-0: runtime и плагины

- `worldsim/runtime.py:12-46` — `SimulationContext` (state, dt, t, fluxes, events, provenance, `skip()/degrade()`); `run_plugins` (`runtime.py:60-119`) — детерминированный прогон с диагностикой `applied/skipped/error`, `detect_write_conflicts`; `step_state` (`runtime.py:188-233`) ведёт `meta.history`, `provenance.budgetLedger`, `lastTick`, budget. `[И]`
- Плагины загружаются из `tools/world-sim/plugins` по умолчанию (`worldsim/__main__.py:26,83`). Состав,Relevant для геологии:
  - `lithosphere_terrain_features.py` — из `static.elevation_m` считает `diagnostic.terrain.class` (код `-1` = depression/basin, `1` = plain, `2` = hill, `3` = mountain), `slope`, `roughness`; `proxy: true`, обе фазы. `[И]`
  - `atmosphere_precipitation.py` — орографический proxy: `uplift = u·dh/dx + v·dh/dy`, множитель осадков, rain/snow split; DEPENDS_ON `atmosphere.terrain_wind`, `lithosphere.terrain_features`. `[И]`
  - `hydrosphere_soil_moisture.py` — bucket + `runoff_mm_day` proxy (без маршрутизации по сети). `[И]`
  - `hydrosphere_freshwater_balance.py` — солёность: E-P-runoff-ice proxy, `runoff_to_ocean_frac=0.35`, `melt` — placeholder. `[И]`
  - `hydrosphere_hydrothermal_vents.py` — константа `vent_wm2=0.02` на океанических ячейках; `energy_volcanic_forcing.py` — константа `geothermal_wm2=0.09` + `volcanic_pulse` (равномерное поле). `[И]`
- **Нет** SIM-плагинов seismicity/ore/river/lake/basin и нет полей с такими id ни в одном state-слое `[И/В]`.
- Дельты/хранение: `simulation-delta-storage.md` требует `planet.field/1` для рендера глобуса; `static` не должен меняться тиками, значит новые геологические static-поля задаются в t=0 и не дронляются дельтами; `initial` меняется дельтами. `[И]`

## 2. Разрывы относительно запрошенных возможностей

Ранг (Must/Should/Could) в репозитории не зафиксирован `[?]`; таблица даёт готовность и предлагаемый приоритет как рабочую гипотезу.

| Запрос | Есть сейчас | Разрыв | Готовность/ранг (гипотеза) |
| --- | --- | --- | --- |
| **Бассейны (океан/озёра/впадины)** | `ocean_basin_id`, `lake_basin_id` в контракте (`planet-state-contract.md:65`); `find_lakes` возвращает cells/level/spill/bottom; SIM diagnostics `terrain.class=-1` | Ни одного basin-id не экспортируется в state; нет карты номеров бассейнов, нет связывания озеро→перелив→океан, нет семантики «бассейн» как сущности. `lake_mask` опционален | Must для связности данных; **0/3** `[И/?]` |
| **Правдоподобные реки** | GEN: `flow_directions` + `trace_rivers`, ширина/глубина по водосбору; SIM: `runoff_mm_day` proxy | Речная сеть не попадает в `planet.state/1`; нет `river_network`, `river_discharge_m3s`, нет маршрутизации стока по сети; `lake_level_m` отсутствует. Правдоподобие есть только в SVG/ GeoJSON | Must/Should; геометрия **есть**, SIM-интеграция **отсутствует** `[И/?]` |
| **Сейсмика** | Статическая классификация границ в `field.py:83-99` (convergent/divergent/transform + скорость сближения) внутри GEN, **не экспортируется** | Нет поля границ/скорости в state, нет событий, магнитуд, частотности, зон hazard, нет SIM-плагина; `ctx.events` в runtime есть, но не наполняется геологией | Should; **0/3** `[И/?]` |
| **Руды/минералы** | Косвенные bases: `crust`, `age` плит, proximity к границам (в GEN), hydro-vent и volcanic heat proxy в SIM (равномерные) | Нет сущности «месторождение», рудных полей, типов/единиц, связей с тектоникой/вулканизмом; нет проверяемых критериев | Could; **0/3** `[И/?]` |
| **История литосферных плит (внешний ресурс)** | `Plate` хранит Euler-полюс и `omega_deg_my`; форматы `plates.geojson`/`plate-poles.geojson`/`velocity-field.json` в прогоне | Нет импортера внешних данных, нет временных срезов/rotation model, нет привязки к t;文档 прямо фиксирует «плиты статичны, реконструкций нет» | Should как **читаемый внешний источник**; без симуляции движения плит в SIM `[И]` |

Итог `[В]`: по запрошенным фичам реализована только **геометрия** рек/озёр в GEN и **статическая** модель плит/границ в GEN; в `planet.state/1` и SIM не проходит ни одна из четырёх сущностей в явном виде.

## 3. Доступные данные и поля (что можно переиспользовать)

| Источник | Данные | Комментарий |
| --- | --- | --- |
| `state_export.py:145-166` | `static.elevation_m` (node grid), `land_mask`, `ocean_mask`, `lake_mask?`; `initial.*` климат/океан/крио/почва; `diagnostic.*` albedo/precip/evap | Единственный официальный канал GEN→SIM; именно здесь добавлять новые поля `[И]` |
| `plates.py:34-58` + `cli.py:141-157` | `plateId`, `crust`, `poleLat`, `poleLon`, `omegaDegMy`, `radiusDeg`, `meanHeightM`, `areaFraction`, контуры `outline` | В `report.json` и `maps/plates.geojson`; в снимке 114 плит `[И/В]` |
| `field.py:696-706,788-802` | сетки границ `converge/ridge/trench/rift/transform`, `closing_grid` (скорость сближения), `labels`, `contGrid` (в `extras`) | Считаются в GEN, но в state не экспортируются — готовый фундамент для seismic/ore proxy `[И]` |
| `hydro.py:84-274` | `fill`, `lakes[]` (level/spill/bottom/depth/cells/center), `receiver`, `area`, `rivers[]` (nodes) | Готовые структуры для будущих `lake_basin_id`, `river_network`, `lake_level_m` `[И]` |
| `field_export.py:77-168` | `relief.height`, `water.mask`, `precipitation.oro_annual`, климат/океан/биом, `spin.velocity` | `planet.field/1` для глобуса; новых гео-слоёв в реестре нет `[И]` |
| `worldsim/runtime.py:123-144` | `FLUX_META` и `_flux_meta`: классы water/ice/energy/other, единицы `mm/step`, `W/m^2` | Куда добавлять метаданные новых потоков (сейсмическая энергия, рудный flux и т.п.) `[И]` |
| `phenomenon-plugin-system.md:35-52,89-111` | манифест плагина `ID/SPHERE/PHASES/DEPENDS_ON/PROVIDES/READS/WRITES/PARAMETERS`, сферы, включая lithosphere | Готовый контракт для новых плагинов; конфликт WRITES запрещён `[И]` |

## 4. Основа чтения истории литосферных плит (внешний ресурс, без симуляции движения в SIM)

- Текущая модель плит — **статический снимок**: один набор Euler-полюсов и `omega_deg_my` на t=0 (`plates.py:251-258`), реконструкций нет (`ALGORITHMS.md:109`) `[И]`.
- Готовый «каркас» для импорта: `Plate.pole_lat/pole_lon/omega_deg_my` + `crust` + `age` уже имеют размерности °/Myr и тип коры; форматы `plate-poles.geojson` и `velocity-field.json` демонстрируют сериализацию `[И/В]`.
- Предлагаемый принцип (рекомендация, не факт): внешний ресурс читается как **immutable history/static dataset** с явным `t`/`age` (Мyr), источником и `inputsDigest`; SIM **не интегрирует** скорости и не двигает плиты, а только читает требуемый срез/атрибуты (например, подсказки для сейсмики/руд/бассейнов). Это сохраняет границу GEN-0 (генерация t=0) и SIM-0 (t→t+dt) из `world-split-gen-sim.md:21-27` `[И]`.
- Риск: `ALGORITHMS.md:117` отклоняет GPlates/GPML именно из-за сложности XSD/GML; любой внешний формат нужно вводить **тонким адаптером** с нормализацией в простой JSON/табличный вид, не таща схему в ядро `[И]`.
- Требуется контракт импорта (см. §7): источник, версия, единицы (`deg/Myr`), система координат, интервал действия/возраст, отображение ID внешних плит на внутренние `plate_id`, politics отказа (нет среза → `skip`/`degrade` с записью в provenance по образцу `SimulationContext.skip/degrade`). `[И/В]`

## 5. Точки интеграции GEN-0 / SIM-0

**GEN-0 (инициализация t=0):**
1. `tools/planet-gen/planetgen/state_export.py:40` (`build_t0_state`) — добавить новые static/initial/diagnostic поля с `kind/units/data/proxy` и обновить `provenance.proxy`. `[И]`
2. `tools/planet-gen/planetgen/cli.py:968-994` — после phenomenon-фазы записать новые поля в `state.t000000.json`; параметры — через `PlanetParams` (`params.py`) и `--set`. `[И]`
3. `tools/planet-gen/phenomenon_plugins/` — новые плагины фазы `generation_initial` (ore/basin/river/plate-history importer) по манифесту `phenomenon-plugin-system.md`. `[И]`
4. `tools/planet-gen/planetgen/field.py:565-903` (`extras`) и `cli.py:141-182` (`write_geojson_maps`) — источник границ/озёр/рек; `field_export.py:77-168` — реестр срезов для глобуса. `[И]`

**SIM-0 (тик t→t+dt):**
5. `tools/world-sim/plugins/` — новые плагины с `PHASES=("simulation_tick",)`; `DEPENDS_ON` на `lithosphere.terrain_features` / `atmosphere.precipitation` / `hydrosphere.soil_moisture_bucket` где нужна связность. `[И]`
6. `worldsim/runtime.py:123-144` (`FLUX_META`) и `budgets.py` — единицы и бюджетные проверки новых полей (особенно вода: `lake_level`, `river_discharge` обязаны быть в global water по `world-sim-budgets.md:51-56`). `[И]`
7. `worldsim/runtime.py:188-233` — `meta.history`, `lastTick.events`, `budgetLedger` как готовые точки для событий сейсмики и накопления диагностики. `[И]`
8. `docs/contracts/planet-state-contract.md:63-73` — расширить минимальный набор, если новые поля станут обязательными для SIM-0 (совместимое расширение без смены schema) `[И]`.

## 6. Риски и ограничения

| Риск | Суть | Митигация |
| --- | --- | --- |
| Расхождение сеток | `elevation_m` — node grid `[ny+1][nx+1]`, остальные поля — cell grid `[ny][nx]`; плагины вручную усредняют (`lithosphere_terrain_features.py:37-50`, `atmosphere_precipitation.py:58-70`) | Явно декларировать `grid/layout` каждого нового поля; unit-тест формы на `[ny][nx]`/`[ny+1][nx+1]` `[И]` |
| Статические поля vs дельты | `static` не меняется тиками; новые бассейны/сеть/руды должны попасть в t=0, иначе они не восстановятся из delta `[И]` | Экспортировать в GEN, в SIM только читать; field-slices для глобуса `[И]` |
| Профили тождества | Много полей уже помечены `proxy: true` (sea ice, snow, soil, vents, volcanic heat); легко выдать прокси за физику `[И]` | Обязательный флаг `proxy` и строка `provenance.proxy` для каждого нового поля; budget-чеки `[И]` |
| Детерминизм | GEN использует stream-RNG (`rng.create`), GEN-плагин volcano использует собственный `Random(1717)` чтобы не сдвинуть поток (`volcano.py:44`) | Новые плагины — свои RNG-потоки/seed; проверка побайтовой идемпотентности (`ALGORITHMS.md:124`) `[И]` |
| Нет внешнего адаптера | GPlates/GPML ранее отклонён; неизвестен доступный внешний ресурс по литосферной истории `[?]` | Сначала уточнить у лида конкретный ресурс/формат; adapter + `inputsDigest`, без зависимости ядра от XSD/GML `[И/?]` |
| Бюджеты воды | Контракт требует `lake_level`, `river_discharge >= 0` и отсутствия молчаливого clamp (`world-sim-budgets.md:52`), но в коде этих reservoirs нет `[И]` | Вводить новые water-поля только вместе с budget-проверкой; тест на global water closure `[И]` |
| Ранг требований | Must/Should/Could не зафиксированы в репозитории `[?]` | Подтвердить у лида/владельца до начала T2/T3; в контракте оставить явные пометки обязательности по слоям `[?]` |

## 7. Рекомендуемые артефакты и контракты (для T2/T3)

1. `docs/contracts/geology-data-contract.md` — минимальная модель данных:
   - **static**: `ocean_basin_id`, `lake_basin_id`, `lake_basin` table (`spill_m`, `bottom_m`, `outlet`), `river_network` (nodes/edges, `upstream_area_km2`, `width_m`, `depth_m`), `plate_boundary` (kind, relative_speed_mm_yr), `lithology/crust_type`, `ore_prospect` (id/type/proxy);
   - **initial/state**: `hydrology.lake_level_m`, `hydrology.river_discharge_m3s`, `groundwater_m`;
   - **diagnostic/event/history**: `seismic.event[]` (`t`, `lat/lon`, `magnitude`, `magnitudeScale`, `sourceBoundaryId`), `seismic.hazard_proxy`, `ore.enrichment_proxy`, `plate_history` срез (`tMa`, `plate_id`, `poleLat/Lon`, `omegaDegMy`, `sourceId`);
   - `units`, `enums`, `proxy`, `provenance` (generator/plugin/inputsDigest) по образцу `planet.state/1`. `[И/В]`
2. **Контракт импорта истории плит**: отдельный источник + формат (внешний, reproducibility digest), отображение ID, единицы `deg/Myr`, `tMa`/age, режимы отказа. SIM не симулирует движение плит. `[И/?]`
3. **Плагины**: `lithosphere.seismicity`, `lithosphere.ore_prospects`, `hydrosphere.river_routing`, `hydrosphere.lake_levels`, `lithosphere.plate_history_adapter` — по манифесту `phenomenon-plugin-system.md`, с `DEPENDS_ON` и уникальными `WRITES` (конфликт `"writes"` ловится `runtime.detect_write_conflicts`). `[И]`
4. **Тесты/приёмка**: схема state (`NaN/Inf` запрещены), форма grid, детерминизм GEN, SIM `no-op` не портит новые поля, budget water closure, `delta apply → field-slice` для ключевых кадров, smoke `gen→sim` (`tests/test_e2e_gen_to_sim_globe.py`). `[И]`
5. **UML/декомпозиция (T3)**: диаграмма потоков GEN→(state/1)→SIM и диаграмма сущностей geology; волны: контракт → GEN-экспорт + SIM-плагины (параллельно) → бюджет/QA → E2E. `[И/В]`

## 8. Открытые вопросы (для лида/владельца)

1. **Q1** `[?]` Точное ранжирование Must/Should/Could для руды/сейсмики/бассейнов/рек — в репозитории источника нет; рабочая гипотеза в §2.
2. **Q2** `[?]` Какой именно внешний ресурс истории плит использовать (провайдер/формат/лицензия/доступ) и нужна ли привязка к внутренним `plate_id`?
3. **Q3** `[?]` Нужен ли `bathymetry_m` и `cell_area_m2` (`area_m2`) в t=0 уже сейчас или только в целевом контракте?
4. **Q4** `[?]` Должна ли сейсмика быть событийным потоком (`ctx.events`) или статическим hazard-полем/диагностикой (влияет на delta vs field-slice)?
5. **Q5** `[?]` Достаточно ли хранить реки как `river_network` (список цепочек) или нужен растр направления стока `receiver/area` в state для SIM-маршрутизации?

---

**Проверено:** все утверждения `[И]` сверены с исходниками по указанным путям/строкам; `[В]` — по `report.json`/GeoJSON снимка `seed-5eed-geojson` и подсчёту файлов плагинов; `[?]` помечены места без источника. Код не изменялся.
