# VEC-V4b-2b-R1: moisture parity closure + F1 mass-budget closure

Дата: 2026-12-23
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-2b-moisture-parity.md`, `docs/reviews/V4b-2b-F1-fixes.md`, `tools/planet-gen/tests/test_vector_moisture_transport.py`, `tools/planet-gen/tests/test_vector_climate_export.py`, `tools/planet-gen/tests/test_vector_parity.py`, `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/planetgen/vector_regions/domain_climate.py`, реальные `tools/planet-gen/planetgen/climate/{moisture,classify,insolation}.py`, `tools/planet-gen/planetgen/vector_regions/{domain_transport,transport,mesh_adapter}.py`.

## Проверенные пункты

### F1 mass closure (бюджет по фактически применённым членам)

- Постфикс `domain_moisture.moisture_budget_domains` (файл `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`): бюджет закрывается на применяемые члены
  `transport_net + shadow_applied_mass + evap_applied_mass + source_applied_mass - precip_applied_mass - runoff_applied_mass + neg_clip_mass + wmax_clip_mass`;
  `mass_residual = (mass_after - mass_before) - applied_delta`; диагностика экспонирует все применяемые члены и `budget_basis="applied_terms_v4b2b_f1"`. Следствие сверено численно на стенде: residual `~1e-16` (`1.2469914490564594e-16`, abs 2.0); на сценарии теста `test_applied_budget_closure_with_sources_sinks_and_clipping` — `~8.4e-17`.
- Физика осадков/тени не изменена: shadow-аналог совпадает с mesh (`w_sh = where(is_water, w_sat + (w - w_sat)*ocean_f, w*land_f)`, `land_f/ocean_f = exp(-|V|*dt/L)`, `L_land=SHADOW_LAND_M=300e3`, `L_ocean=SHADOW_OCEAN_M=1500e3`); E-P bookkeeping, runoff/clamp и отрицительный клип сохранены.
- Тест applied-closure не вакуумный для shadow/evap/precip (assert `precip_applied_mass > 0`, сумма precipitation > 0, присутствие всех ключей применяемых членов, `budget_basis`, не-отрицательность/clip-инвариантов). В его сценарии `runoff_applied_mass`, `source_applied_mass`, `neg_clip_mass`, `wmax_clip_mass`, `transport_net`, `adv_renorm_mass` равны 0; на стенде `transport_net=1.0`, `neg_clip_mass=2.762308298350601e-08`, runoff/source/wmax_clip — 0.

### Shadow/rainout

- Локальный тест `test_shadow_rainout_leeward_drier` проходит: осадки `[34.95, 11.24, 11.24]` (область 0 — вода, отталкивает к `w_sat`; земные области гаснут через `land_f`); утверждение `moisture[2] < moisture[0]` не тривиально.
- Convergence-член: на синтетическом графе (flux `[5e3, -5e3]`) `k=0` даёт `p_conv=0` по всем узлам, `k=0.2` даёт `p_conv=[70.99, 0, 70.99]` (увеличение на узлах 0 и 2, где `div<0`); residual ~7e-17 для обоих. Тест теперь утверждает именно это (рост на узлах 0/2, узел 1 равен).

### Monthly (12,N) driver и агрегация

- Формы (12,N) для `t_month/u_month/v_month` соблюдены; `precip_month/evap_month/runoff_month/p_ls_month/p_conv_month/p_oro_month/w_month` выдаются при monthly-режиме.
- Блокер (доработать), найденный в ходе ревью, исправлен в рабочем дереве: `wind_flux_month` нормализуется через `_monthly_driver(wind_flux_month, g.n_edges, ...)` (было `n = g.n_domains`); новый тест `test_wind_flux_month_uses_edge_count_not_domain_count` проверяет: форма `(12, n_edges)` принимается, форма `(12, n_domains)` даёт `ValueError`.
- Блокер (доработать), найденный в ходе ревью, исправлен в рабочем дереве: месячные срезы масштабируются на `to_year_month = to_year * months_n` (ранее — только на `to_year`). Новый сценарий `test_monthly_shapes_and_aggregation` (с ненулевой осадкой, `t_month` меняется по месяцам) утверждает: для precip/evap/runoff/p_ls/p_conv/p_oro выполняется `annual == mean(monthly_slices)` (tol 1e-9) и `sum(monthly) = 12 * annual` (ratio 12).

### Evap rescaling / balance

- `evap_scale = sum(P)/sum(E_raw)` (mesh-стиль); `balance_ratio ≈ 1e-16` по построению; диагностика экспонирует `evap_scale`, `balance_ratio`; выходная `evaporation` масштабируется, бюджет закрывается по сырым применяемым членам (mesh-подобно).

### domain_climate monthly Koppen

- `sbar_month = insolation.monthly_flux_cells(lat_arr, lon_arr, tilt_deg, s0=s0, ecc=0.0)` (форма (12,Nl)); `precip_month = classify.monthly_precip_climatology_cells(p_arr, t_month)` (форма (12,Nl)); оба передаются в `classify_cells(..., precip_month=precip_month)`. Проверено на синтетическом графе: коды `classify_domains` совпадают с прямым вызовом `classify_cells` с этими monthly-входами.
- Land-only сохранён: `codes_map` содержит только land-домены по определению classify_domains (включая правило sea_level).

### Стенд (паритет осадков/Koppen на одной дискретизации)

- Векторный Koppen извлекается по land только; `missing_land = [6, 107, 118, 133]` (49 land-доменов; эти id имеют отрицательную высоту и исключаются правилом sea_level в classify_domains, тогда как маска parity-теста их считает land). Записано в `koppen_same_missing_land`, `koppen_same_land_coverage_ok=False` — не скрыто.
- Mean precip same-disc (land-only): base 1.769506539928427, vec 0.15229063928296063, abs 1.6172159006454665, pct 91.39% (> 15% → NOT-COMPARABLE).
- Koppen same-disc: L1 0.9592, overlap 0.5204 (< 0.70) → NOT-COMPARABLE.
- Детерминизм: `precip_base`, `precip_vec`, `koppen_base`, `koppen_vec` bitwise-identical (`np.array_equal`) за 2 прогона.
- `vector_mass_residual_rel = 1.2469914490564594e-16` (<= 1e-6), `budget_basis = applied_terms_v4b2b_f1`.
- Тавтологические asserts на "NOT-COMPARABLE" в note убраны (статус conditional по фактическому pct/overlap); `__main__` вызывает `test_vector_parity_metrics()`; shim `_monthly_driver` удалён (реальная функция — в domain_moisture.py).

### Scope

- Коммит `47c039c` меняет только: `docs/reviews/V4b-2b-F1-fixes.md`, `docs/reviews/V4b-2b-moisture-parity.md`, `domain_climate.py`, `domain_moisture.py`, `test_vector_climate_export.py`, `test_vector_moisture_transport.py`, `test_vector_parity.py`. Production climate, legacy `planetgen/vector.py`, остальные vector_regions-модули не изменены.
- В рабочем дереве (не закоммичено) дополнительно применены правки: `domain_moisture.py:328` (`g.n_edges` для `wind_flux_month`), `domain_moisture.py:589-594` (`to_year_month = to_year * months_n`), обновления тестов (monthly-агрегация с ненулевой осадкой, convergence-узлы, wind_flux_month edge-count, notes в test_vector_parity.py).

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tests/test_vector_moisture_transport.py::test_applied_budget_closure_with_sources_sinks_and_clipping` | Сценарий имеет нулевые `runoff_applied_mass`, `source_applied_mass`, `neg_clip_mass`, `wmax_clip_mass`, `transport_net`, `adv_renorm_mass` (ненулевые только shadow/evap/precip) | Члены runoff/source/neg_clip/wmax_clip/transport_net не экспонированы этим тестом | расширить сценарий или добавить проверку диагностик стенда (`transport_net=1.0`, `neg_clip_mass=2.76e-8`; runoff/source/wmax_clip — 0) |

