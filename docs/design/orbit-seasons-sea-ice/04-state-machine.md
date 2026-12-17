---
id: design.orbit-seasons-sea-ice.uml-state-machine
title: "UML state machine: жизненный цикл водной ячейки по льду"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "Какие состояния проходит водная ячейка между водой, морским льдом, fast ice и ледовым перешейком и по каким событиям/условиям идут переходы?"
reader: "Исполнители planet-gen и ревьюеры"
diagramType: "UML state machine"
notation: "Mermaid stateDiagram-v2"
source: "docs/design/orbit-seasons-sea-ice/README.md §5.3–§5.4; tools/planet-gen/planetgen/climate/ocean.py (текущая is_water/component-модель)"
asOf: "2026-12-17"
---

# Диаграмма состояний: водная ячейка и морской лёд

Состояние принадлежит одной водной ячейке `Mesh`/сетки на шаг месяца
(`sea_ice_step`) и определяет вклад в `flow_mask_month` (1 — течения проходят,
0 — барьер). Суша в этой машине не участвует (`is_water=false`, поля льда 0).

```mermaid
stateDiagram-v2
  [*] --> OpenWater: инициализация месяца/прохода

  OpenWater: ice_fraction = 0<br/>ice_thickness_m = 0<br/>flow_mask = 1
  SeaIce: 0 < ice_fraction < bridge_fraction<br/>или h < bridge_thickness<br/>flow_mask = 1
  FastIce: ice_fraction >= bridge_fraction<br/>и h >= bridge_thickness<br/>flow_mask = 0
  IceBridge: fast-ice цепочка касается суши<br/>с двух и более сторон<br/>flow_mask = 0<br/>(диагностический подкласс FastIce)

  OpenWater --> SeaIce: monthly_step(T < T_freeze)<br/>/ h = clamp(h + k_grow*(-ΔT)*dt)
  SeaIce --> OpenWater: monthly_step(T >= T_freeze и h -> 0)<br/>/ h = 0, ice_fraction = 0
  SeaIce --> SeaIce: monthly_step<br/>/ h растёт или тает, порог барьера не достигнут
  SeaIce --> FastIce: monthly_step<br/>[fraction >= bridge_fraction и h >= bridge_thickness]<br/>/ flow_mask := 0
  FastIce --> SeaIce: monthly_step(T > T_freeze)<br/>[fraction < bridge_fraction или h < bridge_thickness]<br/>/ flow_mask := 1
  FastIce --> IceBridge: connectivity<br/>[быстрый лёд связывает участки суши с >=2 сторон]
  IceBridge --> FastIce: connectivity_lost<br/>[цепочка перестала связывать сушу]
  FastIce --> OpenWater: monthly_step(T > T_freeze и h -> 0)<br/>/ h = 0, flow_mask := 1
  IceBridge --> OpenWater: monthly_step(T > T_freeze и h -> 0)<br/>/ h = 0, flow_mask := 1
```

## Условия, события, действия

| Переход | Событие | Условие | Действие |
| --- | --- | --- | --- |
| `OpenWater → SeaIce` | `monthly_step` | `T < T_freeze` (водная ячейка) | `h += growth_m_per_day_k·(T_freeze − T)·Δt_days`, `ice_fraction=clip(h/h_full,0,1)` |
| `SeaIce → OpenWater` | `monthly_step` | `T ≥ T_freeze` и `h` после таяния ≤ 0 | `h=0`, `ice_fraction=0`, `flow_mask=1` |
| `SeaIce → FastIce` | `monthly_step` | `ice_fraction ≥ bridge_fraction_threshold` и `h ≥ bridge_thickness_threshold_m` и `ice_bridge_enabled` | `fast_ice=true`, `flow_mask=0` |
| `FastIce → SeaIce` | `monthly_step` | порог доли/толщины больше не выполняется | `fast_ice=false`, `flow_mask=1` |
| `FastIce ↔ IceBridge` | `connectivity` | связная компонента fast-ice касается суши ≥ 2 сторон | диагностическая метка `ice_bridge_mask`; `flow_mask` уже 0 |
| `SeaIce/FastIce/IceBridge → ...` | `monthly_step` | таяние до `h=0` | `OpenWater` (`ice_fraction=0`) |

При `sea_ice_enabled=false`: все водные ячейки остаются `OpenWater`
(`ice_fraction=0`, `flow_mask=1`) — модель выключена параметром.
При `ice_bridge_enabled=false`: `FastIce/IceBridge` могут существовать как
диагностические состояния, но порог не выставляет `flow_mask=0` (барьер отключён).

## Проверка

- Все переходы имеют событие и условие; цикл `OpenWater ↔ SeaIce ↔ FastIce`
  замкнут по месяцам, тупиковых состояний нет.
- `flow_mask=0` только у `FastIce`/`IceBridge` при включённом барьере — это
  контракт входа `ocean_circulation` (`04` ↔ `01-class.md`/`README §5.3`).
