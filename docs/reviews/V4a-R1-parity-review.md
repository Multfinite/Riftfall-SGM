# VEC-V4a-R1: parity stand (vector climate path vs mesh/grid baseline)

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4a-parity.md`, `tools/planet-gen/tests/test_vector_parity.py`, источники `tools/planet-gen/planetgen/climate/{mesh_pipeline,ebalance,insolation,albedo,sampling,mesh}.py`, `tools/planet-gen/planetgen/vector_regions/{relief_builder,domain_aggregation,domain_energy,domain_wind,domain_ocean,domain_transport,domain_climate,mesh_adapter,transport}.py`, `planetgen/hydro.py`, `planetgen/field.py`, `planetgen/params.py`, дизайн `docs/plans/vector-regions-design.md`.

## Проверенные пункты

- Сопоставимость на той же дискретизации подтверждена: mesh с `freq=4` (N=162, проверено: `build_mesh(...).n_cells == 162`), sampling ячеек реальными `climate.sampling.mesh_center_latlon` / `sample_water_mask`, ячейки через `vector_regions.mesh_adapter.mesh_to_domain_graph` (один домен на ячейку) + `domain_energy.energy_balance_domains` сравниваются с реальным `climate.ebalance.energy_balance_cells` на тех же ячейках, площадях и весах (`belts=min(18, max(2, ny))` в обеих сторонах). Результат: mean T совпадает в точности (0.00%, max|dT|=0.000C).
- Baseline функции настоящие (проверены по сигнатурам): `climate.ebalance.energy_balance_cells`, `climate.insolation.annual_flux_cells`, `climate.albedo.albedo_cells`, `climate.mesh_pipeline.run_pipeline_mesh`, `climate.mesh.build_mesh`, `climate.sampling.mesh_center_latlon`, `climate.sampling.sample_water_mask`, `hydro.ocean_mask`, `planetgen.field.solve_planet`, `PlanetParams`; векторная сторона: `relief_builder.build_relief_domain_graph`, `transport.enrich_boundary_edges`, `domain_aggregation.sample_inputs_to_domains`, `domain_energy.energy_balance_domains`, `domain_energy.energy_transport_step`, `domain_wind.thermal_wind_domains`, `domain_ocean.ocean_circulation_domains`, `domain_transport.water_transport_step`, `domain_climate.classify_domains`, `mesh_adapter.mesh_to_domain_graph`.
- Задержки фиксированы: `SEED=7`, `PlanetParams(plates_min=6, plates_max=6, grid=(24,12), band_step_m=1000.0, land_fraction=0.35)`, алгоритм `pcg32`; R = 9 556 500 m; `TILT_DEG=23.5`, `S0=1361`, `TRANSPORT_B=4.0`; шаги EBM=60, moisture=5, ocean=5 (полный конвейер: `mesh_freq=8`, refine 0).
- NOT-COMPARABLE обоснованы, не скрытые провалы:
  - grid EBM (288 ячеек) vs vector (5 coarse relief-доменов) — разная дискретизация; в `t_note_discretization` явно указано.
  - full mesh (642 ячеек, полный конвейер с moisture/ocean/wind coupling) vs vector (минимальный путь EBM+wind+ocean+transport, фиксированный альбедо) — разный охват физики.
  - precip: vector не имеет moisture/precip-транспорта; передан константный прокси (800/500 мм/год по флагу воды) только для `domain_climate.classify_domains`; прокси отмечен в `precip_note`.
  - Köppen L1/overlap: сравнение по прокси precip и 5 доменам vs полный mesh classify — отмечено в `koppen_note`.
  - Energy residual полного mesh: пайплайн не экспонирует single-step residual (проверено по структуре выхода `run_pipeline_mesh`).
- PASS только там, где сопоставимо: mean T same-discretization (0.00%), energy residual (vector step, rel 2.12e-16), water residual (vector step, 0.0), площади (mesh 2.18e-16, grid 0.0, vector 0.0 — все ≤1e-5). Determinism: два прогона bitwise-identical (vector t/is_water/koppen; grid t; same-dis t_base/t_vec; mesh t/koppen).
- Тест не вакуумный: assertions проверяют (а) совпадение на same-дискретизации (допуск `pct<=15% or abs<=2C`; фактически 0.00%/0.000C); (б) NOT-COMPARABLE пометки; (в) консервацию вектора ≤1e-9; (г) площади ≤1e-5; (д) счётчики/доля воды в допустимых диапазонах. Прогон скриптом печатает таблицу; метрики дополнительно проверены прямым вызовом `test_vector_parity_metrics()` (в `__main__` он не вызывается).
- Read-only/границы: `git diff --name-only 3822769..HEAD` = `docs/reviews/V4a-parity.md`, `tools/planet-gen/tests/test_vector_parity.py`. Production climate (`climate/{albedo,ebalance,ice,insolation,mesh_pipeline,mesh,moisture,ocean,polygons,regions,sampling,solver,wind}.py`), legacy `planetgen/vector.py`, модули и тесты `vector_regions` не изменены.
- Регрессии rc=0 (все пройдены в этой проверке): `test_vector_foundation`, `test_vector_relief_builder`, `test_vector_domain_aggregation`, `test_vector_energy_transport`, `test_vector_wind_transport`, `test_vector_water_transport`, `test_vector_transport_bridge`, `test_vector_ocean_transport` (17 тестов, ALL OK).

## Блокеры

Нет открытых блокеров.

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/tests/test_vector_parity.py:511` (`__main__`) | `__main__` вызывает только `_compare_runs` + `_print_table` + `test_vector_parity_determinism`; `test_vector_parity_metrics` (assertions метрик) не вызывается в скрипт-режиме. | Метрики печатаются, но assertions метрик выполняются только при явном вызове. | В `__main__` добавить `test_vector_parity_metrics()` (или явно зафиксировать, что метрики проверяются через pytest). |
| `tools/planet-gen/tests/test_vector_parity.py:465` | Допуск same-dis: `assert (m["t_same_pct"] <= 15.0) or (m["t_same_abs_C"] <= 2.0)` — one-sided; не фиксирует нижнюю границу 5%. | Фактическое значение 0.00%/0.000C проходит; но требование «средние 5..15%/2C» не закодировано. | Сформулировать как диапазон: `5.0 <= pct <= 15.0 or abs <= 2.0` (или явно зафиксировать фактическое значение как допустимое). |
| `tools/planet-gen/tests/test_vector_parity.py:98,105` (`_cell_centers`, `_cell_areas`) | Grid baseline использует тестовые аналитические `_cell_centers` / `_cell_areas` вместо реальной sampling (mesh_center_latlon / площади ячеек). | Grid-vs-vector объявлен NOT-COMPARABLE по дискретизации, поэтому влияние пренебрежимо. | Не блокирует; при необходимости заменить на `climate.sampling` ячейки. |
| `tools/planet-gen/tests/test_vector_parity.py:202-203,311-312` | Консервация вектора проверяется на нулевом flux (zero-flux step): energy rel 2.12e-16, water 0.0 — тривиально. | Нет-тривиальная консервация покрыта dedicated-тестами (energy/water/transport_bridge), которые rc=0. | Не блокирует; при желании добавить ненулевой flux кейс в parity-стенд. |
| `tools/planet-gen/tests/test_vector_parity.py:435` (`_print_table`) | Для NOT-COMPARABLE строк колонка Diff содержит числа по несопоставимым дискретизациям (напр. 5631.62%); статус NOT-COMPARABLE и NOTE смягчают. | Путает читателя, если не помнить, что Diff для NOT-COMPARABLE не является допуском. | Пометить Diff как «n/a (NOT-COMPARABLE)» для таких строк. |

