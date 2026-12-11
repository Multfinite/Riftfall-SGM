---
id: contracts.geology-data
title: "Контракт: данные геологии (plate/basin/fault/seismic/ore/drainage) и импорт внешней истории плит"
type: contract
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-11"
question: "Какой минимальный машинно-читаемый набор геологических данных хранить в planet.state/1 и как импортировать историю литосферных плит без симуляции движения плит в SIM"
reader: "Разработчики GEN-0/SIM-0 плагинов lithosphere/hydrosphere/energy, QA и визуализации"
source: "docs/contracts/planet-state-contract.md [А]; docs/contracts/simulation-delta-storage.md [А]; docs/contracts/phenomenon-plugin-system.md [А]; docs/plans/geology-foundation-research.md [И]; tools/planet-gen/planetgen/state_export.py [И]; tools/planet-gen/planetgen/plates.py [И]; tools/planet-gen/planetgen/hydro.py [И]; tools/planet-gen/planetgen/field.py [И]; tools/world-sim/worldsim/runtime.py [И]"
---

# Контракт данных геологии `planet.geology/1`

## 0. Границы и обозначения

- Этот документ — **расширение** `planet.state/1`, а не новая версия state. Новые поля и классы
  слоёв добавляются аддитивно; существующие поля `planet.state/1` не переопределяются [Г].
- **Движение литосферных плит не симулируется.** История плит читается как внешний ресурс
  (§7); SIM не интегрирует вращение/Euler-полюса и не меняет `plate_id` по тикам [А-требование задачи, Г-реализация].
- Метки provenance в тексте: `[А]` решение владельца/существующий контракт, `[И]` факт из кода
  репозитория, `[В]` вычислено/выведено автором проекта, `[Г]` гипотеза/предложение, `[?]` открытый вопрос.
  **Если у строки или поля нет явной метки, её статус — `[Г]`** (проект контракта, не утверждён).
- Статус `draft`, `authority: none`: документ не ставит `approved` и не является источником
  для изменения кода без отдельного решения владельца.
- Учтён отчёт T1 `docs/plans/geology-foundation-research.md` [И]: он подтверждает, что ни одна
  из четырёх запрошенных сущностей сейчас не попадает в `planet.state/1`, и предлагает имена
  полей, совместимые с `planet-state-contract.md` (aliases даны в §4.2/§4.3/§4.7). Ранги
  Must/Should/Could в репозитории не зафиксированы [?], таблица §3 — рабочая гипотеза.

### 0.1 Идентификаторы схем

| id | Роль | Статус |
| --- | --- | --- |
| `contracts.geology-data/0.1.0` | этот контракт | draft [В] |
| `planet.geology/1` | профиль расширения `planet.state/1` (геологические поля) | предлагаемый [Г] |
| `planet.plate-history/1` | внешний ресурс истории плит (§7) | предлагаемый [Г] |
| `planet.geology/record/1` | форма record-объектов в слоях `table/event/history` | предлагаемый [Г] |
| `planet.state/1`, `planet.state-delta/1`, `planet.field/1` | базовые контракты, не меняются | существуют [А] |

### 0.2 Пространство имён полей

| Префикс | Сфера плагина | Пример |
| --- | --- | --- |
| `lithosphere.` | `lithosphere` | `lithosphere.plate_id`, `lithosphere.basin_id` |
| `hydrosphere.` | `hydrosphere` | `hydrosphere.river_network`, `hydrosphere.lake_id` |
| `energy.` | `energy` | `energy.heat_flow_wm2`, `energy.magmatic_activity` |

Совместимость: существующие поля `hydrology.river_discharge_m3s`, `energy.volcanic_heat_wm2`
(`planet-state-contract.md`, `energy_volcanic_forcing.py`) сохраняют свои имена; новые поля не
переименовывают старые, а при необходимости указывают `aliasOf` в объекте поля [Г].

## 1. Общая модель поля (field object)

Базовый объект поля из `planet.state/1` — `{kind, units, data, ...}` [А]. Геологическое расширение
добавляет **необязательные** ключи; неизвестные ключи потребитель обязан игнорировать [Г]:

