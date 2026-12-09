---
id: plans.world-split-gen-sim
title: "План: разделение генерации мира и симуляции мира (2 независимые задачи)"
type: plan
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-09"
question: "Как реализовать генерацию начальных условий и тик-симуляцию мира параллельными командами"
reader: "Владелец, планировщики, разработчики planet-gen/world-sim"
source: "Требование владельца 2026-12-09; docs/climate-spec7-plan.md; tools/planet-gen/planetgen/plugins.py; tools/planet-gen/planetgen/pipeline.py"
---

# Разделение: генерация мира vs симуляция мира

## Граница ответственности (жёсткая)

| Контур | Вопрос | Вход | Выход | Время |
| --- | --- | --- | --- | --- |
| **GEN-0 Генерация мира** | Каким мир был в момент старта? | seed + PlanetParams + inputs | `planet.state/1` снимок `t=0` (static + initial + diagnostic) + manifest/report/export | срез времени, без эволюции |
| **SIM-0 Симуляция мира** | Что стало на следующем тике? | `planet.state/1` (`t`) + `dt` + параметры симуляции + события/внешние сервисы | `planet.state/1` (`t+dt`) + fluxes/events/budget report + snapshot/export | шаг `t -> t+dt` |

Независимость:
- GEN-0 **не** зависит от кода симулятора; результат — контрактный state `t=0`.
- SIM-0 **не** зависит от генератора; может стартовать с fixture/загруженного `t=0`.
- Общий слой только **контракты + plugin ABI/registry spec** (C0). После C0 задачи идут параллельно.

## C0 — контрактный шлюз (короткий, до параллельной реализации)

| ID | Задача | Артефакт | Блокирует | Параллельно |
| --- | --- | --- | --- | --- |
| C0.1 | Контракт `planet.state/1` (static/initial/diagnostic, grid, units, masks, dt, versioning) | `docs/contracts/planet-state-contract.md` | A1, B1 | да |
| C0.2 | Контракт плагинной системы явлений (registry, lifecycle, hooks, provenance, overrides) | `docs/contracts/phenomenon-plugin-system.md` | A8, B2 | да |
| C0.3 | Контракт бюджетов/метрик/отчёта (energy/water/mass/ice) | `docs/contracts/world-sim-budgets.md` | A9, B9 | да |
| C0.4 | Каркас каталогов/импортов (`tools/world-sim`, shared contracts) | каталоги + README | B1 | после C0.1-3 |

Команда C0 (параллельно): Архитектор (C0.1/4) + Разработчик платформы (C0.2) + QA/аналитик (C0.3).

## Обязательное требование: плагинная система явлений (все сферы)

База — существующий паттерн `tools/planet-gen/planetgen/plugins.py` (`NAME`, `PARAMETERS`, `activate`, `apply`, опц. `modify_isolines`, загрузка Python/native, overrides `plugin.<name>.<key>=value`, детерминированный порядок по имени, ошибка плагина не роняет прогон).

Расширение для генерации и симуляции:

### API плагина (явление/процесс)

```python
NAME = "clouds"
VERSION = "0.1.0"
SPHERE = "atmosphere"                 # atmosphere|hydrosphere|cryosphere|surface|lithosphere|biosphere|energy|observability
PHASES = {"generation_initial", "simulation_tick"}
DEPENDS_ON = ["solar_insolation"]     # ids плагинов/провайдеров
PROVIDES = ["cloud_fraction", "precipitation_modifier"]
PARAMETERS = {...}

def activate(ctx) -> bool: ...        # условие применимости
def init_state(ctx) -> None: ...       # генерация t=0 (опц.)
def step(ctx) -> None: ...             # тик симуляции (опц.)
def diagnostics(ctx) -> dict: ...      # метрики/бюджеты/счётчики (опц.)
```

Требования registry:
- авто-обнаружение (Python + опц. native C ABI v2), явная регистрация, enable/disable;
- детерминированный порядок: topological sort по `DEPENDS_ON`, tie-break по `id`;
- overrides из CLI/config: `plugin.<id>.<key>=value` (совместимо с текущим форматом);
- provenance: id/version/sphere/phase/params hash/входы/выходы/diagnostics/время;
- изоляция ошибок: падение плагина логируется и попадает в report; политика `fail|skip|quarantine` задаётся конфигом (default для generation — skip с ошибкой в report, для simulation — fail-fast в debug, skip в tolerant-режиме).
- контракты данных: плагин объявляет `reads`/`writes` поля state; registry проверяет конфликты записи.

