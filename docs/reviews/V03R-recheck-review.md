# Отчёт V03R: ре-ревью фикса F01 (коммит 1d2b9ad)

Дата: 2026-12-16
Ветка: `ensemble-riftfall-sgm-polygonal-climate#dr00q2-reviewer5`
HEAD: `1d2b9ad`
Задача: `task_mxqelyt5_004v_y5nsyf`
Роль: Reviewer | Executor
Модель: Flint 1.1 (free) (≠ модель fixer1 / deepseek)

## Вход

- Результат: фикс F01 (ветка fixer1, коммит `1d2b9ad`).
- Контракты: `docs/contracts/climate-map-format.md`, `docs/contracts/climate-mesh-contract.md`.
- План: `docs/plans/polygonal-climate-transition-plan.md` (§2, §8).
- Ревью: `docs/reviews/V03-integration-outputs-review.md` (3 блокера), `docs/reviews/F01-fixes-report.md`, `docs/reviews/V01-mesh-pointwise-review.md`, `docs/reviews/V02-transport-ocean-review.md`.
- Код: `tools/planet-gen/planetgen/climate/{wind,ocean,mesh_pipeline,polygons,point}.py`, `tools/planet-gen/planetgen/field_export.py`, `tools/planet-gen/planetgen/cli.py`, тесты `tests/test_climate_outputs_mesh.py`, `tests/test_climate_pipeline_mesh.py`.

## Вердикт

`fail` (доработать).

Функциональные блокеры V03 строк 1–2 закрыты. Блокер 3 (противорождение note/unsupported) частично закрыт: `diagnostics.compat` приведён к единому виду (`unsupported`/`native`/`nativeProvenance`, note согласуется с кодом), но противорождение сохранено в тексте кода и контракта. Контракт `docs/contracts/climate-map-format.md` §9 также остаётся противоречащим коду.

## Проверка блокеров R-1 (V03 строки 1–3)

| # | Блокер (V03) | Что проверено | Статус |
|---|---|---|---|
| 1 | `psi=phi` алиас; `wind.psi_annual`/`currents.psi_annual` экспортируются из фейковых значений; `currents.zetaTau_annual` — жёсткая ошибка | Код и тесты (см. ниже) | resolved |
| 2 | `climate-points.json` записан в mesh-форме | Код и тесты (см. ниже) | resolved |
| 3 | Note: «psi/zeta_tau отсутствуют на меше», но `unsupported` включает `wind.psi`/`ocean.psi`, а ключи `psi` присутствуют со значением `phi` | Функциональный `diagnostics.compat` приведён к единому виду; но текст остаётся противоречащим (блоки) | частично resolved |

### Блокер 1 (V03 строка 1): psi=phi алиас; экспорт psi_annual из фейка; zetaTau ValueError

- `wind.py` `_mesh_wind_core` (wind.py:582-717): возвращаемый словарь не содержит ключа `psi`; нативное поле — `phi` (плюс `u`, `v`, `velocity`, `flux`, `t_anomaly`, `geopotential_m`, `u_zonal`, `wind_kind`, `clipped_cells`, `solver`). Комментарий у возврата (wind.py:712-716) фиксирует R-1: psi не вычисляется и не подменяется phi.
- `ocean.py` `_mesh_ocean_core` (ocean.py:1247-1360): ключей `psi`/`zeta_tau` нет; нативный потенциал — `phi`; океанский поток передаётся через `u`/`v`, `u_wind`/`v_wind`, `u_th`/`v_th`.
- Растровый путь (wind.py:406, ocean.py:630) не изменён: там `psi`, `zeta_tau` по-прежнему присутствуют (grid-режим совместим).
- `mesh_pipeline.py` compat (mesh_pipeline.py:1032-1039): `unsupported: ["wind.psi", "ocean.psi", "ocean.zetaTau"]`, `native: ["wind.phi", "ocean.phi"]`, `nativeProvenance: {"solver": "helmholtz-phi", "field": "phi"}`; ключа `helmholtzPhi` нет; `placeholders` отсутствует.
- `field_export.py`: для mesh-источника недоступны `wind.psi_annual`, `currents.psi_annual`, `currents.zetaTau_annual` (`_is_unavailable`, `unavailable_fields`); экспорт их пропускает (без файлов-заглушек), прямой `build_field_document` бросает `ValueError`; CLI фиксирует их в `report.fieldsSkipped` + `report.fieldsSkippedReasons` (null+provenance по решению КВУ d).
- Тесты: «psi отсутствует, phi нативный (ветер и океан)», «ocean.zeta_tau отсутствует (нет нулевой заглушки)», «field wind.psi_annual: ValueError на mesh-источнике (R-1, нет подмены phi)», «unavailable_fields(all) = psi/zetaTau (mesh, R-1); export пропускает их».

