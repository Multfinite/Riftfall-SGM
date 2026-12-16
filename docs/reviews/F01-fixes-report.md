# F01 Fixes Report — polygonal climate transition (V01/V02/V03)

Статус: draft (фикс-блокеры V03, точечные правки V01).  
Ветка/ворктри: `ensemble-riftfall-sgm-polygonal-climate#dr00q2-fixer1`  
Задача: `task_mxprxe7o_000k_rnsco8`

## Итог

- Закрыты блокеры V03: R-1 (psi/zetaTau не подменяются phi), обязательный `climate-points.json` снова grid-формы `planet.climate-points/1`, контракт `climate-map-format.md` синхронизирован.
- Физика/калибровка не менялась. Raster/grid путь не ломался (регресс-тесты grid/mesh прошли).
- Неблокирующие замечания V01/V02/V03 частично закрыты/задокументированы (см. таблицу).

## Таблица замечаний

| замечание V0x | статус | файл/строка | тест |
|---|---|---|---|
| V03-R1: polygon-режим пишет `psi=phi` (ветер/океан) — подмена поля | fixed | `tools/planet-gen/planetgen/climate/wind.py:294` (удалён alias, только `phi`); `tools/planet-gen/planetgen/climate/ocean.py:333` (удалён alias) | `tests/test_climate_outputs_mesh.py` (PASS) — проверяет отсутствие `psi`, наличие `phi`, R-1 unavailable |
| V03-R1: `field_export` экспортирует `wind.psi_annual`/`currents.psi_annual` из алиаса; `zetaTau_annual` не в полной схеме mesh | fixed | `tools/planet-gen/planetgen/field_export.py:140` (`_is_mesh_source`), `:320` (`unavailable_fields` для mesh: psi/zetaTau skip+reason) | `tests/test_climate_outputs_mesh.py` (PASS) — build_field_document ValueError для 3 полей, unavailable+skip, без файлов-заглушек |
| V03-R1: diagnostics/compat маркирует psi как `helmholtzPhi`/alias | fixed | `tools/planet-gen/planetgen/climate/mesh_pipeline.py:490` (`native`+`nativeProvenance` solver=`helmholtz-phi`, без aliasing) | `tests/test_climate_outputs_mesh.py` (PASS) |
| V03: `climate-points.json` записывается в mesh-форме, ломает контракт `planet.climate-points/1` | fixed | `tools/planet-gen/planetgen/climate/polygons.py:199` (`_mesh_points_grid_doc`), `:585` (обязательный grid `climate-points.json` = nearest-center проекция; опциональный `climate-points-mesh.json`) | `tests/test_climate_outputs_mesh.py` (PASS) — grid-форма обязательна, mesh — отдельный опциональный файл; `tests/test_climate_polygons.py` (PASS) |
| V03: CLI/report/contract описывают mesh-points как основной артефакт | fixed | `tools/planet-gen/planetgen/cli.py:1006` (`climatePoints=grid`, `pointsLookup=nearest-center`, `optionalMeshPoints`); `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1148` (climate_map.points metadata) | `tests/test_climate_outputs_mesh.py` (PASS) |
| V03: контракт `climate-map-format.md` не синхронизирован с psi/points фактом | fixed | `docs/contracts/climate-map-format.md:200` (§5 grid обязательный, mesh optional), `:300` (§7/§8 R-1), `:360` (Q-T12-1/2 закрыты решением R-1/F01) | doc sync (review) |
| V01-1: `Mesh.to_dict(include_polygons=False)` не round-trip с `from_dict` | fixed (минимально) | `tools/planet-gen/planetgen/climate/mesh.py:281` (`polygon` опционален в `from_dict`) | `tests/test_climate_mesh.py` (PASS, обновлён кейс round-trip) |
| V01-2: `save_fields` нет проверки длины против `mesh.n_cells` | deferred (non-blocking) | `tools/planet-gen/planetgen/climate/mesh.py` (`save_fields`) | не менялось; риск низкий, требует согласования формата/поведения |
| V01-3/4: расхождения чисел/фактов в docs/contracts (Q-MESH-02/03, edge-weight формула) | deferred (non-blocking, doc-only) | `docs/contracts/climate-mesh-contract.md` / связанные docs | не менялось (без фактического прогона доказательств в этом фиксе) |
| V02-1: LS roundtrip ~1.1% не воспроизводится | deferred (needs repro run) | `tools/planet-gen/planetgen/climate/solver.py` / `tests/test_climate_solver.py` | `tests/test_climate_solver.py` (PASS) — существующий тест зелёный; отдельный repro V02 не выполнялся |
| V02-2: `flux_month` в mesh-выходе (~11.8 MB default) | documented (non-blocking) | `tools/planet-gen/planetgen/climate/moisture.py` / mesh pipeline output | не менялось; размер/контракт выхода требует решения ПУО |
| V02-3: `terrain_flow` не портирован на mesh | deferred (scope/physics) | `tools/planet-gen/planetgen/climate/` | не менялось (не блокер V03, требуется отдельное решение) |
| V02-4: океанский raster ref `jacobi=3000` > spec 2000 | deferred (doc/calib evidence) | `tests/test_climate_ocean.py` (ref) | не менялось |
| V03-2: API defaults docs для mesh (`steps_ebalance` default) | deferred (doc-only) | docs/mesh pipeline | не менялось |
| V03-3: `climate-points-mesh.json` размер/формат | mitigated | `tools/planet-gen/planetgen/climate/polygons.py` | optional отдельный файл; обязательный контрактный файл — grid |

## Проверки

Запуск из `tools/planet-gen` (pytest в среде отсутствует, запускались прямые тесты):

- `python tests/test_climate_outputs_mesh.py` — PASS (все прошли, 39.81s)
- `python tests/test_climate_pipeline_mesh.py` — PASS (14.62s)
- `python tests/test_climate_polygons.py` — PASS
- `python tests/test_climate_mesh.py` — PASS (`ALL CLIMATE MESH TESTS OK`)
- `python tests/test_climate_solver.py` — PASS
- `python tests/test_climate_wind_mesh.py` — PASS (1.80s)
- `python tests/test_climate_ocean_mesh.py` — PASS (2.08s)
- `python tests/test_climate_moisture_mesh.py` — PASS
- `python tests/test_climate_weather_mesh.py` — PASS (4.10s)
- `python tests/test_climate_pointwise_mesh.py` — PASS (2.36s)
- `python tests/test_climate_classify_mesh.py` — PASS

Не запускались (>90s/не требовались для данного фикса): длинные/полные прогоны вне перечисленных.

## Ограничения / примечания

- `psi/zetaTau` для mesh теперь отсутствуют в field/1 export (unavailable/skip) — это намеренно по R-1; нативный потенциал остаётся `phi` в mesh-выходе/diagnostics.
- Обязательный `maps/climate/climate-points.json` в polygon-режиме — grid nearest-center проекция на сетку источника (`params.grid`); mesh-таблица — только `climate-points-mesh.json`.
- Изменения не затрагивают физику/калибровку и raster/grid расчёт.
