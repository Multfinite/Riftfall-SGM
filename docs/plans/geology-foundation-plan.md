---
id: plans.geology-foundation
title: "План: геологический фундамент Riftfall-SGM — UML и декомпозиция работ"
type: plan
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-11"
question: "Как разложить реализацию Must/Should/Could по геологии/гидрологии/рудам/сейсмике/бассейнам и импорту истории литосферных плит на максимально параллельные волны с проверяемыми точками приёмки"
reader: "Координатор работ по геологии, исполнители GEN-0/SIM-0, QA/аудитор, владелец (точки решения)"
source: "docs/plans/geology-foundation-research.md (T1) [И]; docs/contracts/geology-data-contract.md (T2) [Г]; docs/contracts/planet-state-contract.md [А]; docs/contracts/simulation-delta-storage.md [А]; docs/contracts/phenomenon-plugin-system.md [А]; docs/contracts/world-sim-budgets.md [А]; docs/plans/world-split-gen-sim.md [А/И]; инструменты и тесты репозитория [И]"
---

# План: геологический фундамент Riftfall-SGM

## 0. Границы, легенда, вход

- Документ — **план**, не решение и не код. Статус `draft`, `authority: none`; `approved` не выставляется, коммиты/пуш не выполняются. Т3 изменил **только** файл `docs/plans/geology-foundation-plan.md` [В].
- Метки: `[А]` решение владельца/действующий контракт, `[И]` факт репозитория (путь указан), `[В]` вычислено/выведено, `[Г]` гипотеза/предложение плана, `[?]` открытый вопрос. Строка без метки считается `[Г]`.
- Пути — от корня `Riftfall-SGM`. Указанный в задаче путь `docs/plan/world-split-gen-sim.md` фактически отсутствует; реальный файл `docs/plans/world-split-gen-sim.md` [И/В]. Все планы второго уровня лежат в `docs/plans/`.
- Входные артефакты:
  - T1 `docs/plans/geology-foundation-research.md` — гэп-анализ, риски сеток/бюджетов, открытые вопросы Q1–Q5 [И].
  - T2 `docs/contracts/geology-data-contract.md` — модель `planet.geology/1`, импорт `planet.plate-history/1`, проверки G1–G15, вопросы Q1–Q12 [Г].
  - Базовые контракты `planet.state/1`, `planet.state-delta/1`, `planet.field/1`, реестр плагинов, бюджеты, разделение GEN/SIM [А].
- **Принцип импорта истории плит:** внешний ресурс read-only; SIM не интегрирует угловую скорость и не меняет `plate_id` по тикам [А-требование задачи; Г-механика T2 §7]. GPlates/GPML в ядро не тащится — только тонкий адаптер с нормализацией [И] `tools/planet-gen/ALGORITHMS.md:117` через T1 §4.
- **Ключ к параллелизму:** единственная точка синхронизации — зафиксированные в W0 идентификаторы полей, слои, `tier`, `proxy`, `source` и enums из T2. Код следующих волн пишется **по контрактным ID**, а не по факту наличия поля от соседнего исполнителя. Интеграция — только на контрольных точках W3/W4 [Г].

### 0.1 Что план НЕ делает

- Не симулирует движение плит в SIM, не добавляет GPlates/GPML-зависимость в ядро [А].
- Не меняет `planet.state/1` на `planet.state/2` молча: `event`/`history` — аддитивные ключи, совместимость требует решения владельца (Q1) [?].
- Не ставит `approved`, не меняет код в рамках T3, не коммитит [В].
- Не фиксирует итоговый ранг Must/Should/Could — в репозитории его нет; T1 и T2 расходятся по руде (Q11) [И/?].

## 1. UML: компоненты и потоки

### 1.1 Компонентная диаграмма (GEN / SIM / importer / plugins / fields / export / visualizer)

