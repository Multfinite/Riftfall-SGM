# VEC-V3b-5b-R1: wind transport на произвольных vector-доменах

Дата: 2026-12-22 (обновлено после recheck коммитом `b9ac791`)
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5b (commit `b9ac791` — фикс V3b-5b-F1), отчёт `docs/reviews/V3b-5b-wind-transport.md`, код `tools/planet-gen/planetgen/vector_regions/domain_wind.py`, тест `tools/planet-gen/tests/test_vector_wind_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/` (`domain_graph.py`, `transport.py`, `domain_energy.py`), реальные `tools/planet-gen/planetgen/climate/wind.py`, `climate/solver.py`, `climate/terrain_flow.py`, `climate/mesh.py`, дизайн `docs/plans/vector-regions-design.md` (§4 строка 71, §6, §9 A1/A4).

## Проверенные пункты

- Ветер на доменах: да. Термический ветер (геопотенциальный прокси из `t_anomaly`, градиент Z, геострофический ветер с Экманом) и Helmholtz-проекция переиспользованы из реальных `climate.wind.thermal_wind_cells` (wind.py:914) и операторов `climate.solver` (`project_flux`, `flux_to_velocity`, `gradient`, `velocity_to_flux`, `divergence`) по реальным сигнатурам; домен-граф подставляется через `vector_regions.transport.as_mesh` (`_MeshLike`: cells=Domain с `area_m2`/`center_lon`/`center_lat`, edges=BoundaryEdge с `length_m`/`shared_length_m`). lat/lon по умолчанию — centroid доменов. Нет фантомных API (edge_flux/solve_cg/mesh_*_regions отсутствуют в `domain_wind.py`).
- Дивергенция после проекции: да — max|div(flux)| ≈ 6.6e-22 (< 1e-7), тест `test_divergence_after_projection`.
- Terrain influence: да — drag/blocking/GWD из 5 плагинов `climate.terrain_flow` (MountainBarrier, HillSlopeDrag, DepressionBasinChannel, LowLevelBlocking, OrographicGravityWaveDrag) применяются через `apply_terrain_flow_mesh`; привязка по `landform_class` опциональна (`class_binding` по умолчанию True); диагностика `dragMean`, `blockedFraction`, `maxDragFraction` корректна (значения в [0,1]).
- Monthly: да — формы (12,N) для `u_month`, `v_month`, `phi_month`, `t_anomaly_month`, `wind_kind_month`, `clipped_cells_month`, `solver_*_month`, `flux_month`, `terrainDragMean_month`, `terrainBlockedFraction_month`, `terrainMaxDragFraction_month`.
- Read-only/границы: да — `git show --stat 4aea908` = только `domain_wind.py`, `__init__.py`, тест, отчёт; production climate и legacy `vector.py` не изменены; океан и vector export не перенесены (V3b-5c/V3c).
- Тесты: закрыто (7 тестов, включая снижение средней скорости).

## Блокеры

Нет открытых блокеров. Закрыт в `b9ac791`: `test_terrain_drag_reduces_speed` теперь содержит `assert s1 < s0` и `assert res1["dragMean"] < 1.0` (проверено: s0=4.4637, s1=2.4627 м/с).

## Миноры

Остались (V3b-5c/V4-deferred):

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_wind.py:218-220`, `:250-252` | месячные диагностика terrain (`terrainDragMean_month` и т.п.) всегда присутствует с нейтральными значениями, хотя в меш-контракте (`thermal_wind_mesh`) они добавляются только при включённом terrain influence | Расхождение с переиспользованным меш-контрактом | выдавать только при применённом terrain |
| `docs/reviews/V3b-5b-wind-transport.md:20-27` | в списке result keys не хватает `speed`, `u_wind`, `v_wind`; alias `thermal_wind_domain_graph` не задокументирован | Отчёт неполный | дополнить |

Закрыты в `b9ac791`: неиспользуемый импорт `math` и helper `_areas` (domain_wind.py); проверка формы `t_month` `(MESH_MONTHS, n)` до `_run_one`; пометка `temperatureSource="t_month_mean"` для annual из среднего `t_month`; broad except вокруг `divergenceFinalMax` заменён прямым вычислением; неиспользуемый импорт `DomainGraph` в тесте; `test_monthly_shape` дополнен детерминизмом monthly.

## Проверенные факты

- `tools/planet-gen/tests/test_vector_wind_transport.py` — rc=0, 7 тестов, `ALL OK`.
- max|div(flux)| после проекции ≈ 6.6e-22 (< 1e-7).
- `git show --stat 4aea908`: изменены только `tools/planet-gen/planetgen/vector_regions/domain_wind.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `tools/planet-gen/tests/test_vector_wind_transport.py`, `docs/reviews/V3b-5b-wind-transport.md`; `b9ac791` дополнительно: `tools/planet-gen/planetgen/vector_regions/domain_wind.py`, `tools/planet-gen/tests/test_vector_wind_transport.py`, `docs/reviews/V3b-5b-F1-fixes.md`.
- production climate (`wind.py`, `solver.py`, `terrain_flow.py`, `mesh.py`) и legacy `planetgen/vector.py` не изменены.

## Вердикт

`pass` — V3b-5b wind transport ACCEPTED для V3b-5c/V4.

## V3b-5b-R1R (подтверждение)

- Блокер закрыт: `test_terrain_drag_reduces_speed` теперь asserts `s1 < s0` (s0=4.4637, s1=2.4627) и `dragMean < 1.0` (dragMean=0.538).
- Миноры закрыты (см. выше): math/_areas, t_month shape check, temperatureSource label, broad except, unused DomainGraph, monthly determinism.
- Остались (V3b-5c/V4-deferred): monthly terrain diag условная; отчёт V3b-5b неполный по result keys/aliases.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5b).