```json
{
  "kind": "scalar|vector|mask|table",
  "units": "m|Ma|mm/year|1/s|W/m2|code|1|...",
  "data": "<[ny][nx] | [record, ...]>",
  "grid": {"nx": 720, "ny": 360},
  "nodeGrid": false,
  "proxy": false,
  "source": "generated|imported|derived",
  "producer": "lithosphere.plates@0.1.0",
  "paramsDigest": "sha256:...",
  "epoch": "0x5eed@c1",
  "recordSchema": "planet.geology/record/1",
  "appendOnly": false,
  "legend": {"-1": "depression/basin", "1": "plain"}
}
```

Правила:

1. `units` обязателен у всех полей, включая `table` (для таблиц номинально `"1"`) [А]。
2. `kind` ограничен множеством `scalar|vector|mask|table` — новый kind не вводится; `event`/`history` — тоже `table` с `recordSchema` [Г].
3. `proxy: true` обязателен, если поле вычислено из других полей или задано внешним приближением;
   происхождение поясняется в `provenance.proxy` [А-практика `state_export.py`, И].
4. `source` обязателен для всех геологических полей: `generated` (GEN), `imported` (внешний ресурс §7),
   `derived` (SIM-плагин из state). `imported` требует ссылку §7.3 [Г].
5. `NaN/Inf` запрещены в `static`/`initial`; у `diagnostic` ошибка фиксируется отдельно [А].
6. Для `table`record'ы immutable по `recordId`;Changes — только добавление/замена целого record по id [Г].

## 2. Слои

| Класс | Изменяемость | Кто пишет | Delta | field-slice | Обязателен SIM |
| --- | --- | --- | --- | --- | --- |
| `static` | не меняется тиком | GEN / импорт §7 | `set` при импорте, иначе не пишется | да (растеризация) | да |
| `initial` | меняется state-плагинами | GEN (t=0) → SIM | `sparse`/`obj`/`set` | да | да |
| `diagnostic` | пересчитывается | SIM/GEN | обычно не хранится | да | нет |
| `event` | **append-only** | SIM event bus | добавление record |нет (не 2D-поле)| да для сейсмики |
| `history` | **append-only** | GEN (bake)/импорт (§7) | добавление record/кадра | нет | да как справочник |

Совместимость: `event`/`history` — новые ключи внутри `layers`; старый ридер, который знает только
`static/initial/diagnostic`, обязан их проигнорировать. Требуется явное подтверждение владельца, что
это совместимое расширение `planet.state/1`, а не переход на `planet.state/2` [?] (§10 Q1).
`planet.state-delta/1` в части `layers` должен быть расширен на два новых класса [?] (§10 Q2).

### 2.1 Минимальный снимок с расширением

```json
{
  "schema": "planet.state/1",
  "meta": {"t": 0, "dtSeconds": 86400, "producer": "planetgen"},
  "grid": {"nx": 720, "ny": 360, "originLon": -180.0, "originLat": 90.0},
  "layers": {
    "static": {
      "lithosphere.plate_id": {"kind":"mask","units":"code","source":"generated","proxy":false,"data":[[0]]},
      "lithosphere.plates": {"kind":"table","units":"1","source":"generated","recordSchema":"planet.geology/record/1","data":[]}
    },
    "initial": {
      "energy.heat_flow_wm2": {"kind":"scalar","units":"W/m2","source":"derived","proxy":true,"data":[[0.09]]}
    },
    "diagnostic": {
      "lithosphere.seismic_potential": {"kind":"mask","units":"code","source":"derived","proxy":true,"data":[[0]]}
    },
    "event": {
      "lithosphere.seismic_event": {"kind":"table","units":"1","source":"derived","appendOnly":true,"data":[]}
    },
    "history": {
      "lithosphere.plate_history_ref": {"kind":"table","units":"1","source":"imported","appendOnly":true,"data":[]}
    }
  },
  "provenance": {"externalRefs": []}
}
```

## 3. Приоритеты Must / Should / Could

Tier пишется в объекте поля как `"tier": "must|should|could"` [Г]. Таблица покрытия:

| Подсистема | Must | Should | Could |
| --- | --- | --- | --- |
| Плиты/террейны | `plate_id`, `crust_type`, `crust_age_ma` | `terrane_id`, `craton_province_id` | полная таксономия террейнов, аккреционная история |
| Границы/деформации | `boundary_type`, `strain_rate` (скаляр) | тензор `strain_rate_s1/s2/azimuth` | локальные зоны деформации, мигрирующие границы |
| Бассейны | `basin_id`, `basin_type`, `subsidence_rate_mm_yr`, `sediment_thickness_m` | фазы погружения, stratigraphic column | 3D геометрия бассейна, тектоническая реконструкция |
| Разломы/зоны трещин | `fault_id`, `fault_type`, `slip_rate_mm_yr` | `fracture_zone_id`, `fault_segment` | сейсмически активные сегменты с историей |
| Сейсмика | `seismic_potential`, `seismic_event` (id/t/тип/магнитуда) | каталог событий, `focal_mechanism_proxy` | ground-motion proxy, сценарии цунами |
| Тепловой поток/магматизм | `energy.heat_flow_wm2` (прокси) | `magmatic_province_id`, `magmatic_activity`, событие извержения | детальная геохимия/временные ряды магматизма |
| Осадки/литология | `lithology_class` (грубый класс) | `sediment_class`, `sediment_env`, мощность по слоям | полная стратиграфия, литофации |
| Руда | `ore_class` (barren/low/moderate/high) | `ore_deposit_class`, `ore_confidence` | минеральные ассоциации, рудные модели |
| Дренаж/реки | `river_network` (id/узлы/водосбор), `lake_id`, `river_width_m` | `river_discharge_m3s`, `river_depth_m`, `catchment_id` | эволюция сети/авпульсия, палеодренаж |
| История плит (импорт) | `provenance.externalRefs` + один кадр/refs | multiframe timeline, интерполяция [Г] | read-at-sim через адаптер, палео-пересчёт |

Все перечисленные в задаче темы покрыты минимум одним уровнем; детальная точность — на усмотрение
решения владельца [Г].

## 4. Поля и записи

### 4.1 Тектонический каркас (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Источник/комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.plate_id` | must | static | mask | code `1..N`, `0=unassigned` | false | id из `Plate.plate_id`, `plates.geojson` [И] |
| `lithosphere.crust_type` | must | static | mask | `oceanic|continental|mixed` | false | `Plate.crust`, `CRUST_TYPES` [И] |
| `lithosphere.crust_age_ma` | must | static | scalar | `Ma`, `>=0` | true | `Plate.age` — псевдовозраст 0..1 [И]; перевод в Ma — [Г], Q3 |
| `lithosphere.terrane_id` | should | static | mask | code `1..M` | true | террейн — тектонический блок внутри/между плитами [Г] |
| `lithosphere.craton_province_id` | should | static | mask | code `1..K` | true | кратон/провинция континентальной коры [Г] |
| `lithosphere.boundary_id` | must | static/table | table | code | false | сегмент границы, ссылается на 2 plate_id [Г] |
| `lithosphere.boundary_type` | must | diagnostic | mask | enum §5.1 | true | тип границы [Г] |
| `lithosphere.strain_rate` | must | diagnostic | scalar | `1/s`, `>=0` | true | скалярная интенсивность [Г] |
| `lithosphere.strain_rate_s1`, `lithosphere.strain_rate_s2` | should | diagnostic | scalar | `1/s` | true | главные компоненты [Г] |
| `lithosphere.strain_rate_azimuth_deg` | should | diagnostic | scalar | `deg`, `[0,180)` | true | ориентация s1 [Г] |

Record границы:

```json
{
  "recordId": "boundary:17", "recordSchema": "planet.geology/record/1", "type": "boundary",
  "plateA": 4, "plateB": 9,
  "boundaryType": "convergent",
  "lengthKm": 0.0,
  "strainRatePerS": 0.0,
  "slipRateMmYr": 0.0,
  "proxy": true, "source": "generated", "producer": "lithosphere.boundaries@0.1.0"
}
```

