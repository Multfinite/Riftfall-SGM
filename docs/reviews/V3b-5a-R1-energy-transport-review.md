# VEC-V3b-5a-R1: energy/temperature transport на произвольных vector-доменах

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5a (commit `b95fc74`), отчёт `docs/reviews/V3b-5a-energy-transport.md`, код `tools/planet-gen/planetgen/vector_regions/domain_energy.py`, тест `tools/planet-gen/tests/test_vector_energy_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/transport.py`, `tools/planet-gen/planetgen/vector_regions/domain_graph.py`, `tools/planet-gen/planetgen/climate/ebalance.py`, дизайн `docs/plans/vector-regions-design.md`.

## Проверенные пункты

- Энергобаланс: закрыто (CFL подстов исправлен; `max_rate` считает `|flux|` для обоих концов ребра).
- Переиспользование ebalance: да (реальные сигнатуры `energy_balance_cells`, `seasonal_energy_balance_cells`, `belt_index`, константы).
- Read-only/границы: да (git stat только `domain_energy.py`, `__init__.py`, тест, отчёт; production climate и legacy `vector.py` не изменены; wind/ocean/vector export не смешаны).
- Тесты: закрыто (23 теста, включая `test_cfl_conservative_single_edge`).

## Блокеры

Нет открытых блокеров.

## Миноры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:134-135` | Silent `except: pass` при агрегации 2D water mask | Ошибки молча игнорируются | Пробросить как `ValueError` (как в `domain_climate.py`). |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:143-144` | Silent `except: pass` при scalar-преобразовании `is_water` | Ошибки молча игнорируются | Явно обработать или убрать. |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:436` | Неиспользуемая переменная `available = T + dt * sr` | Код мёртв | Удалить. |
| `tools/planet-gen/planetgen/vector_regions/domain_energy.py:718` | Параметр `flux` в `mass_balance` не используется | API вводит параметр без эффекта | Удалить или использовать для проверки. |
| `tools/planet-gen/tests/test_vector_energy_transport.py:5` | Неиспользуемый импорт `math` | Лишний импорт | Удалить. |
| `tools/planet-gen/tests/test_vector_energy_transport.py:17` | Неиспользуемый импорт `AREA_REL_TOL` | Лишний импорт | Удалить. |

## Проверенные факты

- `tests/test_vector_energy_transport.py` — rc=0, 23 теста, `ALL VEC-V3b-5a TESTS OK`.
- Новый кейс `test_cfl_conservative_single_edge`: один ребро, `flux=[1.0]`, `area=[1000,1]`, `dt_seconds=3600`, `cfl_limit=0.8` → `max_rate=1.0`, `n_sub=4500`.
- Покрыты: массовая консервативность (diffusion), антисимметрия divergence, знак `a<b` в `heat_flux`, D>0 снижает разброс температуры, clamp, детерминизм, substep balance, budget источников/стоков, forcing-преобразование, опц. формы сезонного цикла `(12,N)`, `a_season (N,)`.
- `heat_flux` формула совпадает с `q = D * shared_length_m / length_m * (T_a - T_b)`.
- Переиспользованы реальные сигнатуры: `energy_balance_cells`, `seasonal_energy_balance_cells`, `belt_index`, константы ebalance; mesh-специфика не просочилась (lat/areas из доменов).
- `git show --stat` подтверждает, что изменены только `domain_energy.py`, `__init__.py`, тест и отчёт; production climate и legacy `planetgen/vector.py` не изменены.

## Вердикт

`pass` — V3b-5a energy/temperature transport ACCEPTED для V3b-5b/V3c/V4.

## V3b-5a-R1R (подтверждение)

- Блокер CFL закрыт: `cfl_substep_count` теперь считает `|flux|` для обоих концов ребра (`domain_energy.py:234-240`); тест `test_cfl_conservative_single_edge` фиксирует `max_rate=1.0`, `n_sub=4500`.
- Формула применена и к `domain_transport.py:cfl_substep_count` (регрессия-safe; для типичных доменов `areas~1e13`, `n_sub` остаётся 1).
- Тесты расширены до 23; миноры остаются как выше.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5a).