```mermaid
flowchart TB
  EXT["Внешний ресурс<br/>planet.plate-history/1<br/>manifest + frames + timeline"]

  subgraph GEN["GEN-0 — генерация t=0 (tools/planet-gen)"]
    SRC["Источники: plates.py, field.py, hydro.py<br/>Plate / границы / lakes / rivers"]
    PHG["Phenomenon plugins<br/>generation_initial"]
    IMPG["Plate-history importer<br/>bake-at-gen"]
    BUILDER["state_export.build_t0_state<br/>+ params.py / cli.py"]
    FREG["FIELD_REGISTRY<br/>field_export.py"]
  end

  subgraph STATE["planet.state/1 (t=0)"]
    L["static / initial / diagnostic<br/>+ event / history — Q1"]
    PROV["provenance.externalRefs<br/>inputsDigest / proxy"]
  end

  subgraph SIM["SIM-0 — тик t→t+dt (tools/world-sim)"]
    RT["runtime.py<br/>SimulationContext / event bus / lastTick"]
    SPP["Phenomenon plugins<br/>simulation_tick"]
    IMPS["Plate-history adapter<br/>read-at-sim (cache, read-only)"]
    BUD["budgets.py / FLUX_META<br/>water closure"]
    DELTA["delta.py / delta_apply.py<br/>planet.state-delta/1"]
  end

  subgraph OUT["Экспорт и визуализация"]
    FS["field-slices<br/>planet.field/1"]
    VIEW["Globe viewer<br/>внешний рендер [Г]"]
    REPORT["budget-report.json<br/>run-index.jsonl"]
  end

  EXT -->|"manifestSha256 / frameSha256"| IMPG
  EXT -->|"read-at-sim, без движения плит"| IMPS
  SRC --> PHG
  IMPG --> BUILDER
  PHG --> BUILDER
  BUILDER --> L
  BUILDER --> PROV
  BUILDER --> FREG
  L --> RT
  PROV --> RT
  RT --> SPP
  IMPS -.->|"только атрибуты кадра"| SPP
  SPP --> BUD
  RT --> DELTA
  DELTA --> FS
  FREG --> FS
  FS --> VIEW
  BUD --> REPORT
  RT --> REPORT
```

Пояснения [Г]:
- `IMPG` пишет `static`/`history`; `IMPS` **только читает** кадр и не пишет `static.plate_id`/`omegaDegMy` [А].
- `SPP` — новые плагины `lithosphere.seismicity`, `lithosphere.ore_diagnostics`, `hydrosphere.river_routing`, `hydrosphere.lake_levels`; конфликт `WRITES` ловится реестром [И] `phenomenon-plugin-system.md:63`.

### 1.2 Поток данных (dataflow)

```mermaid
flowchart LR
  A["seed + PlanetParams"] --> GEN["GEN-0:<br/>plates/field/hydro<br/>+ geology plugins"]
  H["plate-history resource<br/>(внешний)"] -->|"bake-at-gen"| GEN
  GEN --> S0["state.t000000.json<br/>planet.state/1"]
  S0 --> SIM["SIM-0:<br/>t → t+dt"]
  H -.->|"read-at-sim: кадр по ageMa"| SIM
  SIM --> S1["state.tNNNNNN.json / delta<br/>planet.state-delta/1"]
  S0 --> SL0["field-slices t=0"]
  S1 --> SLN["field-slices t=N"]
  SL0 --> V["Globe viewer"]
  SLN --> V
  SIM --> BR["budget-report<br/>water closure"]
```

Инварианты потока [И/Г]:
1. `static` задаётся в t=0 и не дронляется тиками; `initial` меняется дельтами; `event`/`history` — append-only (T2 §2).
2. Дельта **не заменяет** field-slice для рендера глобуса [А] `simulation-delta-storage.md:22-24,135-142`.
3. `imported` поля обязаны нести `externalRefs[].status` (`applied|skipped|degraded`); пропуск не молчит [А].

### 1.3 Модель данных ключевых сущностей (class/data model)

```mermaid
classDiagram
  class FieldObject {
    +string kind
    +string units
    +data
    +grid
    +bool nodeGrid
    +bool proxy
    +string source
    +string producer
    +string paramsDigest
    +string recordSchema
    +string tier
  }
  class StateSnapshot {
    +string schema
    +meta
    +grid
    +layers
    +provenance
  }
  class Plate {
    +int plateId
    +string crust
    +float poleLat
    +float poleLon
    +float omegaDegMy
    +float age
    +polygon
  }
  class Province {
    +int terraneId
    +int cratonProvinceId
    +int plateId
  }
  class Boundary {
    +string boundaryId
    +int plateA
    +int plateB
    +string boundaryType
    +float closingMmYr
    +float strainRatePerS
  }
  class Basin {
    +int basinId
    +string basinType
    +float areaKm2
    +float subsidenceMmYr
    +float sedimentThicknessM
  }
  class Fault {
    +int faultId
    +string faultType
    +float slipRateMmYr
    +int boundaryId
  }
  class SeismicEvent {
    +string recordId
    +int t
    +string eventType
    +float magnitudeMw
    +location
    +int faultId
    +int boundaryId
  }
  class OreProspect {
    +string oreClass
    +float orePotential
    +string oreDepositClass
    +float confidence
  }
  class River {
    +string recordId
    +nodes
    +float catchmentAreaKm2
    +float widthM
    +float depthM
    +outlet
  }
  class Lake {
    +int lakeId
    +float spillM
    +float bottomM
    +int outlet
    +float levelM
  }
  class HistoryFrame {
    +string frameId
    +float ageMa
    +string referenceFrame
    +plates
    +boundaries
    +string frameSha256
  }
  class ExternalRef {
    +string refId
    +string resourceId
    +string frameId
    +string mode
    +string status
    +string reason
  }

  StateSnapshot "1" o-- "*" FieldObject : layers
  StateSnapshot "1" o-- "*" ExternalRef : provenance
  Plate "1" --> "*" Province : содержит
  Plate "2" --> "*" Boundary : plateA/B
  Boundary "1" --> "*" Fault : сегмент
  Boundary "1" --> "*" SeismicEvent : sourceBoundaryId
  Fault "1" --> "*" SeismicEvent : faultId
  Basin "1" --> "*" Lake : lake_basin
  River "*" --> "1" Lake : outlet
  Basin "1" --> "*" OreProspect : proxy
  HistoryFrame "1" --> "*" Plate : срез ageMa
  ExternalRef "*" --> "1" HistoryFrame : ссылка
  ExternalRef --> Plate : bake-at-gen, не двигает плиты
```

