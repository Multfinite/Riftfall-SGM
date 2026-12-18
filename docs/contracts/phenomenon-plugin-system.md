---
id: contracts.phenomenon-plugin-system
title: "Контракт: плагинная система явлений по сферам (генерация + симуляция)"
type: contract
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-09"
question: "Как регистрировать и выполнять плагины явлений в любой сфере мира для GEN-0 и SIM-0"
reader: "Разработчики planet-gen и world-sim"
source: "Требование владельца 2026-12-09; существующий контракт tools/planet-gen/planetgen/plugins.py и tests/test_plugins.py"
---

# Плагинная система явлений (registry)

## Цель

Любое явление/процесс, который может появиться в сфере мира, подключается плагином через регистрацию, а не хардкодом в ядре. Тот же механизм используется:
- в **GEN-0** для формирования начальных условий (`init_state`);
- в **SIM-0** для шага симуляции (`step`).

## Совместимость с текущим рельефным API

Текущий API (`tools/planet-gen/planetgen/plugins.py`) сохраняется адаптером:
- Python plugin: `NAME`, `PARAMETERS`, `activate(ctx)`, `apply(ctx)`, optional `modify_isolines(ctx)`.
- Native plugin: `rf_plugin_name/activate/apply/isoline`.
- Overrides: `plugin.<name>.<key>=value`.
- Поведение: детерминированный порядок, ошибка плагина логируется, прогон не падает молча.

Новый API расширяет его; старые relief-плагины работают через `from_legacy_relief_plugin` (фактический адаптер в `tools/planet-gen/planetgen/phenomenon_plugins.py`, sphere=`lithosphere`, phase=`generation_initial`, id=`lithosphere.relief.<name>`, READS/WRITES=`("relief.height",)`). API реестра (фактический): `register`, `get`, `list`, `resolve_order`, `validate_write_conflicts`; `discover`/`run_phase` в коде отсутствуют.

## Манифест плагина (новый)

```python
ID = "atmosphere.clouds"          # уникальный стабильный id
NAME = "Clouds"
VERSION = "0.1.0"
SPHERE = "atmosphere"              # atmosphere|hydrosphere|hydrology|cryosphere|surface|lithosphere|biosphere|resources|energy|observability
PHASES = ("generation_initial", "simulation_tick")  # поддерживаемые фазы
DEPENDS_ON = ("energy.solar_insolation",)           # ids
PROVIDES = ("atmosphere.cloud_fraction",)           # поля/сервисы
READS = ("atmosphere.temperature_c", "hydrology.evaporation_kgm2s")
WRITES = ("atmosphere.cloud_fraction", "atmosphere.precipitation_modifier")
PARAMETERS = {"enabled": True}
PARAMETERS_SCHEMA = {"enabled": {"type": "bool"}}

def activate(ctx) -> bool: ...
def init_state(ctx) -> None: ...    # generation_initial
def step(ctx) -> None: ...          # simulation_tick
def diagnostics(ctx) -> dict: ...   # опц.
```

## Registry

```text
register(plugin) / discover(path) / list(sphere, phase) / resolve_order() / run_phase(...)
```

Правила:
- Регистрация явная + discovery из каталога; дубликат `ID` = ошибка конфигурации.
- Порядок детерминированный: топологическая сортировка по `DEPENDS_ON`, tie-break по `ID`.
- Конфликт `WRITES` на одном поле в одной фазе запрещён, кроме явно объявленного режима `merge` (редко; по умолчанию нет).
- Overrides: `plugin.<id>.<key>=value` (и alias по legacy `NAME` для совместимости).
- Enable/disable: `--enable-plugin/--disable-plugin` + config.
- Provenance записывается в manifest/report: `id, version, sphere, phase, params, status, diagnostics, duration_ms, reads, writes`.

## Контексты

