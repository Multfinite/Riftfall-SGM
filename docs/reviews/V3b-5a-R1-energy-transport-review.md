# VEC-V3b-5a-R1: energy/temperature transport на произвольных vector-доменах

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5a (commit `b95fc74`), отчёт `docs/reviews/V3b-5a-energy-transport.md`, код `tools/planet-gen/planetgen/vector_regions/domain_energy.py`, тест `tools/planet-gen/tests/test_vector_energy_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/transport.py`, `tools/planet-gen/planetgen/vector_regions/domain_graph.py`, `tools/planet-gen/planetgen/climate/ebalance.py`, дизайн `docs/plans/vector-regions-design.md`.

## Проверенные пункты

- Энергобаланс: частично — CFL подстов неверно оцениваются (блокер).
- Переиспользование ebalance: да (реальные сигнатуры `energy_balance_cells`, `seasonal_energy_balance_cells`, `belt_index`, константы).
- Read-only/границы: да (git stat только `domain_energy.py`, `__init__.py`, тест, отчёт; production climate и legacy `vector.py` не изменены; wind/ocean/vector export не смешаны).
- Тесты: частично — 22 теста rc=0, но не покрывают недооценку CFL.

## Блокеры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:234-238` | `cfl_substep_count` занижает `max_rate`: для ребра `a→b` с flux `q>0` учитывает `q` только для `a`, не для `b`; для `q<0` симметрично. | `div_i = Σ_{b=i} q - Σ_{a=i} q`, поэтому `|div_i|` для обоих концов равен `|q|/area_i`; код даёт `0` для получателя. | Вычислить `rate_i = (Σ_{e incident to i} |flux_e|) / area_i`, `max_rate = max_i rate_i`; затем `n_sub = ceil(max_rate*dt/cfl_limit)`. |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:369-371` | Авто-`n_sub` в `energy_transport_step` использует ту же неверную outflow-логику (считает `cond` как flux). | Даёт заниженный `n_sub` до исправления `cfl_substep_count`. | Переиспользовать исправленный `cfl_substep_count` (или общую функцию оценки `max_rate`). |

Конкретное воспроизведение: один ребро `0→1`, `flux=[1.0]`, `area=[1000,1]`, `dt_seconds=3600`, `cfl_limit=0.8`. Требуемый `max|div| = max(1/1000, 1/1) = 1.0`, `cfl_macro = 3600`, `n_sub = 4500`. Код даёт `n_sub=5`, `max_rate=0.001`, `cfl_macro=3.6`.

## Миноры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:134-135` | Silent `except: pass` при агрегации 2D water mask | Ошибки молча игнорируются | Пробросить как `ValueError` (как в `domain_climate.py`). |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:143-144` | Silent `except: pass` при scalar-преобразовании `is_water` | Ошибки молча игнорируются | Явно обработать или убрать. |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:434` | Неиспользуемая переменная `available = T + dt * sr` | Код мёртв | Удалить. |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:716-739` | Параметр `flux` в `mass_balance` не используется | API вводит параметр без эффекта | Удалить или использовать для проверки. |
| `tools/planet-gen/tests/test_vector_energy_transport.py:5` | Неиспользуемый импорт `math` | Лишний импорт | Удалить. |
| `tools/planet-gen/tests/test_vector_energy_transport.py:17` | Неиспользуемый импорт `AREA_REL_TOL` | Лишний импорт | Удалить. |

## Проверенные факты

- `tests/test_vector_energy_transport.py` — rc=0, 22 теста, `ALL VEC-V3b-5a TESTS OK`.
- Покрыты: массовая консервативность (diffusion), антисимметрия divergence, знак `a<b` в `heat_flux`, D>0 снижает разброс температуры, clamp, детерминизм, substep balance, budget источников/стоков, forcing-преобразование, опц. формы сезонного цикла `(12,N)`, `a_season (N,)`.
- `heat_flux` формула совпадает с `q = D * shared_length_m / length_m * (T_a - T_b)`.
- Переиспользованы реальные сигнатуры: `energy_balance_cells`, `seasonal_energy_balance_cells`, `belt_index`, константы ebalance; mesh-специфика не просочилась (lat/areas из доменов).
- `git show --stat` подтверждает, что изменены только `domain_energy.py`, `__init__.py`, тест и отчёт; production climate и legacy `planetgen/vector.py` не изменены.

## Вердикт

`fail` (доработать) — блокер CFL в `cfl_substep_count` (и дублирующий код в `energy_transport_step`).

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5a).
