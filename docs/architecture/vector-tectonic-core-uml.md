# Промежуточный дизайн: vector-native тектоническое ядро (UML)

---
id: architecture.vector-tectonic-core-uml
title: "Промежуточное проектирование: векторное тектоническое ядро (плиты, движение, границы, фаулты)"
type: architecture-design
status: draft (intermediate design)
visibility: internal
version: "0.2.0"
updated: "2026-12-22"
question: "Как устроить векторно-нативное ядро плит и их движения, чтобы производные (хребты, рифты, субдукция, швы, трансформ-фаулты) строились чистыми векторными дугами без растровых откатов, и как мигрировать с растрового происхождения и sim/L2/L3 контракта?"
reader: "Разработчики planet-gen / world-sim, ревьюер/аудитор, ПВУ/ПУО; следующие волны миграции ядра."
source: "tools/planet-gen: vector_voronoi.py, vector_features.py, field.py, plates.py, tectonics.py, state_export.py, litoform_view.py; docs/contracts/planet-map-l1-l2-l3.md, geology-data-contract.md; решения владельца 2026-12 (vector-first, no raster fallback для дуг движения)."

---

# Промежуточное проектирование: vector-native тектоническое ядро

Статус: это **архитектурный дизайн**, а не сертификация готового кода. Волны 1–3 в основном реализованы и закоммичены в `agent/l1-l3-work`: векторный движок дуг и фаултов от движения, запрет растрового отката для граничных/фаултовых панелей, векторные Voronoi-ядра, `build_plates`/`advance_plates` на векторном покрытии без label-сетки (A6/A7), удалён ny×nx классификатор из GEN (B3/C3), просмотрщик без растрового фолбэка (D2), однонаправленный мост «вектор → диагностическая сетка» в SIM (`worldsim/vector_bridge.py`, E1/E2) и обновлённые контракты (E3/E4). Ниже зафиксированы границы, гейты и оставшиеся риски, чтобы не выдавать неполное за готовое ядро.

Связанные документы: [`geologic-processes-uml.md`](geologic-processes-uml.md), [`system-uml.md`](system-uml.md), [`../contracts/planet-map-l1-l2-l3.md`](../contracts/planet-map-l1-l2-l3.md), [`../contracts/geology-data-contract.md`](../contracts/geology-data-contract.md), [`../plans/vector-first-transition-plan.md`](../plans/vector-first-transition-plan.md).

## 1. Контекст и проблема

Исторически ядро родилось растровым, и векторный слой был наложен оверрайдом с переходным растровым фолбэком. Три источника растра:

1. **Рождение геометрии** — плиты генерируются как взвешенный Voronoi-растр (`plates._label_grid`, сетка ~720×360), а `trace_outlines` марширует по меткам и векторизует их; `tectonics.advance_plates` перерастеризует покрытие на каждом шаге. Точное общее ребро с парами соседей существует только на марше и теряется после независимого сглаживания/упрощения колец.
2. **Sim/L2/L3 контракт** — `world-sim`, L2/L3 и `planet.geology` поля потребляют растровые `boundary_type`, `fault_id/type`, `fault_slip_rate`, `strain_rate`; цикл `ny×nx` в `_plate_geo_inputs` их производит.
3. **Переходный фолбэк** — в сборщике векторных записей и во вьювере отсутствие векторной дуги подменялось контуром/точками из маски (регрессия v15: `Transform MultiPolygon` вместо дуги). Это страховка для старых state/тестов, а не целевая архитектура.

Правило владельца: для межплитных границ и фаултов **растрового отката быть не должно** — только векторная дуга относительного движения; нет дуги — честный пропуск/пустая панель, а не пиксельная маска, выданная за границу. Растр может остаться только как одноразовый импорт покрытия и как явный вторичный кэш для легаси-потребителей, но не как источник и не как фолбэк векторного продукта.

Важная физическая граница: **внутриплитные** объекты (hotspot/LIP, симаунты, пассивные окраины, бассейны, переходная/продолженная кора) не являются межплитными Эйлеровыми дугами. Они не выводятся из относительного движения плит; для них нужны собственные векторные точечные/полигональные источники состояния. Растровые proxy для них — это единственное текущее представление самих объектов, а не откат граничной дуги; в векторное движение их не выдумывают.

