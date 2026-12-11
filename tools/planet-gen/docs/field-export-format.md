---
id: tools.planet_gen.spec.field-export
title: "Спецификация: экспорт скалярных и векторных полей (planet.field/1)"
type: reference
status: review
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-07"
question: "В каком формате генератор экспортирует скалярные и векторные поля"
reader: "Разработчик planet-gen и потребителей полей (Planet View, СГМ); владелец"
notation: "спецификация формата + реестр полей"
source: "Решение владельца 07.12.2026: «векторные поля и скалярные поля экспортировать в формате .json/.yaml»; Спека Г §9 (поля — кэш, детерминизм §8); docs/climate-spec7-plan.md"
---

# Экспорт полей: формат `planet.field/1`

Решение владельца (07.12.2026): скалярные и векторные поля конвейера экспортируются
файлами `.json` (основной) и `.yaml` (опция). Формат текстовый, без бинарных
вложений; побайтовая воспроизводимость — обязательна (Спека Г §8/§10 п.1).

## 1. Расположение и имена

```text
<out>/maps/fields/<fieldId>@<epoch>.json     # основной формат
<out>/maps/fields/<fieldId>@<epoch>.yaml     # только по флагу --field-format yaml
```

- `fieldId` — реестр §3; `epoch` — метка прогона (сид + версия конвейера,
  например `0x5eed@c1`).
- Один файл — одно поле; векторное поле — один файл с компонентами `u`, `v`.

## 2. Схема файла

```json
{
  "schema": "planet.field/1",
  "fieldId": "wind.month.7",
  "kind": "vector",                       // "scalar" | "vector"
  "grid": {
    "nx": 720, "ny": 360,
    "spacingDeg": 0.5,
    "originLon": -180.0,                  // столбец 0 = −180°
    "originLat": 90.0,                    // строка 0 = +90° (север); строки идут к югу
    "coverage": "sphere"                  // "sphere" (±90) | "clamped" (см. §5)
  },
  "units": "m/s",                         // единицы значения; для vector — обеих компонент
  "dtype": "float32",
  "precision": "repr",                    // IEEE-754 round-trip: repr()-печать числа
  "provenance": {
    "seed": "0x5eed", "rng": "pcg32",
    "climateVersion": 1,
    "producer": "planetgen.cli",
    "inputsDigest": "sha256:…",           // свёртка входов (Спека Г §8.2)
    "epoch": "0x5eed@c1"
  },
  "data": {                               // scalar: { "v": … }; vector: { "u": …, "v": … }
    "u": [[…ny строк…], …],               // row-major: data[строка][столбец] = значение
    "v": [[…], …]
  }
}
```

Правила:

1. `data` — строго `[ny][nx]`; никаких `null` (полная сфера без дыр; значения за
   пределами — ошибка генерации, не `missing`).
2. Значения — числа JSON с `repr()`-точностью (круговое преобразование
   IEEE-754 без потерь); запрет округления при печати.
3. Порядок обхода фиксирован: строка сверху вниз (+90 → −90), столбец слева
   направо (−180 → +180). Потребитель читает за O(1) по индексам.
4. `.yaml` — та же структура (только ключи/значения; якоря и алиасы запрещены —
   иначе ломается побайтовое сравнение). Требует PyYAML; при его отсутствии —
   честная ошибка использования, не тихий откат к JSON.
5. Детерминизм: два прогона дают побайтово равные файлы (§10 п.1); ключи JSON
   печатаются в фиксированном порядке.

## 3. Реестр полей (экспортируемые)

