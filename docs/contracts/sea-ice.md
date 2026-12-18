---
id: contracts.sea-ice
title: "Контракт: морской лёд и ледовые мосты — planet.sea-ice/1"
type: contract
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-18"
question: "Какая форма данных, параметры и правила определяют модель морского льда, fast-ice/ice-bridge и сезонную маску проходимости океана в planet-gen?"
reader: "исполнитель planet-gen (climate/ice, climate/ocean, pipeline, state/field export) и ревьюер"
source: "docs/design/orbit-seasons-sea-ice/README.md §4.2, §5.3, §5.4; docs/design/orbit-seasons-sea-ice/04-state-machine.md; tools/planet-gen/planetgen/climate/ice.py; tools/planet-gen/planetgen/climate/ocean.py; tools/planet-gen/planetgen/params.py"
---

# Контракт `planet.sea-ice/1`

## Назначение

Контракт фиксирует фактическую (по коду) и проектную (по design, где ещё не проведено)
форму модели морского льда в `planet-gen`: параметры `PlanetParams`/`SeaIceConfig`,
алгоритм роста/таяния, пороги fast-ice/ice-bridge, связь с океанической циркуляцией через
`flow_mask`, форму выходных полей `planet.sea-ice/1`, а также правила state/field-экспорта.

Источник истины для имён/дефолтов/валидации — код:
`planetgen/climate/ice.py`, `planetgen/climate/ocean.py`, `planetgen/params.py`.
Проектная семантика и место в пайплайне — `docs/design/orbit-seasons-sea-ice/README.md` и
`04-state-machine.md`. Расхождения код↔design не выдумываются: фиксируются как `Q-*`.

## Параметры (`PlanetParams` / `SeaIceConfig`)

Параметры объявляются в `PlanetParams` (дефолты только там), валидируются в
`PlanetParams.validate()` и доступны через CLI `--set`. `SeaIceConfig.from_params(params)`
читает те же имена (отсутствующий атрибут → `ValueError`).

| Параметр | Тип | Дефолт | Валидация (факт) | Назначение |
| --- | --- | --- | --- | --- |
| `sea_ice_enabled` | bool | `True` | bool | Включает модель льда и feedback; при `False` лёд нулевой, flow = вода |
| `sea_ice_freeze_temp_c` | float | `-1.9` | конечное число, `< 0` | Температура замерзания морской воды, °C (`T_freeze`) |
| `sea_ice_growth_m_per_day_k` | float | `0.003` | конечное число, `> 0` | Скорость нарастания толщины на градус ниже точки замерзания за сутки (`k_grow`) |
| `sea_ice_melt_m_per_day_k` | float | `0.010` | конечное число, `>= 0` | Скорость таяния толщины на градус выше точки замерзания за сутки (`k_melt`) |
| `sea_ice_max_thickness_m` | float | `3.0` | конечное число, `> 0` | Предел толщины льда (`h_max`) |
| `sea_ice_full_fraction_thickness_m` | float | `0.5` | конечное число, `> 0` | Толщина, при которой `ice_fraction` достигает 1 (`h_full`) |
| `ice_bridge_enabled` | bool | `True` | bool | Включает маску fast-ice/ice-bridge для проходимости океана |
| `ice_bridge_fraction_threshold` | float | `0.9` | конечное число, `[0, 1]` | Порог доли льда для fast-ice/bridge |
| `ice_bridge_thickness_threshold_m` | float | `0.5` | конечное число, `> 0` | Порог толщины для fast-ice/bridge |
| `ice_albedo_passes` | int | `2` | целое `>= 1` (не bool) | Число проходов `ALBEDO→EBM→SURFACE→ICE` (design, параметр пайплайна) |
| `ice_ocean_passes` | int | `2` | целое `>= 1` (не bool) | Число проходов `WIND→MOISTURE→OCEAN→ICE` (design, параметр пайплайна) |

Примечания:
- `SeaIceConfig` содержит только поля льда/моста (без `ice_albedo_passes`/`ice_ocean_passes`);
  проходы — параметры пайплайна в `PlanetParams`.
- Константа длительности месяца в модели льда: `SEA_ICE_MONTH_DAYS_DEFAULT = 365.25 / 12.0`
  (используется как `month_days` по умолчанию в `sea_ice_fields`).
