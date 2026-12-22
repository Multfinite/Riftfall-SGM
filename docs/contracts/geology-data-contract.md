---
id: contracts.geology-data
title: "Контракт: данные геологии (plate/basin/fault/seismic/resources/drainage) и импорт внешней истории плит"
type: contract
status: draft
authority: none
visibility: internal
version: "0.2.0"
updated: "2026-12-11"
question: "Какой минимальный машинно-читаемый набор геологических данных хранить в planet.state/1 и как импортировать историю литосферных плит без симуляции движения плит в SIM"
reader: "Разработчики GEN-0/SIM-0 плагинов lithosphere/hydrosphere/energy, QA и визуализации"
source: "docs/contracts/planet-state-contract.md [А]; docs/contracts/simulation-delta-storage.md [А]; docs/contracts/phenomenon-plugin-system.md [А]; docs/plans/geology-foundation-research.md [И]; tools/planet-gen/planetgen/state_export.py [И]; tools/planet-gen/planetgen/plates.py [И]; tools/planet-gen/planetgen/hydro.py [И]; tools/planet-gen/planetgen/field.py [И]; tools/world-sim/worldsim/runtime.py [И]; решения владельца W0 по Q1–Q12 [А]"
---

# Контракт данных геологии `planet.geology/1`

## 0. Границы и обозначения

- Этот документ — **расширение** `planet.state/1`, а не новая версия state. Новые поля и классы
  слоёв (`event`, `history`) добавляются аддитивно; существующие поля `planet.state/1` не
  переопределяются [А] Q1. Старый ридер, не знающий новые классы слоёв, обязан их проигнорировать [А] Q1.
- **Движение литосферных плит не симулируется.** История плит читается как внешний ресурс
  (§7); SIM не интегрирует вращение/Euler-полюса и не меняет `plate_id` по тикам [А] Q10/Q2.
  Одиночный кадр истории = плиты не двигаются [А] Q10/Q2. Собственный контракт ресурса допустим [А] Q10;
  конвертер GPlates/GPML в ядро не тащится — TODO [?] (тонкий адаптер, без XSD/GML).
- Метки provenance в тексте: `[А]` решение владельца/существующий контракт, `[И]` факт из кода
  репозитория, `[В]` вычислено/выведено автором проекта, `[Г]` гипотеза/предложение, `[?]` открытый вопрос.
  **Если у строки или поля нет явной метки, её статус — `[Г]`** (проект контракта, не утверждён).
- Статус `draft`, `authority: none`: документ не ставит `approved` и не является источником
  для изменения кода без отдельного решения владельца.
- Учтён отчёт T1 `docs/plans/geology-foundation-research.md` [И]: он подтверждает, что ни одна
  из четырёх запрошенных сущностей сейчас не попадает в `planet.state/1`, и предлагает имена
  полей, совместимые с `planet-state-contract.md` (aliases даны в §4.2/§4.3/§4.7).
  **Must/Should/Could — описательные метки объёма, не приоритеты: весь перечисленный объём
  входит в работу [А].** Расхождение T1/T2 по руде снято: руда — отдельный домен `resources`,
  расширяемый плагинами [А] Q5/Q11.

### 0.1 Идентификаторы схем

| id | Роль | Статус |
| --- | --- | --- |
| `contracts.geology-data/0.2.0` | этот контракт | draft [В] |
| `planet.geology/1` | профиль расширения `planet.state/1` (геологические поля) | принят аддитивно [А] Q1 |
| `planet.plate-history/1` | внешний ресурс истории плит (§7) | собственный контракт допустим [А] Q10/Q2; конвертер GPlates — TODO [?] |
| `planet.geology/record/1` | форма record-объектов в слоях `table/event/history` | предлагаемый [Г] |
| `planet.state/1`, `planet.state-delta/1` | базовые контракты — аддитивно расширены в W0 (v0.2.0) | [А] Q1/Q2/Q12 |
| `planet.field/1` | базовый контракт; реестр расширяется (§8.1) | [А] Q9; запись в реестр — TODO [?] |

### 0.2 Пространство имён полей

| Префикс | Сфера плагина | Пример |
| --- | --- | --- |
| `lithosphere.` | `lithosphere` | `lithosphere.plate_id`, `lithosphere.basin_id` |
| `hydrosphere.` | `hydrosphere` | `hydrosphere.river_network`, `hydrosphere.lake_id` |
| `energy.` | `energy` | `energy.heat_flow_wm2`, `energy.magmatic_activity` |
| `resources.` | `resources` (отдельный расширяемый домен) | `resources.ore_class`, `resources.ore_potential`, `resources.deposit_class` |