Источники полей: `FieldObject`/`StateSnapshot` — T2 §1–2 [А/Г]; `Plate` — `plates.py:34-58` [И]; `Boundary` — `field.py:68-99,388-466` [И]; `Lake`/`River` — `hydro.py:84-274` [И]; остальные сущности и связи — T2 §4 [Г].

### 1.3.1 Вариант диаграммы последовательностей (import → gen → sim → export)

```mermaid
sequenceDiagram
  participant O as Владелец/Seeker
  participant R as plate-history resource
  participant I as Importer (GEN)
  participant G as GEN-0 builder
  participant S as planet.state/1
  participant M as SIM-0 runtime
  participant A as read-at-sim adapter
  participant E as Field-slice exporter
  participant V as Globe viewer

  O->>R: выбрать ресурс (Q2/Q10)
  R-->>I: manifest + frame(ageMa) + sha256
  I->>I: валидация, ID map, status
  alt bake-at-gen
    I->>G: static.plate_id / plates / history ref
  else read-at-sim
    I->>S: только externalRefs (status)
  end
  G->>S: build_t0_state (static/initial/diagnostic/event/history)
  S->>M: загрузка t=0 (без генератора)
  M->>A: запрос атрибутов кадра (read-only)
  A-->>M: атрибуты / skipped+причина
  M->>M: плагины тика, budgets, event bus
  M->>S: delta + state.t+dt
  S->>E: export field-slices
  E->>V: кадры t=0..N
```

## 2. Покрытие Must / Should / Could

Ранг в репозитории не зафиксирован [?] (T1 §8 Q1, T2 §10 Q11). Таблица — **рабочая гипотеза плана** [Г], итог за владельцем.

| Тема | Must (база) | Should | Could | Где в коде/контракте | Волна |
| --- | --- | --- | --- | --- | --- |
| Плиты/провинции | `plate_id`, `crust_type`, `crust_age_ma` | `terrane_id`, `craton_province_id` | таксономия террейнов | `plates.py` [И], T2 §4.1 [Г] | G2.1 |
| Границы/деформации | `boundary_type`, `strain_rate` | `strain_rate_s1/s2/azimuth` | мигрирующие границы | `field.py` [И], T2 §4.1 | G2.2 |
| Бассейны | `basin_id`, `basin_type`, `subsidence`, `sediment_thickness` | фазы погружения | 3D геометрия | `hydro.py` [И], T2 §4.2 | G2.3 |
| Разломы | `fault_id`, `fault_type`, `slip_rate` | `fracture_zone_id`, `fault_segment` | сегменты с историей | T2 §4.2 [Г] | G2.2 |
| Сейсмика | `seismic_potential`, `seismic_event` | `seismic_probability`, `focal_mechanism_proxy` | ground-motion, цунами | T2 §4.3 [Г], `ctx.events` [И] | S2.1 |
| Тепло/магматизм | `heat_flow_wm2` | `magmatic_province_id`, `magmatic_activity/event` | геохимия | `energy_volcanic_forcing.py` [И], T2 §4.4 | G2.4/S2.3 |
| Литология | `lithology_class` | `sediment_class/env` | стратиграфия | T2 §4.5 [Г] | G2.4 |
| Руда | `ore_class`, `ore_potential` | `ore_deposit_class`, `ore_confidence` | минеральные ассоциации | T2 §4.6 [Г]; ранг Q11 [?] | G2.4/S2.3 |
| Реки/озёра | `river_network`, `river_mask`, `width`, `lake_id`, `lake_level_m` | `river_discharge_m3s`, `depth`, `catchment_id` | палеодренаж | `hydro.py` [И], T2 §4.7 | G2.5/S2.2 |
| История плит | `externalRefs`, `plate_history_ref`, 1 кадр | multiframe timeline | read-at-sim, палео-пересчёт | T2 §4.8/§7 [Г] | I2.1/I2.2 |

Итог покрытия [В]: все темы T1 §2 имеют хотя бы один Must-уровень. Детальные таксономии переносятся в Should/Could и не блокируют базовую волну.

