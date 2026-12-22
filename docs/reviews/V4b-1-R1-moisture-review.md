# VEC-V4b-1-R1: moisture transport on vector domains (`domain_moisture`)

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-1-moisture-transport.md`, `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/tests/test_vector_moisture_transport.py`, реальные `tools/planet-gen/planetgen/climate/moisture.py`, `tools/planet-gen/planetgen/climate/wind.py`, `tools/planet-gen/planetgen/vector_regions/{transport,domain_transport,domain_graph,relief_builder}.py`.

## Проверенные пункты

- Физика/консервативность:
  - Адвация влаги — апвиндный upwind по ветровому edge-flux: `upwind_mass_flux` (для положительного flux donor = `edge_a`, ориентация a->b) + divergence-обновление `w += (dt_sub/area) * div`; с положительным flux на ребре `(0,1)` масса переходит с domain 0 в domain 1 (проверено на синтетическом графе). Масса при адвекции сохраняется (`transport_net ≈ 0`).
  - Орографика: `P_oro = RHO_AIR * q_sat * ORO_COLUMN_M * max(0, V·∇h)` (та же форма, что у реального `climate.moisture.orographic_rate`), знаменатель ∇h — локальный least-squares `_domain_local_gradient`; наветренный склон (`V·∇h > 0`) даёт P_oro > 0, подветренный — 0. На синтетической цепочке 0(0 м) — 1(2000 м) — 2(0 м) с ветром к востоку: `poro[0] > poro[2]`, `p[0] > p[2]`, `orographic_fraction > 0` (тест `test_orographic_windward_more_than_leeward`).
  - Ограничение осадками: осадки ограничены доступной водой (`avail = max(0, w + dt*(e + max(src,0)))`, масштабирование `p_total*dt > avail`).
  - Неотрицательность/конечность: `w` clip'ится к [0, w_max]; отрицательные значения после шага преодолеваются уменьшением `e_rate`/`src_rate`; тесты `test_non_negative_and_finite`, `test_zero_source_dry_stays_finite` фиксируют `moisture >= -1e-9` и конечность всех выходов.
  - E-P источник/сток: `source`/`source_rate` — источник (+1), `precipitation`/`precipitation_rate` — сток (−1); `evaporation`/`evap_rate` — по конвенции реального `climate.moisture` (E ≥ 0, `w = w_adv + dt*(e_rate - p_total)`), т.е. добавляет воду к W_sat.
  - Баланс: код (строка 406) фиксирует `lhs = mass_after + precip + runoff == rhs = mass_before + source + evap`; в тестах `test_mass_balance_zero_wind_no_sources` (|residual_rel| ≈ 1.3e-16).
- Честность reuse:
  - Реально использованы: `climate.moisture.saturation_vapor_pressure`, `saturation_mixing_ratio`, `saturation_water_mm`, `condensation_rates`, `evaporation_rate`, `relative_humidity`, `cloudiness`; `domain_transport.cfl_substep_count`, `upwind_mass_flux`; `transport.velocity_to_flux`, `transport.areas`.
  - Не использованы (но заявлены в docstring): `transport.as_mesh` (используется только внутри `velocity_to_flux`), `transport.gradient`, `transport.flux_to_velocity`.
  - Локальные операторы: `_uv_to_xyz` (u,v → xyz), `_domain_local_gradient` (local least-squares), `_orographic_rate_domains` (vector-аналог `climate.moisture.orographic_rate`, но с локальным градиентом вместо grid `derivatives` из `climate.wind`).
  - Нет фантомных API (`edge_flux`, `solve_cg`, `mesh_*_regions`) — grep не находит.
- Read-only/границы: `git diff-tree --no-commit-id --name-status -r HEAD` = `docs/reviews/V4b-1-moisture-transport.md`, `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/tests/test_vector_moisture_transport.py`. Production climate, legacy `planetgen/vector.py`, существующие vector_regions модули и тесты не изменены.
- Тесты: `tools/planet-gen/tests/test_vector_moisture_transport.py` — 8/8, rc=0 (`OK 8/8`). Покрытие: баланс при нулевом ветре/нет внешних E-P; неотрицательность/конечность при случайном flux; orография (windward>leeward, изолированная от адвекции); нулевой ветер без переноса (`transport_net ≈ 0`); детерминизм (два прогона, `array_equal`); CFL/substeps (`n_sub>=1`, `cfl_max <= limit`); dry zero-source; формы/ключи.

## Блокеры

Нет функциональных блокеров.

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:10-16` | Docstring «Reused read-only signatures» заявляет reuse `transport.as_mesh`, `transport.gradient`, `transport.flux_to_velocity`; из них используется только `velocity_to_flux` (as_mesh — внутри, через `velocity_to_flux`->`as_mesh`); gradient/flux_to_velocity не используются. | Переоценка возможностей: документация вводит в заблуждение. | Указать реально использованные: `velocity_to_flux`, `areas`; убрать as_mesh/gradient/flux_to_velocity из списка. |
| `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:20-24` | Список «Local (documented) operators» неполный: не упомянуты `_uv_to_xyz` (строка 97) и `_domain_local_gradient` (строка 135). | Требование: локальные операторы явно помечены. | Добавить оба оператора в список. |
| `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:97` | `_uv_to_xyz` не имеет docstring, т.е. не помечен как локальный. | Требование: локальные операторы явно помечены. | Добавить docstring «Local operator (V4b-1): ...». |
| `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:239` | Параметр `convergence_k` принят, но не используется (нет члена сходимости W·V из mesh moisture). | Задокументировано как ограничение, но параметр мёртв. | Либо применить, либо убрать из сигнатуры с явным указанием. |
| `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:31` | Неиспользуемый импорт `Mapping`. | Мёртвый импорт. | Удалить. |
| `docs/reviews/V4b-1-moisture-transport.md` (раздел «Reused») | Тот же overclaim: `transport.as_mesh` заявлен как напрямую используемый. | Дублирование ошибки в отчёте исполнителя. | Уточнить: как velocity_to_flux (который внутри вызывает as_mesh). |

## Уточнение по знаку evap (расхождение с текстом задачи)

Задача формулирует баланс как `final + precip + runoff == initial + source - evap`, а код (строка 406: «... == initial + source + evap») и реальный `climate/moisture.py` (строка 562: `w = w_adv + dt*(e_rate - p_ls - p_conv - oro_rate)`, т.е. `e_rate ≥ 0` добавляет воду к W_sat; `evaporation_rate` возвращает E ≥ 0) используют **+evap**. Код сам по себе согласован: в тесте `test_mass_balance_zero_wind_no_sources` (|residual_rel| ≈ 1.3e-16). Если требование подразумевало evap как sink, это нужно исправить и в коде, и в формулировке.

## Проверенные факты

- Тесты: rc=0, `OK 8/8` (mass balance, non-negative/finite, orographic, zero wind, determinism, CFL, dry zero-source, shapes/keys).
- Орографика на синтетической цепочке: `p = [78.77, 0, 0]`, `poro = [78.77, 0, 0]` (windward domain 0 получает P_oro, leeward domain 2 — нет).
- Upwind-проб: flux>0 на ребре (0,1) с w0[0]=10 переместил массу с domain 0 в domain 1; transport_net = 0.
- dry zero-source: w остаётся 0, все выходы 0, баланс-резidual ~0.

## Вердикт

`pass` (без блокеров; миноры помечены V4-deferred).
