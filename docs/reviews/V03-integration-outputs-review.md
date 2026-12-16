# Отчёт V03: ревью волны «интеграция и выходы» (задачи T11–T12)

Волна: V03. Задачи: T11 (`tools/planet-gen/planetgen/climate/mesh_pipeline.py`,
`pipeline.py`, `cli.py`, `tests/test_climate_pipeline_mesh.py`) и T12
(`tools/planet-gen/planetgen/climate/polygons.py`, `point.py`, нативные
выходы `mesh_pipeline`, `state_export.py`, `field_export.py`,
`cache_store.py`, `docs/contracts/climate-map-format.md` v0.2,
`tests/test_climate_outputs_mesh.py`).

Контракты: `docs/contracts/climate-mesh-contract.md`,
`docs/contracts/climate-map-format.md` (v0.2), план/карта
`docs/plans/polygonal-climate-transition-plan.md`, `docs/plans/polygonal-climate-transition-map.md`.
Модель ревьюера: Flint 1.1 (free) — отличается от моделей исполнителей (deepseek).

Ограничения ревью: запущены только два целевых теста (`tests/test_climate_pipeline_mesh.py`,
`tests/test_climate_outputs_mesh.py`); полный `run_tests.py` и тяжёлый
`CLIMATE_INTEGRATION_FULL` не запускались. Тест длиннее 90 с — стоп (не
требовался: 11,6 с и 41,0 с).

## Вердикт

`fail` — есть блокирующие замечания (решение КУО R-1 о семантике `psi`/`zetaTau`
и форме `climate-points.json`).

## Замечания

| Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- |
| `tools/planet-gen/planetgen/climate/wind.py:716`, `tools/planet-gen/planetgen/climate/ocean.py:1360` (`"psi": phi`), `tools/planet-gen/planetgen/field_export.py:462-492`, `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1027-1036`, `docs/contracts/climate-map-format.md:288-298`, `tools/planet-gen/tests/test_climate_outputs_mesh.py:166-193`, `555-580` | На полигональном мешах `psi` подменяется потенциалом Гельмгольца `phi` (алиас), а `wind.psi_annual`/`currents.psi_annual` экспортируются из этих фейковых значений; `currents.zetaTau_annual` — жёсткая ошибка (`ValueError`) вместо null с provenance. | Решение КУО R-1: polygon-режим НЕ должен фальсифицировать `psi`/`zetaTau` алиасом `phi`; `phi` остаётся нативным (provenance `helmholtz-phi`), а ключи `psi_annual`/`zetaTau_annual` должны быть `null` с provenance. Тесты и контракт v0.2 закодировали алиас (`psi == phi`, `unsupported` включает psi, zetaTau — `ValueError`). | Убрать `"psi": phi` из mesh-выходов `wind.py`/`ocean.py`; в `field_export` для mesh-источника `wind.psi_annual`/`currents.psi_annual`/`currents.zetaTau_annual` должны даваться null с provenance (не из `phi`, не `ValueError`); обновить `diagnostics.compat`, контракт §8 и тесты. |
| `tools/planet-gen/planetgen/climate/polygons.py:408-460` (`mesh_points_doc`), `tools/planet-gen/planetgen/climate/polygons.py:462-474` (`write_climate_points_mesh`), `docs/contracts/climate-map-format.md:199-240`, `tools/planet-gen/tests/test_climate_outputs_mesh.py:395-405` | `climate-points.json` в polygon-режиме записан в mesh-форме (`grid.mode="mesh"`, массивы длины N, ключ `cells` с полигонами ячеек). По решению КУО (проверка «climate-points.json = planet.climate-points/1 без изменений схемы (1440×720, row0 север, lon wrap, koppen/biome_id/is_water)») артефакт должен остаться прежней grid-формой; поддержка `cell_index` — дополнительно для CLI. | Т12 изменил форму обязательного артефакта `maps/climate/climate-points.json`; тесты фиксируют mesh-форму (`grid.mode=="mesh"`, `len(cells)==n`). | Вернуть запись climate-points.json в grid-форме (как в grid-режиме); cell_index в точке — через CLI/дополнительный индекс, не через замену схемы таблицы. |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1027-1036`, `docs/contracts/climate-map-format.md:288-290` | Note: «psi/zeta_tau отсутствуют на меше», но `unsupported` включает `wind.psi`/`ocean.psi`, а сами ключи `psi` присутствуют со значением `phi`. Контракт оставляет `"note": "…"`. | Внутреннее противоречие: ключи `psi` есть (как alias `phi`), а их называют отсутствующими; `zeta_tau` действительно отсутствует. | Переформулировать note и/или `unsupported` так, чтобы смысл совпадал с фактическим состоянием (zeta_tau отсутствует; psi — alias phi либо отсутствует вовсе по R-1). |

Блокирующие замечания: строки 1 и 2. Строки 3 — major. Строка 4 — minor (входит в строку 1).

## Проверки контракта и реализации (выполнено)

T11 (проверено по коду и тестам):
- Все 9 стадий на Mesh: INSOLATION, ALBEDO (+внутренние `albedo_ebalance`, `moisture_prepass`), ENERGY_BALANCE, SURFACE_CORRECTIONS, WIND, MOISTURE, OCEAN, CLASSIFY, WEATHER; выход — поля `(N,)`/`(12,N)`/`(E,)`.
- Прямой API `run_pipeline` default `mesh_mode="grid"` (`pipeline.py:213`); CLI default `--climate-mesh polygon` (`cli.py:1392`).
- Q-T08-1: дефолт `refine_levels=0` (`mesh_pipeline.py:175`, `levels_source="default-uniform-budget"`); адаптив только при `mesh_refine_levels>0` (`:187`).
- Чекпоинты/резюм: stage-артефакты `climate.<stage>.result`, субчекпоинты (`albedo_ebalance`, `moisture_prepass`, energy-balance `t_hat`), resume бит-в-битово.
- Адаптер T11 `mesh_grid_compat` удалён (вхождений только в комментариях).
- `flux`/`flux_month` передаются из WIND в MOISTURE; `build_weather_model_mesh`/`weather_fields_mesh` для WEATHER; бюджеты зафиксированы (`budget_block.qT08_1`).

T12 (проверено по коду и тестам):
- Регионы из `regions.build_regions`: геометрия = конкатенация `Cell.polygon` ячеек региона (внутренние границы не растворяются), одна фича на код, вода исключена; полигоны — MultiPolygon, координаты зажимлены/округлены до 4 знаков в `_feature`.
- `precipitation-annual`: полосы по `_precip_band_step` (шаг `max(50, round(span/8/50)*50)`, сжатие при `span < step`), геометрия — регионы ячеек полос, вода исключена.
- `temperature-annual.geojson` — глобальный канон 72×37 SW-0034 (заполнение из `report_view` через nearest-center на сетку источника, затем билинейно в узлы канона).
- Состояние: `state.t000000.json` с сеткой nx×ny и `grid.mesh` (mode/schema/nCells/nEdges/freq/refineLevels/projection); `cache.pkl`: `climate` (1° превью), `climate_full` (report_view), `climate_mesh` (сырой mesh-выход); `--export-only` из polygon-кэша даёт те же поля/state.
- `field_export`: `currents.zetaTau_annual` недоступен для mesh (registry не изменён, `ValueError`, `fieldsSkipped`); psi-поля — в порядке текущего (неверного) поведения, см. строки 1.
- CLI `--climate-mesh` (polygon|grid), point-запросы (`cell_index`/nearest-center), полюса ±90 и шов ±180.

## Тесты (реальный прогон)

Команды: `cd tools/planet-gen && python tests/test_climate_pipeline_mesh.py`,
`cd tools/planet-gen && python tests/test_climate_outputs_mesh.py`.

| Тест | rc | [ok] | [fail] | Элонг | Примечание |
| --- | --- | --- | --- | --- | --- |
| `tests/test_climate_pipeline_mesh.py` | 0 | 41 | 0 | 11,6 s | 1 [skip] (CLI generate: CLIMATE_MESH_CLI_FULL=1, защита окружения) |
| `tests/test_climate_outputs_mesh.py` | 0 | 52 | 0 | 41,0 s | — |

Оба меньше 90 s (остановка не требовалась). Детерминизм (повторные прогон-ы байт-в-байт на слоях) подтверждён тестами.

## Решения/расхождения с КВУ (R-1)

КВУ (решение R-1) требует: polygon-режим не должен фальсифицировать `psi`/`zetaTau` алиасом `phi`; `phi` — нативный (provenance `helmholtz-phi`); ключи `psi_annual`/`zetaTau_annual` = null с provenance; `climate-points.json` — прежняя grid-форма. T12 (exec-b3) реализовал `psi = phi` (wind.py:716, ocean.py:1360), экспорт `psi_annual` из `phi` (field_export.py:462-492), жёсткую ошибку для `zetaTau_annual`, а `climate-points.json` записал в mesh-форме. Это зафиксировано как блокирующие замечания.

## Риски и открытые вопросы

- Q-T12-1 (объём mesh-формы climate-points; по решению КВУ форма не меняется — вопрос сохраняется для compact-варианта/индекса).
- Q-T12-2 (семантика psi; по R-1: psi_annual/zetaTau_annual = null с provenance, phi — нативный).
- Q-T12-3 (развязка внутренних границ ячеек в регионах — не выбрана, сохранены).
- Q-T12-4 (ключ `mesh` в кэше 1°).
- Q-T08-1 (дефолт uniform budget; адаптив дороже бюджета), Q-MESH-02/Q-MESH-03 (время/производительность меша и cell_index).

## Не проверено (в рамках ограничения)

Полный `run_tests.py`; тяжёлый `CLIMATE_INTEGRATION_FULL`; тесты
`test_climate_polygons.py`, `test_climate_integration.py`, `test_state_export.py`,
`test_field_export.py`; отчёт V02 в репозитории отсутствует.

## От кого адресована доработка

Блокирующие замечания — исполнителю F01 и владельцу (контракт `climate-map-format.md`, тесты T12, wind/ocean/field_export). Не выставлен `approved`; отчёт не подписан владельцем.