## 3. Декомпозиция: волны задач

### 3.1 Общая схема волн

| Волна | Название | Вход (gate) | Потоки (параллельно) | Выход / gate |
| --- | --- | --- | --- | --- |
| W0 | Контракты и решения | Т1/Т2/базовые контракты | C0.1 docs ∥ C0.2 Seeker | IDs/tier/enums зафиксированы; Q-решения владельца |
| W1 | Каркас/платформа | W0 | G1.0 ∥ S1.0 ∥ I1.0 ∥ V1.0 (4 исполнителя) | каркас экспорта/рантайма/адаптера/реестра |
| W2 | Сущности и плагины | W1 | G2.1–G2.5 ∥ S2.1–S2.3 ∥ I2.1/I2.2 ∥ V2.1 (до ~10) | все поля и плагины по контрактным ID |
| W3 | Бюджеты, QA, аудит | W2 | Q3.1 ∥ Q3.2 ∥ Q3.3 ∥ Q3.4, затем A3.1 | отчёт проверок G1–G15, F1–F6 |
| W4 | E2E и сдача | W3 | E4.1 ∥ E4.2 | gen→sim→globe smoke, итоговый отчёт |

Последовательно только: `W0 → W1 → W2 → W3 → W4` и внутри W3 переход к аудиту A3.1 [Г]. Всё остальное — параллельно по непересекающимся зонам файлов.

### 3.2 Карточка задачи (шаблон исполнения)

Каждая задача исполняется по четырём полям; проверка — **сразу до перехода к следующему шагу** [Г]:

```text
ID: <wave.stream.n>
Вход: <пути/артефакты/ID контракта>
Действие: <конкретное изменение, без догадок>
Результат: <путь артефакта и его формат>
Критерий проверки: <команда/тест/условие, которое должно быть true>
```

### 3.3 W0 — контракты и точки решения (sequential gate)

| ID | Поток / зона | Вход → действие → результат | Роль | Зависимости | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| C0.1 | `docs/contracts/geology-data-contract.md`, смежные `docs/contracts/*.md` (cross_scope — объявить) | T1+T2+базовые контракты → снять `[?]` по слоям `event`/`history`, aliases, `tier`, формату записи; зафиксировать v0.2 → draft v0.2 | Executor (docs) | — | все Q из T2 §10 имеют статус `resolved` или `deferred-to-owner`; `approved` не выставлен |
| C0.2 | `docs/plans/` (записка-исследование), без кода | T2 §7/Q2/Q10 → найти конкретный внешний ресурс: citation/license/url, формат, `ageRange`, `referenceFrame`, доступ → записка с рекомендацией | Seeker (через КУО, не напрямую к другим отделам) | — | в записке есть источник с URL и лицензией; неизвестное помечено `[?]`; нет ключей/секретов |
| C0.3 | ревью C0.1 | draft v0.2 → проверить машинную читаемость, отсутствие переопределений `planet.state/1`, непротиворечивость enums → список замечаний | Reviewer (модель ≠ модели C0.1) | C0.1 | замечания закрыты или эскалированы владельцу; конфликт `WRITES` не допущен |
| C0.4 | точки решения владельца | Q1, Q2, Q4, Q5, Q6, Q7, Q8, Q9, Q10, Q11 → решение → запись в `meta/decisions/` (по правилам репозитория) | Владелец (не агент) | C0.1, C0.2 | каждое решение имеет ID и источник; без решения блокирующие задачи помечаются `[?]` |

**Параллелизм W0:** C0.1 ∥ C0.2; C0.3 после C0.1; C0.4 после C0.1+C0.2. Блокирующие решения для W1 — Q1 (слои) и Q4 (хранение событий); для W2 — Q2/Q10 (ресурс), Q5/Q6/Q11 (ранг/пороги/таксономия); для I2.2 — Q7/Q8.

### 3.4 W1 — каркас/платформа (4 параллельных потока)