## 2. Целевая компонентная архитектура

Слои: векторное покрытие и топология дуг → Эйлерово движение и компоненты скорости → движок типизации границ/фаултов → векторные записи state → view/экспорт и потребители. Растровое происхождение и растровая классификация помечены как legacy: на волнах 2–3 они либо заменяются, либо остаются явным однонаправленным кэшем до миграции потребителей; фолбэка векторного продукта в растр нет.

```mermaid
flowchart TB
  subgraph PLATE["Плиты и тектоника"]
    PB["plates.build_plates: seeds, weights, radii, crust, Euler poles"]
    ADV["tectonics.advance_plates: шаги dt_my, эволюция полюсов"]
    OUT["Plate.outline: сглаженные lon/lat кольца + pole/omega/crust"]
    PB --> OUT
    ADV --> OUT
  end

  subgraph VCORE["Векторное тектоническое ядро (цель)"]
    VV["vector_voronoi: сферический взвешенный Voronoi, биссекторные дуги (i,j)"]
    TOPO["SharedArc топология: общие рёбра, пары плит, шов ±180, полюса"]
    MOT["field.PlateMotion velocity=ω×r; motion_components: normal/strike"]
    ENG["vector_features: derive_boundaries_from_outlines / typed_lines_from_shared_edges; classify_boundary"]
    FAULT["Типизированные дуги: Ridge/Rift/Subduction/Suture/Transform/Fracture + slip"]
    VV --> TOPO
    OUT --> ENG
    TOPO --> ENG
    MOT --> ENG
    ENG --> FAULT
  end

  FAULT --> REC["vector_records_from_features: override-only, без raster line fallback"]
  OUT --> REC
  REC --> ST["state static: lithosphere.plate_outlines + lithosphere.vector_features (canonical)"]
  ST --> VIEW["litoform_view: векторные дуги/точки; GeoJSON; L1"]
  ST --> SIM["world-sim plugins"]
  ST --> L23["L2 map-plan / L3 projection / mod generator"]
  ST --> PG["PostgreSQL world schema + deltas (причинность)"]

  LEGACY["LEGACY raster (wave 2-3): _label_grid, trace_outlines, ny×nx boundary/fault/strain/slip, mask line proxies, viewer mask render"]
  LEGACY -.->|"origin replaced by vector coverage arcs"| VV
  LEGACY -.->|"one-way derived cache until consumers migrate"| SIM

  classDef target fill:#eafaf1,stroke:#1e8449,color:#145a32;
  classDef legacy fill:#fdecea,stroke:#c0392b,stroke-dasharray:5 5,color:#7b241c;
  class VV,TOPO,MOT,ENG,FAULT,REC,ST,VIEW target;
  class LEGACY legacy;
```

## 3. Классы и связи

Имена и методы соответствуют коду; `<<legacy>>` — то, что мигрирует/удаляется, `<<utility>>`/`<<callable>>` — без состояния. Сложные generic-типы в диаграмме опущены (простые имена), сигнатуры уточняются в коде и контрактах.

