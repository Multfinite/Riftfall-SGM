---
id: contracts.orbit-season
title: "Контракт: орбита и сезоны planet-gen (planet.orbit/1)"
type: contract
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-18"
question: "Как задаются параметры орбиты и сезонов planet-gen, как считаются орбитальные величины (Кеплер, аномалии, солнечная долгота, поток, склонение, суточное/месячное/годовое среднее) и какие поля входят в planet.orbit/1?"
reader: "Разработчики и ревьюеры planet-gen (орбита, инсоляция, климат), ПУО/ПВУ, владелец"
source: "docs/design/orbit-seasons-sea-ice/README.md §4.1, §5.1, §5.4; tools/planet-gen/planetgen/orbit.py; tools/planet-gen/planetgen/params.py; tools/planet-gen/planetgen/climate/insolation.py; tools/planet-gen/tests/test_orbit.py; tools/planet-gen/tests/test_params_orbit_ice.py"
---

# Контракт `planet.orbit/1`

## 0. Назначение и статус

Контракт фиксирует, как в `planet-gen` задаются параметры орбиты и сезонов,
как из них считаются орбитальные величины и какие поля образуют формат
`planet.orbit/1` для отчёта, диагностики и state meta (дизайн
[`orbit-seasons-sea-ice`](../design/orbit-seasons-sea-ice/README.md) §4.1, §5.1,
§5.4).

Маркеры статуса по тексту:

- `[КОД]` — есть в смерженном коде (проверено по `tools/planet-gen`);
- `[НОРМ]` — нормативно по дизайну, но кода ещё нет; обещанием реализации не
  является.

Что уже есть `[КОД]`:

- поля орбиты и сезонов в `PlanetParams` (`planetgen/params.py`) с валидацией
  в `validate()`, отчётом в `params.report()` и доступом через `--set`;
- `OrbitConfig` (`planetgen/orbit.py`) — валидированный срез `PlanetParams` и
  орбитальная математика: календарь месяцев, уравнение Кеплера, аномалии,
  солнечная долгота, расстояние, поток, склонение, суточное, месячное и годовое
  среднее;
- эмиттер `planet.orbit/1` (Q-ORBIT-03 закрыт): `_orbit_diagnostics`
  (`planetgen/climate/pipeline.py`), `orbit_payload`
  (`planetgen/climate/mesh_pipeline.py`), `report.orbit`
  (`planetgen/cli.py`, блок `orbit_ice_report_blocks`), `state.meta.orbit`
  (`planetgen/state_export.py`);
- `planetgen/climate/insolation.py` использует `OrbitConfig` (Q-ORBIT-04
  закрыт): `monthly_flux_cells_orbit`, `insolation_cells_orbit`,
  `insolation_mesh_orbit`; в растровом конвейере инсоляция собирается из
  `OrbitConfig.monthly_mean_flux` (зональная транслировка по долготе),
  в меш-конвейере — из `insolation_mesh_orbit`; тест
  `tests/test_climate_insolation_orbit.py` покрывает это;
- тесты `tests/test_orbit.py` и `tests/test_params_orbit_ice.py`.

## 1. Параметры `PlanetParams`

Все вводные орбиты и сезонов — поля dataclass `PlanetParams` с дефолтами только
в нём (дизайн §4.1). Валидация выполняется в `PlanetParams.validate()`
(`planetgen/params.py`).

| Параметр | Тип | Дефолт | Валидация | Смысл |
| --- | --- | --- | --- | --- |
| `rotation_axis_tilt_deg` (obliquity) | float | `0.0` | `[0, 90]` в `PlanetParams.validate()` и `OrbitConfig` (V06/M5; Q-ORBIT-02 закрыт) | Наклон оси к нормали орбиты (обликвити) |
| `orbit_eccentricity` (e) | float | `0.0` | конечное, `0 ≤ e < 0.95` | эксцентриситет орбитального эллипса |
| `orbit_perihelion_longitude_deg` (ϖ) | float | `0.0` | конечное, `[0, 360)` | долгота перигелия от точки равноденствия |
| `orbit_period_days` (P) | float | `365.25` | конечное, `> 0` | период обращения (год); длина месяца `P/12` |
| `heat_capacity_ocean_j_m2_k` | float | `2.0e8` | конечное, `> 0` | эффективная теплоёмкость океана в сезонном EBM |
| `heat_capacity_land_j_m2_k` | float | `5.0e6` | конечное, `> 0` | эффективная теплоёмкость суши в сезонном EBM |
| `rotation_period_seconds` | float | `86400.0` | `> 0` | длина суток |
| `rotation_retrograde` | bool | `False` | bool | направление вращения (`true` — обратное) |
| `rotation_tidal_lock` | bool | `False` | bool | приливный захват |
| `star_luminosity_lsun` | float | `40.0` | `> 0` | светимость звезды, `L☉` |
| `star_distance_au` | float | `2.5` | `> 0` | расстояние до звезды, а.е. |
| `s0_scale` | float | `1.0` | `> 0` | масштаб солнечной постоянной |