## Итоговые числа (проверенные прогоны)

- Паритет precip (land-only): base 1.769506539928427, vec 0.15229063928296063, abs 1.6172159006454665, pct 91.3936% (> 15% → NOT-COMPARABLE).
- Паритет Koppen (land-only): L1 0.9592, overlap 0.5204 (< 0.70 → NOT-COMPARABLE).
- Векторный residual массы: `vector_mass_residual_rel = 1.2469914490564594e-16`, `mass_residual = -2.0`; `budget_basis = applied_terms_v4b2b_f1`.
- Кодовое покрытие Koppen: `n_land=49`, `missing_land=[6, 107, 118, 133]`.
- Прогон `tests/test_vector_parity.py` rc=0 (таблица: 91.39%, overlap 0.5204, NOT-COMPARABLE по обоим); `tests/test_vector_moisture_transport.py` 14/14; `tests/test_vector_climate_export.py` ALL VEC-V3b-4 TESTS OK.

## Вердикт

V4b-2 moisture parity work ACCEPTED (precip/Koppen remain NOT-COMPARABLE, documented); ownership switch V4b-3 remains owner decision.

## V4b-2b-R1R (финальная подтверждающая проверка)

### B1 — нормализация wind_flux_month по числу рёбер

- `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:328` — `_monthly_driver(wind_flux_month, g.n_edges, "wind_flux_month")` (раньше `n = g.n_domains`).
- Тест `test_wind_flux_month_uses_edge_count_not_domain_count` (tests/test_vector_moisture_transport.py): форма `(12, n_edges)` = `(12, 2)` (n=3, n_edges=2) принимается, `mass_residual_rel <= 1e-9`, moisture shape (3,); форма `(12, n_domains)` = `(12, 3)` отклоняется `ValueError` (`wind_flux_month: expected scalar, (2,), (12,2) or (2,12), got (12, 3)`).

