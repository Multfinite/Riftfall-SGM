# План: Drainage follow-up 2

Геометрия русел, lake/ocean бюджет, precip/evap в routing [Г]

## 0. Вводные

- Плагин: tools/world-sim/plugins/hydrology_drainage_routing.py v0.3.0 (D8+priority-flood, runoff из water-budget, basin graph, ocean/lake inflow скаляры и per-object water_body_inflow) [И].
- Нет: reach-геометрии (width/depth/catchment), per-lake water bodies по объектам, precip/evap/infil в routing meta, catchment объектов [В].

## 1. Цель

Объектные русла с площадью водосбора и локальным бюджетом precip/evap/runoff/infil; связь с lake/ocean объектами; сохранить compat scalar/grid выходы. Границы: нет гидравлики/Manning и седимента; нет GEN-изменений; нет смены канон. форматов state/budget; только diagnostic таблицы и ctx.fluxes [Г].

## 2. Дизайн

1. **Catchment graph:** из downstream[] и basin_grid — для каждого bid: cells, outlet, sink, аккум. m3/day, mouth_cells.
2. **Reach objects:** сегменты river_network получают reach_id, catchment_area_m2 (upstream reverse graph * cell_area), width_m/depth_m proxy (w~Q^0.5, d~Q^0.4, clamp), velocity proxy, path_cells_ij/path_length_m; отдельная таблица diagnostic.hydrosphere.river_reaches [Г].
3. **Water bodies:** diagnostic.hydrosphere.water_bodies: ocean (inlet_cells_count) + per-lake CC/lake_id inflow. Сумма per-lake == lake_inflow.
4. **Routing budget meta:** в drainage_routing.data — precip/evap/infil mean, routing_total, ocean/lake inflow, land_sink, closure residual (ocean+lake+land - total).

Новые diagnostic: hydrosphere.river_reaches (table), hydrosphere.catchments (table), hydrosphere.water_bodies (table). Существующие ключи без поломки.

## 3. Задачи

| ID | Что | Критерий |
|---|---|---|
| D2.1 | План | Этот файл |
| D2.2 | Catchments | diagnostic.catchments соответствует basin_count |
| D2.3 | Reaches геометрия | сегменты имеют reach_id, catchment_area_m2, width>0, depth>0, path |
| D2.4 | Water bodies (per-lake/ocean) | сумма per-lake == lake_inflow |
| D2.5 | Budget meta (precip/evap/infil, residual, land sink) | ключи есть, residual учитывает land |
| D2.6 | Тесты | test_drainage_routing зелон |
| D2.7 | Contract sync | docs упоминают новые диагностические поля |

## 4. Проверка

- python tools/world-sim/tests/test_drainage_routing.py
- python tools/world-sim/tests/test_geo_e2e_plate_history.py, test_seismic_and_resources_plugins.py
