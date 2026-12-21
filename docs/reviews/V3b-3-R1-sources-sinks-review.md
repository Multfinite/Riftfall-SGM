# VEC-V3b-3-R1: гидрологический перенос — источники/стоки E-P на произвольных vector-доменах

Дата: 2026-12-21
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-3 (commit `21d2673` «feat(vector): V3b-3 E-P source/sink budget + water transport hardening»), предыдущий pass V3b-2-R1 (`docs/reviews/V3b-2-R1-water-transport-review.md`), отчёт исполнителя `docs/reviews/V3b-3-water-sources-sinks.md`, код `tools/planet-gen/planetgen/vector_regions/domain_transport.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `tools/planet-gen/tests/test_vector_water_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/transport.py`, `domain_graph.py`, `domain_aggregation.py`, `tools/planet-gen/planetgen/climate/moisture.py`, `climate/solver.py`, дизайн `docs/plans/vector-regions-design.md`.

## Входные артефакты

- `tools/planet-gen/planetgen/vector_regions/domain_transport.py`
- `tools/planet-gen/planetgen/vector_regions/__init__.py`
- `tools/planet-gen/tests/test_vector_water_transport.py`
- `docs/reviews/V3b-3-water-sources-sinks.md`
- `docs/reviews/V3b-2-R1-water-transport-review.md`

## Проверенные пункты

| № | Пункт | Сходится | Замечание |
|---|---|---|---|
| 1 | E-P explicit arrays (`ep`, `ep_rate`, `p_minus_e`, `precip_minus_evap`, `precipitation`/`evaporation` + aliases) | да | Area-weighted; бюджет `transport_net + sources_net = Δmass` для sink ≤ доступной массы; zero source не меняет чистый перенос. |
| 2 | E-P из V3a aggregation (`domain_inputs`/`aggregated`/`domains_data`/`aggregation`) | да (после V3b-3-F1) | `Mapping` импортирован; field-mapping isinstance упрощён и корректен. |
| 3 | Неотрицательность и бюджет при источниках/стоках | да (после V3b-3-F1) | sink ограничен доступной массой; `sink_unmet_mass` диагностика; бюджет и неотрицательность сохраняются. |
| 4 | Minоры R1-R7 | да (после V3b-3-F1) | R1, R2, R4, R5(area>0), M1–M7 закрыты; остаются M4 и M8 (отложены на V3b-4). |
| 5 | FVM/численные инварианты | да | Antisymmetry `div(-F) = -div(F)`, upwind donor для обоих знаков, `transport_net ≈ 0`, CFL `cfl_max ≤ 0.8`, determinism, area-weighted mass balance. |
| 6 | Тесты | частично | rc=0; новые кейсы есть; отсутствуют domain_inputs, source_rate/sink_rate, negative E-P, sink>mass, edge length validation, mass_balance usage. |
| 7 | Read-only/gates | да | `git show --stat` коммита = только `domain_transport.py`, `__init__.py`, тест, отчёт; production climate, legacy `vector.py` и другие `vector_regions` модули не изменены. |
| 8 | Нет фантомных API | да | Отсутствуют `edge_flux`, `solve_cg`, `mesh_*_regions`. |

## Блокеры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_transport.py:134`, `:161`, `:180`, `:182`, `:203`, `:207`, `:217` | `Mapping` использовался, но не импортирован | `NameError: name 'Mapping' is not defined` при любой попытке извлечь E-P из V3a-агрегации; все формы `domain_inputs`/`aggregated`/`domains_data`/`aggregation` падали | Добавить `from collections.abc import Mapping` (и упростить условие в `:161`). |
| `tools/planet-gen/planetgen/vector_regions/domain_transport.py:458`, `:474` | sink/source мог превысить доступную массу; значительные отрицательные состояния молча обнулялись финальным clamp | При zero flux и `sink_rate=1000` на `w=1`: `mass_before=5.1006447190978825e14`, `mass_after=0.0`, `sink_mass=1.836232098875238e+21`, `mass_residual=1.8362315888107662e+21; бюджет `transport_net + sources_net = Δmass` нарушался | Ограничить sink по доступной массе; убрать молчащий clamp значительных отрицательных значений. |

## Миноры (не блокирующие)

| # | Место | Дефект | Что исправить |
|---|---|---|---|
| M1 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:161` | Сложный тернарный `if` в `_extract_ep_from_aggregation` | Заменить на явный `if`: `if isinstance(agg, Mapping) and agg and any(not isinstance(v, Mapping) for v in agg.values()):`. |
| M2 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:1` | Module docstring по-прежнему «VEC-V3b-2» | Обновить версию на VEC-V3b-3. |
| M3 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:78` | `cfl_substep_count` не валидирует `length_m`, `shared_length_m`, `normal_azimuth_deg_a_to_b` | Добавить проверку конечности/положительности длин и корректности нормалей (по дизайну §2/§9 A1). |
| M4 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:599` | `mass_balance` принимает неиспользуемые `flux` и `dt_seconds` | Убрать параметры или явно задокументировать, что они не используются. |
| M5 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:527` | Docstring `transport_water` не описывает проброс E-P/source/sink параметров | Дополнить. |
| M6 | `tools/planet-gen/tests/test_vector_water_transport.py:2`, `:321` | Docstring и финальный вывод по-прежний «VEC-V3b-2» | Обновить на VEC-V3b-3. |
| M7 | `tools/planet-gen/planetgen/vector_regions/__init__.py:24`, `:31` | Дублирующийся `from . import domain_transport` | Оставить один импорт. |
| M8 | `tools/planet-gen/tests/test_vector_water_transport.py` | Отсутствуют кейсы: `domain_inputs`, `source_rate`/`sink_rate`, negative E-P, sink>mass, edge length validation, mass_balance usage | Добавить. |