| ID | Поток | Зона файлов | Вход → действие → результат | Роль | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| G1.0 | GEN export plumbing | `tools/planet-gen/planetgen/state_export.py`, `params.py`, `cli.py`, `tools/planet-gen/tests/test_state_export.py` | T2 §1/§2 → добавить в `build_t0_state` карточки полей с `kind/units/data/grid/layout/tier/source/proxy/recordSchema` и `provenance.proxy`; параметры в `PlanetParams` → расширенный `state.t000000.json` | Executor | `test_state_export.py`: форма `[ny][nx]`/`[ny+1][nx+1]`, нет NaN/Inf, у каждого геополя `tier` и `units`; G2/G14 зелёные |
| S1.0 | SIM scaffolding | `tools/world-sim/worldsim/runtime.py` (`FLUX_META`, event bus, `lastTick`), `plugins.py`, `budgets.py`, `__main__.py`, `tests/test_plugins_registry.py`, `tests/test_noop_skip_diagnostics.py` | T2 §8 + `phenomenon-plugin-system.md` → зарегистрировать новые `WRITES`/`READS`,flux-метаданные `kind: proxy_forcing`, checksum事件 → каркас SIM с уникальными WRITES | Executor | `test_plugins_registry.py` ловит дубликат ID и конфликт WRITES; `test_noop_skip_diagnostics.py`: no-op плагин не портит новые поля; G9 зелёный |
| I1.0 | Import adapter skeleton | `tools/planet-gen/planetgen/plate_history/` (новое [Г]), `tests/test_plate_history_import.py` (новое [Г]) | T2 §7.1–7.3 → reader manifest/frame/timeline, валидация `schema/sha256/ageMa`, ID-map, `status/applied/skipped/degraded`, тестовый fixture → скелет адаптера | Executor + Seeker (данные) | тест на fixture: считывает кадр, считает digest, при отсутствии кадра пишет `skipped` с причиной; G8 зелёный; ядро не зависит от XSD/GML |
| V1.0 | Field-slice registry | `tools/planet-gen/planetgen/field_export.py` (`FIELD_REGISTRY`), `tools/world-sim/worldsim/field_export.py`, оба `tests/test_field_export.py` | T2 §8/Q9 → аддитивно добавить fieldId для геосрезов, описать layout → реестр и CLI `--export-fields` | Executor | тесты Field Export F1–F6 на новом fieldId; старые id не переименованы; G12 зелёный |

Критические зависимости W1: все четыре потока зависят **только от W0**, не друг от друга — писать код можно одновременно. G1.0 и S1.0 синхронизируются через «контракт ID» из C0.1, а не через общий файл.

### 3.5 W2 — сущности и плагины (до ~10 параллельных потоков)

**GEN-0 (plugins `generation_initial` + экспорт в t=0):**

| ID | Зона файлов | Вход → действие → результат | Роль | Зависимости | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| G2.1 | `phenomenon_plugins/lithosphere_plates.py` [Г], `state_export.py`, `tools/planet-gen/tests/test_plates.py` | `plates.py` вычисляет → `plate_id`, `crust_type`, `crust_age_ma` (Q3), `terrane_id`, `craton_province_id` → static + table `plates` | Executor | G1.0, Q3/Q11 | G4 (каждая ячейка), G5 (ссылки), G6 (enum `crust_type`); покрытие сферы = 1 [И] |
| G2.2 | `phenomenon_plugins/lithosphere_boundaries.py`, `lithosphere_faults.py` [Г], `tests/test_field_export.py` | `field.py` сетки `converge/ridge/trench/rift/transform` + `closing_grid` [И] → `boundary_id/type`, `strain_rate`, `fault_id/type/slip_rate` → static/table/diagnostic | Executor | G1.0, Q6 | G6 enum `boundary_type/fault_type`, согласование знака `slip_rate` (T2 §6.4), детерминизм |
| G2.3 | `phenomenon_plugins/lithosphere_basins.py` [Г], `tests/test_hydro.py` | `hydro.py::find_lakes` (level/spill/bottom/cells) [И] → `basin_id/type`, `lake_basin`, `subsidence`, `sediment_thickness` → static/initial | Executor | G1.0 | все `lake_id`/resolver разрешаются; нет висячих ссылок (G5); `lake_level_m >= 0` (G15) |
| G2.4 | `phenomenon_plugins/lithosphere_ore.py`, `energy_heat_flow.py`, `lithosphere_lithology.py` [Г] | G2.1–G2.3 прокси + `energy_volcanic_forcing.py` [И] → `lithology_class`, `ore_class/potential`, `heat_flow_wm2` → diagnostic/initial | Executor | G1.0; данные G2.1–G2.3 по контрактным ID (код — параллельно) | G7 (`proxy:true` + `provenance.proxy`), G6 enum `ore_class/lithology_class`, Q5 пороги зафиксированы |
| G2.5 | `phenomenon_plugins/hydrosphere_rivers.py` [Г], `tests/test_hydro.py`, `tests/test_geojson.py` | `hydro.py::flow_directions/trace_rivers` [И] → `river_network` (id/узлы/водосбор), `river_mask`, `width`, `lake_id`, начальный `river_discharge` → static/initial | Executor | G1.0 | физический порядок priority-flood→озёра→направления→реки сохранён [И]; `outlet` валиден; G5/G15 |

**SIM-0 (plugins `simulation_tick`):**