Готовый фундамент [И] `field.py:68-99,388-466` (`geology-foundation-research.md` §3): `PlateMotion`
(`v = ω × r`), `_boundary_kind` (`convergent|divergent|transform`, порог 5 мм/год), сетки
`converge/ridge/trench/rift/transform` и `closing_grid` (скорость сближения). GEN их считает, но
в state не экспортирует; именно отсюда берутся `boundary_type`/`strain_rate` [И/Г]. Таксономия §5.2
расширяет три существующих класса [Г].

### 4.2 Бассейны и разломы (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.basin_id` | must | static | mask | code `1..B` | false | id бассейна; alias `ocean_basin_id`/`lake_basin_id` из `planet-state-contract.md` [А/И/Г] |
| `lithosphere.basin_type` | must | static | mask | enum §5.8 | true | `rift|foreland|intracratonic|flexural|...` [Г] |
| `lithosphere.lake_basin` | must | static/table | table | record ниже | false | alias-структура T1: `spill_m`, `bottom_m`, `outlet` [И/Г] |
| `lithosphere.basin_subsidence_rate_mm_yr` | must | initial | scalar | `mm/year` | true | текущая скорость погружения [Г] |
| `lithosphere.sediment_thickness_m` | must | initial | scalar | `m`, `>=0` | true | мощность осадков [Г] |
| `lithosphere.fault_id` | must | static | mask | code `1..F` | false | id разлома [Г] |
| `lithosphere.fault_type` | must | static | mask | enum §5.3 | true | [Г] |
| `lithosphere.fault_slip_rate_mm_yr` | must | initial | scalar | `mm/year`, знак по кинематике | true | [Г] |
| `lithosphere.fracture_zone_id` | should | static | mask | code | true | зона трещин без смещения [Г] |
| `lithosphere.terrain.class` | should | diagnostic | mask | `-1|1|2|3` | true | уже существует [И] `lithosphere_terrain_features.py` |

Record бассейна/разлома:

```json
{
  "recordId": "basin:3", "recordSchema": "planet.geology/record/1", "type": "basin",
  "basinType": "rift", "areaKm2": 0.0,
  "subsidenceMmYr": 0.0, "sedimentThicknessM": 0.0,
  "center": {"lon": 0.0, "lat": 0.0},
  "proxy": true, "source": "generated", "producer": "lithosphere.basins@0.1.0"
}
```

### 4.3 Сейсмика (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.seismic_potential` | must | diagnostic | mask | enum §5.4 | true | класс потенциальной сейсмичности; alias `seismic.hazard_proxy` [И/Г] |
| `lithosphere.seismic_probability` | should | diagnostic | scalar | `[0,1]` | true | шаг-вероятность события [Г] |
| `lithosphere.seismic_event` | must | event | table | record §4.3 | true | append-only журнал; alias `seismic.event[]` [И/Г] |
| `lithosphere.focal_mechanism_proxy` | should | event | table | `strike|dip|rake` (deg) | true | [Г] |
| `lithosphere.ground_motion_proxy` | could | diagnostic | scalar | proxy units | true | [Г] |

Record события (общий формат для `seismic_event`, магматизма и наводнений):

```json
{
  "recordId": "seismic:t00086400:0001", "recordSchema": "planet.geology/record/1",
  "type": "earthquake", "t": 86400, "dtSeconds": 86400,
  "eventType": "earthquake", "magnitudeMw": 0.0,
  "location": {"i": 0, "j": 0, "lon": 0.0, "lat": 0.0},
  "faultId": 0, "boundaryId": 0, "energyJ": 0.0,
  "proxy": true, "source": "derived", "producer": "lithosphere.seismicity@0.1.0"
}
```

Связь с runtime: `ctx.events` уже собирается в `provenance.lastTick.events` [И]
(`worldsim/runtime.py`). Каноническим хранилищем считается `layers.event`, а запись в
`provenance.lastTick.events` — зеркало для совместимости [Г]; дублирование не должно расходиться [?] Q4.