## Проверенные факты (численные)

- E-P explicit через `ep=0.1` (uniform), `dt=3600`: `sources_net = 1.8362320988752378e+17`; `ep_mass` совпадает; бюджет `transport_net + sources_net = Δmass` — ошибка 0.0.
- E-P через `precipitation=2.0`, `evaporation=1.0`: `sources_net = 1.836232098875238e+18` (net = 1.0).
- Zero ep: `sources_net = 0.0`; чистый перенос не меняется (transport_net — погрешность округления, rel ~2e-16).
- B2 reproduction (до фикса): zero flux, `sink_rate=1000`, `w0=1`: `mass_before=5.1006447190978825e14`, `mass_after=0.0`, `sink_mass=1.836232098875238e+21`, `mass_residual=1.8362315888107662e+21.
- With `Mapping` simulated, все три формы V3a-агрегации (field-mapping, domain-indexed, list) дают корректный net (1.0 - 0.5 = 0.5).
- CFL: `cfl_max = 0.7986 ≤ 0.8`.
- Mass conservation: max relative residual < 1e-9 (фактическое ~1.9e-16).
- Upwind donor: `fm = flux·W[a]` при `flux>0`, `fm = flux·W[b]` при `flux<0`.
- Antisymmetry: `div(-F) = -div(F)` выполняется.
- Pure transport: `transport_net ≈ 0` (rel < 1e-9).
- Регрессии rc=0: `test_vector_transport_bridge.py` (ALL VEC-V3b-1 TESTS OK), `test_vector_domain_aggregation.py` (ALL VEC-V3a TESTS OK), `test_vector_relief_builder.py` (ALL VEC-V2 TESTS OK), `test_vector_foundation.py` (ALL VEC-V1a/V1b TESTS OK).

## Вердикт

`pass` — VEC-V3b-3 water/sources-sinks ACCEPTED (после закрытия B1/B2 и M1–M7; M8 и M4 отложены на V3b-4).

## V3b-3-R1R (подтверждение)

- **B1 закрыт**: `domain_transport.py` импортирует `Mapping` из `collections.abc`; условие field-mapping упрощено и корректно (`isinstance(agg, Mapping) and agg and any(not isinstance(v, Mapping) for v in agg.values())`).
- **B2 закрыт**: sink ограничен доступной массой через `available_state`, `max_sink_rate`, `sink_actual = min(sink_arr, max_sink_rate)`; `sink_unmet_rate`/`sink_unmet_mass` диагностика добавлена; бюджет `transport_net + sources_net = Δmass` и неотрицательность сохраняются.
- **M1–M7 закрыты**: сложный `if` упрощён; docstring/версии согласованы; edge length/area валидация добавлена в `cfl_substep_count`; force `n_sub` clamp+warning; `transport_water` docstring полный; дублирующий импорт в `__init__.py` убран.
- **M8 и M4 отложены** на V3b-4 test/lint hardening (не блокеры).
- Lead-прогон `test_vector_water_transport` после V3b-3-F1: `ALL VEC-V3b-3 TESTS OK rc=0`.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b3). Блокеры B1–B2 адресуются исполнителю; миноры M1–M8 — для бэклога V3b-4/V3c.
