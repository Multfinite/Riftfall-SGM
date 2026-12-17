---
id: design.orbit-seasons-sea-ice.uml-sequence
title: "UML sequence: вызовы стадий с орбитой, сезонами и льдом"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "Кто кому и в каком порядке передаёт параметры орбиты, месячные температуры, ледовые поля и маски течений при запуске конвейера?"
reader: "Исполнители planet-gen и ревьюеры"
diagramType: "UML sequence"
notation: "Mermaid sequenceDiagram"
source: "docs/design/orbit-seasons-sea-ice/README.md §5–§7; tools/planet-gen/planetgen/climate/pipeline.py; tools/planet-gen/planetgen/climate/mesh_pipeline.py"
asOf: "2026-12-17"
---

# Диаграмма последовательности: один запуск климат-конвейера

```mermaid
sequenceDiagram
  autonumber
  actor CLI as CLI / --set / params
  participant P as PlanetParams
  participant O as Orchestrator<br/>pipeline/mesh_pipeline
  participant Orb as orbit.py
  participant Ins as insolation.py
  participant Alb as albedo.py
  participant EBM as ebalance.py
  participant Surf as surface.py
  participant Ice as ice.py
  participant W as wind.py
  participant M as moisture.py
  participant Oc as ocean.py
  participant Cls as classify/weather
  participant Exp as state/field/export

  CLI->>P: --set orbit_*/tilt/sea_ice_*/ice_bridge_*/passes
  P-->>CLI: validate() ошибки диапазонов/NaN
  CLI->>O: run_pipeline(params, ...)
  O->>P: читает валидированные поля
  O->>Orb: OrbitConfig.fromParams(params)
  Orb-->>O: eccentricity, obliquity, perihelion, period, S0
  O->>Ins: monthly_flux(OrbitConfig, lat/lon, mesh|grid)
  Ins-->>O: annual, monthly, monthBoundariesDays, monthWeights, diagnostics.orbit

  loop ice_albedo_passes (1..ice_albedo_passes)
    O->>Alb: albedo(T, is_water, ice_fraction, alpha params)
    Alb-->>O: alpha_annual, alpha_monthly
    O->>EBM: seasonal_energy_balance(insol.monthly, alpha_monthly,<br/>C_ocean, C_land, dt=P/12, params)
    EBM-->>O: T_annual, T_belts_month -> T_month
    O->>Surf: surface_corrections(T_annual, T_month, height, coast)
    Surf-->>O: T_sfc, T_month, a_season (диагностика)
    O->>Ice: from_surface(T_month, T_sfc, is_water, IceConfig)
    Ice-->>O: SeaIceFields(ice_fraction_month, thickness_month,<br/>fast_ice_mask, flow_mask_month)
  end

  loop ice_ocean_passes (1..ice_ocean_passes)
    O->>W: thermal_wind_monthly(T_month, is_water, ice_fraction?)
    W-->>O: u/v annual+month
    O->>M: moisture_budget(..., ice_fraction_month, ice_bridge_month)
    M-->>O: precip, evap, cloudiness, moisture fields
    O->>Oc: ocean_circulation(..., flow_mask_month, u/v month, T_month)
    Oc-->>O: currents(u/v/flux/phi), SST/T_ocean_month, salinity
    O->>Ice: update_from_ocean(T_ocean_month, prev SeaIceFields, IceConfig)
    Ice-->>O: updated SeaIceFields, flow_mask_month
  end

  O->>Cls: classify(T_month, precip, insol.monthly, ...) + weather_model(...)
  Cls-->>O: koppen/biomes, weather fields
  O->>Exp: climate + orbit + sea_ice + diagnostics
  Exp-->>O: planet.state/1, planet.field/1, report.orbit/seaIce
  O-->>CLI: result, report, diagnostics (времена/бюджет)
```

## Примечания к последовательности

- `alt sea_ice_enabled=False`: вызовы `Ice.from_surface/update_from_ocean`
  пропускаются (`ice_fraction=0`, `flow_mask=is_water`), как описано в
  `02-activity.md`.
- `flow_mask_month` и `ice_fraction_month` — массивы формы `(12,N)` для Mesh и
  `(12,ny,nx)` для растра; `ice_fraction` на суше = 0.
- На каждом проходе `ice_ocean_passes` океан получает актуальную маску барьера;
  финальные поля фиксируются после последнего прохода, порядок детерминирован.
- `state_export`/`field_export` читают не proxy `sea_ice_fraction`, а
  `SeaICEFields`; `planet.orbit/1` и `planet.sea-ice/1` попадают в
  `report`/`state`/`diagnostics`.
- Набор сообщений — контракт дизайна; точные имена функций фиксируются при
  реализации в тех же модулях.