### 4.4 Тепловой поток и магматизм (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `energy.heat_flow_wm2` | must | initial/diagnostic | scalar | `W/m2`, `>=0` | true | базовый geothermal ~0.09 Вт/м² [И] `energy_volcanic_forcing.py` |
| `energy.volcanic_heat_wm2` | should | diagnostic | scalar | `W/m2` | true | уже существует [И] |
| `lithosphere.magmatic_province_id` | should | static | mask | code | true | [Г] |
| `lithosphere.magmatic_activity` | should | initial | scalar | `[0,1]` | true | [Г] |
| `lithosphere.magmatic_event` | should | event | table | record §4.3 | true | [Г] |

### 4.5 Осадки и литология (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.lithology_class` | must | static | mask | enum §5.5 | true | грубый класс [Г] |
| `lithosphere.sediment_class` | should | static | mask | enum §5.5 | true | [Г] |
| `lithosphere.sediment_env` | should | diagnostic | mask | `marine|lacustrine|fluvial|aeolian|glacial` | true | [Г] |
| `lithosphere.stratigraphic_unit_id` | could | static/table | table | code | true | [Г] |

### 4.6 Руда (Must/Should/Could)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.ore_class` | must | diagnostic | mask | enum §5.6 | true | потенциальная рудоносность по классу [Г] |
| `lithosphere.ore_potential` | must | diagnostic | scalar | `[0,1]` | true | оценка; alias `ore.enrichment_proxy` [И/Г] |
| `lithosphere.ore_deposit_class` | should | diagnostic | mask | `magmatic|sedex|skarn|porphyry|placer|evaporite` | true | [Г] |
| `lithosphere.ore_confidence` | should | diagnostic | scalar | `[0,1]` | true | [Г] |
| `lithosphere.mineral_assemblage` | could | table | table | record | true | [Г] |

Входные прокси для руды (все уже в контракте): `lithology_class`, `heat_flow_wm2`,
`fault_id`, `boundary_type`, `sediment_thickness_m`, `magmatic_activity` [Г]. Пороги классов — Q5.

### 4.7 Дренаж и речная сеть (Must/Should)

Базируется на существующей модели `hydro.py`: priority-flood → озёра → направления стока →
цепочки рек [И]. Сохранять физический порядок расчёта обязательно [И].

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `hydrosphere.river_network` | must | static/table | table | record ниже | false | id, узлы, водосбор [И/Г] |
| `hydrosphere.river_mask` | must | static | mask | code `0/1` | false | растеризованная сеть [И] |
| `hydrosphere.river_width_m` | must | static | scalar | `m`, `>=0` | true | `w≈2√A` [И] |
| `hydrosphere.lake_id` | must | static | mask | code | false | id озера [И/Г] |
| `hydrosphere.lake_level_m` | must | initial | scalar | `m` | false | уровень=перелив; alias `hydrology.lake_level_m` [И/А] |
| `hydrosphere.river_discharge_m3s` | should | initial | scalar | `m3/s`, `>=0` | true | alias `hydrology.river_discharge_m3s` [А/И] |
| `hydrosphere.groundwater_m` | could | initial | scalar | `m`, `>=0` | true | alias `groundwater_m` из `planet-state-contract.md` [А/И] |
| `hydrosphere.river_depth_m` | should | initial | scalar | `m` | true | `d≈0.05w` [И] |
| `hydrosphere.catchment_id` | should | static | mask | code | false | бассейн водосбора [Г] |
| `hydrosphere.paleo_drainage` | could | history | table | record | true | [Г] |

Record реки:

```json
{
  "recordId": "river:12", "recordSchema": "planet.geology/record/1", "type": "river",
  "nodes": [[0,0],[0,1],[1,1]],
  "catchmentAreaKm2": 0.0, "widthM": 0.0, "depthM": 0.0,
  "outlet": {"type": "ocean|lake|inland", "id": 0},
  "proxy": false, "source": "generated", "producer": "hydrosphere.rivers@0.1.0"
}
```

### 4.8 История плит в state (Must/Should)

| Field ID | Tier | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `provenance.externalRefs` | must | provenance | table | record §7.3 | false | пустой массив = история не импортирована [Г] |
| `lithosphere.plate_history_ref` | must | history | table | record §7.3 | false | ссылка на кадр(ы); alias `plate_history` [И/Г] |
| `lithosphere.plate_id@ageMa` | could | history | table | record | true | палео-карта меток [Г] |