```mermaid
classDiagram
  class Plate {
    +int plate_id
    +tuple seed_point
    +str crust
    +float pole_lat
    +float pole_lon
    +float omega_deg_my
    +list outline
    +float weight
    +float age
  }
  class VectorCoverage {
    +vector_voronoi(sites, domain) cells_edges
    +spherical_bisector(si, sj, wi, wj) circle
    +sample_bisector_lonlat(params, n) pts
  }
  class SharedArc {
    +int plate_a
    +int plate_b
    +list geometry_lonlat
    +split_antimeridian() arcs
  }
  class PlateMotion {
    +Plate plate
    +vec3 axis
    +float omega_rad_per_year
    +velocity(r) vec3
  }
  class MotionComponents {
    <<utility>>
    +motion_components(mi, mj, r, si, sj) tuple
    +_boundary_kind(mi, mj, r, si, sj) str
  }
  class BoundaryClassifier {
    <<callable>>
    +classify(p, q, lon, lat) str
  }
  class TypedBoundary {
    +str litoform
    +str motion_kind
    +geometry LineString
    +float normal_speed
    +float strike_speed
  }
  class FaultArc {
    +float slip_mm_yr
    +str fault_kind
  }
  class VectorFeatureRecord {
    +str recordId
    +str litoform
    +geometry
    +dict properties
  }
  class RasterLabelGrid {
    <<legacy>>
    +_label_grid() labels
    +trace_outlines() rings
    +_cells_from_labels() cells
  }
  class RasterClassification {
    <<legacy>>
    +boundary_type grid
    +fault_id grid
    +fault_type grid
    +strain_rate grid
    +slip_rate grid
  }

  Plate "1" *-- "*" SharedArc : outline arcs
  VectorCoverage ..> SharedArc : builds pair topology
  Plate "1" --> "1" PlateMotion : Euler pole and omega
  PlateMotion ..> MotionComponents : velocity at r
  SharedArc ..> BoundaryClassifier : midpoint pair and lonlat
  MotionComponents ..> BoundaryClassifier : normal and strike
  BoundaryClassifier ..> TypedBoundary : kind code crust
  TypedBoundary <|-- FaultArc : strike-slip derivative
  SharedArc "1" --> "*" TypedBoundary : typed segments
  TypedBoundary ..> VectorFeatureRecord : override-only record
  RasterLabelGrid ..> SharedArc : superseded by vector coverage
  RasterClassification ..> TypedBoundary : superseded by motion arcs
```

Пояснение: `boundary_type_code` (GEN `convergent/divergent/transform` + кора + наличие скольжения → канонический код 0..12) остаётся тонкой функцией-атрибутом, но применяется к векторной дуге и её скоростям, а не к растровой ячейке. `Plate.outline` уже несёт сглаженные lon/lat кольца; общий край между независимо сглаженными кольцами теряет точное совпадение — поэтому точные пары соседей живут в coverage-топологии (`vector_voronoi`), а outline-движок использует векторный пространственный индекс и wrapped point-to-segment добор соседа как практический мост до волны 2.

## 4. Последовательность: покрытие, движение, типизация, выдача

Физика на дуге: `v_rel = ω_A×r − ω_B×r`; нормальная компонента `normal_speed` отвечает за сближение/расхождение, касательная `strike_speed` — за сдвиг. Это исправляет ошибку v15: для трансформа нормаль ~0, поэтому скольжение нельзя мерить через `|approach|`; оно берётся из тангенциальной компоненты (`field.motion_components`).

```mermaid
sequenceDiagram
  participant GEN as build_plates / advance_plates
  participant VV as VectorCoverage
  participant ARC as SharedArc topology
  participant MOT as PlateMotion + motion_components
  participant ENG as Boundary/Fault engine
  participant REC as vector_records override-only
  participant ST as state vector tables
  participant OUT as SVG / GeoJSON / L1
  participant SIM as world-sim / L2 / L3

  GEN->>VV: sites, weights, radii, Euler poles
  VV->>ARC: spherical weighted bisector arcs with pair (i,j)
  Note over VV,ARC: seam ±180, polar caps, small-plate rescue; parity wave 2
  loop each shared arc midpoint r and plate pair p,q
    ARC->>MOT: velocity ωp×r and ωq×r, seeds p,q
    MOT-->>ENG: normal_speed, strike_speed, total
    ENG->>ENG: motion kind + crust + boundary_type_code
    ENG->>ARC: Ridge/Rift/Subduction/Suture/Transform/Fracture + slip
  end
  ARC->>REC: typed Line/MultiLineString arcs
  Note over REC: no raster centerline/contour fallback for motion arcs; missing arc = no record
  REC->>ST: lithosphere.plate_outlines + lithosphere.vector_features canonical
  ST->>OUT: vector geometry only for boundary/fault panels
  ST->>SIM: arcs/attributes, or explicit one-way derived cache until wave 3
```

## 5. Состояния границы и фаулта

Нормаль и сдвиг разделяют три режима; активное тангенциальное скольжение отличает трансформ-фаулт от малоактивной зоны трещин. Пассивная окраина и широкий ороген — не одиночные Эйлеровы дуги: это внутриплитная кора/зона деформации, и в эту машину состояний они не входят (собственные полигональные векторные источники).

