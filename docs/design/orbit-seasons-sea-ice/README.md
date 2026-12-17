---
id: design.orbit-seasons-sea-ice
title: "Проектирование: орбита, сезонный цикл и морской лёд с ледовыми перешейками"
type: design
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-17"
question: "Как встроить параметры орбиты, орбитально-обусловленные сезоны и морской лёд (включая ледовые барьеры/перешейки, влияющие на течения) в климатический конвейер planet-gen?"
reader: "Владелец (ревью), ПВУ/ПУО, исполнители и ревьюеры planet-gen"
source: "Постановка владельца 2026-12-17; tools/planet-gen/planetgen/params.py; tools/planet-gen/planetgen/climate/{insolation,albedo,ebalance,surface,ocean,pipeline,mesh_pipeline}.py; tools/planet-gen/planetgen/{state_export,field_export}.py; docs/contracts/climate-mesh-contract.md; docs/contracts/climate-map-format.md"
---

# Дизайн: орбита → сезоны → морской лёд → течения

Документ отвечает на вопрос, как добавить в `planet-gen` явную орбитальную
конфигурацию, сезонный цикл из орбитального форсинга и морской лёд, который
образует сезонные барьеры/перешейки и меняет течения. Это **проект** (`status: draft`):
требования нормативны, реализация ещё не сделана.

## 1. Что сейчас есть в коде (срез 2026-12-17)

| Место | Сейчас | Следствие |
| --- | --- | --- |
| `planetgen/params.py` | `rotation_axis_tilt_deg` (default `0.0`), `rotation_period_seconds`, `rotation_retrograde`, `rotation_tidal_lock`, `star_luminosity_lsun`, `star_distance_au`, `s0_scale`; эксцентриситета и перигелия нет | орбита задаётся неполно |
| `planetgen/climate/pipeline.py` | `ECCENTRICITY_DEFAULT = 0.0` жёстко; `SOLAR_CONSTANT_WM2 = 1361.0` | e всегда 0, перигелий не задать |
| `planetgen/climate/insolation.py` | формулы наклона `δ` и эксцентриситета `S0/(1−e·cos λ)²` есть; месяцы — 12 равных 30°-секторов солнечной долготы | нет времени-взвешенных месяцев, перигелия и Кеплера |
| `planetgen/climate/surface.py` | `T_month = T_sfc + A_season·cos(2π(m−m0)/12)`, `A_season` зависит только от `f_c` (расстояние до берега), `m0` фиксировано (4/10) | сезоны не зависят от орбиты; даже при `tilt=0` есть сезонный ход |
| `planetgen/climate/ebalance.py` | 1D EBM по широтным поясам, годовой срез; `C_OCEAN`, `C_LAND` — константы модуля | нет месячного/сезонного EBM; теплоёмкости не параметры |
| `planetgen/climate/albedo.py` | `ice_weight(T)` — только альбедная сигмоида (`T < −2 °C` вода, `T < 0 °C` суша) | льда как состояния и маски нет |
| `planetgen/climate/ocean.py` | `is_water` статическая маска; компоненты воды и течения считаются по ней | лёд не блокирует течения, перешейков нет |
| `planetgen/state_export.py` | `cryosphere.sea_ice_fraction` — диагностический proxy из годовой T | не связано с моделью и океаном |

## 2. Решения владельца (приняты в дизайне)

1. **Все вводные переменные — параметры** `PlanetParams` (как раньше): без
   скрытых констант вида `ECCENTRICITY_DEFAULT`; доступ через params/`--set`,
   отчёт, диагностику; параметры валидируются при создании `PlanetParams` и при
   вызовах стадий.
2. **Орбита — эллипс**: `orbit_eccentricity` (e), `orbit_perihelion_longitude_deg`
   (долгота перигелия ϖ), `rotation_axis_tilt_deg` (обликвити ε), `orbit_period_days`
   (период обращения); существующие звёздные параметры переиспользуются.
3. **Сезоны — из орбиты, а не из эвристики**: месячная температура выводится из
   месячного орбитального форсинга и теплоёмкости (сезонный EBM/поверхность);
   эвристика `A_season`/`m0` удаляется, `a_season` остаётся диагностикой
   `max(T_month)−min(T_month) / 2`.
4. **Морской лёд — отдельное состояние** (`ice_fraction`, `ice_thickness_m`),
   плюс **fast-ice/ice-bridge маска**. Перешеек — сезонный **барьер для поверхностных
   течений** (`flow_mask_month`), постоянная маска `is_water` рельефа/суши не
   меняется. Это первый рекомендуемый вариант; переход льда в постоянную сушу/биом —
   отдельное решение (`Q-ICE-02`).