### Сферы и примеры плагинов

| Сфера | Примеры явлений/плагинов | Фаза |
| --- | --- | --- |
| `atmosphere` | `clouds`, `thunderstorms`, `toxic_rain`, `acid_rain`, `storms`, `cyclones`, `anticyclones`, `aerosols_radiation` | init + tick |
| `surface` | `land_surface`, `rock_weathering`, `soil_bucket`, `snow_cover`, `ice_cover`, `albedo_surface` | init + tick |
| `hydrosphere` | `rivers`, `lakes`, `groundwater`, `runoff`, `ocean_mixed_layer`, `hydrothermal_vents` | init + tick |
| `cryosphere` | `sea_ice`, `snowpack`, `glacier_mass_balance` (опц. позже) | init + tick |
| `energy` | `solar_insolation`, `geothermal_flux`, `volcanic_heat`, `volcanic_aerosols` | provider/init/tick |
| `biosphere` | `vegetation_cover` (внутренний), `biome_feedback`, `population_service_adapter` (внешний сервис популяций) | init + tick |
| `lithosphere` | `volcanism`, `tectonic_uplift` (обычно generation/slow tick) | init / slow tick |

Правило биосферы: **популяциями владеет внешний сервис**. Внутри мира только адаптер-плагин с контрактом (pull/population state, push impacts/constraints), таймаут/кеш/деградация.

## Р—Р°РґР°С‡Р° A (GEN-0) вЂ” Р“РµРЅРµСЂР°С†РёСЏ РјРёСЂР° / РЅР°С‡Р°Р»СЊРЅС‹Рµ СѓСЃР»РѕРІРёСЏ

**Р¦РµР»СЊ:** РїРѕСЃС‚СЂРѕРёС‚СЊ С„РёР·РёС‡РµСЃРєРё СЃРѕРіР»Р°СЃРѕРІР°РЅРЅС‹Р№ СЃС‚Р°СЂС‚РѕРІС‹Р№ `planet.state/1` (`t=0`) РґР»СЏ СЃРёРјСѓР»СЏС‚РѕСЂР°.  
**РљРѕРґРѕРІР°СЏ Р·РѕРЅР°:** `tools/planet-gen/` (РѕСЃРЅРѕРІРЅР°СЏ), `docs/contracts/`, `docs/specs/`, С‚РµСЃС‚С‹.  
**РќРµ РґРµР»Р°РµС‚:** СЌРІРѕР»СЋС†РёСЋ РїРѕ С‚РёРєР°Рј, runtime РѕС‡РµСЂРµРґРё СЃРѕР±С‹С‚РёР№ СЃРёРјСѓР»СЏС†РёРё, РІРЅРµС€РЅРёРµ РїРѕРїСѓР»СЏС†РёРё.

### Р”РµРєРѕРјРїРѕР·РёС†РёСЏ A