## 5. Перечисления (machine-readable)

### 5.1 `crust_type`
`["continental","oceanic","mixed"]` [И] `plates.py::CRUST_TYPES`.

### 5.2 `boundary_type` [Г]
`["divergent","convergent","transform","collision","passive","fracture_zone","undefined"]`.
Таксономия уточняется [?] Q6.

### 5.3 `fault_type` [Г]
`["normal","reverse","strike_slip","oblique","thrust","unknown"]`.

### 5.4 `seismic_potential` [Г]
`["none","low","moderate","high","very_high"]`.

### 5.5 `lithology_class` [Г]
`["igneous","sedimentary","metamorphic","unconsolidated","water","ice","unknown"]`;
`sediment_class` = подмножество `sedimentary` + `unconsolidated`.

### 5.6 `ore_class` [Г]
`["barren","low","moderate","high","very_high","unknown"]`.

### 5.7 `event_type` [Г]
`["earthquake","volcanic_eruption","magmatic_intrusion","flood","landslide","basin_subsidence_pulse"]`.

### 5.8 `basin_type` [Г]
`["ocean","lake","rift","foreland","intracratonic","flexural","depression","unknown"]`.

## 6. Связи и целостность

1. Каждый `plate_id` (>0) в `lithosphere.plate_id` обязан существовать в таблице `lithosphere.plates` [Г].
2. `boundary.plateA/plateB` обязаны быть валидными и различными [Г].
3. `fault_id`/`basin_id`/`lake_id`/`terrane_id` — ссылки на справочники в `static` или `history`; висячих ссылок нет [Г].
4. `boundary_type` и `fault_type` согласованы со знаком `slip_rate_mm_yr` [Г].
5. Суммарная площадь плит покрывает сферу ровно один раз — уже проверяется в `plates.py` [И].
6. Реки направлены вниз по `fill` из priority-flood; `outlet` должен быть океаном/озером/сухой впадиной [И/Г].

## 7. Импорт внешнего ресурса истории плит `planet.plate-history/1`

**Принцип:** SIM не моделирует движение плит. Внешний ресурс — read-only справочник кадров;
GEN может «запечь» (`bake-at-gen`) нужный кадр в `static`, SIM может читать другой кадр через
адаптер (`read-at-sim`), но не интегрирует угловую скорость [А-требование, Г-механика].
Обоснование [И] `ALGORITHMS.md:109,117` (через отчёт T1 §4): «плиты статичны, реконструкций во
времени нет», GPlates/GPML отклонён из-за сложности XSD/GML — внешний формат вводится **тонким
адаптером** с нормализацией в простой JSON/табличный вид, без зависимости ядра от XSD/GML.

### 7.1 Структура ресурса

```text
<resource>/
  manifest.json
  frames/<frameId>.json
  timeline.json
```

### 7.2 manifest / frame

```json
{
  "schema": "planet.plate-history/1",
  "resourceId": "ph.example.v1",
  "version": "1.0.0",
  "source": {"citation": "...", "license": "...", "url": "...", "retrievedAt": "..."},
  "ageUnit": "Ma", "ageRange": [0, 250],
  "referenceFrame": "...",
  "frameCount": 0,
  "platesRecordSchema": "planet.geology/record/1",
  "timeline": "timeline.json",
  "sha256": "sha256:..."
}
```

```json
{
  "schema": "planet.plate-history/1",
  "frameId": "ma-120", "ageMa": 120.0,
  "referenceFrame": "...",
  "plates": [
    {"plateId": 1, "crust": "continental", "poleLat": 0.0, "poleLon": 0.0,
     "omegaDegMy": 0.0, "polygon": [[lon,lat]], "terraneId": 0}
  ],
  "boundaries": []
}
```

Поля `plateId/crust/poleLat/poleLon/omegaDegMy` совпадают с уже экспортируемыми
`plate-poles.geojson` [И]; `polygon` — как `plates.geojson` [И]. `terraneId` — расширение [Г].