| ID | Зона файлов | Вход → действие → результат | Роль | Зависимости | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| S2.1 | `tools/world-sim/plugins/lithosphere_seismicity.py` [Г], `tests/test_runtime_smoke.py` | G2.2 `boundary_type`/`strain_rate` + S1.0 event bus → `seismic_potential` (diagnostic), `seismic_event` (append-only), `seismic_probability` → event + mirror в `lastTick.events` | Executor | S1.0, G2.2 (ID), Q4 | G9 (static не меняется), G10 (recordId уникален, зеркало совпадает); детерминированный RNG-поток |
| S2.2 | `plugins/hydrosphere_river_routing.py`, `hydrosphere_lake_levels.py`, `hydrosphere_groundwater.py` [Г], `tests/test_runtime_smoke.py` | G2.5 `river_network`/`lake_id` + S1.0 → `river_discharge_m3s`, `lake_level_m`, `groundwater_m`; сток по сети → initial + flux | Executor | S1.0, G2.5 (ID) | G15: `>=0`, замыкание global water без молчаливого clamp; `world-sim-budgets.md:51-56` |
| S2.3 | `plugins/lithosphere_ore_diagnostics.py`, `energy_heat_flow_tick.py` [Г] | G2.4 + S1.0 → производные `ore_potential`/`magmatic_activity`/`heat_flow` → diagnostic/flux | Executor | S1.0, G2.4 (ID) | G7 proxy, flux в `fluxMeta`; SIM не меняет static (G9) |

**Импорт истории плит:**

| ID | Зона файлов | Вход → действие → результат | Роль | Зависимости | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| I2.1 | `plate_history/` + `state_export.py` + `phenomenon_plugins/plate_history_bake.py` [Г] | I1.0 + выбранный ресурс → режим `bake-at-gen`: запечь кадр в `static.plate_id/plates`, записать `plate_history_ref` + `externalRefs.mode=bake-at-gen` | Executor | I1.0, G2.1, C0.4 (Q10) | G8 status задан; G13 детерминизм при одинаковом `resourceSha256`; Q7/Q8 не блокируют MVP |
| I2.2 | `tools/world-sim/worldsim/services/plate_history_adapter.py` [Г], `tests/` [Г] | I1.0 + S1.0 → режим `read-at-sim`: чтение кадра по `ageMa`, кэш last-known-good, timeout/read-only fallback, отказ → `skipped`+причина | Executor (по образцу `population_service_adapter`) | I1.0, S1.0, C0.4 (Q7/Q8) | G9: ни один плагин не меняет `omegaDegMy`/`plate_id`; при отсутствии ресурса — `status: skipped`, не «нулевая история»;吃完 timeout/cached fallback |

**Визуализация/экспорт:**

| ID | Зона файлов | Вход → действие → результат | Роль | Зависимости | Критерий проверки |
| --- | --- | --- | --- | --- | --- |
| V2.1 | `field_export.py` (GEN+SIM), `tests/test_field_export.py`, `tests/test_e2e_gen_to_sim_globe.py`, `tests/test_delta_only_globe_slices.py` | V1.0 + готовые поля G2.x/S2.x → растеризовать `lithosphere.plate_id`, `seismic_potential`, `ore_class`, `heat_flow_wm2`, `hydrosphere.river_mask` в field-slices → набор срезов | Executor | V1.0; поля по мере готовности | G12/F1–F6; `delta apply → field-slice` для ключевых кадров; viewer читает срез, не дельту |

### 3.6 W3 — бюджеты, QA, аудит

| ID | Что проверяет | Роль | Зависимости | Критерий |
| --- | --- | --- | --- | --- |
| Q3.1 | G1–G8, G10, G13, G14: схема, форма, tier, ссылки, enums, proxy, история, уникальность recordId, побайтовый детерминизм, layout | Reviewer (модель ≠ исполняющих) | W2 | отчёт с Results по каждому чеку; падающий тест исправляется, не отключается [А] |
| Q3.2 | G15 + budgets: global water closure, `lake_level/river_discharge >= 0`, отсутствие молчаливого clamp, flux-учёт | Executor + Reviewer | S2.2, S1.0 | `planet.budget-report/1` status `ok` (или `warn` с причиной); дрейф в лимите |
| Q3.3 | G9 + G11: SIM не меняет `static.plate_id`/`omegaDegMy`; дельта применяется к базовому снимку со новыми слоями | Reviewer | W2 | `test_delta.py`, `test_delta_apply_cli.py` зелёные; event/history восстанавливаются |
| Q3.4 | G12 + F1–F6: field-slices t=0 и t=N читаются globe viewer | Reviewer | V2.1 | `test_e2e_gen_to_sim_globe.py`, `test_delta_only_globe_slices.py` зелёные |
| A3.1 | Независимый аудит отдела перед объявлением готовности | Auditor (уровень отдела) | Q3.1–Q3.4 | вердикт аудита; ПУО не сообщает ПВУ о готовности до аудита [А] `readiness-gates` |

### 3.7 W4 — E2E и сдача