- pipeline/mesh: число проходов `_ice_ocean_passes = max(1, int(getattr(params, "ice_ocean_passes", 2)))` — значение по умолчанию 2.
- Дефолты — только в `PlanetParams`/`SeaIceConfig`, не в отдельных стадиях.

## Алгоритм (фактическая модель `ice.py`)

Вход `sea_ice_fields(t_month, is_water, cfg, month_days=365.25/12, adjacency=None)`:
- `t_month`: массив формы `(12, *spatial)`, конечные значения (NaN/inf → `ValueError`).
- `is_water`: булева маска формы `spatial` (dtype kind `b`), не object.
- `month_days > 0`, конечное.
- `adjacency`: `None` (без связи — маска пороговая по ячейке, прежнее
  поведение), `'grid4'` (4-соседства для 2D `spatial`; используется
  pipeline grid) или список соседей (mesh: `[mesh.neighbors(i) for
  i in range(n)]`); длина списка обязана совпадать с размером `spatial`.

Шаг по месяцам `m = 0..11` (последовательно, детерминированно):
1. Начальная толщина `h_0 = 0` (нули) для каждой ячейки.
2. `dT = T[m] - freeze_temp_c`.
3. `delta = growth_m_per_day_k * max(0, -dT) - melt_m_per_day_k * max(0, dT)`.
4. `h = clip(h + active * delta * month_days, 0, max_thickness_m)`, где `active = is_water`;
   для суши `h = 0`.
5. `ice_fraction = clip(h / full_fraction_thickness_m, 0, 1)` на воде, иначе `0`.
6. `fast_ice_mask = ice_bridge_mask = uint8(active & (fraction >= bridge_fraction_threshold) & (h >= bridge_thickness_threshold_m) & bridge_enabled)` (если модель выключена — нули).
7. `flow_mask_month = uint8(active & (ice_bridge_mask == 0))` (1 = течение проходит).

Годовые агрегаты (по 12 месяцам):
- `ice_fraction_annual = mean(ice_fraction, axis=0)`.
- `ice_thickness_annual = mean(ice_thickness_m, axis=0)`.
- `ice_bridge_mask_annual = uint8(active & (ice_fraction_annual >= bridge_fraction_threshold) & (ice_thickness_annual >= bridge_thickness_threshold_m))` при `bridge_enabled`, иначе нули.
- `flow_mask_annual = uint8(active & (ice_bridge_mask_annual == 0))`.

Режим `sea_ice_enabled=False`: все поля льда/мостов нулевые, `flow_mask_month/flow_mask_annual`
равны `is_water`.

Семантика bridge (design `04-state-machine.md`): fast-ice — водная ячейка с долей/толщиной
выше порогов; `ice_bridge` — связная компонента fast-ice, соединяющая берега.
Реализация: без `adjacency` (`None`) `ice_bridge_mask`/`fast_ice_mask` вычисляются по
порогам на ячейку (прежнее поведение). С `adjacency` из маски fast-ice/ice-bridge
остаются только компоненты, касающиеся ≥2 различных земляных ячеек (BFS по
adjacency); изолированные fast-ice и fast-ice, касающиеся земли ровно с одной
стороны, удаляются. Q-ICE-02 закрыт.

## Форма данных `planet.sea-ice/1`

Выход стадии ICE (проектное размещение: `climate["ice"]` / `planet.sea-ice/1`).

| Поле | Форма | Dtype | Описание |
| --- | --- | --- | --- |
| `ice_fraction` | `(12, *spatial)` | `float64` | Месячная доля льда, `[0, 1]` |
| `ice_thickness_m` | `(12, *spatial)` | `float64` | Месячная толщина льда, м, `[0, max_thickness_m]` |
| `fast_ice_mask` | `(12, *spatial)` | `uint8` | Месячная маска fast-ice (по порогам); в коде совпадает с `ice_bridge_mask` |
| `ice_bridge_mask` | `(12, *spatial)` | `uint8` | Месячная маска ледового моста/fast-ice |
| `flow_mask_month` | `(12, *spatial)` | `uint8` | Месячная маска проходимости океана: `1` — течение проходит, `0` — блокировано |
| `ice_fraction_annual` | `(*spatial)` | `float64` | Средняя за 12 месяцев доля льда |
| `ice_thickness_annual` | `(*spatial)` | `float64` | Средняя за 12 месяцев толщина |
| `ice_bridge_mask_annual` | `(*spatial)` | `uint8` | Годовая маска моста по средним fraction/thickness и тем же порогам |
| `flow_mask_annual` | `(*spatial)` | `uint8` | Годовая маска проходимости: `active & (ice_bridge_mask_annual == 0)` |