### 7.3 Ссылка из `planet.state`

```json
{
  "provenance": {
    "externalRefs": [{
      "refId": "phr-1",
      "resourceId": "ph.example.v1",
      "manifestSha256": "sha256:...",
      "frameId": "ma-120", "frameSha256": "sha256:...",
      "ageMa": 120.0, "mode": "bake-at-gen|read-at-sim",
      "referenceFrame": "...", "appliedAtT": 0,
      "status": "applied|skipped|degraded"
    }]
  }
}
```

`status` обязан быть записан: пропуск/деградация не молчат [А-политика плагинов].

### 7.4 Режимы

| Режим | GEN | SIM | Комментарий |
| --- | --- | --- | --- |
| `bake-at-gen` (рекомендуется) | читает кадр, пишет `static.plate_id`/`plates` | только читает `static` | детерминизм и офлайн-прогон [Г] |
| `read-at-sim` | пишет только `externalRefs` | адаптер читает кадр по `ageMa`, кэширует | timeout/cache/read-only fallback по образцу `population_service_adapter` [А] |

Интерполяция между кадрами (линейная по Euler-параметрам vs ближайший кадр) — `[Г]`, Q7.
Преобразование палео-системы отсчёта в фиксированную сетку планеты — `[Г]`, Q8.

### 7.5 Запреты

- Запрещено менять `omegaDegMy` или пересчитывать `plate_id` в тике SIM [А-требование].
- Запрещено молча подменять отсутствующий ресурс «нулевой историей»: пишется `status: skipped`
  и причина [А].
- Запрещено хранить в ресурсе секреты/ключи доступа; только citation/license/url [А-perm].

## 8. Совместимость

| Контракт/механизм | Как используется | Статус |
| --- | --- | --- |
| `planet.state/1` | все поля — аддитивные ключи внутри `layers`/`provenance` | [А/Г], Q1 |
| `planet.state-delta/1` | `static` меняется только `set` при импорте; `initial` — `sparse`; `event/history` — `set` полного `data` или `sparse` | [А/Г], Q2 |
| `planet.field/1` | растеризованные срезы: `lithosphere.plate_id`, `lithosphere.seismic_potential`, `lithosphere.ore_class`, `lithosphere.heat_flow_wm2`, `hydrosphere.river_mask` | [Г]; реестр полей venue — Q9 |
| Plugin registry | `SPHERE=lithosphere|hydrosphere|energy`, `PROVIDES/READS/WRITES` по §4; конфликт WRITES запрещён | [А] |
| Event bus SIM | `ctx.events` → `layers.event` → `provenance.lastTick.events` | [И/Г], Q4 |
| Бюджеты | сейсмика/магматизм — flux/ledger через `fluxMeta` (`kind: proxy_forcing`) | [И/Г] |

Предлагаемые id плагинов (добавляются в реестр, не в этот контракт) [Г]:
`lithosphere.plates`, `lithosphere.boundaries`, `lithosphere.basins`, `lithosphere.faults`,
`lithosphere.seismicity`, `lithosphere.magmatism`, `lithosphere.ore`, `hydrosphere.rivers`,
`energy.heat_flow`.

## 9. Проверки приёмки