| fieldId | kind | units | Откуда | Срез |
| --- | --- | --- | --- | --- |
| `relief.height` | scalar | m | поле высот (SOURCE) | always |
| `temperature.annual` | scalar | degC | ENERGY_BALANCE → SURFACE_CORRECTIONS | always |
| `temperature.month.<m>` (m=1..12) | scalar | degC | SURFACE_CORRECTIONS | `--export-fields all` |
| `albedo.annual` | scalar | 1 | ALBEDO (последняя итерация) | always |
| `precipitation.annual` | scalar | mm/year | MOISTURE | always |
| `precipitation.month.<m>` | scalar | mm | MOISTURE | `--export-fields all` |
| `evaporation.annual` | scalar | mm/year | MOISTURE | always |
| `moisture.W.annual` | scalar | mm | MOISTURE | always |
| `cloudiness.annual` | scalar | 1 | MOISTURE | always |
| `wind.annual` | vector | m/s | WIND (u, v годовые) | always |
| `wind.month.<m>` | vector | m/s | WIND (месячные срезы) | `--export-fields all` |
| `currents.annual` | vector | m/s | OCEAN (u, v ветровые+термохалинные) | always |
| `currents.tAnomaly` | scalar | degC | OCEAN (t_anomaly) | always |
| `spin.velocity` | vector | m/s | velocity (v = ω×r) | always |

### 3.1 Гео- и водные срезы `planet.field/1` (W1-G1V1, Q9)

Реестр расширен аддитивно по `docs/contracts/geology-data-contract.md §8.1` [А] Q9.
Значения читаются из карточек `planet.state/1` (`stateLayer`/`stateField` в записи
реестра). CLI строит `t=0` state **до** экспорта срезов и передаёт его в
`FieldContext(state=t0_state)`, поэтому geo/water-срезы несут реальные значения
плит/границ/гидрологии; при `export-on-ready` они откладываются до финального
экспорта. При отсутствии `state` в `FieldContext` (partial-контекст, старые
вызовы) экспортируется нулевая cell-заглушка с `provenance.proxy = true`.
Канонические uint64-секунды `crust_age_s` живут в state;
срез — float32-представление (`provenance.precisionNote`).

| fieldId | kind | units | Источник в state | Срез |
| --- | --- | --- | --- | --- |
| `geo.plate_id` | scalar | code | `lithosphere.plate_id` (`static`) | always |
| `geo.seismic_potential` | scalar | code | `lithosphere.seismic_potential` (`diagnostic`) | always |
| `geo.boundary_type` | scalar | code | `lithosphere.boundary_type` (`diagnostic`) | `all` |
| `geo.crust_type` | scalar | code | `lithosphere.crust_type` (`static`) | `all` |
| `geo.crust_age_s` | scalar | s | `lithosphere.crust_age_s` (`static`, uint64) | `all` |
| `geo.province_type` | scalar | code | `lithosphere.province_type` (`static`) | `all` |
| `geo.strain_rate` | scalar | 1/s | `lithosphere.strain_rate` (`diagnostic`) | `all` |
| `geo.fault_density` | scalar | km/km2 | `lithosphere.fault_density` (`diagnostic`) | `all` |
| `geo.basin_id` | scalar | code | `lithosphere.basin_id` (`static`) | `all` |
| `geo.basin_type` | scalar | code | `lithosphere.basin_type` (`static`) | `all` |
| `geo.sediment_thickness_m` | scalar | m | `lithosphere.sediment_thickness_m` (`initial`) | `all` |
| `geo.heat_flow` | scalar | W/m2 | `energy.heat_flow_wm2` (`initial`) | `all` |
| `geo.lithology_class` | scalar | code | `lithosphere.lithology_class` (`diagnostic`) | `all` |
| `geo.ore_class` | scalar | code | `resources.ore_class` (`diagnostic`) | `all` |
| `geo.ore_potential` | scalar | 1 | `resources.ore_potential` (`diagnostic`) | `all` |
| `water.river_mask` | scalar | code | `hydrosphere.river_mask` (`static`) | `all` |
| `water.lake_id` | scalar | code | `hydrosphere.lake_id` (`static`) | `all` |
| `water.river_discharge_m3s` | scalar | m3/s | `hydrosphere.river_discharge_m3s` (`initial`) | `all` |
| `water.flow_direction_d4` | scalar | index | `hydrosphere.flow_direction_d4` (`diagnostic`, D4 downstream index, `-1`=sink) | `all` |
| `water.river_discharge_m3s_grid` | scalar | m3/s | `hydrosphere.river_discharge_m3s_grid` (`diagnostic`) | `all` |
| `water.drainage_flow_accum_m3_day` | scalar | m3/day | `hydrosphere.drainage_flow_accum_m3_day_grid` (`diagnostic`) | `all` |
| `geo.resource_potential` | scalar | 1 | `resources.resource_potential_grid` (`diagnostic`, proxy) | `all` |