5. **Связь лёд ↔ океан**: фиксированное число проходов (параметр
   `ice_ocean_passes`, по умолчанию 2), детерминированно; без итераций до
   сходимости (как `ALBEDO_PASSES`). Лёд влияет на альбедо, испарение и маску
   течений.
6. **Дефолты орбиты сохраняют прежнее поведение**: `rotation_axis_tilt_deg=0.0`,
   `orbit_eccentricity=0.0`, `orbit_perihelion_longitude_deg=0.0`,
   `orbit_period_days=365.25`; землеподобный набор задаётся параметрами/примером
   (`--set rotation_axis_tilt_deg=23.44 --set orbit_eccentricity=0.0167 ...`).

## 3. Требования и критерии приёмки

| ID | Требование | Критерий приёмки |
| --- | --- | --- |
| `REQ-O1` | Все параметры орбиты/сезонов/льда — поля `PlanetParams` (поля, диапазоны, дефолты, валидация) и доступны через CLI `--set`/report/params | тест: `--set` меняет поле; `report.params`/`diagnostics.orbit` содержат значения; нет используемой константы `ECCENTRICITY_DEFAULT`/`C_OCEAN`/`C_LAND`/`A_OCEAN_K`/`A_LAND_K` в расчётном пути |
| `REQ-O2` | INSOLATION считает эллиптическую орбиту: e, ϖ, ε, период; месяцы — равные интервалы времени, среднее по времени через уравнение Кеплера; поток с перигелием | тест: e=0 совпадает с текущим; e>0 даёт асимметрию полушарий/сезонов; годовой поток по планете = аналитическому `S0/(4√(1−e²))` в допуске; смена ϖ сдвигает фазу сезонов; NaN/inf/недопустимые e отклоняются |
| `REQ-O3` | Месячная температура на суше/океане/ячейках Mesh следует орбитальному сезонному циклу (месячный EBM/поверхность с теплоёмкостью); `a_season` — диагностика, не вход | тест: при ε=0, e=0 сезонный ход `T_month` отсутствует; при ε>0 максимум/минимум сдвигаются по широте/полушарию; смена e/ϖ меняет `T_month`; старые растровый и Mesh-пути согласованы |
| `REQ-I1` | Модель морского льда считает по месяцам `ice_fraction` и `ice_thickness_m` из температуры и параметров замерзания/таяния; поля `(12,N)`/`(12,ny,nx)` + годовые агрегаты; детерминированно | тест: холодная вода → лёд растёт до `max_thickness`; тёплая → тает до 0; суша остаётся 0; повторный прогон побитово равен; диапазоны 0…1 и ≥0; NaN/невалидные параметры отклоняются |
| `REQ-I2` | Лёд влияет на альбедо (доля льда), испарение/влагу и на течения: `fast_ice`/`ice_bridge` исключается из `flow_mask_month` для OCEAN; статическая `is_water` не меняется | тест: при `ice_bridge` компонента воды/поток через ячейку исчезает, после таяния восстанавливается; испарение над льдом меньше; альбедо океана растёт с `ice_fraction`; годовой/месячный OCEAN использует маску |
| `REQ-I3` | Ледовые поля и маски экспортируются: `ocean.ice_fraction`, `ocean.ice_thickness_m`, `ocean.ice_bridge_mask`, `ocean.flow_mask_month` (плюс месячные), `state.cryosphere.sea_ice_fraction` из модели (не proxy), `field/1` новые поля, отчёт/диагностика | тест: `state_export`/`field_export`/`report` содержат поля; при `sea_ice_enabled=false` — нули/прежнее поведение; старые тесты не ломаются |
| `REQ-I4` | Все орбитальные и ледовые параметры доступны в растровом и Mesh-конвейере; формы и семантика одинаковы для grid/polygon; детерминизм; производительность 1440×720 приемлема | тест e2e малого grid и polygon; сравнение полей; замер времени/памяти 1440×720 фиксируется в отчёте; `run_pipeline` и `run_pipeline_mesh` принимают одинаковые новые параметры |
| `REQ-C1` | Контракты документируют `planet.orbit/1`, `planet.sea-ice/1`, новые поля/параметры, дефолты и ограничения | контракты обновлены; тесты валидации форматов; отчёт ревью/аудита подтверждает |

