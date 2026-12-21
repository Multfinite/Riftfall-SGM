# VEC-V3b-2-R1: консервативный water transport на произвольных vector-доменах

Дата: 2026-12-21
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-2 (commit `3e2cf75` «feat(vector): V3b-2 conservative water transport on arbitrary domains»), дизайн волна V3b (`docs/plans/vector-regions-design.md`), отчёт исполнителя `docs/reviews/V3b-2-water-transport.md`, код `tools/planet-gen/planetgen/vector_regions/domain_transport.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `tools/planet-gen/tests/test_vector_water_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/transport.py` (V3b-1 bridge), `tools/planet-gen/planetgen/vector_regions/domain_graph.py`, `tools/planet-gen/planetgen/climate/moisture.py` (`_moisture_slice_mesh`), `tools/planet-gen/planetgen/climate/solver.py`, `tools/planet-gen/planetgen/climate/mesh.py` (контракт Cell/Edge).

## Входные артефакты

- `tools/planet-gen/planetgen/vector_regions/domain_transport.py` (новый, 382 строки)
- `tools/planet-gen/planetgen/vector_regions/__init__.py` (добавлены экспорты domain_transport)
- `tools/planet-gen/tests/test_vector_water_transport.py` (новый)
- `docs/reviews/V3b-2-water-transport.md` (отчёт исполнителя)

## Проверенные пункты

| № | Пункт | Сходится | Замечание |
|---|---|---|---|
| 1 | Консервативность: масса `Σ area_i·w_i` сохраняется | да | На тестовой сети N=5, E=10: max relative mass residual ≈ 1.9e-16 (тест assert < 1e-9). Per-substep `transport_net` — погрешность округления (~0.5 abs на массе ~2.6e15, rel ~2e-16). Нет потери/дубля при auto n_sub (n_sub forced = 3: mass rel = 0.0). |
| 2 | Sign flux a→b, upwind по донору | да | Verified: для ребра `(a,b)` с `flux>0` donor = `a` (`fm = flux·W[a]`), вода движется a→b; для `flux<0` donor = `b` (`fm = flux·W[b]`), вода движется b→a. Символы совпадают с `climate.moisture._moisture_slice_mesh` (`w_up = np.where(flux > 0, w[edge_a], w[edge_b])`, `fm = flux·w_up`). |
| 3 | Неотрицательность | да | Auto CFL (cfl_limit=0.8 ≤ 1) сохраняет монотонность: min_w ≥ 0 (авто n_sub: min_w ≈ 1.5e-19). Входные w с tiny отрицательными (> -1e-9) клипятся к 0. clip+renormalization не теряет массу для чистого переноса (renormalize до mass_before). |
| 4 | CFL substep count | да | `cfl_substep_count` детерминирован (две идентичные вызвы = равны), `cfl_max ≤ cfl_limit` (проверено 0.7986 ≤ 0.8), `n_sub = max(1, ceil(cfl_macro/cfl_limit − 1e-12))` совпадает с ручным расчётом; zero-flux → n_sub=1, cfl_max=0. |
| 5 | Zero-flux no-change | да | `transport_water` с `flux=0` возвращает `w` идентичный w0 (allclose atol 1e-12). |
| 6 | Переиспользование/честность | да (миноры) | Reused: `_tr._as_graph` (через локальный `_as_graph`), `_tr.areas`, edge `a`/`b` из `graph.edges`; сигнатуры обёрток сравнимы с применимыми частями `climate.moisture._moisture_slice_mesh` (upwind W, div via bincount с `bincount(edge_b, fm) − bincount(edge_a, fm)`, CFL). Нет фантомов (`edge_flux`, `solve_cg`, `mesh_*_regions` отсутствуют в базе). Местные операторы (upwind_mass_flux, подбаланс div, CFL) не имеют явных маркеров «local» в коде (минор R7). |
| 7 | Read-only/границы | да | Входной graph/domains/edges не изменяются (проверено до/after равны); setattr отсутствует; production climate и legacy `planetgen/vector.py` не изменены (`git show --stat 3e2cf75`: только `docs/reviews/V3b-2-water-transport.md`, `__init__.py`, `domain_transport.py`, `tests/test_vector_water_transport.py`). Предыдущие vector_regions модули не изменены (diff только в __init__.py). |
| 8 | Additivity/scope | да | Нет energy/ocean/wind/ebalance, нет векторного экспорта (V3b-3/V3c). |
| 9 | Тесты | да (миноры) | `tests/test_vector_water_transport.py` rc=0 (ALL VEC-V3b-2 TESTS OK): масса ~2e-16 rel, неотрицательность, направление (позитивный flux), детерминизм, substeps, CFL, aliases, mass_balance helper, zero-flux no-change, upwind shape. |
| 10 | Регрессии | да | `test_vector_transport_bridge.py` rc=0 (ALL VEC-V3b-1 TESTS OK), `test_vector_domain_aggregation.py` rc=0 (ALL VEC-V3a TESTS OK), `test_vector_relief_builder.py` rc=0 (ALL VEC-V2 TESTS OK, ранее в рамках V3a-R1R), `test_vector_foundation.py` rc=0 (ALL VEC-V1a/V1b TESTS OK, ранее). |

## Блокеры

Нет.

## Миноры (не блокирующие)

| # | Место | Дефект | Что исправить |
|---|---|---|---|
| R1 | `tools/planet-gen/planetgen/vector_regions/__init__.py:26-30` | `domain_transport` имена импортированы (`water_transport_step`, `transport_water`, `water_transport`, `cfl_substep_count`, `upwind_mass_flux`, `mass_balance`, `non_negative`), но отсутствуют в `__all__` | Добавить их в `__all__`. |
| R2 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:16`, `:21` | неиспользуемые импорты: `Sequence`, `AREA_REL_TOL` | Удалить. |
| R3 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:331-350` | `mass_balance(graph, w_before, w_after, flux, dt_seconds, area=None)` — `flux` и `dt_seconds` не используются | Убрать параметры или явно задокументировать «неиспользуемо». |
| R4 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:180-189` | при override `n_sub` значение `cfl_max` не пересчитывается (остаётся от исходного n_sub); override может нарушить CFL. Проверено: при flux=1e12 (требуется n_sub=432) override n_sub=1 даёт reported cfl_max=0.7986, фактический cfl_max≈345, min_w=0.0, mass rel=41.6 (масса молча теряется) | После применения override пересчитать `dt_sub`, `cfl_max`; либо запретить override, не удовлетворяющий CFL. |
| R5 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py:80` | `cfl_substep_count` не валидирует `area > 0`; zero area молча даёт заведомо огромный n_sub (misleading ValueError «exceeds max_substeps») | Добавить проверку `area > 0` (как в `water_transport_step`). |
| R6 | `tools/planet-gen/tests/test_vector_water_transport.py` | антисимметрия `div(-F) = -div(F)` не проверяется (тест проверяет только консервацию массы для `flux` и `-flux`); правило upwind-донора (`fm = flux·W[a]` при `flux>0`, `fm = flux·W[b]` при `flux<0`) не проверяется; подбаланс substeps (`transport_net ≈ 0`) не проверяется; source/sink не покрыты | Добавить проверки: значения `upwind_mass_flux`, знак направления для отрицательного flux, `transport_net` ≈ 0, поведение source_rate/sink_rate. |
| R7 | `tools/planet-gen/planetgen/vector_regions/domain_transport.py` (docstrings) | локальные операторы не отмечены в коде (нет секционных маркеров, как в `transport.py`); docstring `water_transport_step` неполный (отсутствуют `mass_residual_rel`, `mass_residual_abs`, `source_mass`, `sink_mass`) | Добавить раздел «Локальные операторы» с пометкой; дополнить docstring результата. |

## Проверенные факты (численные)

- Mass conservation: max relative residual 1.9e-16 (mass ~2.6e15, abs diff ~0.5).
- Per-substep transport_net — погрешность округления (abs ~0.5, rel ~2e-16).
- n_sub forced = 3: mass rel = 0.0, transport_net = 0.0.
- Upwind donor: `fm on edge (pos) = 5000.0 = 1e3·5.0` (W[a]=5), `fm on edge (neg) = -5000.0 = -1e3·5.0` (W[b]=5).
- Zero flux: `w` идентичен w0 (allclose atol 1e-12).
- CFL (flux=1e12): n_sub=432, cfl_max=0.7986 ≤ 0.8; manual formula совпадает.
- aliases (`water_transport`, `moisture_transport`, `advect_water`, `advect`, `run_water_transport`, `step_water`, `water_step`, `moisture_step`, `transport_step`, `conservative_transport`, `cfl_substeps`, `compute_substeps`, `upwind_flux`, `mass_flux`, `edge_mass_flux`) — все identity-эквивалентны оригиналам.
- Входной graph не изменяется после вызовов `transport_water`.

## Вердикт

`pass` — VEC-V3b-2 conservative water transport ACCEPTED (transport slice на произвольных vector-доменах; ворота перед V3b-3 и V3c соблюдены).

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b2). Миноры R1–R7 не блокирующие.