| ID | РўСЂРµРє | Р§С‚Рѕ СЃРґРµР»Р°С‚СЊ | РђСЂС‚РµС„Р°РєС‚С‹ | Р—Р°РІРёСЃРёРјРѕСЃС‚Рё | РџР°СЂР°Р»Р»РµР»СЊ |
| --- | --- | --- | --- | --- | --- |
| A1 | State РєРѕРЅС‚СЂР°РєС‚/СЌРєСЃРїРѕСЂС‚ | Р Р°Р·РґРµР»РёС‚СЊ РїРѕР»СЏ РЅР° `static/initial/diagnostic`; СЃРѕР±СЂР°С‚СЊ `state/t0` builder; СЂР°СЃС€РёСЂРёС‚СЊ `run-manifest`/export/state snapshot; РІР°Р»РёРґР°С‚РѕСЂ СЃС…РµРјС‹ | `planetgen/state/*`, `cli.py`, manifest/state json | C0.1 | СЃС‚Р°СЂС‚ |
| A2 | РљСЂРёРѕСЃС„РµСЂР° init | РќР°С‡Р°Р»СЊРЅС‹Рµ `snow_water_equivalent`, `sea_ice_fraction`, `sea_ice_thickness`, `land_ice_mask` (РјРёРЅРёРјСѓРј) РёР· T/precip/ocean mask | РїР»Р°РіРёРЅ(С‹) + РїРѕР»СЏ + С‚РµСЃС‚С‹ | A1,A8 | РґР° |
| A3 | Р“РёРґСЂРѕСЃС„РµСЂР° init | `soil_moisture`, `groundwater_storage` proxy, `lake_storage_level`, `river_discharge_initial`, runoff routing hooks | РїР»Р°РіРёРЅ(С‹) + РїРѕР»СЏ + С‚РµСЃС‚С‹ | A1,A8 | РґР° |
| A4 | РћРєРµР°РЅ init | `sst/mixed_layer_temp`, `mixed_layer_depth`, `salinity_state`, freshwater hooks (E-P, runoff, ice) | РїР»Р°РіРёРЅ(С‹) + РїРѕР»СЏ + С‚РµСЃС‚С‹ | A1,A8 | РґР° |
| A5 | РђС‚РјРѕСЃС„РµСЂР° init | `precipitable_water_state`, `cloud_fraction_low/high` РёР»Рё РµРґРёРЅРѕРµ cloud state, radiation diagnostics | РїР»Р°РіРёРЅ(С‹) + РїРѕР»СЏ + С‚РµСЃС‚С‹ | A1,A8 | РґР° |
| A6 | РџРѕРІРµСЂС…РЅРѕСЃС‚СЊ/Р±РёРѕСЃС„РµСЂР° init | `surface_class`, `vegetation_cover`, albedo params; Р°РґР°РїС‚РµСЂ `population_service_adapter` (РєРѕРЅС‚СЂР°РєС‚/stub, no ownership) | РїР»Р°РіРёРЅ(С‹) + boundary contract | A1,A8 | РґР° |
| A7 | Р­РЅРµСЂРіРёСЏ providers | `solar_insolation`, `geothermal_flux`, `volcanic_heat/aerosols` РєР°Рє provider plugins (initial fields/forcings) | РїР»Р°РіРёРЅ(С‹) + registry metadata | A1,A8 | РґР° |
| A8 | Plugin runtime generation | РћР±РѕР±С‰РёС‚СЊ С‚РµРєСѓС‰РёР№ `plugins.py` РІ СЏРІР»РµРЅС‡РµСЃРєРёР№ registry/hooks; Р°РґР°РїС‚РµСЂ РґР»СЏ СЃСѓС‰РµСЃС‚РІСѓСЋС‰РёС… relief plugins; provenance/overrides/enable-disable | `planetgen/plugins/*` РёР»Рё `plugins_runtime.py` + compat | C0.2 | СЃС‚Р°СЂС‚ |
| A9 | Р‘СЋРґР¶РµС‚С‹/РёРЅС‚РµРіСЂР°С†РёСЏ/QA | Budget report `t=0` (energy/water/mass), smoke `generate --export-fields full`, РґРµС‚РµСЂРјРёРЅРёР·Рј, contract tests | С‚РµСЃС‚С‹ + РѕС‚С‡С‘С‚ | A2-A7 | С„РёРЅР°Р» |

### РљРѕРјР°РЅРґР° A (РјР°РєСЃРёРјР°Р»СЊРЅР°СЏ РїР°СЂР°Р»Р»РµР»СЊРЅРѕСЃС‚СЊ)

- A-Lead (РёРЅС‚РµРіСЂР°С‚РѕСЂ): С‚РѕР»СЊРєРѕ C0->A1/A8 СЃРєР»РµР№РєР°, РѕР±С‰РёРµ РєРѕРЅС‚СЂР°РєС‚С‹/CLI.
- A-Platform: A8 (plugin registry/runtime/compat).
- A-State: A1 (state schema/builder/export/manifest).
- A-Cryo: A2.
- A-Hydro: A3.
- A-Ocean: A4.
- A-Atmos: A5.
- A-BioSurface: A6.
- A-Energy: A7.
- A-QA: A9 (РїР°СЂР°Р»Р»РµР»СЊРЅРѕ РїРёС€РµС‚ С‚РµСЃС‚С‹ РЅР° РєРѕРЅС‚СЂР°РєС‚С‹, С„РёРЅР°Р»СЊРЅР°СЏ РёРЅС‚РµРіСЂР°С†РёСЏ).

РњР°РєСЃРёРјСѓРј РѕРґРЅРѕРІСЂРµРјРµРЅРЅРѕ РїРѕСЃР»Рµ A1/A8: **6 РёСЃРїРѕР»РЅРёС‚РµР»РµР№ РїРѕ СЃС„РµСЂР°Рј + QA**.

