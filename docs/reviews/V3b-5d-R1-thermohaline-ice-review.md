# VEC-V3b-5d-R1: thermohaline flux + sea-ice barrier

Дата: 2026-12-22 (обновлено после recheck коммитом `cd1d918`)
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5d (коммит `cd1d918` — фикс V3b-5d-F1), отчёт `docs/reviews/V3b-5d-thermohaline-ice.md`, код `tools/planet-gen/planetgen/vector_regions/domain_ocean.py`, тест `tools/planet-gen/tests/test_vector_ocean_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/` (`transport.py`, `domain_graph.py`), реальные `tools/planet-gen/planetgen/climate/ice.py`, `climate/ocean.py`, `climate/solver.py`, дизайн `docs/plans/vector-regions-design.md`.

## Проверенные пункты

- Термохалин (вспомогательный хелпер `thermohaline_flux`): да. Flux из плотностного градиента `rho = density_water(t, salinity)` (реальные сигнатуры `climate.ocean.density_water`), знак по rho: `flux[e] = -k_th * conductance[e] * (rho_b - rho_a)` (ориентация `edge_a -> edge_b`), нулевые на рёбрах не из двух водных клеток. Совпадение с ручным расчётом max diff ≈ 7.3e-12; `antisymmetry_check` = True; `|flux_residual|` ≈ 7.3e-12 (< 1e-9).
- Термохалин (интеграция в `ocean_circulation_domains`): да после фикса. `thermohaline_flux` (kwarg) применяется только при `thermohaline=True`; размер N (per-domain speed addition) добавляется к `u` на водах; размер E задаёт термохалинный flux, который **заменяет** (не добавляется к) `flux_total`: `flux_total = res["flux"] + th` (ветровой flux + подставленный th), без удвоения.
- Лёд: да. `flow_mask`/`ice_mask`/`ice_mask_month`/`flow_mask_month` хуков; маска из `climate.ice.sea_ice_fields` (1 = проход, 0 = заблокирован); барьер убирает заблокированные клетки из эффективной воды (`water_eff = water & flow`); `ocean_mask` и Domain `is_water` не меняются; месячные маски (12, N) / (12, E).
- `None` (и отсутствие всех хуков) = прежнее wind-driven поведение (проверено: `test_none_wind_driven_preserved`).
- Прочие проверки (из V3b-5c-R1R): monthly (12,N)/(12,E), консервация, маска ocean/shelf, mixed layer clamp, детерминизм — без изменений.
- Пакет: `vector_regions/__init__.py` экспортирует `thermohaline_flux`, `compute_thermohaline_flux`, `thermohaline_flux_edges`, `density_gradient_flux`, `sea_ice_fields_domains`, `sea_ice_fields_on_domains`, `sea_ice_on_domains`, `flow_mask`, `ice_mask`, `sea_ice_mask`, `compute_flow_mask`, `compute_ice_mask`, `ice_flow_mask`, `ice_bridge_mask`, `sea_ice_bridge_mask`, `compute_ice_bridge_mask`, `ice_fraction`, `sea_ice_fraction` (проверено: все есть в `vr.__all__`).
- Тесты: rc=0, 17 тестов (16 прежних + `test_thermohaline_flux_edge_no_double`), `ALL OK`.
- Read-only/границы: `git diff --name-only 10ede64..cd1d918` = `docs/reviews/V3b-5d-R1-thermohaline-ice-review.md`, `docs/reviews/V3b-5d-thermohaline-ice.md`, `domain_ocean.py`, тест. Production climate (включая `climate/ice.py`, `climate/ocean.py`) и legacy `planetgen/vector.py` не изменены.

## Блокеры

Нет открытых блокеров. Закрыты в `cd1d918`:
1. size E для kwarg `thermohaline_flux`: `flux_total = res["flux"] + th` (замена, не добавка); тест `test_thermohaline_flux_edge_no_double` фиксирует это.
2. Мёртвая ветка в `test_ice_flow_mask_barrier` убрана; sign-тест усилен (ручной расчёт `expected = -k_th * gradient(rho)` + `np.allclose`); docstring `domain_ocean.py` обновлён (термохалин-фlux и sea-ice входят в срез).

## Проверенные факты

- Формула термохалинного фlux: `flux[e] = -k_th * conductance[e] * (rho_b - rho_a)`, нулевые на рёбрах без двух водных клеток.
- Лёд: `do.flow_mask(g, t_month=all-cold)` → `[1,0,0,0]` на synthetic-грейк; после `flow_mask=fm` `water_mask=[True,False,False,False]`, `ocean_mask` не изменён.
- Миноры из предыдущего ревью закрыты (см. выше).

## Вердикт

`pass` — строка: **V3b-5d thermohaline+sea-ice ACCEPTED; векторный климат закрыт для V4**.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5d-r1).