| # | Проверка | Критерий |
| --- | --- | --- |
| G1 | Схема | `schema == "planet.state/1"`; неизвестные классы слоёв игнорируются без ошибки |
| G2 | Форма поля | у каждого поля есть `kind`, `units`, `data`; `NaN/Inf` нет в `static/initial` |
| G3 | Tier | каждое геологическое поле имеет `tier ∈ {must,should,could}` |
| G4 | Покрытие | `plate_id` задан в каждой ячейке; `0` — только вне области импорта |
| G5 | Ссылки | все `*Id` из static/record разрешаются в справочники |
| G6 | Перечисления | значения `boundary_type`/`fault_type`/`ore_class`/`seismic_potential` ∈ §5 |
| G7 | Прокси | у производных полей `proxy:true` и заполнен `provenance.proxy` |
| G8 | История | `externalRefs[].status` задан; при `skipped` есть причина |
| G9 | SIM | ни один плагин `simulation_tick` не меняет `static.plate_id`/`omegaDegMy` |
| G10 | События | `layers.event.*` append-only, `recordId` уникален, дубль в `lastTick.events` совпадает |
| G11 | Дельта | применение `planet.state-delta/1` к базовому снимку восстанавливает state с новыми слоями |
| G12 | Field-slice | экспортированные срезы проходят F1–F6 `field-export-format.md` |
| G13 | Детерминизм | одинаковый seed + resourceSha256 + плагины → побайтово равные поля |
| G14 | Сетки [И/Г] | у каждого поля декларирован `layout`: `elevation_m` — node `[ny+1][nx+1]`, новые геополя — cell `[ny][nx]`; форма проверена тестом |
| G15 | Вода [И] | `lake_level_m`/`river_discharge_m3s >= 0`, замыкание global water без молчаливого clamp (`world-sim-budgets.md`) |

## 10. Открытые вопросы и гипотезы

| ID | Вопрос | Метка |
| --- | --- | --- |
| Q1 | `event`/`history` — совместимое расширение `planet.state/1` или нужен `planet.state/2`? | [?] |
| Q2 | Кто обновляет `simulation-delta-storage.md` для новых классов слоёв? | [?] |
| Q3 | Перевод `Plate.age` (0..1) в `crust_age_ma`: диапазон и закон | [Г][?] |
| Q4 | Каноническое хранилище событий: `layers.event` или `provenance.lastTick.events`? | [?] |
| Q5 | Пороги `ore_class` и веса входных прокси | [Г][?] |
| Q6 | Утверждённая таксономия `boundary_type`/`fault_type` | [Г][?] |
| Q7 | Интерполяция кадров истории плит (nearest vs linear) | [Г][?] |
| Q8 | Палео-reference frame → сетка планеты (нужен ли поворот координат) | [Г][?] |
| Q9 | Расширение реестра `planet.field/1` §3 новыми fieldId | [?] |
| Q10 | Конкретный внешний ресурс истории плит (citation/license/url) не выбран | [?] |
| Q11 | T1 учтён: имена/aliases согласованы. **Расхождение рангов**: T1 предлагает руду `Could`, сейсмику `Should`, историю плит `Should`; здесь базовый `ore_class` — `must` (пользователь просит «более полноценную руду»), а детальные рудные классы — `should/could`. Итоговый ранг за владельцем | [И][?] |
| Q12 | Семантика `sparse` для добавления record за концом массива | [?] |

## 11. Источники

- `[А] docs/contracts/planet-state-contract.md` — схема state, классы полей, версионирование.
- `[А] docs/contracts/simulation-delta-storage.md` — операции дельт, field-slice, git-хранение.
- `[А] docs/contracts/phenomenon-plugin-system.md` — сферы, фазы, PROVIDES/READS/WRITES, политика ошибок.
- `[А] docs/contracts/world-sim-budgets.md` — бюджеты и отчёт `planet.budget-report/1`.
- `[И] tools/planet-gen/planetgen/state_export.py` — формат field object, proxy-флаги, provenance.
- `[И] tools/planet-gen/planetgen/plates.py` — plate_id, crust, Euler pole, omega, age, coverage.
- `[И] tools/planet-gen/planetgen/hydro.py` — lakes/spill, flow directions, rivers, width/depth law.
- `[И] tools/planet-gen/planetgen/field.py` — `PlateMotion`, `_boundary_kind`, сетки границ и `closing_grid`.
- `[И] docs/plans/geology-foundation-research.md` (T1) — гэп-анализ, aliases, риски сеток/бюджетов.
- `[И] tools/planet-gen/ALGORITHMS.md` — статичность плит, отказ от GPlates/GPML.
- `[И] tools/world-sim/worldsim/runtime.py` — event bus, `lastTick`, ledger, delta-слой initial.
- `[И] tools/world-sim/plugins/lithosphere_terrain_features.py`, `energy_volcanic_forcing.py` — существующие поля.
- `[И] tools/planet-gen/docs/field-export-format.md` — `planet.field/1`, реестр, проверки F1–F6.