Алиасы (обратная совместимость, [А] Q5/Q9): `lithosphere.ore_class` →
`geo.ore_class`, `lithosphere.ore_potential`/`ore.enrichment_proxy` →
`geo.ore_potential`, `energy.heat_flow_wm2` → `geo.heat_flow`,
`hydrosphere.river_mask` → `water.river_mask`,
`hydrology.river_discharge_m3s` → `water.river_discharge_m3s`,
`hydrosphere.flow_direction_d4` → `water.flow_direction_d4`,
`hydrosphere.river_discharge_m3s_grid` → `water.river_discharge_m3s_grid`,
`hydrosphere.drainage_flow_accum_m3_day_grid` → `water.drainage_flow_accum_m3_day`,
`resources.resource_potential_grid` → `geo.resource_potential`.
`registry_entry()` резолвит алиас; `select_field_ids()` работает только с
каноническими id, дублей нет. Старые id не переименованы.

Месячные срезы по умолчанию не экспортируются (×12 к объёму, Q-SW-118);
включаются флагом. Реестр расширяется записью в этот раздел — код не источник.

## 4. CLI

```text
--export-fields annual|all|none     # default: annual
--field-format json|yaml            # default: json
```

- `none` — поля не экспортируются (канонические артефакты и cache.pkl остаются).
- Экспорт выполняется после конвейера **и после построения `state.t000000.json`**,
  до записи cache.pkl; `FieldContext` получает построенный state, так что срезы
  §3.1 согласованы с карточками state. Не валиден экспорт при незавершённом конвейере.
- `report.json` получает блок `fields`: список `{fieldId, file, bytes, sha256}`.

## 5. Покрытие и зажим

Поле наследует покрытие входной сетки: при дефолте — `sphere` (±90, FULLSPHERE-01);
если задан `vectorLatClampDeg<90`, `grid.coverage = "clamped"`, `grid.originLat`/
нижняя широта выводятся явно, чтобы потребитель знал границы.

## 6. Объёмы (оценка, сетка 720×360)

| Набор | Оценка |
| --- | --- |
| Одно скалярное поле (repr) | ≈ 2,5–4 МБ |
| Векторное поле (u+v) | ≈ 5–8 МБ |
| Годовой набор по умолчанию (13 позиций §3 + 2 геопозиции §3.1) | ≈ 35–50 МБ |
| С `all` (+ 24 месячных и гео/водные срезы §3.1) | ≈ 155–240 МБ |

JSON выбран осознанно (решение владельца): обмен без бинарных зависимостей;
рост размера против f32-бинарника ~×3–4 принят как плата за текстовость.

## 7. Проверки

| # | Проверка | Критерий |
| --- | --- | --- |
| F1 | Детерминизм | два прогона — побайтово равные файлы полей |
| F2 | Геометрия | `len(data[0])==nx`, `len(data)==ny`, все значения числа |
| F3 | Круговой обход | прочитанное значение == записанное (repr-точность) |
| F4 | Реестр | экспортированный fieldId ∈ §3; неизвестный — ошибка, не тихий пропуск |
| F5 | Диапазоны | температура в [−120, 120] °C, \|V\| ≤ 100 м/с, P ≥ 0 (§10 п.8) |
| F6 | Валидатор | re-read файла и сверка с manifest `fields` (sha256) |