## Р—Р°РґР°С‡Р° B (SIM-0) вЂ” РЎРёРјСѓР»СЏС†РёСЏ РјРёСЂР° / С‚РёРє `t -> t+dt`

**Р¦РµР»СЊ:** РґРµС‚РµСЂРјРёРЅРёСЂРѕРІР°РЅРЅРѕ СЌРІРѕР»СЋС†РёРѕРЅРёСЂРѕРІР°С‚СЊ `planet.state/1` РїРѕ С‚РёРєaРј СЃ Р±СЋРґР¶РµС‚Р°РјРё Рё РїР»Р°РіРёРЅР°РјРё СЏРІР»РµРЅРёР№.  
**РљРѕРґРѕРІР°СЏ Р·РѕРЅР°:** `tools/world-sim/` (РЅРѕРІС‹Р№), `docs/contracts/`, С‚РµСЃС‚С‹, РѕРїС†. bridge РІ `tools/planet-gen` С‚РѕР»СЊРєРѕ РґР»СЏ С‡С‚РµРЅРёСЏ state.  
**РќРµ РґРµР»Р°РµС‚:** РіРµРЅРµСЂР°С†РёСЋ РЅР°С‡Р°Р»СЊРЅРѕРіРѕ РјРёСЂР° СЃ РЅСѓР»СЏ (С‚РѕР»СЊРєРѕ РёРјРїРѕСЂС‚ `t=0`).

### Р”РµРєРѕРјРїРѕР·РёС†РёСЏ B

| ID | РўСЂРµРє | Р§С‚Рѕ СЃРґРµР»Р°С‚СЊ | РђСЂС‚РµС„Р°РєС‚С‹ | Р—Р°РІРёСЃРёРјРѕСЃС‚Рё | РџР°СЂР°Р»Р»РµР»СЊ |
| --- | --- | --- | --- | --- | --- |
| B1 | Sim runtime | loader `t=0`, tick loop, `dt`, scheduler С„Р°Р·, RNG, checkpoint/resume, snapshots/export | `worldsim/runtime/*`, CLI | C0.1,C0.4 | СЃС‚Р°СЂС‚ |
| B2 | Plugin runtime sim | registry/hooks РґР»СЏ `simulation_tick`, topo-order, enable/disable, overrides, event bus, provenance | `worldsim/plugins/*` | C0.2 | СЃС‚Р°СЂС‚ |
| B3 | Р­РЅРµСЂРіРёСЏ | radiation budget + land/ocean heat inertia (mixed layer), solar/geothermal/volcanic forcings | energy plugins + tests | B1,B2 | РґР° |
| B4 | РђС‚РјРѕСЃС„РµСЂР° | РІР»Р°РіРѕР·Р°РїР°СЃ/РѕР±Р»Р°РєР°/РѕСЃР°РґРєРё/РІРµС‚РµСЂ-РїРµСЂРµРЅРѕСЃ РїР°СЂР°РјРµС‚СЂРёР·Р°С†РёСЏ; РїР»Р°РіРёРЅС‹ storms/cyclones/anticyclones/thunderstorms/acid_rain | atmosphere plugins + tests | B1,B2 | РґР° |
| B5 | РљСЂРёРѕСЃС„РµСЂР°/РїРѕРІРµСЂС…РЅРѕСЃС‚СЊ | snow/sea-ice accumulation-melt, albedo feedback, ice/water/soil/rock surface state | cryo/surface plugins + tests | B1,B2 | РґР° |
| B6 | Р“РёРґСЂРѕСЃС„РµСЂР° СЃСѓС€Рё | soil bucket, infiltration, ET, runoff, river discharge, lake/groundwater update, vents hook | hydro plugins + tests | B1,B2 | РґР° |
| B7 | РћРєРµР°РЅ | mixed-layer heat update, E-P-runoff-ice freshwater/salinity, currents proxy update, sea-ice coupling hooks | ocean plugins + tests | B1,B2 | РґР° |
| B8 | Р‘РёРѕСЃС„РµСЂР° boundary | vegetation response (РїСЂРѕСЃС‚Р°СЏ РІРЅСѓС‚СЂ.), `population_service_adapter` (pull/push, timeout/cache/fallback), Р±РµР· РІР»Р°РґРµРЅРёСЏ РїРѕРїСѓР»СЏС†РёСЏРјРё | biosphere adapter + tests | B1,B2 | РґР° |
| B9 | Р‘СЋРґР¶РµС‚С‹/РЅР°Р±Р»СЋРґР°РµРјРѕСЃС‚СЊ/QA | budget/conservation checks per tick, drift alerts, progress/graph-viz bridge, golden/regression tests | QA + reports | B3-B8 | С„РёРЅР°Р» |