### Блокер 2 (V03 строка 2): climate-points.json

- `polygons.py` `write_climate_polygons_mesh` (polygons.py:598-619) пишет обязательный `maps/climate/climate-points.json` в grid-форме (`_mesh_points_grid_doc`, polygons.py:481-529): schema `planet.climate-points/1`, grid `nx/ny/lonMin/latMax/lonStep/latStep`, row0 — север, lon wrap, legend, koppen/biome_id/is_water; значения — nearest-center проекция из Mesh.
- mesh-форма только опциональный отдельный файл `maps/climate/climate-points-mesh.json` (`write_climate_points_mesh`, polygons.py:462-478).
- `point.py` читает обе формы (schema-проверка `planet.climate-points/1`; mesh — `grid.mode="mesh"`, lookup через `cell_index`/centers; grid — row/col).
- Контракт: §5 grid-форма обязательная, §5.2 mesh-форма — отдельный опциональный файл.
- Тесты: «climate-points (обязательный): grid-форма planet.climate-points/1», «опциональный climate-points-mesh.json: mesh-форма + cell_index», «grid-путь: climate-points.json — сеточная (grid) форма (nx/ny), а не mesh».

### Блокер 3 (V03 строка 3): противорождение note/unsupported

- Функциональный `diagnostics.compat` приведён к единому виду (см. блокер 1): `unsupported`/`native`/`nativeProvenance`, note «R-1: mesh-native phi (Helmholtz potential, solver=helmholtz-phi); psi/zetaTau not computed on mesh and not aliased — psi_annual/zetaTau_annual absent (null+provenance) in field/1 for mesh source».
- Но противорождение сохранено в тексте (см. блоки).

## Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1091-1097` (docstring `mesh_map_report`, mesh_view) | docstring говорит: «`climate-points.json` в mesh-форме» | По контракту §5 обязательная `climate-points.json` — grid-форма; mesh-форма — только отдельный опциональный файл `maps/climate/climate-points-mesh.json` (polygons.py:598-619, contracts §5/§5.2) | В тексте mesh_view: climate-points.json — grid-форма (planet.climate-points/1); mesh-форма — `climate-points-mesh.json` |
| `tools/planet-gen/planetgen/climate/polygons.py:16` (модульный docstring) | «`climate-points.json` — таблица `planet.climate-points/1` в mesh-форме» | Тот же конфликт с контрактом §5/§5.2 | Указать: обязательный climate-points.json — grid-форма; mesh-форма — отдельный файл |
| `tools/planet-gen/planetgen/climate/polygons.py:409` (docstring `mesh_points_doc`) | «Таблица `planet.climate-points/1` в mesh-форме» | Тот же конфликт | Переформулировать как описание опциональной mesh-формы файла `climate-points-mesh.json` |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1106-1111` (docstring `mesh_map_report`) | «wind.py и ocean.py отдают `psi = phi`»; «`diagnostics.compat` — `{"unsupported": [...], "helmholtzPhi": [...]}`» | По коду mesh-выходы `wind.py`/`ocean.py` не содержат ключ `psi`; фактический compat — `{"unsupported": ["wind.psi", "ocean.psi", "ocean.zetaTau"], "native": ["wind.phi", "ocean.phi"], "nativeProvenance": {"solver": "helmholtz-phi", "field": "phi"}}` (mesh_pipeline.py:1032-1039) | Обновить: psi отсутствует на меше; нативный `phi`; provenance `helmholtz-phi`/`phi` |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1154-1155` (комментарий) | «ключ `psi` приходит из mesh-выхода» | Ключа `psi` в mesh-выходах нет (проверено по `wind.py:_mesh_wind_core`, `ocean.py:_mesh_ocean_core`) | Удалить/поправить комментарий |
| `tools/planet-gen/planetgen/field_export.py:462-464` и `:485-487` | Комментарии: «`psi` — нативный ключ выхода WIND/OCEAN (на меше = потенциал Гельмгольца `phi`)» | По R-1 на mesh psi нет; нативный потенциал — `phi`; для mesh-источника `wind.psi_annual`/`currents.psi_annual`/`currents.zetaTau_annual` недоступны (null+provenance) | Для grid-источника этот комментарий остаётся верным; для mesh-источника — указать, что psi отсутствует и поля недоступны |
| `docs/contracts/climate-map-format.md:331` (вопрос Q-T12-2) | «семантика `psi` на меше (`psi = phi`)» | Решение R-1: psi НЕ подменяется phi; `psi_annual`/`zetaTau_annual` отсутствуют (null+provenance); `phi` — нативный с provenance `helmholtz-phi` (contracts §8, mesh_pipeline.py compat) | Отметить, что Q-T12-2 решён противоположно: psi ≠ phi |
| `docs/contracts/climate-map-format.md:346` (§9 «Проверено») | «`wind.py`/`ocean.py` (`psi = phi`)» | По коду в mesh-выходах нет ключа `psi` (wind.py, ocean.py) | Заменить на: «`wind.py`/`ocean.py` (нативный потенциал Гельмгольца `phi`, solver=helmholtz-phi; psi/zetaTau отсутствуют на меше) |
| `docs/plans/polygonal-climate-transition-plan.md:202`, `:216` | Журнал §8 фиксирует «psi=phi как алиас»; контракт §9 (climate-map-format.md:331, :346) тоже фиксирует `psi = phi` | План и контракт противоречат решению R-1 (psi ≠ phi; нативный `phi` с provenance `solver=helmholtz-phi`, `field=phi`) | Обновить план и контракт с решением R-1 (d) |

## Отложенные (нб) замечания — V01/V02/Q-T12

