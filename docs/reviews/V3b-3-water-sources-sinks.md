# VEC-V3b-3: гидрологический перенос — источники/стоки E-P на произвольных векторных доменах

Дата: 2026-12-21
Автор: Executor | Executor (exec-v3b3)
Вход: VEC-V3b-2 (commit 3e2cf75, ревью V3b-2-R1 pass), V3b-1 transport bridge, V3a domain aggregation.

## 1. Scope & boundaries

- Изменён только `tools/planet-gen/planetgen/vector_regions/domain_transport.py`
  (аддитивно: E-P source/sink, закрытие миноров R1-R7, локальные helper'ы).
- Расширены `tools/planet-gen/tests/test_vector_water_transport.py`.
- Обновлён `tools/planet-gen/planetgen/vector_regions/__init__.py` (экспорты domain_transport).
- Production climate, legacy `planetgen/vector.py`, прочие `vector_regions` модули
  не изменены (только read-only импорты).

## 2. API (domain_transport.py)

`water_transport_step(graph, w, flux, *, dt_seconds=..., cfl_limit=0.8, n_sub=None,
area=None, source_rate=None, sink_rate=None, clip_negative=True,
max_substeps=..., ep=None, ep_rate=None, p_minus_e=None, precip_minus_evap=None,
precipitation=None, evaporation=None, precip=None, evap=None,
precip_rate=None, evap_rate=None, domain_inputs=None, aggregated=None,
domains_data=None, aggregation=None, force_n_sub=False)`

Новые/сохранённые поля результата:
- `w`, `n_sub`, `cfl_max`, `max_rate`, `cfl_macro`, `dt_sub`, `dt_seconds`,
  `cfl_limit`, `mass_before`, `mass_after`, `mass_residual`, `mass_residual_rel`,
  `mass_residual_abs`, `transport_net`, `source_mass`, `sink_mass`, `sources_net`,
  `ep_mass`, `cfl_warning`, `cfl_violated`, `required_n_sub`, `min_w`, `max_w`.

`transport_water(...)` принимает те же source/sink/E-P параметры и пробрасывает их
в каждый macro step.

`mass_balance(graph, w_before, w_after, flux=None, *, dt_seconds=None, area=None)`
— `flux`/`dt_seconds` теперь опциональны (обратная совместимость).

## 3. E-P source/sink (V3b-3 пункт 1)

- Net E-P задаётся как `precipitation - evaporation` (положительное значение
  добавляет воду) в state-units/s; units согласованы с `w`.
- Поддерживаются:
  - явный net массив: `ep`, `ep_rate`, `p_minus_e`, `precip_minus_evap`;
  - раздельные массивы: `precipitation`/`evaporation` (и алиасы `precip`,
    `evap`, `precip_rate`, `evap_rate`);
  - V3a-агрегация: `domain_inputs`/`aggregated`/`domains_data`/`aggregation`
    (dict[int->entry], list[entry] или field-mapping), откуда извлекаются
    `precipitation_mean`/`precip_mean`/`precipitation` и
    `evaporation_mean`/`evap_mean`/`evaporation` (отсутствующие трактуются как 0).
- Net E-P разбивается на source (положительная часть) и sink (отрицательная
  часть), которые суммируются с явными `source_rate`/`sink_rate`.
- Бюджет: `sources_net = source_mass - sink_mass`; для чистого переноса
  `transport_net + sources_net ≈ Δmass` (с учётом clip-поправок).
- Неотрицательность сохраняется (tiny negatives клипятся; renormalization
  только для чистого переноса).

Что переиспользовано vs локальный оператор:
- Reused read-only: `vector_regions.transport` (`_as_graph`, `areas`,
  `divergence`, `antisymmetry_check`), `vector_regions.domain_graph.DomainGraph`,
  консервативная upwind-схема из `climate.moisture._moisture_slice_mesh`
  (upwind donor `W[a]` при flux>0, `W[b]` при flux<0; bincount-дивергенция;
  локальный CFL).
- Локальный оператор (помечен в коде): area-weighted E-P source/sink с
  разбиением net на source/sink и бюджетным учётом; mesh-специфика
  `climate.moisture` изолирована через transport bridge, mesh E-P не вызывается
  напрямую (нет фантомных вызовов).

## 4. Закрытие миноров V3b-2-R1 (R1-R7)

- R1: `vector_regions/__init__.py` — `__all__` дополнен экспортоми
  `domain_transport` (star-import + `domain_transport` module name).
- R2: удалены неиспользуемые импорты `Sequence` и `AREA_REL_TOL` в
  `domain_transport.py`.
- R3: `mass_balance` — `flux` и `dt_seconds` сделаны опциональными
  (`flux=None`, `dt_seconds=None`) и задокументированы как необязательные
  (обратная совместимость сохранена).
- R4: ручной override `n_sub` теперь пересчитывает `dt_sub` и `cfl_max`;
  при нарушении CFL выставляется `cfl_warning` и (без `force_n_sub`) n_sub
  клампится вверх до безопасного значения; с `force_n_sub=True` выполняется
  принудительно с предупреждением.
- R5: `cfl_substep_count` валидирует `area > 0`, конечность и >0.
- R6: добавлены тесты (см. §6).
- R7: локальные операторы помечены комментариями/секциями; docstring
  `water_transport_step` расширен (входы/выходы/инварианты/source-sink/CFL/
  ограничения), включая `mass_residual_abs`, `sources_net`, `ep_mass`.

## 5. CFL / force политика

- Auto: `n_sub = max(1, ceil(cfl_macro / cfl_limit - 1e-12))`, `cfl_max = max_rate * dt_sub`,
  гарантирует `cfl_max <= cfl_limit`.
- Override: пересчёт `cfl_max`; при `n_sub < required`:
  - по умолчанию clamp вверх до `required_n_sub` + `cfl_warning`;
  - при `force_n_sub=True` выполняется принудительно, warning выставляется,
    `cfl_violated=True`.
- `cfl_substep_count` отклоняет неположительные/нефинитные area.

## 6. Spherely / boundary geometry

- Геометрия границ (`shared_length_m`, `normal_azimuth_deg`) поставляется
  `transport.enrich_boundary_edges` (V3b-1, spherely 0.1.1) и здесь только
  потребляется read-only. Новых сферических вычислений нет.

## 7. Тесты и rc

- `tests/test_vector_water_transport.py`: ALL VEC-V3b-2 TESTS OK (+ новые:
  antisymmetry divergence, upwind donor flux values (оба знака), transport_net≈0,
  source/sink budget (transport_net+sources_net=Δmass), precip/evap, zero-flux,
  cfl override recompute/clamp/warning, area validation, mass_balance optional).
- Регрессии (rc=0):
  - `test_vector_transport_bridge.py` — ALL VEC-V3b-1 TESTS OK
  - `test_vector_domain_aggregation.py` — ALL VEC-V3a TESTS OK
  - `test_vector_relief_builder.py` — ALL VEC-V2 TESTS OK
  - `test_vector_foundation.py` — ALL VEC-V1a/V1b TESTS OK
- Тяжёлые climate_mesh/relief не перегонялись.

## 8. Известные ограничения

- Источники/стоки — area-weighted rates; полная физика влаги (насыщение,
  конденсация, испарение, орография) остаётся в `climate.moisture`.
- Массовая консервация ограничена плавающей точкой (~1e-16 relative).
- CFL override может нарушать устойчивость при `force_n_sub=True`; предупреждение
  выставляется.
- `max_substeps` (default 100000) ограничивает экстремальные потоки.

## 9. Отложено

- V3b-4: energy/heat transport, wind advection coupling, ocean на доменах.
- V3c: прямой векторный экспорт.