### РљРѕРјР°РЅРґР° B (РјР°РєСЃРёРјР°Р»СЊРЅР°СЏ РїР°СЂР°Р»Р»РµР»СЊРЅРѕСЃС‚СЊ)

- B-Lead (РёРЅС‚РµРіСЂР°С‚РѕСЂ): B1 СЃС‚С‹РєРѕРІРєР°, РєРѕРЅС‚СЂР°РєС‚ state, release.
- B-Platform: B2 (plugin runtime/event bus/provenance).
- B-Energy: B3.
- B-Atmos: B4.
- B-CryoSurface: B5.
- B-Hydro: B6.
- B-Ocean: B7.
- B-BioBoundary: B8 (РІРЅРµС€РЅРёР№ СЃРµСЂРІРёСЃ РїРѕРїСѓР»СЏС†РёР№).
- B-QA/Obs: B9 (progress, budgets, СЂРµРіСЂРµСЃСЃРёСЏ).

РњР°РєСЃРёРјСѓРј РѕРґРЅРѕРІСЂРµРјРµРЅРЅРѕ РїРѕСЃР»Рµ B1/B2: **6 РёСЃРїРѕР»РЅРёС‚РµР»РµР№ РїРѕ СЃС„РµСЂР°Рј + QA**.

## РњР°С‚СЂРёС†Р° РїР°СЂР°Р»Р»РµР»СЊРЅРѕСЃС‚Рё (РєС‚Рѕ РєРѕРіРѕ РЅРµ Р¶РґС‘С‚)

- РџР°СЂР°Р»Р»РµР»СЊРЅРѕ С†РµР»РёРєРѕРј: **A Рё B** РїРѕСЃР»Рµ C0.
- Р’РЅСѓС‚СЂРё A РїР°СЂР°Р»Р»РµР»СЊРЅРѕ: A2-A7 (РїРѕСЃР»Рµ A1+A8).
- Р’РЅСѓС‚СЂРё B РїР°СЂР°Р»Р»РµР»СЊРЅРѕ: B3-B8 (РїРѕСЃР»Рµ B1+B2).
- РџРѕСЃР»РµРґРѕРІР°С‚РµР»СЊРЅРѕ С‚РѕР»СЊРєРѕ: C0 -> (A1,A8,B1,B2) -> СЃС„РµСЂРЅС‹Рµ С‚СЂРµРєРё -> (A9,B9) -> E2E.

## E2E-РїСЂРёС‘РјРєР° (РѕР±С‰Р°СЏ)

1. GEN-0 РІС‹РґР°С‘С‚ РІР°Р»РёРґРЅС‹Р№ `planet.state/1` (`t=0`) + `run-manifest` + budget report.
2. SIM-0 Р·Р°РіСЂСѓР¶Р°РµС‚ `t=0` Р±РµР· РґРѕСЃС‚СѓРїР° Рє РіРµРЅРµСЂР°С‚РѕСЂСѓ Рё РґРµР»Р°РµС‚ N С‚РёРєРѕРІ.
3. РќР° РєР°Р¶РґРѕРј С‚РёРєРµ: РЅРµС‚ NaN/Inf, Р±СЋРґР¶РµС‚С‹ РІ РґРѕРїСѓСЃРєРµ, provenance РїР»Р°РіРёРЅРѕРІ Р·Р°РїРёСЃР°РЅ.
4. Р‘РёРѕСЃС„РµСЂР°-РїРѕРїСѓР»СЏС†РёРё СЂР°Р±РѕС‚Р°РµС‚ С‡РµСЂРµР· Р°РґР°РїС‚РµСЂ (mock service РІ С‚РµСЃС‚Р°С…), РґРµРіСЂР°РґР°С†РёСЏ Р±РµР·РѕРїР°СЃРЅР°.
5. Export/graph-viz РїРѕРєР°Р·С‹РІР°РµС‚ РїСЂРѕРіСЂРµСЃСЃ Рё РґР»СЏ РіРµРЅРµСЂР°С†РёРё, Рё РґР»СЏ СЃРёРјСѓР»СЏС†РёРё.
