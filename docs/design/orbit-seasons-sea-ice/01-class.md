---
id: design.orbit-seasons-sea-ice.uml-class
title: "UML class: параметры орбиты/сезонов/льда и поля климат-конвейера"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "Из чего состоят параметры орбиты, сезонного цикла и морского льда, какие поля они порождают и как типы связаны?"
reader: "Исполнители и ревьюеры planet-gen"
diagramType: "UML class"
notation: "Mermaid classDiagram"
source: "docs/design/orbit-seasons-sea-ice/README.md §4–§5; tools/planet-gen/planetgen/params.py; tools/planet-gen/planetgen/climate/{insolation,ebalance,surface,albedo,ocean,pipeline,mesh_pipeline}.py; docs/contracts/climate-mesh-contract.md"
asOf: "2026-12-17"
---

# Диаграмма классов: орбита, сезоны, лёд и поля конвейера

```mermaid
classDiagram
direction LR

class PlanetParams {
  +float rotation_axis_tilt_deg
  +float orbit_eccentricity
  +float orbit_perihelion_longitude_deg
  +float orbit_period_days
  +float heat_capacity_ocean_j_m2_k
  +float heat_capacity_land_j_m2_k
  +bool sea_ice_enabled
  +float sea_ice_freeze_temp_c
  +float sea_ice_growth_m_per_day_k
  +float sea_ice_melt_m_per_day_k
  +float sea_ice_max_thickness_m
  +float sea_ice_full_fraction_thickness_m
  +bool ice_bridge_enabled
  +float ice_bridge_fraction_threshold
  +float ice_bridge_thickness_threshold_m
  +int ice_albedo_passes
  +int ice_ocean_passes
  +validate() bool
}

class OrbitConfig {
  +float eccentricity
  +float obliquityDeg
  +float perihelionLongitudeDeg
  +float periodDays
  +float solarConstantWm2
  +fromParams(params PlanetParams) OrbitConfig
  +monthBoundariesDays() float
  +monthWeights() float
  +trueAnomaly(meanAnomaly float) float
  +declination(lambdaS float) float
  +meanFlux(latDeg float, month int) float
}

class IceConfig {
  +bool enabled
  +float freezeTempC
  +float growthMPerDayK
  +float meltMPerDayK
  +float maxThicknessM
  +float fullFractionThicknessM
  +bool bridgeEnabled
  +float bridgeFractionThreshold
  +float bridgeThicknessThresholdM
  +fromParams(params PlanetParams) IceConfig
}

class InsolationFields {
  +float annual
  +float monthly
  +OrbitDiagnostics orbit
}

class OrbitDiagnostics {
  +float monthBoundariesDays
  +float monthWeights
  +bool timeWeighted
}

class SeasonalFields {
  +float tAnnual
  +float tMonthly
  +float tSfc
  +float aSeasonDiagnostic
  +float tOceanMonthly
}

class AlbedoFields {
  +float alphaAnnual
  +float alphaMonthly
}

class SeaIceFields {
  +float iceFractionMonthly
  +float iceThicknessMonthly
  +int iceBridgeMaskMonthly
  +int flowMaskMonthly
  +float iceFractionAnnual
  +float iceThicknessAnnual
  +int iceBridgeMaskAnnual
  +int flowMaskAnnual
  +fromSurface(tMonthly float, isWater bool, cfg IceConfig) SeaIceFields
  +updateFromOcean(tOceanMonthly float, prev SeaIceFields, cfg IceConfig) SeaIceFields
}

class OceanFields {
  +float u
  +float v
  +float uWind
  +float vWind
  +float tOcean
  +float tOceanMonthly
  +float salinity
  +float currentKind
  +float phi
}

class ClimateFields {
  +InsolationFields insolation
  +AlbedoFields albedo
  +SeasonalFields seasonal
  +SeaIceFields seaIce
  +OceanFields ocean
  +dict wind
  +dict moisture
  +dict classify
  +dict weather
}

class OrbitContract {
  <<contract>>
  +string schema = planet.orbit/1
}

class SeaIceContract {
  <<contract>>
  +string schema = planet.sea-ice/1
}

PlanetParams "1" *-- "1" OrbitConfig : порождает (orbit/season)
PlanetParams "1" *-- "1" IceConfig : порождает (ice)
OrbitConfig "1" --> "1" InsolationFields : считает INSOLATION
IceConfig "1" --> "1" SeaIceFields : конфигурирует ICE
InsolationFields "1" --> "1" SeasonalFields : месячный EBM/SURFACE
SeasonalFields "1" --> "1" SeaIceFields : T_month -> ice_fraction
SeaIceFields "1" --> "1" OceanFields : flow_mask_month (барьер течений)
OceanFields "1" --> "1" SeaIceFields : t_ocean_month (update, ice_ocean_passes)
SeaIceFields "1" --> "1" AlbedoFields : ice_fraction -> альбедо
ClimateFields "1" *-- "1" InsolationFields
ClimateFields "1" *-- "1" AlbedoFields
ClimateFields "1" *-- "1" SeasonalFields
ClimateFields "1" *-- "1" SeaIceFields
ClimateFields "1" *-- "1" OceanFields
InsolationFields ..> OrbitContract : отчёт/диагностика
SeaIceFields ..> SeaIceContract : поля/контракт
```

## Пояснение к связям

- `PlanetParams` — единственный вход; `OrbitConfig`/`IceConfig` — производные
  валидированные срезы параметров (не вторые источники истины).
- `SeaIceFields` — месячные поля `(12,N)`/`(12,ny,nx)` по умолчанию; агрегаты
  годовые и FSM-подобные состояния ячейки определены в `04-state-machine.md`.
- `flow_mask_month` — проекция `is_water & ~fast_ice_mask`; `OceanFields`
  (течения/компоненты воды) использует её как вход, а `SeaIceFields` получает
  `t_ocean_month` для следующего прохода `ice_ocean_passes`.
- `a_season` остаётся только диагностикой (`SeasonalFields.aSeasonDiagnostic`);
  сезонный цикл определяется орбитой в `SeasonalFields.tMonthly`.

## Проверка

- Классы `OrbitConfig`, `IceConfig`, `SeaIceFields`, `OrbitDiagnostics`,
  `OrbitContract`, `SeaIceContract` — целевые типы дизайна (нормативные);
  существующие `PlanetParams`, `InsolationFields`, `AlbedoFields`,
  `SeasonalFields`, `OceanFields` расширяются полями из `README.md §4–§5`.
- Связи прочитаны как предложения: параметры порождают конфиги; инсоляция →
  сезонный баланс → лёд; лёд даёт маску течений океану; океан обновляет лёд;
  лёд влияет на альбедо; всё агрегируется в `ClimateFields`.
