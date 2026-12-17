---
id: design.orbit-seasons-sea-ice.uml-component
title: "UML component: компоненты planet-gen и интерфейсы орбиты/сезонов/льда"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "Из каких компонентов состоит planet-gen и через какие интерфейсы они передают орбиту, сезонные температуры, лёд и маски течений?"
reader: "Исполнители, ревьюеры и ПУО"
diagramType: "UML component"
notation: "Mermaid flowchart (component)"
source: "docs/design/orbit-seasons-sea-ice/README.md §5–§7; tools/planet-gen/planetgen/ (params.py, climate/*, state_export.py, field_export.py); docs/contracts/climate-mesh-contract.md"
asOf: "2026-12-17"
---

# Диаграмма компонентов: что кому предоставляет

Границы компонентов совпадают с модулями/файлами `planetgen` (см. §7 README);
стрелки подписаны предоставляемым/требуемым интерфейсом (контракт — в README §5).

```mermaid
flowchart TB
  subgraph PARAMS["params.py + orbit.py (новый)"]
    PP["PlanetParams<br/>+orbit/ice/season params"]
    OC["OrbitConfig / IceConfig<br/>(валидированные срезы)"]
    PP -->|"предоставляет IConfig"| OC
  end

  subgraph CLIMATE["climate/ (стадии)"]
    INS["insolation.py<br/>IO: annual/monthly + orbitDiagnostics"]
    ALB["albedo.py<br/>IO: alpha(annual/monthly) от T и ice_fraction"]
    EBM["ebalance.py<br/>IO: T_month/T_annual (сезонный EBM)"]
    SURF["surface.py<br/>IO: T_sfc, T_month, a_season(diag)"]
    ICE["ice.py (новый)<br/>IO: SeaIceFields + flow_mask"]
    WIND["wind.py<br/>IO: u/v annual/month"]
    MOIST["moisture.py<br/>IO: precip/cloud/evap"]
    OCEAN["ocean.py<br/>IO: currents, SST/month, salinity"]
    CLS["classify.py + weather.py<br/>IO: koppen/biomes/weather"]
    ORCH["pipeline.py + mesh_pipeline.py<br/>IO: оркестрация проходов"]
  end

  subgraph EXPORT["экспорт/потребители"]
    SE["state_export.py<br/>planet.state/1 + cryosphere"]
    FE["field_export.py<br/>planet.field/1 (+ ice.*)"]
    ART["artifacts.py / polygons.py<br/>карты, report"]
    WS["world-sim cryosphere plugins<br/>(позже Q-ICE-03)"]
  end

  OC -->|"IOrbitConfig"| INS
  OC -->|"IOrbitConfig"| EBM
  OC -->|"IIceConfig"| ICE
  INS -->|"IInsolationFields"| EBM
  ALB -->|"IAlbedoFields"| EBM
  EBM -->|"ISeasonalTemperature"| SURF
  SURF -->|"ITemperatureFields"| ICE
  ICE -->|"IIceFraction"| ALB
  ICE -->|"IFlowMaskMonth"| OCEAN
  ICE -->|"IIceFractionMonth"| MOIST
  SURF -->|"ITemperatureMonth"| WIND
  WIND -->|"IWindFields"| MOIST
  WIND -->|"IWindFields"| OCEAN
  MOIST -->|"IMoistureFields"| OCEAN
  OCEAN -->|"IToceanMonth"| ICE
  SURF -->|"ITemperatureMonth"| CLS
  MOIST -->|"IPrecipitation"| CLS
  WIND -->|"IWindFields"| CLS
  ORCH -->|"вызывает стадии/проходы"| INS
  ORCH -->|"вызывает стадии/проходы"| ALB
  ORCH -->|"вызывает стадии/проходы"| EBM
  ORCH -->|"вызывает стадии/проходы"| SURF
  ORCH -->|"вызывает стадии/проходы"| ICE
  ORCH -->|"вызывает стадии/проходы"| WIND
  ORCH -->|"вызывает стадии/проходы"| MOIST
  ORCH -->|"вызывает стадии/проходы"| OCEAN
  ORCH -->|"вызывает стадии/проходы"| CLS
  ORCH -->|"IClimateResult/отчёт"| SE
  ORCH -->|"IClimateResult/отчёт"| FE
  ORCH -->|"IClimateResult/отчёт"| ART
  SE -.->|"cryosphere.sea_ice_fraction / ice_bridge_mask"| WS
  FE -.->|"ice.* / ocean.* поля"| WS
```

## Предоставляемые и требуемые интерфейсы

| Компонент | Предоставляет | Требует |
| --- | --- | --- |
| `params.py` + `orbit.py` | `IConfig`: `PlanetParams`, `OrbitConfig`, `IceConfig`; валидация диапазонов | — |
| `insolation.py` | `IInsolationFields`: `annual`, `monthly`, `monthBounds`, `diagnostics.orbit` | `IOrbitConfig`, координаты центров Mesh/сетки |
| `albedo.py` | `IAlbedoFields`: `alpha` (annual/monthly) | `ITemperatureFields`, `IIceFraction`, `is_water` |
| `ebalance.py` | `ISeasonalTemperature`: `T_month`, `T_annual`, belts | `IInsolationFields`, `IAlbedoFields`, `C_ocean/C_land` из params |
| `surface.py` | `ITemperatureFields`: `T_sfc`, `T_month`, `a_season` (diag) | `ISeasonalTemperature`, `height`, `is_water`, `coast` |
| `ice.py` | `ISeaIceFields` (`planet.sea-ice/1`), `IFlowMaskMonth` | `ITemperatureFields`, `IToceanMonth` (update), `IceConfig`, `is_water` |
| `wind.py` | `IWindFields`: `u/v` annual/month | `ITemperatureMonth`, `is_water`, `ice` (если шероховатость учитывается) |
| `moisture.py` | `IMoistureFields`: `precip`, `evap`, `cloudiness` | `IWindFields`, `IIceFractionMonth`, `ITemperatureMonth` |
| `ocean.py` | `IOceanFields`: `u/v/flux/phi`, `t_ocean_month`, `salinity` | `IWindFields`, `ITocean/ITemperature`, `IFlowMaskMonth`, `IIceFraction` |
| `classify.py`/`weather.py` | `IClassifyWeather`: `koppen/biomes`, `weather_model` | `ITemperatureMonth`, `IPrecipitation`, `IInsolationFields`, `IWindFields` |
| `state_export.py`/`field_export.py`/`artifacts.py` | `planet.state/1`, `planet.field/1`, `maps/climate/*`, `report` с `planet.orbit/1`/`planet.sea-ice/1` | `IClimateResult`, `planet.sea-ice/1` |

## Проверка

- Каждый компонент соответствует модулю/файлу репозитория; новые компоненты
  (`orbit.py`, `ice.py`) явно помечены как целевые.
- Каждый интерфейс имеет контракт в README §5/§4 и в контрактах, которые
  обновляются на этапе реализации; физика/энергобаланс не смешиваются с UI/картами.
- Зависимость `world-sim` от `state/field` показана пунктиром (не входит в
  орбитально-ледовый объём O1/O2; вынесена в `Q-ICE-03`).