Солнечная постоянная на орбите планеты не является отдельным вводным полем:
`OrbitConfig.from_params` считает её из звёздных параметров `[КОД]`:

```text
S0 = 1361 · (L / L☉) / (a / а.е.)² · s0_scale          [Вт/м²]
```

`1361` Вт/м² (`SOLAR_CONSTANT_WM2`) — физическая константа потока на 1 а.е.
(`planetgen/orbit.py`). При дефолтах: `1361 · 40 / 2.5² · 1 = 8710.4` Вт/м².

Отчёт и CLI `[КОД]`:

- `params.report()` содержит `rotation.{axisTiltDeg, orbitEccentricity,
  orbitPerihelionLongitudeDeg, orbitPeriodDays, retrograde, tidalLock}`,
  `star.{luminosityLSun, distanceAU, s0Scale}` и
  `climate.{heatCapacityOceanJM2K, heatCapacityLandJM2K}`;
- любое поле меняется через `--set имя=значение` (`PlanetParams.set_field`),
  что проверено в `tests/test_params_orbit_ice.py`.

Число точек квадратуры месяца `samples_per_month` — не поле `PlanetParams`, а
аргумент методов `OrbitConfig.monthly_mean_flux`/`annual_mean_flux` со
значением по умолчанию `8` (целое ≥ 1) `[КОД]`; дизайн §5.1 допускает для него
«параметр/константу численного качества» (Q-ORBIT-05, закрыт).

## 2. Формулы и определения

Источник формул — docstring и методы `planetgen/orbit.py`; те же формулы
записаны в дизайне §5.1. Для времени `t` в сутках внутри года `u = t/P`:

```text
M   = 360°·u (mod 360°)                     средняя аномалия, равномерна по времени
M   = E − e·sin E                          уравнение Кеплера
ν   = 2·atan2(√(1+e)·sin(E/2), √(1−e)·cos(E/2))   истинная аномалия
λs  = (ν + ϖ) mod 360°                      солнечная долгота от равноденствия
r/a = (1 − e²) / (1 + e·cos ν) = 1 − e·cos E
S   = S0 / (r/a)²                           поток на верхней границе атмосферы
δ   = asin(sin ε · sin λs)                  склонение Солнца
H0  = acos(clamp(−tan φ · tan δ, −1, 1))    часовой угол восхода/захода
S̄   = (S/π)·(H0·sin φ·sin δ + cos φ·cos δ·sin H0)   суточное среднее на широте φ
```

Детали реализации `[КОД]`:

- уравнение Кеплера решается методом Ньютона: допуск по невязке
  `KEPLER_TOL = 1e-12` рад, не более `KEPLER_MAX_ITER = 60` итераций,
  стартовое приближение `E0 = M` (при `e ≥ 0.8` — `π`); при нехождении —
  `ValueError`;
- на полюсе при `δ = 0` произведение `−tan φ·tan δ` даёт `NaN`; он заменяется
  на `0`, то есть `H0 = π/2` (половина суток освещения);
- `λs` и аномалии возвращаются по модулю 360°, `M` также принимает
  отрицательное время;
- перигелий достигается при `M = 0`, то есть `λs = ϖ`.

Месяц и осреднение `[КОД]`:

- канон числа месяцев `MONTH_COUNT = 12`;
- месяц `m` (`0…11`) — равный временной интервал `[m·P/12, (m+1)·P/12]`;
  границы — 13 значений `[0, P/12, …, P]` (`month_boundaries_days`);