`spatial` — `(N,)` для mesh-ячеек или `(ny, nx)` для grid (модель работает с `ndim >= 2`,
первая ось — 12 месяцев). Значения конечные (без NaN/inf); на суше (`is_water=False`) ледовые
поля нулевые.

Проектная привязка к mesh/grid (design §5.4): в mesh-варианте те же имена с формами
`(12, N)`/`(N,)`; в grid-варианте `(12, ny, nx)`/`(ny, nx)`.

## Связь с OCEAN (`flow_mask`, барьер)

`ocean_circulation_mesh` / `ocean_circulation_cells` принимают опциональные маски:
- `flow_mask` — `(N,)` bool/uint8 или скаляр: эффективная вода = `is_water & (flow_mask != 0)`.
- `flow_mask_month` — `(12, N)` bool/uint8: для месяца `m` эффективная вода =
  `is_water & (flow_mask_month[m] != 0)`; требует `u_month/v_month/t_month`.

Семантика (факт кода): заблокированные маской ячейки исключаются из компонент связности
воды и из течений (скорости/flux/`current_kind` нулевые, `t_ocean = t_sfc`), поток через
рёбра в/из блокированной ячейки нулевой. Статическая маска `is_water` не мутируется.
`flow_mask=None`/`flow_mask_month=None` сохраняет прежнее поведение.

Инварианты (design §5.3/§5.4, проверяются тестами): при `ice_bridge`/fast-ice перенос и
течение через ячейку прекращаются; после таяния восстанавливаются; альбедо повышается
для льда; суша не становится водой; `ocean_circulation_mesh/cells` используют ту же
статическую `is_water` и дополнительную `flow_mask`.

## Синхронизация pipeline/mesh с ледом (monthly wiring)

Растровой (grid) pipeline при `sea_ice_enabled` (X3a):
- MOISTURE: 12 месячных проходов; на месяц `m` передаётся
  `ice_fraction=ice_fields["ice_fraction"][m]`;
- OCEAN: месячные проходы через `_run_ocean_monthly` с
  `flow_mask=ice_fields["flow_mask_month"][m]`; выход содержит месячные
  ключи (`u_month`, `v_month`, `sst_month`, `current_kind_month` и др.);
  годовые ключи — агрегаты по 12 месяцам (mean);
- проходы ice-ocean (`ice_ocean_passes`, default 2): источником t для
  `sea_ice_fields` служит `sst_month`, если он доступен; при повторных
  проходах OCEAN перезапускается с обновлённым `flow_mask_month`.

Mesh pipeline (X3b): MOISTURE вызывается через `moisture_budget_mesh`
с `ice_fraction` (annual), `ice_fraction_month`, `t_month`/`u_month`/
`v_month`/`flux_month`; OCEAN — через `ocean_circulation_mesh` с
`flow_mask` (annual), `flow_mask_month`, `u_month`/`v_month`/`t_month`;
выход имеет нативные месячные `sst_month` и т.п.; ice-проходы
аналогично используют `sst_month` как источник t.

## State / field export

Факт текущего кода (M5 закрыт):

- `planet.field/1`: `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask`
  (annual + monthly по `--export-fields all`); добавлены `ice.flow_mask`
  (annual) и `ice.flow_mask.month.{m}` (12 месяцев), источники —
  `ice.flow_mask_annual` / `ice.flow_mask_month`.
- `state_export`: `cryosphere.sea_ice_fraction` берётся из модели льда
  (не proxy) при наличии `ice.ice_fraction_annual`; добавляются
  `cryosphere.ice_bridge_mask` и `cryosphere.flow_mask` (из
  `ice.flow_mask_annual`, `proxy: false`).