## 4. Параметры `PlanetParams` (все вводные — поля, без скрытых констант)

### 4.1 Орбита и сезоны

| Параметр | Тип | Дефолт | Диапазон/валидация | Смысл |
| --- | --- | --- | --- | --- |
| `rotation_axis_tilt_deg` (существует) | float | `0.0` | `0…90°` (обликвити ε; для старого диапазона 0…180 нормализовать/ограничить) | наклон оси к нормали орбиты |
| `orbit_eccentricity` (новый) | float | `0.0` | `0 ≤ e < 0.95` (конечное) | эксцентриситет эллипса |
| `orbit_perihelion_longitude_deg` (новый) | float | `0.0` | `[0, 360)` конечное | долгота перигелия ϖ от точки равноденствия |
| `orbit_period_days` (новый) | float | `365.25` | `> 0` конечное | длина года/период обращения; длина месяца `P/12` |
| `heat_capacity_ocean_j_m2_k` (новый; из `ebalance.C_OCEAN`) | float | `2.0e8` | `> 0` конечное | эффективная теплоёмкость океана в сезонном EBM |
| `heat_capacity_land_j_m2_k` (новый; из `ebalance.C_LAND`) | float | `5.0e6` | `> 0` конечное | эффективная теплоёмкость суши в сезонном EBM |
| `rotation_period_seconds`, `star_luminosity_lsun`, `star_distance_au`, `s0_scale`, `rotation_retrograde`, `rotation_tidal_lock` (существуют) | — | без изменений | существующая валидация | звёздный поток, сутки, приливный захват |

`S0` по-прежнему вычисляется из звёздных параметров
(`SOLAR_CONSTANT_WM2` — физическая константа, не вводная); `ECCENTRICITY_DEFAULT`
удаляется. При `rotation_tidal_lock=True` сезонность от освещённой долготы
сохраняется как отдельный режим (текущая семантика).

### 4.2 Морской лёд и ледовые барьеры

| Параметр | Тип | Дефолт | Диапазон/валидация | Смысл |
| --- | --- | --- | --- | --- |
| `sea_ice_enabled` | bool | `True` | bool | включает модель льда и feedback |
| `sea_ice_freeze_temp_c` | float | `-1.9` | `< 0`, конечное | температура замерзания морской воды (°C) |
| `sea_ice_growth_m_per_day_k` | float | `0.003` | `> 0` | скорость нарастания толщины на градус ниже точки замерзания за сутки |
| `sea_ice_melt_m_per_day_k` | float | `0.010` | `≥ 0` | скорость таяния толщины на градус выше точки замерзания за сутки |
| `sea_ice_max_thickness_m` | float | `3.0` | `> 0` | предел толщины льда |
| `sea_ice_full_fraction_thickness_m` | float | `0.5` | `> 0` | толщина, при которой `ice_fraction` достигает 1 (`fraction=clip(h/h_full,0,1)`) |
| `ice_bridge_enabled` | bool | `True` | bool | включает барьер для течений из fast ice |
| `ice_bridge_fraction_threshold` | float | `0.9` | `[0,1]` | порог доли льда для fast ice |
| `ice_bridge_thickness_threshold_m` | float | `0.5` | `> 0` | порог толщины для fast ice |
| `ice_albedo_passes` | int | `2` | `≥ 1` | число проходов `ALBEDO→EBM→SURFACE→ICE` (замена фиксированного `ALBEDO_PASSES` как параметра) |
| `ice_ocean_passes` | int | `2` | `≥ 1` | число проходов `WIND→MOISTURE→OCEAN→ICE` |
| `ice_albedo`, `ocean_albedo`, `land_albedo`, `land_ice_temp_c`*, `land_ice_sigma_k`* | float | существующие значения | существующая валидация | альбедо/порог суши; `*` — новые параметры для порога снега/льда суши, если он входит в расчёт |

Все поля входят в `PlanetParams` (dataclass), валидируются в `PlanetParams.__post_init__`
(или `validate`), печатаются в `report.params`/`diagnostics`, доступны через CLI
`--set имя=значение` и `params`-конфиг; дефолты — только в `PlanetParams`, не в
модулях стадий. Параметры, влияющие на форму полей (месяцы), остаются каноном
`CLIMATE_MONTHS = 12`.

## 5. Формулы и интерфейсы (дизайн-уровень)

### 5.1 Орбита и инсоляция