| Ид | Тема | Место | Комментарий |
|---|---|---|---|
| V01-2 | `Mesh.save_fields` не проверяет длину массива против `mesh.nCells` | `tools/planet-gen/planetgen/climate/mesh.py` (`save_fields`) | deferred (non-blocking) |
| V01-3/4 | Расхождения чисел/фактов в `docs/contracts/climate-mesh-contract.md`: Q-MESH-02 (адаптивный mesh > 2 s), Q-MESH-03 (cell_index 92.7 µs против заявленного 95–120 µs), edge-weight формула | `docs/contracts/climate-mesh-contract.md` | deferred (doc-only) |
| V01 | Тест `test_climate_solver.py`: заявлено `tor rel L2 CG vs FFT 5.9e-11` (план §8), в тесте порог `err <= 1e-8` | `tools/planet-gen/tests/test_climate_solver.py` | deferred (требует замера) |
| V01 | `mesh_strategy_spike.py` не воспроизводим (scipy отсутствует) | `tools/planet-gen/spikes/mesh_strategy_spike.py` | deferred (требует среды с scipy) |
| V01 | Требования «surface Дейкстра/поправки» и «потенциал Гельмгольца» отсутствуют в коде (часть уточнена) | `tools/planet-gen/planetgen/climate/` | deferred (требует постановки) |
| V02-1 | LS roundtrip `velocity` ↔ `flux` ~1.1% не воспроизводится | `tools/planet-gen/planetgen/climate/solver.py`, `tests/test_climate_solver.py` | deferred (needs repro run) |
| V02-2 | Размер `flux_month` (~11.8 MB при дефолте freq=64) — documented (non-blocking) | `tools/planet-gen/planetgen/climate/moisture.py` | documented (non-blocking) |
| V02-3 | `terrain_flow` не портирован на mesh-режимы ветра/океана | `tools/planet-gen/planetgen/climate/wind.py:434`, `mesh_pipeline.py` | deferred (scope/physics) |
| V02-4 | Якоби=3000 в растровой ссылке океана (30 итераций не сходятся) | `tools/planet-gen/tests/test_climate_ocean.py` | deferred (caveat) |
| Q-T12-1 | Объём mesh-формы `climate-points` (≈28,6 МБ на freq=64 с `cells`) | `docs/contracts/climate-map-format.md` §5.2 | deferred (нужен compact-вариант/бинарный индекс) |
| Q-T12-2 | Семантика psi — решена по R-1 (psi ≠ phi; `psi_annual`/`zetaTau_annual` отсутствуют (null+provenance)) | `docs/contracts/climate-map-format.md:331` | resolved by R-1 (текст §9 контракта требует поправки; см. блок «Блокирующие замечания») |
| Q-T12-3 | Растворять ли внутренние границы ячеек в регионах — не выбрана | `docs/contracts/climate-map-format.md` §8 | deferred (не выбрана) |
| Q-T12-4 | Ключ `mesh` в кэше 1° — опциональный | `tools/planet-gen/planetgen/climate/weather.py` | deferred (опциональный по T09) |

## Тесты (реальный прогон)

Команды: `cd tools/planet-gen && python tests/test_climate_pipeline_mesh.py`,
`cd tools/planet-gen && python tests/test_climate_outputs_mesh.py`.
Запущены только два целевых теста; полный `run_tests.py` и тяжёлый `CLIMATE_INTEGRATION_FULL` не запускались. Оба теста < 90 s (остановка не требовалась).

| Тест | rc | ok | fail | skip | Энтро | Примечание |
|---|---:|---:|---:|---:|---:|---|
| `tests/test_climate_pipeline_mesh.py` | 0 | 41 | 0 | 1 | 15.71 s | 1 skip (тяжёлый CLI generate: `CLIMATE_MESH_CLI_FULL=1` не задан) |
| `tests/test_climate_outputs_mesh.py` | 0 | 52 | 0 | 0 | 57.31 s | — |

Первый итог: «Итог: все прошло (15.71 с)»; второй итог: «Итог: все прошло (57.31 с)».

## Приложение: сводка по проверенным фактам

- Меш-выходы ветра/океана polygon-режима не содержат ключей `psi`/`zeta_tau`; нативный потенциал — `phi` (provenance `solver=helmholtz-phi`, `field=phi`).
- `wind.psi_annual`, `currents.psi_annual`, `currents.zetaTau_annual` для mesh-источника недоступны: пропуск через `unavailable_fields`/skip в экспорте, `ValueError` при прямом `build_field_document`, фиксация в `report.fieldsSkipped`/`report.fieldsSkippedReasons`; нулевых заглушек нет; export не падает (все остальные документы собираются).
- `maps/climate/climate-points.json` — grid-форма `planet.climate-points/1`; mesh-форма — только `maps/climate/climate-points-mesh.json`.
- CLI/report: `climatePoints="grid"`, `pointsLookup="nearest-center"`, `optionalMeshPoints="maps/climate/climate-points-mesh.json"` (cli.py:1006-1008).

## От кого адресована доработка

Блокирующие замечания — исполнителю F01 (ветка fixer1) и владельцу (контракт `docs/contracts/climate-map-format.md`, тексты кодов `mesh_pipeline.py`, `polygons.py`, `field_export.py`). Не выставлен `approved`; отчёт не подписан владельцем.