### B2 — масштабирование месячных срезов

- `tools/planet-gen/planetgen/vector_regions/domain_moisture.py:590` — `to_year_month = to_year * float(months_n)`; monthly outputs (precip/evap/runoff/p_ls/p_conv/p_oro) умножаются на `to_year_month`.
- Тест `test_monthly_shapes_and_aggregation` (tests/test_vector_moisture_transport.py) с ненулевой осадкой (t_month = linspace(-5, 25, 12) по месяцам, ptp(precip_month) > 1e-9) для каждого из полей precip/evap/runoff/p_ls/p_conv/p_oro: `mean(monthly) == annual` (tol 1e-9) и `sum(monthly)/annual ~ 12`.

### Миноры после R1R

- Applied-closure сценарий (tests/test_vector_moisture_transport.py::test_applied_budget_closure_with_sources_sinks_and_clipping) теперь имеет source_rate=[0, 1e-5, 0]: `source_applied_mass = 2.16e9 != 0`, `transport_net = -2.44e-4`; в этой сценарии `neg_clip_mass = 0`, `runoff_applied_mass = 0`, `wmax_clip_mass = 0` (на стенде `neg_clip_mass = 2.762308298350601e-08`).
- Прочие миноры закрыты: parity notes обновлены (shadow/rainout analog, convergence_k, monthly driver; domain_climate monthly sbar + precip climatology), convergence asserts на узлах 0/2 (узел 1 неизменен).

### Прочие проверки

- mass residual стенда: `1.2469914490564594e-16` (<= 1e-6 strict); shadow/convergence физика соответствует mesh-аналогам (формулы сверены; convergence probe: k=0 → p_conv=0, k=0.2 → p_conv=[70.99, 0, 70.99], residual ~7e-17).
- production climate, legacy planetgen/vector.py, domain_climate не тронуты в этом фиксе; scope чист.