Для времени `t ∈ [0, P)` (доля года `u=t/P`):
- средняя аномалия `M = 2πu`, уравнение Кеплера `M = E − e·sin E`; истинная
  аномалия `ν = 2 atan2(√(1+e) sin(E/2), √(1−e) cos(E/2))`;
- солнечная долгота от точки равноденствия `λs = ν + ϖ` (перигелий при `λs=ϖ`);
- расстояние `r = a(1 − e·cos E)`, поток `S(t) = S0 · (1−e·cos E)^(−2)` (на
  верхней границе);
- наклонение `δ = asin(sin ε · sin λs)`, суточное среднее `S̄(φ, t)` — та же
  формула часового угла `H0 = acos(clamp(−tan φ tan δ, −1, 1))`;
- месяц `m` — равный временной интервал `[m·P/12, (m+1)·P/12]`; месячное среднее —
  квадратура по `samples_per_month` точкам внутри интервала (параметр/константа
  численного качества); год — среднее по 12 месяцам.

### 5.2 Сезонный тепловой баланс

- EBM по широтным поясам (как сейчас), но с шагом `dt = P/12` в 12 месяцев:
  входы — `insol.monthly (12, belts)`, альбедо `alpha (12, belts)` (с учётом
  `ice_fraction`), теплоёмкость пояса
  `C_belt = C_ocean·water_frac + C_land·(1−water_frac)`, транспорт D, OLR B;
- выходы — `T_belts_month (12, belts)`, `T_annual (belts)`, `T_month (12, N)` (после
  раздачи по поясам), `T_sfc` (ежегодная поверхность с поправкой на высоту);
  `a_season = (max_m T_month − min_m T_month)/2` — только диагностика;
- `SURFACE_CORRECTIONS` больше не создаёт сезонный ход из `f_c`/`m0`; фаза и
  амплитуда определяются EBM/орбитой. При `ε=0, e=0` месячная температура
  постоянна (сезонного цикла нет).

### 5.3 Морской лёд и барьеры

Для каждой водной ячейки и месяца (детерминированный последовательный проход
`m=0..11`, старт толщины `h_0=0` либо значение предыдущего прохода — фиксируется
в реализации и тесте):
- `ΔT = T[ячейка, месяц] − T_freeze`;
- `h ← clamp(h + k_grow·max(0, −ΔT)·Δt_days − k_melt·max(0, ΔT)·Δt_days, 0, h_max)`;
- `ice_fraction = clamp(h / h_full, 0, 1)`; при `sea_ice_enabled=False` — 0;
- на суше — 0; на воде с `T < T_freeze` растёт толщина; при таянии — уменьшается;
- `fast_ice_mask = (ice_fraction ≥ thresh_f) & (h ≥ thresh_h)` при `ice_bridge_enabled`;
- `flow_mask_month = is_water & ~fast_ice_mask`; для OCEAN компоненты воды и
  рёбра с `flow_mask_month=0` исключаются (течение через лёд/перешеек 0);
- `ice_bridge_mask` = fast-ice ячейка/связная цепочка, касающаяся суши
  (диагностика перешейка); для течений достаточно `fast_ice_mask` (барьер);
- годовой агрегат `ice_bridge_mask_annual` = fast ice по средним за год `ice_fraction`
  и `ice_thickness_m` с теми же порогами; `flow_mask_annual` аналогично.

### 5.4 Контракты и поля

- `planet.orbit/1` (report/diagnostics/state meta): `eccentricity`,
  `perihelionLongitudeDeg`, `obliquityDeg`, `periodDays`, `months: 12`,
  `monthBoundariesDays[]`, `monthWeights[]`, `solarConstantWm2`, `timeWeighted: true`.
- `planet.sea-ice/1` (выход стадии ICE / `climate["ice"]`): `ice_fraction (12,N)`,
  `ice_thickness_m (12,N)`, `ice_bridge_mask (12,N) uint8`, `flow_mask_month (12,N) uint8`,
  ежегодные `ice_fraction_annual (N,)`, `ice_thickness_annual (N,)`,
  `ice_bridge_mask_annual (N,)`, `flow_mask_annual (N,)`; в растровом режиме те же
  формы с `(12, ny, nx)`/`(ny, nx)`.
- `planet.field/1`: `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask`
  (годовые + месячные при `--export-fields all`); `ocean.*` currents/поля как
  раньше; `state_export`: `cryosphere.sea_ice_fraction` берётся из модели (не proxy),
  добавляется `cryosphere.ice_bridge_mask` (diagnostic/initial) и `meta.orbit`.