Совместимость: существующие поля `hydrology.river_discharge_m3s`, `energy.volcanic_heat_wm2`
(`planet-state-contract.md`, `energy_volcanic_forcing.py`) сохраняют свои имена; новые поля не
переименовывают старые, а при необходимости указывают `aliasOf` в объекте поля [А] Q5.
Домен `resources.` — канонический для руд/ресурсов [А] Q5; прежние `lithosphere.ore_*` сохранены
как алиасы (`aliasOf: resources.*`) — обратная совместимость не ломается [А] Q5. Система ресурсов
не ограничена реальными рудами: реальные руды — примеры плагинов, домен расширяем [А] Q5.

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
2. `kind` ограничен множеством `scalar|vector|mask|table` — новый kind не вводится; `event`/`history` — тоже `table` с `recordSchema` [А] Q1.
3. `proxy: true` обязателен, если поле вычислено из других полей или задано внешним приближением;
   происхождение поясняется в `provenance.proxy` [А-практика `state_export.py`, И].
4. `source` обязателен для всех геологических полей: `generated` (GEN), `imported` (внешний ресурс §7),
   `derived` (SIM-плагин из state). `imported` требует ссылку §7.3 [Г].
5. `NaN/Inf` запрещены в `static`/`initial`; у `diagnostic` ошибка фиксируется отдельно [А].
6. Для `table`record'ы immutable по `recordId`;Changes — только добавление/замена целого record по id [Г].
7. Единица возраста/времени геоистории — `Ma` (миллионы лет) [А] Q3: `crust_age_s`, `geo_t_s`,
   `ageRange` измеряются в секундах (uint64); скорости вращения остаются `deg/Myr` (Myr ≡ Ma как длительность) [А] Q3.

## 2. Слои

| Класс | Изменяемость | Кто пишет | Delta | field-slice | Обязателен SIM |
| --- | --- | --- | --- | --- | --- |
| `static` | не меняется тиком | GEN / импорт §7 | `set` при импорте, иначе не пишется | да (растеризация) | да |
| `initial` | меняется state-плагинами | GEN (t=0) → SIM | `sparse`/`obj`/`set` | да | да |
| `diagnostic` | пересчитывается | SIM/GEN | обычно не хранится | да | нет |
| `event` | **append-only** | SIM event bus | добавление record |нет (не 2D-поле)| да для сейсмики |
| `history` | **append-only** | GEN (bake)/импорт (§7) | добавление record/кадра | нет | да как справочник |

Совместимость: `event`/`history` — новые ключи внутри `layers`; старый ридер, который знает только
`static/initial/diagnostic`, обязан их проигнорировать [А] Q1. Подтверждено владельцем: это
совместимое расширение `planet.state/1`, а не переход на `planet.state/2` [А] Q1.
`planet.state-delta/1` в части `layers` расширен на два новых класса в
`docs/contracts/simulation-delta-storage.md` [А] Q2; семантика упорядоченных изменений — [А] Q12.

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

## 3. Объём и метки Must / Should / Could (не приоритеты)

Must/Should/Could — описательные метки объёма, а **НЕ приоритеты**: весь перечисленный объём
входит в работу [А]. Метка пишется в объекте поля как `"tier": "must|should|could"` и не
используется для исключения, откладывания или ослабления проверок полей [А]. Таблица покрытия:

| Подсистема | Must | Should | Could |
| --- | --- | --- | --- |
| Плиты/террейны | `plate_id`, `crust_type`, `crust_age_s` | `terrane_id`, `craton_province_id` | полная таксономия террейнов, аккреционная история |
| Границы/деформации | `boundary_type`, `strain_rate` (скаляр) | тензор `strain_rate_s1/s2/azimuth` | локальные зоны деформации, мигрирующие границы |
| Бассейны | `basin_id`, `basin_type`, `subsidence_rate_mm_yr`, `sediment_thickness_m` | фазы погружения, stratigraphic column | 3D геометрия бассейна, тектоническая реконструкция |
| Разломы/зоны трещин | `fault_id`, `fault_type`, `slip_rate_mm_yr` | `fracture_zone_id`, `fault_segment` | сейсмически активные сегменты с историей |
| Сейсмика | `seismic_potential`, `seismic_event` (id/t/тип/магнитуда) | каталог событий, `focal_mechanism_proxy` | ground-motion proxy, сценарии цунами |
| Тепловой поток/магматизм | `energy.heat_flow_wm2` (прокси) | `magmatic_province_id`, `magmatic_activity`, событие извержения | детальная геохимия/временные ряды магматизма |
| Осадки/литология | `lithology_class` (грубый класс) | `sediment_class`, `sediment_env`, мощность по слоям | полная стратиграфия, литофации |
| Руда/ресурсы | `resources.ore_class` (barren/low/moderate/high), `resources.ore_potential` | `resources.resource_kind`, `resources.deposit_class`, `resources.confidence` | минеральные ассоциации, рудные модели, новые виды ресурсов |
| Дренаж/реки | `river_network` (id/узлы/водосбор), `lake_id`, `river_width_m` | `river_discharge_m3s`, `river_depth_m`, `catchment_id` | эволюция сети/авпульсия, палеодренаж |
| История плит (импорт) | `provenance.externalRefs` + один кадр/refs | multiframe timeline, интерполяция `linear|static` [А] Q7 | read-at-sim через адаптер, палео-пересчёт |

