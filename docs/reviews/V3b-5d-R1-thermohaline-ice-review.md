# VEC-V3b-5d-R1: thermohaline flux + sea-ice barrier

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5d (коммит `34094d7`), отчёт `docs/reviews/V3b-5d-thermohaline-ice.md`, код `tools/planet-gen/planetgen/vector_regions/domain_ocean.py`, тест `tools/planet-gen/tests/test_vector_ocean_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/` (`transport.py`, `domain_graph.py`), реальные `tools/planet-gen/planetgen/climate/ice.py`, `climate/ocean.py`, `climate/solver.py`, дизайн `docs/plans/vector-regions-design.md`.

## Проверенные пункты

- Термохалин (вспомогательный хелпер `thermohaline_flux`): да. Flux из плотностного градиента `rho = density_water(t, salinity)` (реальные сигнатуры `climate.ocean.density_water`), знак по rho: `flux[e] = -k_th * conductance[e] * (rho_b - rho_a)` (ориентация `edge_a -> edge_b`), нулевые на рёбрах не из двух водных клеток. Эмпирика на реальном графе: совпадение с ручным расчётом max diff ≈ 7.3e-12; `antisymmetry_check` = True; `|flux_residual|` ≈ 7.3e-12 (< 1e-9).
- Термохалин (интеграция в `ocean_circulation_domains`): частично (см. блокер).
- Лёд: да. `flow_mask`/`ice_mask`/`ice_mask_month`/`flow_mask_month` хуков; маска из `climate.ice.sea_ice_fields` (1 = проход, 0 = заблокирован); барьер убирает заблокированные клетки из эффективной воды (`water_eff = water & flow`), `ocean_mask`/Domain `is_water` не меняются; месячные маски поддержаны (`flow_mask(..., annual=False)` → (12, N), `ice_bridge_mask_domains(..., annual=False)` → (12, E), `ice_fraction_domains(..., annual=False)` → (12, N)).
- `None` (и отсутствие всех хуков) = прежнее wind-driven поведение (проверено: `test_none_wind_driven_preserved`).
- `thermohaline_flux` (kwarg) применяется только при `thermohaline=True`; размер N = прибавка к u на водах; размер E добавляется к `flux_total`.
- Прочие проверки (из V3b-5c-R1R): monthly (12,N)/(12,E), консервация, маска ocean/shelf, mixed layer clamp, детерминизм — без изменений.
- Тесты: rc=0, 16 тестов, `ALL OK` (прогон через `W:\Python\Python311\python.exe tools/planet-gen/tests/test_vector_ocean_transport.py`).
- Read-only/границы: `git diff --name-only 10ede64..34094d7` = `docs/reviews/V3b-5c-ocean-transport.md`, `docs/reviews/V3b-5d-thermohaline-ice.md`, `domain_ocean.py`, тест. Production climate (включая `climate/ice.py`) и legacy `planetgen/vector.py` не изменены.

## Блокеры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_ocean.py:356-357` | `elif th.size == g.n_edges: flux_total = flux_total + th` — при `thermohaline=True` ядро уже включает тот же термохалинный flux (`flux_th_core == do.thermohaline_flux(...)` в точности, max diff 0.0), поэтому добавление `th` удваивает его: `flux_total` становится в 2 раза больше. | Функциональный дефект: «термохалинный flux из плотностного градиента» применяется дважды. | Для size E заменить термохалинную часть: `flux_total = res["flux"] + th` (res["flux"] — ветровой flux без термохалина; th уже обнулён на рёбрах без двух водных клеток). |
| `tools/planet-gen/planetgen/vector_regions/domain_ocean.py:20-25` | Модульный docstring устарел: «Thermohaline deep circulation and sea ice are intentionally NOT in this slice (V3b-5d / V4)» и «All climate/ocean/solver access is read-only» (теперь используется и `climate/ice`). | Документация не соответствует коду (V3b-5d добавил термохалин-фlux и sea-ice). | Обновить docstring: термохалин-фlux и sea-ice wrappers входят в срез; упомянуть `planetgen.climate.ice` в read-only списке. |

## Миноры (V3b-5d/V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/tests/test_vector_ocean_transport.py:301` | `fm_a = fm[0] if False else do.flow_mask(g, t_month=t_month, annual=True)` | Мёртвая ветка `if False`; тест всё равно проходит через else. | Убрать `if False`, оставив явный `do.flow_mask(g, t_month=t_month, annual=True)`. |
| `tools/planet-gen/tests/test_vector_ocean_transport.py:271-288` (`test_thermohaline_flux_sign`) | Проверяет только знак (`flux[0] < 0`), не абсолютное значение/формулу. | Не фиксирует коэффициент `conductance = shared/length` и значение `-k_th * conductance * (rho_b - rho_a)`. | Добавить сравнение с ручным расчётом. |
| `tools/planet-gen/tests/test_vector_ocean_transport.py` | Отсутствует тест на размер E для kwarg `thermohaline_flux` (edge flux, добавляемый в `flux_total`). | Единственный путь с double-count (блокер) не покрыт тестом. | Добавить кейс: `thermohaline=True, thermohaline_flux=<flux из do.thermohaline_flux>` → `flux_total == res["flux"] + th` после исправления. |
| `docs/reviews/V3b-5d-thermohaline-ice.md` | Утверждение «orientation a -> b, a < b»; код использует сохранённую ориентацию (`edge_a`/`edge_b`). | Незначительный расхождение в формулировке. | Уточнить: ориентация — как в edge (`edge_a -> edge_b`). |

## Проверенные факты

- Формула термохалинного фlux воспроизводится: max diff ≈ 7.3e-12; знак: при `rho_b > rho_a` flux(a→b) < 0 (синтетик: flux[0] = -11316 < 0).
- Антисимметрия: `do.antisymmetry_check(g, flux)` = True; консервация: `|flux_residual| ≈ 7.3e-12` (< 1e-9).
- Рёбра не из двух водных клеток обнулены (на реальном графе 6 таких рёбер из 10).
- Лёд: `do.flow_mask(g, t_month=t_month)` с t=-10 по всем месяцам даёт `[1,0,0,0]` на synthetic-грейк; после передачи `flow_mask=fm` `water_mask=[True,False,False,False]` (блок cell 1 убран), `ocean_mask` не изменён; `is_water` Domain-атрибуты не изменены; месячные формы (12,N)/(12,E) для bridge/fraction/flow_mask.
- `git diff --name-only 10ede64..34094d7`: только `docs/reviews/V3b-5c-ocean-transport.md`, `docs/reviews/V3b-5d-thermohaline-ice.md`, `domain_ocean.py`, тест.

## Вердикт

`fail` (доработать) — блокер: размер E для `thermohaline_flux` (kwarg `ocean_circulation_domains`) удваивает термохалинный flux, потому что ядро при `thermohaline=True` уже включает ровно этот flux.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5d-r1).