- Расширение `state.grid.mesh`/`report.climateMesh` — без изменения `planet.state/1`
  (только новые ключи с версионированием/описанием в контрактах).

## 6. UML-диаграммы (UML 2.5, Mermaid, текстовые источники)

| Файл | Тип | Вопрос |
| --- | --- | --- |
| [`01-class.md`](01-class.md) | class | Из чего состоят параметры орбиты/сезонов/льда и поля конвейера? |
| [`02-activity.md`](02-activity.md) | activity | В каком порядке идут стадии и проходы `лёд↔альбедо`/`лёд↔океан`? |
| [`03-sequence.md`](03-sequence.md) | sequence | Кто и кому передаёт орбиту, температуры, лёд и маски при `run_pipeline`? |
| [`04-state-machine.md`](04-state-machine.md) | state machine | Как водная ячейка переходит между водой, льдом и ледовым барьером? |
| [`05-component.md`](05-component.md) | component | Из каких компонентов состоит planet-gen и какие интерфейсы связывают орбиту/лёд? |

## 7. Матрица изменений по файлам (план реализации)

| Файл | Изменение |
| --- | --- |
| `planetgen/params.py` | новые поля/валидация из §4 |
| `planetgen/orbit.py` (новый) | `OrbitConfig`, Кеплер, `monthBoundaries`, `solarFlux`, `declination` |
| `planetgen/climate/insolation.py` | время-взвешенные месяцы, перигелий/e/ε из `OrbitConfig`, диагностика |
| `planetgen/climate/ebalance.py` | сезонный 12-месячный EBM; `C_OCEAN`/`C_LAND` → параметры |
| `planetgen/climate/surface.py` | `T_month` из сезонного EBM; убрать эвристику `A_season`/`m0`; `a_season` — диагностика |
| `planetgen/climate/ice.py` (новый) | `SeaIceConfig`, `SeaIceFields`, `sea_ice_step` (grid+mesh), `ice_bridge_mask` |
| `planetgen/climate/albedo.py` | `albedo_cells/grid` принимают `ice_fraction` (и уменьшают зависимость от T-сигмоиды) |
| `planetgen/climate/moisture.py` | испарение/поток влаги с учётом `ice_fraction_month` |
| `planetgen/climate/ocean.py` | `flow_mask_month`/`flow_mask` в `ocean_circulation_mesh` и растровом пути; компоненты воды по маске |
| `planetgen/climate/pipeline.py`, `mesh_pipeline.py` | проходы `ice_albedo_passes`, `ice_ocean_passes`; сборка `planet.orbit/1`, `planet.sea-ice/1`; диагностика |
| `planetgen/state_export.py`, `field_export.py`, `cli.py` | экспорт полей/state/report; `--set` для всех новых параметров; отчёт |
| `docs/contracts/*` | `orbit-season.md`/`sea-ice.md` + ссылки в существующих контрактах |
| `tools/planet-gen/tests/*` | новые тесты O1/O2/I1–I4; обновить старые тесты `surface`/`insolation`/`ebalance` |

## 8. Открытые вопросы

- `Q-ICE-01`: точная калибровка `sea_ice_growth_m_per_day_k`/`sea_ice_melt_m_per_day_k`
  и стартового условия толщины (0 или годовой цикл) — подобрать на реальном 1440×720
  и зафиксировать числами в отчёте; параметры уже вынесены.
- `Q-ICE-02`: считать ли ледовый перешеек временной сушей для биомов/карты/навигации
  и/или менять постоянную `is_water` — в текущем дизайне только сезонный
  `flow_mask`; расширение — отдельным решением.
- `Q-ICE-03`: синхронизация с `world-sim`-плагинами `cryosphere_sea_ice`/`snowpack`
  (использовать ли поля `planetgen` вместо proxy) — отдельная задача O3 после O1/O2.
- `Q-ORBIT-01`: землеподобный пресет (`ε=23.44°`, `e=0.0167`, `ϖ≈283°`,
  `P=365.2422`) — пример конфигурации, не дефолт; дефолты сохраняют прежние 0/0.

## 9. Проверки дизайна

- Требования §3 покрывают оба пункта постановки владельца и все новые вводные
  параметры (§4).
- Диаграммы строятся по источникам, указанным в их шапках; расхождения с кодом
  отмечены в §1 как исходное состояние, а не как реализованное поведение.
- UML-файлы хранятся текстом Mermaid; рендер/сверка выполняются при ревью дизайна
  (см. `docs/design/orbit-seasons-sea-ice/*.md`).