Все перечисленные в задаче темы входят в объём работ [А]; метки `tier` лишь группируют поля,
а не задают порядок или приоритет [А]. Полнота таксономий границ/разломов и ресурсов — [А] Q5/Q6.

## 4. Поля и записи

### 4.1 Тектонический каркас (Must/Should)

| Field ID | Метка | Слой | kind | units / values | proxy | Источник/комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.plate_id` | must | static | mask | code `1..N`, `0=unassigned` | false | id из `Plate.plate_id`, `plates.geojson` [И] |
| `lithosphere.crust_type` | must | static | mask | `oceanic|continental|mixed` | false | `Plate.crust`, `CRUST_TYPES` [И] |
| `lithosphere.crust_age_ma` | must | static | scalar | `Ma`, `>=0` | true | `Plate.age` — псевдовозраст 0..1 [И]; единица — Ma [А] Q3; закон перевода 0..1 → Ma — [Г] Q3 |
| `lithosphere.terrane_id` | should | static | mask | code `1..M` | true | террейн — тектонический блок внутри/между плитами [Г] |
| `lithosphere.craton_province_id` | should | static | mask | code `1..K` | true | кратон/провинция континентальной коры [Г] |
| `lithosphere.boundary_id` | must | static/table | table | code | false | сегмент границы, ссылается на 2 plate_id [Г] |
| `lithosphere.boundary_type` | must | diagnostic | mask | enum §5.2 | true | тип границы; полная научная таксономия [А] Q6; канонически — векторные дуги (`static.lithosphere.vector_features`), сетка — производный кэш (`worldsim.vector_bridge`) |
| `lithosphere.strain_rate` | must | diagnostic | scalar | `1/s`, `>=0` | true | скалярная интенсивность [Г]; производный кэш из векторных дуг |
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
`converge/ridge/trench/rift/transform` и `closing_grid` (скорость сближения). В vector-native GEN
границы экспортируются векторно: типизированные дуги `MultiLineString` в
`static.lithosphere.vector_features` (litoform `MidOceanRidge`/`ContinentalRift`/`SubductionZone`/
`Transform`/`Suture`/…), построенные из относительного Эйлерова движения по общим рёбрам покрытия.
Диагностические сетки `boundary_type`/`strain_rate`/`fault_density` не являются источником: в SIM
они выводятся из этих же дуг однонаправленно (`worldsim/vector_bridge.py`, digest-кэш с
provenance) и регенерируемы в любой момент. Таксономия §5.2 расширяет три существующих класса [А] Q6.

### 4.2 Бассейны и разломы (Must/Should)

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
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

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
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
(`worldsim/runtime.py`). Каноническое хранилище сейсмособытий — `layers.event.*` [А] Q4;
`provenance.lastTick.events` — зеркало/индекс для отладки [А] Q4. Дублирование не должно
расходиться: зеркало обязано совпадать с каноном [А] Q4.

### 4.4 Тепловой поток и магматизм (Must/Should)

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `energy.heat_flow_wm2` | must | initial/diagnostic | scalar | `W/m2`, `>=0` | true | базовый geothermal ~0.09 Вт/м² [И] `energy_volcanic_forcing.py` |
| `energy.volcanic_heat_wm2` | should | diagnostic | scalar | `W/m2` | true | уже существует [И] |
| `lithosphere.magmatic_province_id` | should | static | mask | code | true | [Г] |
| `lithosphere.magmatic_activity` | should | initial | scalar | `[0,1]` | true | [Г] |
| `lithosphere.magmatic_event` | should | event | table | record §4.3 | true | [Г] |

### 4.5 Осадки и литология (Must/Should)

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `lithosphere.lithology_class` | must | static | mask | enum §5.5 | true | грубый класс [Г] |
| `lithosphere.sediment_class` | should | static | mask | enum §5.5 | true | [Г] |
| `lithosphere.sediment_env` | should | diagnostic | mask | `marine|lacustrine|fluvial|aeolian|glacial` | true | [Г] |
| `lithosphere.stratigraphic_unit_id` | could | static/table | table | code | true | [Г] |

### 4.6 Руды и ресурсы — домен `resources` (Must/Should/Could как метки)

Руда/ресурсы — отдельный домен `resources`, расширяемый плагинами; система **не ограничена
реальными рудами**: реальные руды (магматические, седекс, скарновые, порфировые, россыпные,
испарительные) — лишь примеры плагинов [А] Q5. В домен входят также энергетические, водные,
биомассные и иные ресурсы [А] Q5. Сохранены алиасы прежних `lithosphere.ore_*` [А] Q5.

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `resources.ore_class` | must | diagnostic | mask | enum §5.6 | true | потенциальная рудоносность/ресурсность; alias `lithosphere.ore_class` [А] Q5 |
| `resources.ore_potential` | must | diagnostic | scalar | `[0,1]` | true | оценка; alias `lithosphere.ore_potential`, `ore.enrichment_proxy` [И/А] |
| `resources.resource_kind` | should | diagnostic | mask | enum §5.9 | true | вид ресурса (руда/энергия/вода/…); расширяемо [А] Q5 |
| `resources.deposit_class` | should | diagnostic | mask | enum §5.10 | true | класс месторождения; alias `lithosphere.ore_deposit_class` [А] Q5 |
| `resources.confidence` | should | diagnostic | scalar | `[0,1]` | true | alias `lithosphere.ore_confidence` [А] Q5 |
| `resources.mineral_assemblage` | could | table | table | record | true | alias `lithosphere.mineral_assemblage` [А] Q5 |

Входные прокси (все уже в контракте): `lithology_class`, `energy.heat_flow_wm2`,
`fault_id`, `boundary_type`, `sediment_thickness_m`, `magmatic_activity` [И/Г]. Пороги классов
и веса прокси остаются на усмотрение плагина — конкретные числа не зафиксированы [Г] Q5.

### 4.7 Дренаж и речная сеть (Must/Should)

Базируется на существующей модели `hydro.py`: priority-flood → озёра → направления стока →
цепочки рек [И]. Сохранять физический порядок расчёта обязательно [И].

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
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

| Field ID | Метка | Слой | kind | units / values | proxy | Комментарий |
| --- | --- | --- | --- | --- | --- | --- |
| `provenance.externalRefs` | must | provenance | table | record §7.3 | false | пустой массив = история не импортирована [Г] |
| `lithosphere.plate_history_ref` | must | history | table | record §7.3 | false | ссылка на кадр(ы); alias `plate_history` [И/Г] |
| `lithosphere.plate_id@geo_t_s` | could | history | table | record | true | палео-карта меток [Г] |

## 5. Перечисления (machine-readable)

### 5.1 `crust_type`
`["continental","oceanic","mixed"]` [И] `plates.py::CRUST_TYPES`.

### 5.2 `boundary_type` — полная научная таксономия [А] Q6

Принцип [А] Q6: полная научная таксономия границ + `other`/расширяемо; список не ограничен
ядром, новые значения задаются плагинами. Базовый перечень [А/Г] Q6:
`["divergent","convergent","subduction","collision","transform","passive","fracture_zone",
"triple_junction","intraplate","accretionary","back_arc","other","undefined"]`.

Маппинг из существующих GEN-классов `_boundary_kind` = `convergent|divergent|transform` [И]
`field.py:83-99` — обязателен [А] Q6:

| GEN `field.py` [И] | Канон `boundary_type` [А] Q6 | Уточнение [Г] Q6 |
| --- | --- | --- |
| `convergent` | `convergent` | `subduction` (океан/континент) или `collision` (континент/континент) по proxy коры |
| `divergent` | `divergent` | `ridge` (океан) / `rift` (континент) по proxy коры |
| `transform` | `transform` | `fracture_zone`, если смещения нет |

### 5.3 `fault_type` — полная научная таксономия [А] Q6

Принцип [А] Q6: полная научная таксономия разломов + `other`/расширяемо. Базовый перечень
[А/Г] Q6:
`["normal","reverse","thrust","strike_slip","strike_slip_normal","strike_slip_reverse",
"oblique","detachment","listric","transform_fault","other","unknown"]`.
Знак `slip_rate_mm_yr` согласован с типом (§6.4); подтипы задаются плагинами [А] Q6.

### 5.4 `seismic_potential` [Г]
`["none","low","moderate","high","very_high"]`.

### 5.5 `lithology_class` [Г]
`["igneous","sedimentary","metamorphic","unconsolidated","water","ice","unknown"]`;
`sediment_class` = подмножество `sedimentary` + `unconsolidated`.

### 5.6 `ore_class` / `resource_class` [Г] Q5
`["barren","low","moderate","high","very_high","other","unknown"]`; домен `resources`
расширяем плагинами, `other` — обязательный вариант для новых классов [А] Q5. Пороги — [Г] Q5.

### 5.7 `event_type` [Г]
`["earthquake","volcanic_eruption","magmatic_intrusion","flood","landslide","basin_subsidence_pulse"]`.

### 5.8 `basin_type` [Г]
`["ocean","lake","rift","foreland","intracratonic","flexural","depression","other","unknown"]`.

### 5.9 `resource_kind` [А] Q5
`["metallic_ore","industrial_mineral","energy_resource","water_resource","biomass","carbon",
"other","unknown"]`. Реальные руды — примеры; список расширяем плагинами [А] Q5.

### 5.10 `deposit_class` [А/Г] Q5
`["magmatic","sedex","skarn","porphyry","placer","evaporite","banded_iron","laterite",
"hydrothermal","sedimentary","other","unknown"]`. Реальные руды — примеры, не исчерпывающий
список; домен расширяем [А] Q5.

### 5.11 `interpolation_mode` [А] Q7
`["linear","static"]`. `linear` — интерполяция между кадрами; `static` — одиночный кадр
(`frameCount <= 1`) или отсутствие соседнего кадра [А] Q7. Вариант `nearest` не применяется [А] Q7.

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
адаптер (`read-at-sim`), но не интегрирует угловую скорость [А] Q10/Q2. Одиночный срез =
плиты не двигаются [А] Q10/Q2. **Собственный контракт ресурса допустим** [А] Q10/Q2;
конвертер GPlates/GPML — TODO [?] (ядро не зависит от XSD/GML), внешний формат вводится
**тонким адаптером** с нормализацией в простой JSON/табличный вид [И] `ALGORITHMS.md:109,117`
(через T1 §4).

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
  "frameId": "ma-120", "geo_t_s": 120.0,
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
`geo_t_s`/`ageRange` измеряются в секундах (uint64) [А] Q3; `omegaDegMy` — в `deg/Myr` (Myr ≡ Ma как длительность) [А] Q3.

### 7.3 Ссылка из `planet.state`

```json
{
  "provenance": {
    "externalRefs": [{
      "refId": "phr-1",
      "resourceId": "ph.example.v1",
      "manifestSha256": "sha256:...",
      "frameId": "ma-120", "frameSha256": "sha256:...",
      "geo_t_s": 120.0, "mode": "bake-at-gen|read-at-sim",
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
| `read-at-sim` | пишет только `externalRefs` | адаптер читает кадр по `geo_t_s`, кэширует | timeout/cache/read-only fallback по образцу `population_service_adapter` [А] |

Интерполяция кадров — `interpolation: linear|static` [А] Q7: `linear` по Euler-параметрам между
кадрами, `static` при одиночном кадре (`frameCount <= 1`) или отсутствии соседнего кадра [А] Q7;
вариант `nearest` не применяется [А] Q7 (enum §5.11).
Координаты v1 — только `lat/lon` или та же grid планеты [А] Q8; иная палео-система отсчёта
приводится к контракту конвертером [А] Q8 (TODO [?] для конкретного ресурса).

### 7.5 Запреты

- Запрещено менять `omegaDegMy` или пересчитывать `plate_id` в тике SIM [А] Q10/Q2;
  одиночный срез = плиты не двигаются [А] Q10/Q2.
- Запрещено молча подменять отсутствующий ресурс «нулевой историей»: пишется `status: skipped`
  и причина [А].
- Запрещено хранить в ресурсе секреты/ключи доступа; только citation/license/url [А-perm].

## 8. Совместимость

| Контракт/механизм | Как используется | Статус |
| --- | --- | --- |
| `planet.state/1` | все поля — аддитивные ключи внутри `layers`/`provenance` | [А] Q1 |
| `planet.state-delta/1` | `static` — `set` при импорте; `initial` — `sparse`; `event/history` — упорядоченный список изменений (`sparse`/`append`), `len` опционален | [А] Q2/Q12 |
| `planet.field/1` | растеризованные срезы: `lithosphere.plate_id`, `lithosphere.seismic_potential`, `resources.ore_potential`, `energy.heat_flow_wm2`, `hydrosphere.river_mask`; расширение реестра — §8.1 | [А] Q9 |
| Plugin registry | `SPHERE=lithosphere|hydrosphere|energy` (существующий список), `PROVIDES/READS/WRITES` по §4; конфликт WRITES запрещён; домен `resources` — отдельный расширяемый домен [А] Q5 (запись сферы в реестр — cross-scope TODO [?]) | [А] Q5 |
| Event bus SIM | `ctx.events` → `layers.event.*` (канон) → `provenance.lastTick.events` (зеркало/индекс) | [А] Q4 |
| Бюджеты | сейсмика/магматизм — flux/ledger через `fluxMeta` (`kind: proxy_forcing`) | [И/Г] |

### 8.1 Расширение реестра `planet.field/1` (Q9) [А]

Реестр `planet.field/1` расширяется аддитивно; код не источник — запись в реестр обязательна
[А] Q9, по образцу `tools/planet-gen/docs/field-export-format.md §3` [И]. Предлагаемые fieldId
(имена — [Г]; фактическая запись в реестр вне зоны W0 — cross-scope TODO [?]):

| fieldId | kind | units | Источник в state | Срез |
| --- | --- | --- | --- | --- |
| `geo.plate_id` | scalar | code | `lithosphere.plate_id` | always |
| `geo.boundary_type` | scalar | code | `lithosphere.boundary_type` | all |
| `geo.seismic_potential` | scalar | code | `lithosphere.seismic_potential` | always |
| `geo.ore_potential` | scalar | 1 | `resources.ore_potential` | all |
| `geo.heat_flow` | scalar | W/m2 | `energy.heat_flow_wm2` | all |
| `geo.lithology_class` | scalar | code | `lithosphere.lithology_class` | all |
| `water.river_mask` | scalar | code | `hydrosphere.river_mask` | all |

v1 — только `lat/lon` или та же grid планеты [А] Q8; иная система координат приводится
конвертером [А] Q8.

Предлагаемые id плагинов (добавляются в реестр, не в этот контракт) [Г]:
`lithosphere.plates`, `lithosphere.boundaries`, `lithosphere.basins`, `lithosphere.faults`,
`lithosphere.seismicity`, `lithosphere.magmatism`, `resources.ore`, `hydrosphere.rivers`,
`energy.heat_flow`.

## 9. Проверки приёмки

| # | Проверка | Критерий |
| --- | --- | --- |
| G1 | Схема | `schema == "planet.state/1"`; неизвестные классы слоёв игнорируются без ошибки |
| G2 | Форма поля | у каждого поля есть `kind`, `units`, `data`; `NaN/Inf` нет в `static/initial` |
| G3 | Tier | каждое геологическое поле имеет `tier ∈ {must,should,could}` |
| G4 | Покрытие | `plate_id` задан в каждой ячейке; `0` — только вне области импорта |
| G5 | Ссылки | все `*Id` из static/record разрешаются в справочники |
| G6 | Перечисления | значения `boundary_type`/`fault_type`/`ore_class`/`resource_kind`/`deposit_class`/`seismic_potential` ∈ §5 |
| G7 | Прокси | у производных полей `proxy:true` и заполнен `provenance.proxy` |
| G8 | История | `externalRefs[].status` задан; при `skipped` есть причина |
| G9 | SIM | ни один плагин `simulation_tick` не меняет `static.plate_id`/`omegaDegMy` |
| G10 | События | `layers.event.*` append-only, `recordId` уникален, дубль в `lastTick.events` совпадает |
| G11 | Дельта | применение `planet.state-delta/1` к базовому снимку восстанавливает state с новыми слоями |
| G12 | Field-slice | экспортированные срезы проходят F1–F6 `field-export-format.md` |
| G13 | Детерминизм | одинаковый seed + resourceSha256 + плагины → побайтово равные поля |
| G14 | Сетки [И/Г] | у каждого поля декларирован `layout`: `elevation_m` — node `[ny+1][nx+1]`, новые геополя — cell `[ny][nx]`; форма проверена тестом |
| G15 | Вода [И] | `lake_level_m`/`river_discharge_m3s >= 0`, замыкание global water без молчаливого clamp (`world-sim-budgets.md`) |
| G16 | Интерполяция [А] Q7 | при `frameCount <= 1` задан `interpolation: static`; иначе значение из §5.11 (`linear|static`) |
| G17 | Ресурсы [А] Q5 | поля `resources.*` расширяемы; алиасы `lithosphere.ore_*` сохранены; enum содержит `other` |
| G18 | Порядок дельт [А] Q12 | изменения применяются в порядке списка; `len` отсутствует или игнорируется; `append` — обычное изменение |

## 9.1 TODO
- TODO: GPlates converter (GPML/rotation/history) -> planet.plate-history/1 (own contract). [А Q10/Q2]
  - [И] Minimal offline adapter implemented: `tools/world-sim/worldsim/gplates_convert.py` converts exported JSON frames/dir and minimal GPML text (`<pos>lat lon</pos>`, `<Lat>/<Lon>`) to `planet.plate-history/1` (manifest+frames). Full pyGPlates/GPML topology/rotation model — still TODO [?].

## 10. Открытые вопросы и гипотезы

Все вопросы Q1–Q12 закрыты решениями владельца [А] (задача W0); оставшиеся неопределённости
помечены `[Г]`/`[?]` в строках ниже и не блокируют объём работ.

| ID | Бывший вопрос | Статус и решение [А] |
| --- | --- | --- |
| Q1 | `event`/`history` — расширение или `state/2`? | **[А] закрыт:** аддитивные ключи в `planet.state/1`, не `state/2`; старый ридер игнорирует |
| Q2 | Кто обновляет `simulation-delta-storage.md` для новых слоёв? | **[А] закрыт:** контракт обновлён в W0 (`docs/contracts/simulation-delta-storage.md`, классы `event`/`history`); конкретный ресурс — см. Q10 [?] |
| Q3 | Единица возраста/времени геоистории | **[А] закрыт:** `Ma` (миллионы лет); [Г] закон перевода `Plate.age` 0..1 → Ma |
| Q4 | Каноническое хранилище событий | **[А] закрыт:** `layers.event.*` — канон; `provenance.lastTick.events` — зеркало/индекс для отладки |
| Q5 | Домен руд/ресурсов и пороги | **[А] закрыт:** отдельный домен `resources`, расширяемый плагинами; реальные руды — примеры; [Г] пороги и веса прокси |
| Q6 | Таксономия `boundary_type`/`fault_type` | **[А] закрыт:** полная научная таксономия + `other`/расширяемо + маппинг `convergent|divergent|transform` (§5.2–5.3) |
| Q7 | Интерполяция кадров истории | **[А] закрыт:** `linear|static`; одиночный кадр → `static` (§5.11); `nearest` не используется |
| Q8 | Палео-система отсчёта → сетка планеты | **[А] закрыт:** v1 — `lat/lon` или та же grid; иначе конвертер к контракту (TODO [?]) |
| Q9 | Расширение реестра `planet.field/1` | **[А] закрыт:** реестр расширяется, описание в §8.1; [?] фактическая запись в `tools/planet-gen/docs/field-export-format.md §3` (вне зоны W0) |
| Q10 | Внешний ресурс истории плит | **[А] закрыт:** собственный контракт допустим; конвертер GPlates — TODO [?]; [?] конкретный citation/license/url не выбран (Seeker) |
| Q11 | Расхождение рангов T1/T2 по руде | **[А] закрыт:** Must/Should/Could — не приоритеты, весь объём в работу; рейтинг не требуется |
| Q12 | Семантика `sparse` и добавление record | **[А] закрыт:** дельта — упорядоченный список изменений; `len` опционален/игнорируется; порядок применения важен; `append` — обычное изменение в списке |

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
- `[А] решения владельца W0 по Q1–Q12` — зафиксированы в задаче и отражены в §10 (v0.2.0).

Cross-scope (вне зоны W0, не менялось): `tools/planet-gen/docs/field-export-format.md §3` — фактическая
запись новых fieldId (Q9); `docs/contracts/phenomenon-plugin-system.md` — реестр сфер для домена
`resources` (Q5). Оба пункта — TODO [?]; код не изменялся.

## Приложение: диагностика дренажа (proxy)

`hydrosphere.river_reaches`, `hydrosphere.catchments`, `hydrosphere.water_bodies` — диагностические таблицы плагина D8/priority-flood маршрутизации (proxy, [Г]); geometry width/depth — empirical proxy, не гидравлика.

Follow-up 3 (diagnostic proxy, [Г]): все river-клетки как reach объекты со Strahler order, lake volume/level proxy, basin graph (upstream_basins), per-catchment budget; геометрия width/depth — параметризованные proxy-формулы, не гидравлика.

## 10. Геологические процессы в симуляции (диагностические поля)

Плагины SIM добавляют производные поля; исходные слои не перезаписываются, все значения `proxy=True`.
Каталог процессов и UML: `docs/architecture/geologic-processes-uml.md`.

| Поле | Плагин | Единицы | Смысл |
| --- | --- | --- | --- |
| `diagnostic.lithosphere.tectonic_uplift_m` | `lithosphere.tectonic_forcing` | m | поднятие на конвергентных/субдукционных/коллизионных границах |
| `diagnostic.lithosphere.tectonic_subsidence_m` | `lithosphere.tectonic_forcing` | m | опускание на дивергентных границах |
| `diagnostic.lithosphere.tectonic_forcing` | `lithosphere.tectonic_forcing` | meta | счётчики, суммы, коды границ, dt |
| `diagnostic.lithosphere.erosion_rate_m` | `lithosphere.erosion` | m/тик | скорость эрозии по уклону и стоку (без изменения рельефа) |
| `diagnostic.lithosphere.erosion_meta` | `lithosphere.erosion` | meta | среднее/максимум/сумма, число склоновых клеток |
| `diagnostic.lithosphere.sedimentation_rate_m` | `lithosphere.sedimentation` | m/тик | накопление осадков в локальных низинах |
| `diagnostic.lithosphere.sedimentation_meta` | `lithosphere.sedimentation` | meta | сводка осадконакопления |
| `diagnostic.lithosphere.volcanic_edifice_m` | `lithosphere.volcanism` | m | вулканические постройки на границах и при высоком теплопотоке |
| `diagnostic.lithosphere.volcanism_meta` | `lithosphere.volcanism` | meta | сводка вулканизма |
| `diagnostic.lithosphere.metamorphic_facies` | `lithosphere.metamorphism` | code | фации по прокси T/P (zeolite → granulite) |
| `diagnostic.lithosphere.metamorphism_meta` | `lithosphere.metamorphism` | meta | легенда фаций |
| `diagnostic.lithosphere.karst_intensity` | `lithosphere.karst` | 1 | интенсивность карста (осадки × температура × растворимость) |
| `diagnostic.lithosphere.cave_density` | `lithosphere.karst` | 1 | плотность пещер |
| `diagnostic.lithosphere.karst_meta` | `lithosphere.karst` | meta | сводка карста |
| `diagnostic.cryosphere.permafrost_fraction` | `cryosphere.permafrost` | 1 | доля многолетней мерзлоты |
| `diagnostic.cryosphere.active_layer_depth_m` | `cryosphere.permafrost` | m | глубина деятельного слоя |
| `diagnostic.cryosphere.glacier_mask` | `cryosphere.permafrost` | mask | ледники (мерзлота и высота) |
| `diagnostic.cryosphere.permafrost_meta` | `cryosphere.permafrost` | meta | сводка мерзлоты |

### 10.1 Литосферные особенности (static, `lithosphere.features@0.1.0`)

Генерируются из геовходов GEN (`plate_id`, `crust_type`, `province_type`, `boundary_type`,
таблица плит); маски `[ny][nx]`, uint8, `0` = нет особенности, `proxy=True`.

| Поле | Смысл |
| --- | --- |
| `lithosphere.extended_continental_crust` | подводная продолженная континентальная кора (шельф) |
| `lithosphere.island_arc_id` | островная дуга у зоны субдукции (на перекрывающей плите) |
| `lithosphere.slab_edge` | контур зоны субдукции (край слэба) |
| `lithosphere.ophiolite_id` | океаническая кора у коллизии (прокси обдукции) |
| `lithosphere.volcano_id` | вулканические центры на конвергентных границах |
| `lithosphere.pluton_id` | интрузии под вулканами (прокси) |
| `lithosphere.large_igneous_province_id` | крупная магматическая провинция (плотное пятно вулканизма) |
| `lithosphere.aseismic_ridge` | асейсмический хребет (дивергентная граница) |
| `lithosphere.terrane_boundary` | граница террейнов (провинции terrane и островные дуги) |
| `lithosphere.hot_spot_id` | хот-споты (K детерминированных точек) |
| `lithosphere.hot_spot_trail_id` | трек хот-спота назад по движению плиты |
| `lithosphere.seamount_id` | симаунты на треках/хот-спотах в океане |
| `lithosphere.terrane_id` | террейны: провинция terrane, островные дуги, кора у коллизии |
| `lithosphere.transitional_crust` | переходная кора: континентальная клетка у океанической |
| `lithosphere.transform_boundary` | трансформные границы по относительному движению плит |
| `lithosphere.orogenic_belt` | орогенный пояс: конвергенция континентальной коры у континентальной |
| `lithosphere.passive_margin` | пассивная окраина: континент у океана без активного сближения |

Соответствующие срезы `planet.field/1`: `geo.<имя без префикса>` (реестр в `field_export.py`).
