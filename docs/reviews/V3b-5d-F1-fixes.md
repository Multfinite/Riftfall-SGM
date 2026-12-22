# V3b-5d-F1 fixes: thermohaline edge flux double-count + minors

Дата: 2026-12-22
Исполнитель: Fixer | Executor (fixer-v5c).
Вход: `docs/reviews/V3b-5d-R1-thermohaline-ice-review.md`.

## Блокер — size E double-count

- Место: `domain_ocean.py` thermohaline hook, ветка `th.size == g.n_edges`.
- До: `flux_total = flux_total + th` (core при thermohaline=True уже включает тот же flux_th, итог 2x).
- После: `flux_total = res["flux"] + th` (ветровой flux + переданный th, без удвоения).
- Проверка: `test_thermohaline_flux_edge_no_double` -> `flux_total == res["flux"] + th`, rc=0.

## Миноры

- Модульный docstring обновлён (термохалин-фlux и sea-ice входят в срез; climate.ice read-only).
- Убрана мёртвая ветка `fm[0] if False else ...` в `test_ice_flow_mask_barrier`.
- Усилен `test_thermohaline_flux_sign`: сравнение с ручным расчётом `-k_th * gradient(rho)`, antisymmetry, conservation.
- Добавлен тест `test_thermohaline_flux_edge_no_double`.
- Уточнена формулировка ориентации в `V3b-5d-thermohaline-ice.md`.

## Результаты

- `test_vector_ocean_transport.py`: rc=0, `ALL OK` (16+ тестов).
- Регрессии wind/energy/water/transport/aggregation/relief/foundation: rc=0.
- `git diff --name-only` ограничен разрешёнными файлами.