```mermaid
stateDiagram-v2
  [*] --> SharedArc
  SharedArc --> Divergent : normal approach below minus 5
  SharedArc --> Convergent : normal approach above plus 5
  SharedArc --> StrikeSlip : normal near zero, strike above 5
  Divergent --> MidOceanRidge : both oceanic crust
  Divergent --> ContinentalRift : continental involved
  Convergent --> SubductionZone : oceanic plate involved
  Convergent --> Suture : continental collision
  StrikeSlip --> TransformFault : active strike slip mm per yr
  StrikeSlip --> FractureZone : inactive low slip remnant
  MidOceanRidge --> [*]
  ContinentalRift --> [*]
  SubductionZone --> [*]
  Suture --> [*]
  TransformFault --> [*]
  FractureZone --> [*]
```

Порог `±5 мм/год` — существующий порог `_boundary_kind`/`has_slip`; для фаулта используется именно касательная скорость, а не нормальный `approach`.

## 6. Поток миграции волнами и гейты паритета

Правило: каждая волна переключает реальный путь генерации/потребления и закрывается зелёными тестами + регенерацией сида `0x5eed`; без паритета переключение не коммитится как готовое. Растровый фолбэк для дуг движения уже удалён (волна 1); оставшийся растр — это происхождение покрытия и sim-контракт, которые мигрируют волнами 2–3, а не silently fallback.

```mermaid
flowchart TB
  START(["Wave 1 done: vector arc + Euler motion + strike-slip faults; override-only records; viewer no raster fallback for MOTION_ARC_LITOFORMS; vector Voronoi planar + spherical bisector kernels and tests"]) --> W2
  subgraph W2["Wave 2: vector coverage origin + tectonic evolution"]
    A1["spherical weighted shared arcs: seam ±180, polar caps, radii"] --> A2["small-plate rescue / areas parity with raster coverage"]
    A2 --> A3["replace _label_grid + trace_outlines in build_plates"]
    A3 --> A4["vector Euler evolution in advance_plates; shared topology preserved"]
  end
  W2 --> G1{"parity seed 0x5eed: plates 114, arc/boundary counts, tests, SVG + GeoJSON?"}
  G1 -->|no| FIX2["fix geometry/topology; do not switch live path"] --> A1
  G1 -->|yes| W3
  subgraph W3["Wave 3: consumers and raster deletion"]
    B1["world-sim / L2 / L3 read arcs or explicit one-way raster cache"] --> B2["remove ny×nx classification, line mask proxies, viewer mask render for migrated types"]
    B2 --> B3["intraplate vector point/polygon sources, or honest empty panels"]
    B3 --> B4["delete dead grid helpers; contracts + PostgreSQL deltas"]
  end
  W3 --> G2{"full planet-gen + world-sim + mod green?"}
  G2 -->|no| FIX3["migrate consumer; keep cache explicit and derived"] --> B1
  G2 -->|yes| DONE(["vector-native core: raster only one-time import / derived cache; no motion-arc raster fallback"])
  classDef done fill:#eafaf1,stroke:#1e8449,color:#145a32;
  classDef gate fill:#fef9e7,stroke:#b7950b,color:#7d6608;
  class START,DONE done;
  class G1,G2 gate;
```

### Таблица соответствия: растр → векторный источник → потребитель

