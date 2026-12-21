# VEC-V3b-1: транспортный мост (transport bridge)

Дата: 2026-12-21
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-1 (commit `f80f708` «feat(vector): V3b-1 transport bridge — edge geometry + conservative flux/divergence»), дизайн волна V3 (`docs/plans/vector-regions-design.md`), отчёт исполнителя `docs/reviews/V3b-1-transport-bridge.md`, код `tools/planet-gen/planetgen/vector_regions/transport.py`, `tools/planet-gen/planetgen/vector_regions/graph_transport.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `tools/planet-gen/tests/test_vector_transport_bridge.py`, источники `tools/planet-gen/planetgen/climate/solver.py`, `tools/planet-gen/planetgen/climate/mesh.py` (контракт Cell/Edge), `tools/planet-gen/planetgen/vector_regions/domain_graph.py`, `mesh_adapter.py`, `spherical_ops.py`.

## Входные артефакты

- `tools/planet-gen/planetgen/vector_regions/transport.py` (новый, 392 строки)
- `tools/planet-gen/planetgen/vector_regions/graph_transport.py` (alias)
- `tools/planet-gen/planetgen/vector_regions/__init__.py` (добавлены экспорты transport)
- `tools/planet-gen/tests/test_vector_transport_bridge.py` (новый)
- `docs/reviews/V3b-1-transport-bridge.md` (отчёт исполнителя)

## Проверенные пункты

| № | Пункт | Сходится | Замечание |
|---|---|---|---|
| 1 | Reuse solver: `_MeshLike` view + делегирование операторов | да | Сигнатуры обёрток transport совпадают с `climate.solver` (проверено `inspect`): `divergence`, `edge_difference`, `edge_gradient`, `gradient`, `weighted_laplacian` (alias `laplacian`), `poisson_solve` (`tol`/`max_iter`/`preconditioner`/`x0`), `project_flux`, `velocity_to_flux`, `flux_to_velocity`, `project_velocity`. Нет фантомов (`edge_flux`, `solve_cg`, `mesh_*_regions` отсутствуют в кодовой базе). `_MeshLike` view отдаёт `cells` = `Domain` (поля `area_m2`, `center_lon`, `center_lat`, `polygon`) и `edges` = `BoundaryEdge` (поля `a`, `b`, `length_m`, `shared_length_m`) — реальные поля, соответствующие контрактам `climate.mesh.Cell`/`Edge`; `Domain.center_lon/center_lat` свойства дают те же значения, что `Cell.center_lon/center_lat` |
| 2 | Read-only | да | Входной `DomainGraph`/domains/edges не мутируются (проверено: до/after равны); `setattr` на чужой граф отсутствует; production climate (`tools/planet-gen/planetgen/climate/` и `hydro.py`/`isobands.py` и др.) и legacy `planetgen/vector.py` не изменены (`git show --stat f80f708`: только `docs/reviews/V3b-1-transport-bridge.md`, `__init__.py`, `graph_transport.py`, `transport.py`, `tests/test_vector_transport_bridge.py`) |
| 3 | FVM-инварианты | да | Edge orientation `a < b`; знак потока положителен «от a к b» (для единичного потока на ребро `(a,b)`: `div[b] += 1/A_b`, `div[a] -= 1/A_a`); антисимметрия (`div(-F) = -div(F)`); консервация `Σ A_i·div_i ≈ 0` (1.8e-15 на тестовой сети); zero flux → div 0; постоянный потенциал → поток градиента с div 0; длины/площади > 0; normal/centroid конечны; shared length через spherely (`compute_shared_boundary_length` совпадает с `edge.shared_length_m`, mismatches 0); spherely 0.1.1 API реальный (area/union/intersection/centroid/boundary/convex_hull/length) |
| 4 | Additivity/scope | да | `transport.py` не содержит wind/moisture/ocean/ebalance и не выполняет vector export; коммит затрагивает только vector_regions + тест + отчёт (scope additive). Перенос климатических процессов — V3b-2, vector export — V3c, вне ворота |
| 5 | Тесты | да | `tests/test_vector_transport_bridge.py` — rc=0 (ALL VEC-V3b-1 TESTS OK); регрессии: `tests/test_vector_foundation.py` (ALL VEC-V1a/V1b TESTS OK), `tests/test_vector_relief_builder.py` (ALL VEC-V2 TESTS OK), `tests/test_vector_domain_aggregation.py` (ALL VEC-V3a TESTS OK) — rc=0. Тесты покрывают: edge orientation `a<b` и конечность length/shared/normal, area sum, zero flux divergence ~0, антисимметрия, constant potential -> zero div, project_flux divergence ~0, shared lengths/normals finite, velocity roundtrip (shapes + tangency), alias `graph_transport`, determinism |
| 6 | Сетевые/вредные действия | да | pip/network/git/push не использовались; temp smoke файлы удалены; тяжёлые climate-тесты не запускались (по инструкции) |

## Блокеры

Нет.

## Миноры (не блокирующие)

| # | Место | Дефект | Что исправить |
|---|---|---|---|
| R1 | `tools/planet-gen/planetgen/vector_regions/transport.py:47` | `_MeshLike.__slots__` не содержит `"__weakref__"`: `weakref.ref(_MeshLike)` raises TypeError, глотается в `tools/planet-gen/planetgen/climate/solver.py:231-239`, поэтому solver.mesh_graph не кэширует GraphOperators для _MeshLike. Кроме того `to_graph_operators`/`as_mesh` создают новый _MeshLike при каждом вызове, так что кэш не может срабатывать; docstring `to_graph_operators` (transport.py:193) и отчёт исполнителя (V3b-1-transport-bridge.md:21-22) claim «cached GraphOperators» |
| R2 | `tools/planet-gen/planetgen/vector_regions/transport.py:122-123`, `:152-157` | `compute_shared_boundary_length` глотает все исключения → 0.0; при неудаче `shared` остаётся <=0, а `length` фабрируется как `max(shared, 1.0)` — тихая подмена инвариантов |
| R3 | `tools/planet-gen/planetgen/vector_regions/transport.py:145-146` | normal azimuth вычисляется от центроидов доменов (reusing `mesh_adapter._normal_azimuth_deg_a_to_b`), не от средины общей границы; приближение может ошибаться для несимметричных пар |
| R4 | `tools/planet-gen/planetgen/vector_regions/__init__.py:24-31` | package root экспортирует только подмножество `transport.__all__`: отсутствуют `edge_difference`, `edge_gradient`, `weighted_laplacian`, `laplacian`, `conductance`, `edge_lengths`, `shared_lengths`, `normal_azimuths`, `edge_a`, `edge_b`, `areas`, `zero_flux`, `ones_flux`, `compute_shared_boundary_length`, `compute_normal_azimuth_deg`, `normal_azimuth_deg_a_to_b` |
| R5 | `tools/planet-gen/planetgen/vector_regions/transport.py:186` | `enrich_shared_lengths = lambda g, **kw: ...` — lambda вместо `def` |
| R6 | `tools/planet-gen/planetgen/vector_regions/transport.py:304` | `normal_azimuths` молча возвращает NaN для рёбер без normal, вместо явного сигнала |

## Проверенные факты (численные)

- `Σ A_i·div_i = 1.8e-15` (тестовая сеть, N=5, E=10); `div(F)` совпадает с ручным `B F / A`; знак потока: для единичного потока на ребро `(a,b)` с `a<b` — `div[b] += 1/A_b`, `div[a] -= 1/A_a`.
- Антисимметрия: `div(-F) = -div(F)` (allclose, atol 1e-12).
- Zero flux: `div max = 0.0`, `flux_residual_sum = 0.0`.
- Постоянный потенциал: поток градиента, `div max = 0.0`.
- `velocity_to_flux` -> `flux_to_velocity`: круговой остаток по нормальности касательной плоскости `max = 8.3e-17`.
- `project_velocity`: converged `True`, residual sum `-2.8e-9`, div projected max `3.4e-22`.
- Shared length: mismatches с `compute_shared_boundary_length` = 0.
- Входной граф не изменяется после вызовов операторов (edges/domains до=после).
- `_MeshLike` view совместима с `climate.solver` напрямую: `solver.divergence(ml, f)` совпадает с `tr.divergence(g, f)` (allclose 1e-12).
- `graph_transport` содержит все имена из `transport.__all__` (`missing: []`).

## Вердикт

`pass` — V3b-1 transport bridge ACCEPTED; ворота перед V3b-2 соблюдены (только transport bridge: геометрия общих границ + консервативные flux/divergence адаптер; полный перенос wind/moisture/ocean/ebalance — V3b-2, vector export — V3c).

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b1). Миноры R1–R6 не блокирующие; R1 (кэш _MeshLike) и R2 (тихая подмена значений при неудаче shared/length) наиболее существенны и могут быть частью следующего ревью.