## Проверенные факты (точные значения)

- Same-discretization EBM: `t_same_base_C = t_same_vec_C = -0.013375798577983303`, `t_same_abs_C = 0.0`, `t_same_pct = 0.0`, `t_same_max_abs_C = 0.0`, N=162.
- Grid EBM vs vector (5 доменов): mean grid `-0.14329427118490218`, vector `-8.213079374500204`, `|Δ| = 8.0697851033153 C` (5631.62%) — NOT-COMPARABLE (288 vs 5 доменов).
- Full mesh (ctx) vs vector: mean mesh `38.244285375877574`, vector `-8.213079374500204`, 121.48% — NOT-COMPARABLE (разный охват физики).
- Precip: mesh `79.71598064123752`, vector proxy `698.6076638162838`, 776.37% — NOT-COMPARABLE.
- Köppen: L1 `1.8971837090004111`, overlap `0.051408145499794444` — NOT-COMPARABLE.
- Energy residual (vector step): abs `2.0`, rel `2.1218583266055702e-16`; water residual `0.0`.
- Area rel err vs 4πR²: mesh `2.178373857231966e-16`, grid `0.0`, vector `0.0` (все ≤1e-5).
- Counts: mesh `642` ячеек, grid `288`, vector `5` доменов.
- Water fraction: mesh `0.6784514352274902`, grid `0.669044746165202`, vector `0.6620255460542797`, diff `0.007019200110922386`; mesh water balance ratio `0.0`.

## Вердикт

`pass` — строка: **V3b-5d thermohaline+sea-ice ACCEPTED; векторный климат закрыт для V4**.

## От кого адресована доработка

Доработка не требуется (без блокеров). При необходимости миноры из таблицы выше — V4-deferred.