- месячное среднее — квадратура по `samples_per_month` равным точкам времени
  внутри интервала: `t = (m + (k + 0.5)/N)·P/12`, `k = 0…N−1`; для каждой точки
  считаются `M → E → ν → λs → S, δ` и суточное среднее, затем берётся среднее
  по точкам;
- `month_weights` возвращает 12 весов по `1/12` (сумма 1): месяцы равны по
  времени, поэтому взвешивание месяцев единичное, а сезонная асимметрия
  возникает из отображения времени в угол через уравнение Кеплера, а не из
  разных весов месяцев;
- годовое среднее по широте — среднее 12 месячных средних
  (`annual_mean_flux`).

### Д-transport в сезонном EBM (X1)

`transport_d_w_m2_k` (Вт/(м²·К)) — параметр, передаваемый в
`seasonal_energy_balance_cells`/`seasonal_energy_balance_mesh`; по умолчанию
`None` (прежняя схема без D; в конвейерах берётся из `PlanetParams`
`transport_d_w_m2_k`, дефолт 3.0).

- `None`: без D, прежнее поведение 1:1; аномалия климпится к
  `±SEASONAL_ANOMALY_LIMIT_C = ±120.0` K.
- Заданное D: включает поясной перенос (пояса по `belt_index(lat, belts)`;
  `D_h = D·radius²`; ячеечный путь: `dy = MERIDIAN_SCALE·π·radius/b`;
  меш-путь: `dy = √(2/3)·π·radius/belts`); клэмп аномалии `±120` не
  применяется; на `t_month` остаётся абсолютный предохранитель
  `±SEASONAL_T_MONTH_ABS_LIMIT_C = ±200.0` °C.

Числа (`tests/test_ebalance_seasonal.py`):
- суша, S0=8710: `a_season` 120.0 (raw without D ≈550 K, b=2.09 W/m2/K, cycles=2, alpha=0.2, S0=8710, tilt=23.44°) → 66.8 при D=3;
- вода, S0=8710: 37.7 → 24.3 при D=3;
- суши, S0=1361 (Земля): 86.0 → 10.4 при D=3;
- меш-путь: max_high `a_season` 32.94 при D=3 против 200.0 при D=1e-6
  (mean_high: 31.94 против 197.69).

Аналитические тождества (используются как проверки):

- при `ε = 0`: `S̄ = S·cos φ / π`;
- при `e = 0`: `S = S0`, среднее по планете `S0/4`;
- при `e > 0` годовое среднее по планете `= S0 / (4·√(1 − e²))`
  (среднее по времени `(1 − e·cos E)⁻¹ = 1/√(1 − e²)`).

## 3. Формат `planet.orbit/1`

Формат описан дизайном §5.4; эмиттеры в коде: `_orbit_diagnostics`
(`planetgen/climate/pipeline.py`), `orbit_payload`
(`planetgen/climate/mesh_pipeline.py`), `report.orbit`
(`planetgen/cli.py`, блок `orbit_ice_report_blocks`) и `state.meta.orbit`
(`planetgen/state_export.py`, schema `planet.orbit/1`).

Пример payload при дефолтах `ε=0`, `e=0`, `ϖ=0`, `P=365.25`
(`monthBoundariesDays` и `monthWeights` получены методами `OrbitConfig`):

```json
{
  "eccentricity": 0.0,
  "perihelionLongitudeDeg": 0.0,
  "obliquityDeg": 0.0,
  "periodDays": 365.25,
  "months": 12,
  "monthBoundariesDays": [0.0, 30.4375, 60.875, 91.3125, 121.75, 152.1875, 182.625, 213.0625, 243.5, 273.9375, 304.375, 334.8125, 365.25],
  "monthWeights": [0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333, 0.08333333333333333],
  "solarConstantWm2": 8710.4,
  "timeWeighted": true
}
```

Поля и их источники:

| Поле | Тип | Источник | Смысл |
| --- | --- | --- | --- |
| `eccentricity` | number | `OrbitConfig.eccentricity` ← `orbit_eccentricity` | эксцентриситет `e` |
| `perihelionLongitudeDeg` | number | `OrbitConfig.perihelion_longitude_deg` ← `orbit_perihelion_longitude_deg` | долгота перигелия `ϖ`, градусы |
| `obliquityDeg` | number | `OrbitConfig.obliquity_deg` ← `rotation_axis_tilt_deg` | обликвити `ε`, градусы |
| `periodDays` | number | `OrbitConfig.period_days` ← `orbit_period_days` | период `P`, сутки |
| `months` | integer | `MONTH_COUNT = 12` | число месяцев |
| `monthBoundariesDays` | number[13] | `month_boundaries_days()` | границы месяцев `[0, P/12, …, P]` |
| `monthWeights` | number[12] | `month_weights()` | веса месяцев, по `1/12` |
| `solarConstantWm2` | number | `OrbitConfig.solar_constant_wm2` | `S0` на орбите планеты, Вт/м² |
| `timeWeighted` | boolean | константа | `true`: месяцы и годовое среднее взвешены по времени |

Правила валидации формата (проверяются в `tests/test_orbit_ice_e2e.py`,
`tests/test_orbit_ice_reports.py`):

- все числовые поля конечны (`NaN`/`inf` запрещены);
- `0 ≤ eccentricity < 0.95`; `0 ≤ obliquityDeg ≤ 90`;
  `0 ≤ perihelionLongitudeDeg < 360`; `periodDays > 0`; `solarConstantWm2 > 0`;
- `months == 12`;
- `len(monthBoundariesDays) == 13`, первый элемент `0`, последний `periodDays`,
  шаг постоянный `periodDays/12`;
- `len(monthWeights) == 12`, каждый вес `1/12`, сумма `1`;
- `timeWeighted == true`.

## 4. Совместимость и дефолты

- Дефолты сохраняют прежнее поведение: `rotation_axis_tilt_deg = 0`,
  `orbit_eccentricity = 0`, `orbit_perihelion_longitude_deg = 0`,
  `orbit_period_days = 365.25`. При `ε = 0`, `e = 0` склонение `δ ≡ 0`, поток
  постоянен `S ≡ S0`, все 12 месячных средних равны — орбитального сезонного
  хода нет (критерий REQ-O3).
- При `e = 0` уравнение Кеплера даёт `E = M`, `ν = M`, `r/a = 1`.
- `ϖ` не меняет амплитуды, только сдвигает фазу сезонов по модулю 360°.
- `P` меняет длину месяца `P/12` в сутках, но не веса месяцев (`1/12`).
- Землеподобный набор (`ε = 23.44°`, `e = 0.0167`, `ϖ ≈ 283°`,
  `P = 365.2422`) задаётся `--set` явно и дефолтом не является (Q-ORBIT-01).
- При `rotation_tidal_lock = True` сезонность от освещённой долготы сохраняется
  как отдельный режим (дизайн §4.1).

## 5. Проверки и тесты

Запуск из `tools/planet-gen`:

```text
python tests/test_orbit.py
python tests/test_params_orbit_ice.py
python tests/test_climate_insolation.py
python tests/test_climate_insolation_orbit.py
python tests/test_ebalance_seasonal.py
python tests/test_pipeline_orbit_season.py
python tests/test_mesh_pipeline_orbit_season.py
```

`tests/test_orbit.py` `[КОД]` проверяет: валидацию `OrbitConfig` (диапазоны,
конечность, `ValueError`), `from_params` (поля и `S0 = 1361·L/a²·scale`),
календарь (13 границ, равные интервалы, веса `1/12`, сумма 1), уравнение
Кеплера (включая `e = 0.3`, `e = 0.9`, `e = 0`), истинную аномалию,
солнечную долготу со сдвигом `ϖ`, `r/a` и поток (согласованность с
`r = a(1 − e·cos E)`), склонение, суточное среднее (аналитика `S0·cos φ/π`,
полюс при `δ = 0` без `NaN`, полярный день/ночь, симметрия полушарий),
месячное/годовое среднее (форма `(12, N)`, детерминизм, годовой баланс
`S0/(4√(1−e²))` в допуске 0,1 %, асимметрия сезонов от `ϖ`, сходимость
квадратуры 8 против 64 точек), отказ при недопустимых аргументах.

`tests/test_params_orbit_ice.py` `[КОД]` проверяет дефолты и отчёт полей
`PlanetParams`, `--set` для орбитальных полей и отказ валидации при
`e < 0`, `e ≥ 0.95`, `NaN`, `ϖ ∉ [0, 360)`, `P ≤ 0`.

