---
id: design.orbit-seasons-sea-ice.uml-activity
title: "UML activity: климат-конвейер с орбитой, сезонным EBM и льдом"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "В каком порядке идут стадии и проходы лёд↔альбедо и лёд↔океан в обновлённом климат-конвейере?"
reader: "Исполнители planet-gen, ревьюеры и ПУО"
diagramType: "UML activity"
notation: "Mermaid flowchart (activity)"
source: "docs/design/orbit-seasons-sea-ice/README.md §5–§7; tools/planet-gen/planetgen/climate/pipeline.py (текущий порядок стадий); tools/planet-gen/planetgen/climate/mesh_pipeline.py"
asOf: "2026-12-17"
---

# Диаграмма активности: орбита → сезоны → лёд → течения

Дорожки — зоны ответственности (оркестратор, орбита/инсоляция, тепловой баланс,
лёд, океан/влага, экспорт). Условия петель — счётчики параметров
`ice_albedo_passes` и `ice_ocean_passes`.

```mermaid
flowchart TB
  subgraph ORCH["Оркестратор: pipeline.py / mesh_pipeline.py"]
    S(["Старт run_pipeline(params, mesh|grid)"]) --> P["Прочитать и валидировать PlanetParams<br/>orbit_* / tilt / heat_capacity_* / sea_ice_* / ice_bridge_*"]
    P --> O["Построить OrbitConfig и IceConfig"]
    O --> INIT["passAlb := 1; passOc := 1"]
  end

  subgraph ORBIT["Орбита и инсоляция: orbit.py + insolation.py"]
    I1["INSOLATION(OrbitConfig, lat/lon/центры Mesh):<br/>Кеплер, перигелий ϖ, ε, e, P<br/>время-взвешенные 12 месяцев"]
    I1 --> I2["annual (N,), monthly (12,N)<br/>monthBoundariesDays, monthWeights, diagnostics.orbit"]
  end

  subgraph THERMO["Тепловой баланс: albedo.py + ebalance.py + surface.py"]
    A1["ALBEDO:<br/>alpha(T, is_water, ice_fraction)<br/>+ land_ice/snow albedo"]
    A1 --> A2["ENERGY_BALANCE (сезонный EBM):<br/>12 шагов dt = orbit_period_days/12<br/>C_ocean/C_land по воде в поясе<br/>+ monthly insolation + alpha"]
    A2 --> A3["T_annual, T_belts_month → T_month (12,N)<br/>SURFACE: T_sfc, T_month<br/>(a_season — только диагностика)"]
  end

  subgraph ICE["Морской лёд: ice.py"]
    IC1["SEA_ICE: из T_month/T_sfc<br/>h и ice_fraction по месяцам<br/>fast_ice → ice_bridge_mask (flow_mask_month)"]
  end

  subgraph OCEAN["Океан и влага: wind.py + moisture.py + ocean.py"]
    W1["WIND: месячные ветры по T_month"]
    W1 --> M1["MOISTURE:<br/>перенос влаги, испарение × (1 - ice_fraction)<br/>осадки/облачность"]
    M1 --> OCN["OCEAN:<br/>компоненты воды и течения по flow_mask_month<br/>SST/солёность/E−P, месячные срезы"]
  end

  subgraph EXPORT["Экспорт: state_export + field_export + report"]
    EX1["CLASSIFY + WEATHER (по T_month/precip/wind)<br/>+ экспорт planet.orbit/1, planet.sea-ice/1,<br/>полей льда/течений/state/карт"]
  end

  INIT --> I1
  I2 --> A1
  A1 --> A2 --> A3
  A3 --> IC1
  IC1 --> DEC1{"ice_bridge_enabled?<br/>flow_mask = is_water & ~fast_ice<br/>иначе flow_mask = is_water"}
  DEC1 --> DEC2{"passAlb <= ice_albedo_passes?"}
  DEC2 -- "да: обновить ice_fraction для ALBEDO<br/>passAlb := passAlb + 1" --> A1
  DEC2 -- "нет: выйти из albedo/ice цикла" --> W1
  OCN --> IC2["SEA_ICE update:<br/>T_ocean_month → h, ice_fraction,<br/>fast_ice/flow_mask_month (проход passOc)"]
  IC2 --> DEC3{"passOc < ice_ocean_passes?"}
  DEC3 -- "да: passOc := passOc + 1<br/>повторить WIND/MOISTURE/OCEAN с новой маской" --> W1
  DEC3 -- "нет: зафиксировать финальные поля льда/океана" --> EX1
  EX1 --> E(["Конец: ClimateFields + отчёт/state/fields"])
```

## Условия и инварианты

1. **Первый проход** `passAlb=1`: `ice_fraction` инициализируется нулём (или
   сохраняется в `SeaICEFields` при resume); после `SEA_ICE` обновлённая
   `ice_fraction` подаётся в следующий `ALBEDO`-проход.
2. `ice_albedo_passes >= 1`; при `ice_albedo_passes=1` цикл выполняется один раз
   (лёд считается после первого EBM и не влияет на альбедо до конца — явно
   документируется как режим быстрой сверки).
3. В цикле `ice_ocean_passes` `WIND` пересчитывается только если его входы
   изменились; в дизайне допускается пересчёт на каждом проходе (детерминизм,
   простая реализация). `MOISTURE` использует `ice_fraction` текущего прохода;
   `OCEAN` — `flow_mask_month` текущего прохода.
4. При `sea_ice_enabled=False` шаги `SEA_ICE` пропускаются, `ice_fraction=0`,
   `flow_mask_month = is_water`; старый путь сохраняется.
5. Все ветвления — по числовым параметрам/булевым флагам из `PlanetParams`;
   внешние/скрытые пороги не используются.