| ID | Зона | Действие | Роль | Критерий |
| --- | --- | --- | --- | --- |
| E4.1 | `tools/world-sim/tests/test_e2e_gen_to_sim_globe.py`, `test_cli_gen_to_sim_smoke.py` | GEN выдаёт валидный `state/1` + manifest + budget → SIM читает t=0 без генератора, делает N тиков → field-slices → viewer | Executor + Reviewer | полный прогон без NaN/Inf, бюджеты в допуске, provenance плагинов записан |
| E4.2 | `docs/plans/geology-foundation-plan.md`, `docs/lessons/` [Г] | Обновить статус волн, зафиксировать открытые вопросы и уроки импорта | Executor (docs) | итоговый отчёт по WF-05; `approved` не выставляется |

### 3.8 Матрица параллельности (кто кого не ждёт)

- W0: `C0.1 ∥ C0.2`; C0.3 после C0.1; C0.4 после обоих [Г].
- W1: `G1.0 ∥ S1.0 ∥ I1.0 ∥ V1.0` — **4 исполнителя**, зоны файлов не пересекаются (GEN `state_export/cli/params`, SIM `runtime/plugins/budgets`, importer `plate_history/`, export `field_export/`) [В].
- W2: `G2.1 ∥ G2.2 ∥ G2.3 ∥ G2.4 ∥ G2.5 ∥ S2.1 ∥ S2.2 ∥ S2.3 ∥ I2.1 ∥ I2.2 ∥ V2.1` — **до ~11 потоков**. Прямые зависимости G2.2→S2.1 и G2.5→S2.2 идут **по контрактным ID**, поэтому код пишется параллельно; интеграция — в W3/W4 [Г].
- W3: `Q3.1 ∥ Q3.2 ∥ Q3.3 ∥ Q3.4`, затем `A3.1` [А].
- W4: `E4.1 ∥ E4.2` [Г].
- Последовательно только цепочка волн и аудит [Г].

## 4. Риски, открытые вопросы, точки решения владельца

### 4.1 Перенос из T1 §6/§8 и T2 §10

| ID | Вопрос / риск | Метка | Предложенное решение плана | Точка решения | Блокирует |
| --- | --- | --- | --- | --- | --- |
| Q1 | `event`/`history` — аддитивное расширение `planet.state/1` или `state/2`? | [?] | Аддитивные ключи; старый ридер игнорирует; совместимость подтвердить владельцу | C0.4 | G1.0, S1.0, W3 QA |
| Q2 | Кто обновляет `simulation-delta-storage.md` под новые классы слоёв? | [?] | Назначить владельца контракта в C0.4; обновление — поток C0.1 | C0.4 | Q3.3 |
| Q3 | Перевод `Plate.age` (0..1) → `crust_age_ma` | [Г][?] | Линейная шкала 0..1 → 0..`ageRange[1]` Ma, `proxy:true`;.range фиксируется в C0.1 | C0.4 | G2.1 |
| Q4 | Каноническое хранилище событий: `layers.event` vs `lastTick.events` | [?] | `layers.event` — канон, `lastTick.events` — зеркало; расхождение тестируется | C0.4 | S2.1, Q3.1 |
| Q5 | Пороги `ore_class`, веса прокси | [Г][?] | Таблица весов в контракте; Seeker ищет референс; MVP — грубый класс | C0.4 + C0.2 | G2.4, S2.3 |
| Q6 | Утверждённая таксономия `boundary_type`/`fault_type` | [Г][?] | Использовать T2 §5.2/§5.3 как draft enum | C0.4 | G2.2, Q3.1 |
| Q7 | Интерполяция кадров истории (nearest vs linear) | [Г][?] | MVP — `nearest`; linear — Could | C0.4 | I2.2 |
| Q8 | Палео-reference frame → сетка планеты | [Г][?] | MVP — без поворота, хранить `referenceFrame` строкой; поворот — Could | C0.4 | I2.2 |
| Q9 | Расширение реестра `planet.field/1` | [?] | Аддитивные fieldId в V1.0 | C0.4 | V1.0, V2.1 |
| Q10 | Конкретный внешний ресурс (citation/license/url) | [?] | Seeker C0.2 готовит 2–3 кандидата; владелец выбирает | C0.4 | I1.0 (реальные данные), I2.1/I2.2 |
| Q11 | Расхождение рангов: T1 руда `Could` vs T2 `ore_class` `must` | [И][?] | План держит базовую руду в Must как гипотезу; итог за владельцем | C0.4 | G2.4, приёмка |
| Q12 | Семантика `sparse` при добавлении record за концом массива | [?] | Для event/history использовать `set` всего `data` вместо `sparse` | C0.4 | Q3.3 |

### 4.2 Риски реализации и митигации [И/Г]