`tests/test_climate_insolation.py` `[КОД]` покрывает текущую инсоляцию
(формулы, баланс, крайние случаи) и регресс прежних функций.

`tests/test_climate_insolation_orbit.py` `[КОД]` покрывает орбитальную
инсоляцию: `OrbitConfig` (e=0/ε=0, e=0/ε=23.44, e>0/ϖ), tidal_lock
(12 одинаковых срезов), формы/валидация, mesh-обёртка, регресс старых
функций.

`tests/test_ebalance_seasonal.py` `[КОД]` покрывает сезонный линейный EBM
(`seasonal_energy_balance_cells`/`_mesh`) и D-транспорт (X1): legacy без
D (клэмп аномалии `±120`) и с D (клэмп аномалии не применяется; на
`t_month` остаётся абсолютный предохранитель `±200`); числа: суша
S0=8710 — `a_season` 120.0 (raw without D ≈550 K, b=2.09 W/m2/K, cycles=2, alpha=0.2, S0=8710, tilt=23.44°) → 66.8 при D=3, вода S0=8710 —
37.7 → 24.3, суши S0=1361 — 86.0 → 10.4; меш-путь: max_high
`a_season` 32.94 при D=3 против 200.0 при D=1e-6.

`tests/test_pipeline_orbit_season.py` и
`tests/test_mesh_pipeline_orbit_season.py` `[КОД]` проверяют конвейерные
орбитальные сезоны: эмиттер `planet.orbit/1` (`climate["orbit"]`,
`diagnostics.orbit`), 12 срезов `t_month`, амплитуда при tilt, D-транспорт
в меш-варианте (D=3 против D=1e-6).

## 6. Открытые вопросы

- `Q-ORBIT-01` (из дизайна §8): землеподобный пресет `ε=23.44°`, `e=0.0167`,
  `ϖ≈283°`, `P=365.2422` остаётся примером конфигурации, не дефолтом.
- `Q-ORBIT-02` (закрыт, V06/M5): obliquity/tilt ограничен `[0,90]` в `PlanetParams.validate()` и в `OrbitConfig` (единый контракт); значения вне диапазона отклоняются (`ValueError`). Нормализация не предусмотрена.
- `Q-ORBIT-03` (закрыт, V06/m6): отдельный артефакт `planet.orbit/1` опубликован; эмиттеры — `diagnostics.orbit` и `climate["orbit"]` (pipeline `_orbit_diagnostics`, mesh `orbit_payload`), `report.orbit` (cli блок `orbit_ice_report_blocks`), `state.meta.orbit` (state_export, schema `planet.orbit/1`).
- `Q-ORBIT-04` (закрыт, V06/m1): `climate/insolation.py` использует `OrbitConfig` (функции `monthly_flux_cells_orbit`, `insolation_cells_orbit`, `insolation_mesh_orbit`; старый 30°-секторный путь заменён в конвейерах). REQ-O2 выполнен; `tests/test_climate_insolation_orbit.py` покрывает орбитальную инсоляцию.
- `Q-ORBIT-05` (закрыт, низкий приоритет): `samples_per_month` — аргумент
  методов `OrbitConfig.monthly_mean_flux`/`annual_mean_flux` (целое ≥ 1,
  default 8), не поле `PlanetParams`; это постоянная численного качества.

## 7. Источники

- [`docs/design/orbit-seasons-sea-ice/README.md`](../design/orbit-seasons-sea-ice/README.md) §4.1, §5.1, §5.4, §8
- [`tools/planet-gen/planetgen/orbit.py`](../../tools/planet-gen/planetgen/orbit.py)
- [`tools/planet-gen/planetgen/params.py`](../../tools/planet-gen/planetgen/params.py)
- [`tools/planet-gen/planetgen/climate/insolation.py`](../../tools/planet-gen/planetgen/climate/insolation.py)
- [`tools/planet-gen/tests/test_orbit.py`](../../tools/planet-gen/tests/test_orbit.py)
- [`tools/planet-gen/tests/test_params_orbit_ice.py`](../../tools/planet-gen/tests/test_params_orbit_ice.py)