### GenerationContext (`init_state`)
- `params`, `grid`, `rng` (детерминированный), `static`, `initial`, `diagnostic`
- `relief`/существующие поля генератора (adapter)
- `emit(field_id, data, units, kind)` / `get(field_id)`

### SimulationContext (`step`)
- `t`, `dt_seconds`, `rng`, `state_t` (read/write buffers), `static`
- `fluxes` (accumulators), `events` (event bus), `services` (внешние адаптеры)
- `budget` (energy/water/mass/ice counters)
- `get()/set()/add_flux()`

## Политика ошибок

- `activate=False` — штатный пропуск.
- Ошибка плагина: записать в report/provenance.
  - GEN default: `skip` (не ронять весь экспорт, но пометить run как degraded).
  - SIM default: `fail` (чтобы не продолжать физически битое состояние); опционально `tolerant-skip` для debug.
- Запрещено молча глотать исключения.

## Сферы и примеры (обязательное покрытие реестром)

| Сфера | Примеры плагинов |
| --- | --- |
| atmosphere | `clouds`, `fog`, `thunderstorms`, `rain`, `toxic_rain`, `acid_rain`, `storms`, `cyclones`, `anticyclones`, `aerosols_radiation` |
| hydrosphere | `ocean_mixed_layer`, `currents_proxy`, `rivers`, `lakes`, `groundwater`, `runoff`, `hydrothermal_vents` |
| cryosphere | `snowpack`, `sea_ice`, `glaciers` |
| surface | `soil_layer`, `rock_weathering`, `ice_cover`, `water_cover`, `land_cover`, `albedo_surface` |
| lithosphere/topography | `relief_volcano` (legacy adapter), `mountain_range`, `hills`, `depression_basin`, `ridge`, `canyon`, `tectonics_uplift`, `volcanism_events` |
| energy | `solar_insolation`, `geothermal_flux`, `volcanic_heat`, `volcanic_aerosols` |
| biosphere | `vegetation_cover`, `biome_feedback`, `population_service_adapter` (внешний владелец популяций) |
| hydrology | `drainage_routing` (D8/priority-flood proxy; `river_network` + `river_reaches`/`catchments`/`water_bodies` diagnostic, [Г]), `runoff` |
| resources | `resource_potential_extensible`, `iron_ore`, `aetherium_deposit` (домен расширяемый, Q5) |

### Обязательные сущности/эффекты рельефа (topography)

Горы, холмы, впадины/котловины, хребты, плато, каньоны и другие формы рельефа
моделируются как отдельные сущности/плагины домена рельефа (или как явления,
влияющие на рельеф), а не как ad-hoc if/else в атмосферном/океанском коде.

Минимальный контракт влияния рельефа:
- генерация/состояние: поля `height_m`, slope/roughness (или производные), class/id формы;
- атмосфера: ветер учитывает рельеф (drag/deflection/channeling + subgrid parameterizations: low-level blocking, orographic gravity-wave drag proxy); полноценный non-hydrostatic/волновой CFD — отдельный этап при появлении вертикального state;
- влага: орографические осадки и тень (уже есть базовая схема) должны использовать те же height/slope сущности;
- симуляция: плагины могут добавлять новые формы/события (вулкан, uplift, erosion proxy) через registry.

## Внешняя биосфера (популяции)

`population_service_adapter` — единственная точка интеграции популяций:
- вход: агрегаты среды из state (biome/temp/water/season);
- выход: воздействия/лимиты (grazing/biomass pressure) как поля/fluxes;
- режимы отказа: timeout/retry budget/cached last-known-good/read-only fallback;
- симулятор/генератор **не** моделируют популяции сами.

## Тесты контракта

- регистрация/дубликаты/зависимости/toposort;
- overrides (`plugin.<id>.<key>=value`) и legacy alias;
- activate false пропускает;
- ошибка плагина -> report+policy;
- конфликт WRITES ловится;
- legacy relief plugin проходит через adapter.