| Риск | Суть | Митигация | Проверка |
| --- | --- | --- | --- |
| Расхождение сеток | `elevation_m` — node `[ny+1][nx+1]`, новые поля — cell `[ny][nx]` [И] | Явный `grid/layout` в каждой карточке поля | G14 + unit-тест формы |
| Static vs дельты | Новые бассейны/сеть/руды должны попасть в t=0, иначе не восстановятся [И] | Экспорт в GEN, SIM только читает | G9, G11 |
| Инфляция прокси | Много полей уже `proxy:true` [И] | Обязательный `proxy` + `provenance.proxy` | G7 |
| Детерминизм |_NEW плагины со собственным RNG [И] `volcano.py:44` | Свои RNG-потоки/seed; побайтовая идемпотентность | G13, `test_determinism.py` |
| Нет внешнего адаптера | GPlates/GPML отклонён [И] | Тонкий адаптер + `inputsDigest`, без XSD/GML в ядре | I1.0 тест на fixture |
| Бюджеты воды | `lake_level`/`river_discharge` обязаны быть >=0 без clamp [И] | Новые water-поля только с budget-чеком | G15 |
| Конфликт WRITES | Несколько плагинов пишут одно поле [И] | Уникальные WRITES, topo-order по DEPENDS_ON | `test_plugins_registry.py` |
| Дублирование событий | `layers.event` vs `lastTick.events` [?] | Канон + зеркало, тест совпадения | G10 (Q4) |
| Отказ ресурса | Нет кадра/таймаут | `status: skipped/degraded` + причина; cached last-known-good | G8, I2.2 |

### 4.3 Рекомендация по порядку снятия блокировок [Г]

1. Немедленно (до W1): Q1, Q4 — иначе каркас слоёв/событий переделывается.
2. Перед W2: Q2/Q10 (Seeker + владелец), Q3, Q5, Q6, Q11.
3. Перед I2.2: Q7, Q8.
4. Перед W3/W4: Q2 (обновление delta-контракта), Q9, Q12.

Если решение не принято — задача выполняется на `[Г]`-варианте с явной пометкой `[?]` и пересматривается на контрольной точке [Г]. Ни один агент не ставит `approved` вместо владельца [А].

## 5. Проверки приёмки (сводка)

| Группа | Источник | Чeki |
| --- | --- | --- |
| Контракт/схема | T2 §9 | G1–G8: schema, units/data, tier, покрытие, ссылки, enums, proxy, история |
| SIM/events/delta | T2 §9 | G9–G11, G13, G14: неизменяемость static, append-only, восстановление дельтой, детерминизм, layout |
| Field-slice | `field-export-format.md` F1–F6, T2 G12 | срезы t=0 и t=N, globe viewer |
| Бюджеты | `world-sim-budgets.md`, T2 G15 | water closure, `>=0`, без clamp, flux-учёт |
| E2E | `test_e2e_gen_to_sim_globe.py`, `test_cli_gen_to_sim_smoke.py` | gen→sim→globe без NaN/Inf, provenance записан |

Проверки соразмерны правке [А]; полный `run_checks.py` — только при изменении каркаса/контрактов/схем (C0.1) или по явной просьбе.

## 6. Источники

- `[И] docs/plans/geology-foundation-research.md` (T1) — гэп, aliases, риски, Q1–Q5.
- `[Г] docs/contracts/geology-data-contract.md` (T2) — модель, импорт, G1–G15, Q1–Q12.
- `[А] docs/contracts/planet-state-contract.md` — `planet.state/1`, классы полей, версионирование.
- `[А] docs/contracts/simulation-delta-storage.md` — дельты, field-slice, восстановление.
- `[А] docs/contracts/phenomenon-plugin-system.md` — registry, фазы, PROVIDES/READS/WRITES, политика ошибок.
- `[А] docs/contracts/world-sim-budgets.md` — бюджеты water/energy/mass/ice.
- `[А/И] docs/plans/world-split-gen-sim.md` — разделение GEN-0/SIM-0, матрица параллельности A/B.
- `[И] tools/planet-gen/planetgen/{plates,field,hydro,state_export,field_export,cli,params}.py` — точки интеграции GEN.
- `[И] tools/world-sim/worldsim/{runtime,budgets,delta,field_export}.py` и `tools/world-sim/plugins/` — точки интеграции SIM.
- `[И] tools/world-sim/tests/{test_e2e_gen_to_sim_globe,test_delta_only_globe_slices,test_plugins_registry,test_determinism,test_field_export}.py` — тесты приёмки.

---

**Проверено:** все `[И]` сверены с путями/строками T1/T2 и списком файлов репозитория; `[В]` — по факту отсутствия `docs/plan/` и количеству параллельных потоков; `[Г]` и `[?]` помечены места без принятого решения. Код не изменялся, `approved` не выставлен, коммиты/пуш не выполнялись.
