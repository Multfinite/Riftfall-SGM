---
id: contracts.planet-state
title: "Контракт: состояние мира planet.state/1 (генерация t=0 / симуляция t+dt)"
type: contract
status: draft
authority: none
visibility: internal
version: "0.2.0"
updated: "2026-12-11"
question: "Какой формат состояния мира передаётся от генератора к симулятору и между тиками"
reader: "Разработчики GEN-0 и SIM-0"
source: "Решение владельца 2026-12-09 (генерация = начальные условия, симуляция = следующий тик); tools/planet-gen field_export/progress/pipeline; решения владельца W0 Q1/Q4 [А]"
---

# Контракт `planet.state/1`

## Назначение

Единый снимок состояния мира. Используется как:
- результат генерации (`t=0`, начальные условия);
- вход/выход симуляции (`t -> t+dt`).

Генератор и симулятор независимы: обмен только через этот контракт (файлы/объект в памяти).

## Структура

```json
{
  "schema": "planet.state/1",
  "meta": {
    "seed": "0x...",
    "epoch": "0x...@c1",
    "t": 0,
    "dtSeconds": 86400,
    "timeUnit": "day",
    "createdAt": "2026-12-09T00:00:00Z",
    "producer": "planetgen|worldsim",
    "pipelineVersion": "..."
  },
  "grid": {
    "nx": 720, "ny": 360,
    "originLon": -180.0, "originLat": 90.0,
    "cellLonDeg": 0.5, "cellLatDeg": 0.5
  },
  "layers": {
    "static": { "<fieldId>": { "kind": "scalar|vector|mask|table", "units": "...", "data": ... } },
    "initial": { ... },      // для t=0; далее это текущее state
    "diagnostic": { ... },   // пересчитываемое, можно не хранить как источник истины
    "event": { ... },        // аддитивно [А] Q1: append-only журнал событий (таблица record)
    "history": { ... }       // аддитивно [А] Q1: append-only справочник/снимки истории
  },
  "provenance": { "plugins": [], "budgets": {}, "inputsDigest": "sha256:..." }
}
```

Хранение на диске (рекомендуемое):
```text
<run>/state/state.t000000.json        # полный снимок (или .yaml)
<run>/state/state.latest.json         # ссылка/копия последнего
<run>/state/layers/<class>/<field>.bin|json  # опционально для больших полей
```

## Классы полей

| Класс | Меняется тиком | Обязателен для SIM-0 | Примеры |
| --- | --- | --- | --- |
| `static` | нет | да | `elevation_m`, `bathymetry_m`, `land_mask`, `ocean_basin_id`, `lake_basin_id`, `river_network`, `area_m2`, `soil_type` (базовый) |
| `initial/state` | да | да (как state) | `atmosphere.t_surf_c`, `atmosphere.precipitable_water_kgm2`, `atmosphere.cloud_fraction`, `ocean.sst_c`, `ocean.mixed_layer_depth_m`, `ocean.salinity_psu`, `cryosphere.snow_swe_m`, `cryosphere.sea_ice_fraction`, `hydrology.soil_moisture_m`, `hydrology.groundwater_m`, `hydrology.lake_level_m`, `hydrology.river_discharge_m3s` |
| `diagnostic` | пересчитывается | нет | `wind.u/v`, `precip_rate`, `evap_rate`, `albedo`, `biome_id`, `koppen`, flux components |
| `event` | append-only | да для сейсмики | `lithosphere.seismic_event`, `lithosphere.magmatic_event` |
| `history` | append-only | да как справочник | `lithosphere.plate_history_ref`, `hydrosphere.paleo_drainage` |

`event`/`history` — аддитивные ключи внутри `layers`, совместимое расширение `planet.state/1`
(не `planet.state/2`) [А] Q1. Старый ридер, не знающий эти классы, обязан их проигнорировать [А] Q1.
Каноническое хранилище событий — `layers.event.*`; `provenance.lastTick.events` — зеркало/индекс
для отладки [А] Q4. Подробности — `docs/contracts/geology-data-contract.md` §2/§4.3.

## Минимальный обязательный набор `t=0` (MVP для SIM-0)

Static: `elevation_m`, `land_mask`, `ocean_mask`, `lake_mask` (если есть), `cell_area_m2`, `latitude_deg`.
State: `surface_temp_c`, `ocean_mixed_layer_temp_c` (или sst), `ocean_mixed_layer_depth_m`, `sea_ice_fraction`, `snow_swe_m`, `soil_moisture_m`, `precipitable_water_kgm2`, `cloud_fraction`, `ocean_salinity_psu` (может быть константой+аномалии).
Diagnostic: `albedo`, `wind_u/v`, `precipitation`, `evaporation` (для проверки/визуализации).

## Хранение и визуализация

- Полный снимок состояния: `planet.state/1` (`state.t*.json`).
- Компактная история: `planet.state-delta/1` (дельты от `t0` или checkpoint). См. `docs/contracts/simulation-delta-storage.md`.
- Для визуализации на глобусе нужны экспортированные полевые срезы `planet.field/1` (2D поля на кадр), а не только delta.

## Правила

- Все поля имеют `units`; grid/shape обязателен (`[ny][nx]` или явный layout).
- `NaN/Inf` запрещены в state/static; diagnostic при ошибке помечается отдельно.
- Детерминизм: одинаковый вход + одинаковые плагины/параметры/seed => одинаковый `t=0`/тик.
- Версионирование: несовместимое изменение = новая schema (`planet.state/2`); совместимое расширение = новые поля.
  `event`/`history` — совместимое расширение, не новая schema [А] Q1.
- Представление и порядок дельт для `event`/`history` — `docs/contracts/simulation-delta-storage.md`
  [А] Q2/Q12; единица возраста/времени геоистории — `Ma` [А] Q3.
- Генератор пишет `t=0`; симулятор никогда не перегенерирует static/initial «молча», только читает.