| Растровое поле / легаси | Векторный источник | Потребитель | Статус на 2026-12-22 |
| --- | --- | --- | --- |
| `lithosphere.boundary_type` grid | `SharedArc` + `motion_components` (normal/strike) + кора + `boundary_type_code` → типизированная дуга | `vector_features`, GeoJSON, L1; sim cache | **готово**: GEN-цикл ny×nx удалён (B3/C3); в SIM сетка — производный digest-кэш из дуг (`worldsim/vector_bridge.py`, E1/E2) |
| `fault_id`, `fault_type`, `fault_slip_rate_mm_yr` | `Transform`/`FractureZone` дуги + `strike_speed` | faults table, world-sim | **готово для дуг**: Transform/FractureZone рендерятся `MultiLineString`; растровые поля удалены из GEN |
| `_label_grid` labels, `trace_outlines` rings | `vector_voronoi` степенная диаграмма (веса W=2w·(180/π)²) + сферические площади | `plates.Plate.outline`, топология | **готово по сетке**: `_label_grid`/`_areas`/`_cells_from_labels`/`_rescue_small_plates`/`trace_outlines` удалены. Остались `_resample_labels`/`_nearest_plate_index` (state_export) как производные проекции `plate_id/crust/province` из векторного покрытия, не классификатор границ |
| `advance_plates` перерастеризация | векторная эволюция дуг/полюсов Эйлера, сохранение shared topology | tectonic history, чекпойнты | **частично (A7)**: шаги идут на векторном покрытии, границы шага классифицируются по общим рёбрам (`classify_boundaries_vector`), чекпойнты непусты. Полная топологическая эволюция общих дуг при расходящихся полюсах — открытый риск §7, не заявлено готовым |
| маски volcano/LIP/hotspot/seamount/окраины/бассейны | собственные внутриплитные векторные точки/полигоны (не Эйлеровы дуги) | `vector_features`, view | ETL `mask-vectorize` с provenance; тонкие фринжи честно пропускаются; растровый источник масок остаётся входом ETL |
| viewer `_mask_paths`/`_dot_paths` | `_vector_geometry_paths` | SVG | **частично (D2)**: панели-особенности рендерятся только из вектора (нет вектора — пустая панель); сводная панель ещё строится по маскам, `derive_litoform_masks` жив |

## 7. Открытая проблема динамической топологии (честный риск волны 2)

Две соседние плиты вращаются вокруг РАЗНЫХ полюсов Эйлера. Общая граница не является одним жёстким материальным кривым: при вращении каждой стороны по своему полюсу совпадение дуг нарушается. Растровый пере-Вороной на каждом шаге обходит эту проблему, заново решая покрытие. Векторно-нативный путь не может просто вращать общие точки как единое целое. Кандидаты решения (прототип до переключения live):

1. **Относительная граница как мгновенная биссекторная кривая**: дуги пересчитываются из текущих полюсов/весов как малые круги `dot(seed_i−seed_j, r)=w_j−w_i` + сборка тройных стыков; это не материальные линии, а мгновенная граница относительного движения (согласовано с `_boundary_kind`/`motion_components`).
2. **Деформация дуг + события топологии**: вращать дуги, допуская расхождение, и перестраивать только швы/тройные стыки при событиях (раскрытие/схлопывание), с сохранением причинности и чекпойнтов.

До выбора и зелёного прототипа на сиде `0x5eed` с паритетом числа плит (114) и границ переключение `advance_plates` на векторную эволюцию не коммитится как готовое. Это зафиксировано как гейт волны 2, а не скрыто.

## 8. Объём документа и проверка

- Это UML-проектирование с отметкой фактического состояния: компоненты, классы, последовательность, состояния и поток миграции соответствуют именам и сигнатурам `planet-gen`/`world-sim` на ветке `agent/l1-l3-work` (HEAD после `ddb8b8b` и последующих коммитов сессии).
- Реализовано и проверено тестами: векторные Voronoi-ядра (`vector_voronoi`: planar half-plane + spherical weighted bisector), движок дуг/фаултов и запрет растрового отката для граничных/фаултовых записей и SVG-панелей; `build_plates`/`advance_plates` на векторном степенном покрытии без label-сетки (A6/A7); удаление ny×nx классификатора и растровых grid-хелперов из GEN (B3/C3, F3); просмотрщик без растрового фолбэка (D2); однонаправленный мост «вектор → диагностическая сетка» в SIM (`worldsim/vector_bridge.py`, E1/E2) и обновлённые контракты (E3/E4).
- Остаётся открытым (честно): точный сферический паритет взвешенного покрытия и динамическая топология общих дуг при расходящихся полюсах Эйлера (§7). `weighted_spherical_cells` (отсечение шапками) — экспериментальное ядро: в живой путь не включено, базовые случаи покрытия проверяются, полное покрытие не гарантировано (есть конфигурации с суммой долей < 1) и оно не заявлено рабочим.
- Внутриплитные маски по-прежнему выводятся из однонаправленного кэша кодов границ (типизированные дуги → сетка → маска → ETL), а не из собственных векторных источников каждого объекта; это отдельная задача B4-остатка.
