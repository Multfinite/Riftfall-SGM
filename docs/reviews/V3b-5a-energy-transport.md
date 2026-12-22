---
id: reviews.V3b-5a-energy-transport
title: "V3b-5a: energy/temperature transport на произвольных векторных доменах"
type: review
status: draft
---

# V3b-5a — energy/temperature transport на произвольных векторных доменах

## 1. Что сделано

Добавлен аддитивный модуль `tools/planet-gen/planetgen/vector_regions/domain_energy.py`
и тесты `tools/planet-gen/tests/test_vector_energy_transport.py`. Production `climate/*`,
`planetgen/vector.py`, mesh/solver/wind/moisture/ocean/mesh_pipeline` не изменены.

Модуль реализует один ограниченный процесс: консервативный энергобаланс/температура
(EBM с D-диффузией) на произвольных рельефно-якорных векторных доменах через общие
границы (`BoundaryEdge`).

## 2. API

Основные функции (с алиасами для discoverability):

- `energy_transport_step(graph, T, flux=None, *, dt_seconds, cfl_limit, n_sub, area,
  source_rate, forcing/forcing_wm2, shortwave, longwave, latent, sensible,
  greenhouse_forcing, ocean_flux, is_water, heat_capacity, d_w_m2_k,
  transport_d_w_m2_k, external_flux, clip_min, clip_max, clamp_temperature,
  max_substeps, force_n_sub)` — один макрошаг.
- `transport_energy(...)` / `energy_transport(...)` — `steps` макрошагов.
- `cfl_substep_count(graph, flux=None, *, dt_seconds, cfl_limit, area, T, d_w_m2_k,
  transport_d_w_m2_k, max_substeps)`.
- `heat_flux(graph, T, *, d_w_m2_k, transport_d_w_m2_k, external_flux)` — поток
  тепла a→b: `D * shared_length_m / length_m * (T_a - T_b)`.
- `conductance(graph, d_w_m2_k, transport_d_w_m2_k)`.
- `energy_balance_domains(graph, annual_flux, alpha, is_water, ...)` — годовой EBM
  на доменах (°C).
- `seasonal_energy_balance_domains(graph, t_annual, flux_month, alpha_month, is_water, ...)`
  — сезонная надстройка (dict: `t_month` (12,N), `t_anomaly_month`, `a_season`).
- `mass_balance(graph, T_before, T_after, ...)`, `non_negative`, `clamp_temperature`,
  `divergence`, `antisymmetry_check`.

Возвращаемый шаг содержит: `T`/`t`/`temperature`/`w`, `n_sub`, `cfl_max`, `max_rate`,
`cfl_macro`, `dt_sub`, `dt_seconds`, `cfl_limit`, `energy_before`/`mass_before`,
`energy_after`/`mass_after`, `energy_residual`/`mass_residual`/`residual`,
`transport_net`, `source_energy`/`source_mass`, `sources_net`, `clamp_count`,
`min_T`/`max_T` (и алиасы), `cfl_warning`, `cfl_violated`, `required_n_sub`.

## 3. Переиспользование (file:symbol) vs локальный оператор

Переиспользовано read-only:

- `climate/ebalance.py`: `A_CONSTANT`, `B_CONSTANT`, `C_OCEAN`, `C_LAND`,
  `DEFAULT_STEPS`, `DEFAULT_DT_S`, `DEFAULT_BELTS`, `SEASONAL_T_MONTH_ABS_LIMIT_C`,
  `energy_balance_cells` (`climate/ebalance.py:346`),
  `seasonal_energy_balance_cells` (`climate/ebalance.py:637`),
  `belt_index` (`climate/ebalance.py:294`).
- `climate/solver.py` (через `vector_regions/transport.py`): `divergence`,
  `mesh_graph`, инварианты A2 (`flux_residual_sum`, `antisymmetry_check`).
- `vector_regions/transport.py`: `_as_graph`, `areas`, `divergence`,
  `antisymmetry_check`.
- `vector_regions/domain_graph.py`: `Domain`, `BoundaryEdge`, `DomainGraph`.
- `vector_regions/domain_climate.py`-паттерн `_water_flags` (локально воспроизведён).

Локальный оператор (не в production):

- D-диффузия тепла между соседними доменами по общим границам:
  `q_ab = D * shared_length_m / length_m * (T_a - T_b)` с последующим
  консервативным FVM-обновлением `T_i += (dt_sub/area_i) * div_i`.
  Это локальный консервативный оператор, а не mesh-спектральная схема EBM.
- CFL-подшаги по проводимости (worst-case): `rate_i = (sum incident conductance)/area_i`.
- Источники/стоки: net W/m² → K/s через теплоёмкость `C` (океан/суша),
  area-weighted; `shortwave - longwave - latent + sensible + gh + ocean_flux + forcing`.
- Физические границы: `np.clip(T, clip_min, clip_max)` (по умолчанию ±100 °C).
- Годовой/сезонный EBM переиспользуют `climate/ebalance.py` на domain
  centroid/area входах (area-weighted).

## 4. D-transport / CFL / сезонный цикл

- D-диффузия: параметр `d_w_m2_k` (Budyko D, W/(m²·K)) или
  `transport_d_w_m2_k`; по умолчанию `D_H / radius²` (~0.271, согласовано с
  `climate/ebalance.py`). `D=0` отключает диффузию.
- CFL: `n_sub = ceil(cfl_macro / cfl_limit)`; ручной override с предупреждением
  и clamp при нарушении (как в `domain_transport`).
- Сезонный цикл: `seasonal_energy_balance_domains` возвращает `(12, N)` формы
  через `seasonal_energy_balance_cells` (D-транспорт по поясам, опционально).

## 5. Spherely / границы

- Геометрия доменов/границ не пересчитывается; `BoundaryEdge.shared_length_m`
  и `length_m` используются как есть (обогащение — `vector_regions/transport.py`).
- spherely-находки: `compute_shared_boundary_length` может возвращать 0.0 при
  сбое — такие рёбра отклоняются валидацией (`shared_length_m > 0`).
- Не изменяются production climate и legacy `planetgen/vector.py`.

## 6. Тесты и rc

Запуск: `W:/Python/Python311/python.exe tests/test_vector_energy_transport.py`,
`PYTHONIOENCODING=utf-8`, из `tools/planet-gen`:

```
ALL VEC-V3b-5a TESTS OK
rc=0
```

Регрессии (rc=0):

- `test_vector_water_transport.py` — `ALL VEC-V3b-3 TESTS OK`
- `test_vector_transport_bridge.py` — `ALL VEC-V3b-1 TESTS OK`
- `test_vector_domain_aggregation.py` — `ALL VEC-V3a TESTS OK`
- `test_vector_relief_builder.py` — `ALL VEC-V2 TESTS OK`
- `test_vector_foundation.py` — `ALL VEC-V1a/V1b TESTS OK`

Тяжёлые `climate_mesh`/`relief` не перегонялись.

## 7. Что отложено

- Ветер (V3b-5b) и океан/течения (V3b-5c) — отдельные волны.
- Прямой векторный экспорт (V3c) — уже V3b-4, здесь не трогается.
- Mesh→vector паритет по энергии и perf-gates — V4.
- Удаление legacy mesh/grid кода — финальный шаг V4 (инженерное условие лида).