- При `sea_ice_enabled=false` — нули/исходные значения по умолчанию; поля отсутствуют
  только там, где экспорт явно условный.
- Без модели льда `cryosphere.sea_ice_fraction` остаётся fallback по температуре
  (явно помеченный `proxy: true`).

## Тесты (факт наличия)

- `tools/planet-gen/tests/test_ice.py` — конфиг/валидация, рост/таяние, смешенные ячейки,
  пороги/enable-disable, `adjacency` (`None`/`'grid4'`/list), компонент связности
  ice-bridge (компоненты, касающиеся ≥2 земляных ячеек), формы/типы, годовые агрегаты,
  `ice_bridge_mask`, детерминизм, валидация входов.
- `tools/planet-gen/tests/test_ocean_flow_mask.py` — регрессия `None`/all-true, годовая и
  месячная `flow_mask`, суша/озеро, валидация/NaN/inf/shape, детерминизм, производительность.
- `tools/planet-gen/tests/test_moisture_ice.py` — связь влаги/осадков с ледовой маской (ice).
- `tools/planet-gen/tests/test_climate_albedo_ice.py` — связь альбедо/климата с ледовой маской.
- `tools/planet-gen/tests/test_field_export_ice.py` — экспорт `ice.flow_mask`
  (annual) и `ice.flow_mask.month.{m}` (12 месяцев).
- `tools/planet-gen/tests/test_state_export_ice.py` — `cryosphere.sea_ice_fraction`
  из модели льда, `cryosphere.ice_bridge_mask`, `cryosphere.flow_mask`.
- `tools/planet-gen/tests/test_pipeline_ice_feedback.py` — monthly wiring растрового
  pipeline (moisture по месяцам с ice_fraction, ocean с flow_mask_month, sst_month,
  обновление льда из sst, ice_ocean_passes).
- `tools/planet-gen/tests/test_mesh_pipeline_ice_feedback.py` — то же для mesh
  (нативные monthly API, adjacency — список соседей mesh).
- `tools/planet-gen/tests/test_params_orbit_ice.py` — параметры orbit/ice в `PlanetParams`/CLI
  (наличие в дереве тестов; состав сверять по файлу при изменениях).

## Открытые вопросы

- `Q-ICE-01` (design): калибровка `sea_ice_growth_m_per_day_k`/`sea_ice_melt_m_per_day_k`
  и итоговой толщины (0 см для тёплых зим) — по реальному 1440×720 прогону; параметры вынесены.
- `Q-ICE-02` (закрыт, X2/X3a/X3b): `ice_bridge_mask`/`fast_ice_mask` вычисляются по
  порогам; при `adjacency` из маски fast-ice остаются только компоненты, касающиеся
  ≥2 различных земляных ячеек. Pipeline grid передаёт `adjacency='grid4'`; mesh —
  список соседей `mesh.neighbors(i)`; без `adjacency` (`None`) поведение прежнее
  (пороговая по ячейке).
- `Q-ICE-03` (design, out of scope): синхронизация с `world-sim` слоями
  `cryosphere_sea_ice`/`snowpack` и замена proxy `cryosphere.sea_ice_fraction` в
  `state_export` на модельное поле — отдельная задача.

- `Q-ORBIT-01` (design, контекст): земные дефолты орбиты — пример конфигурации, не дефолт;
  дефолт орбиты сохранён нулевым (связанный контракт орбиты/сезонов вне данного файла).


## V06 fix notes (2026-12-17)

- M3: monthly wiring реализована (X3a/X3b): grid pipeline MOISTURE по месяцам с
  `ice_fraction`, OCEAN через `_run_ocean_monthly` с `flow_mask_month`, выход содержит
  месячные ключи (`u_month`, `v_month`, `sst_month` и др.); mesh — нативные monthly API
  (`ice_fraction_month`, `flow_mask_month`, `t_month`/`u_month`/`v_month`, `sst_month`).
- m5: экспорт соответствует реализации: `ice.flow_mask` (annual) и `ice.flow_mask.month.{m}`
  как поля `planet.field/1`; `state_export` экспортирует `cryosphere.flow_mask`.
- m6: `state.meta.orbit` добавлен при наличии `climate['orbit']`.
