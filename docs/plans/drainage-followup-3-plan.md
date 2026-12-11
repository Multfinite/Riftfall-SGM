# План: Drainage follow-up 3 (все реки как объекты)

## Что есть сейчас (follow-up 2)

- Топ-64 сегментов из river-клеток/всех клеток по убыванию accum; для каждого — reach proxy (width/depth эмпирика Q^0.5/Q^0.4 [Г], velocity proxy, catchment из reverse graph, path до sink при обрыве >255 клеток).
- Catchments по basin_id (cells/area/outlet/sink/mouth, accum). Water bodies: ocean inlet count + per-lake inflow по CC/lake_id (без volume/level/outlet).
- Routing budget global: precip/evap/infil mean (часто evap=null без grid), routing_total, ocean+lake+land=total, closure residual.

## Что будет (follow-up 3)

1. **Все реки:** каждый river-клеточный сегмент сети как объект (не топ-64). Лимит только как предохранитель `max_river_reaches` (по умолчанию без сокращения при малом grid, при большом grid — cap с diagnostic note). Связи upstream/downstream по downstream[] (mouth = sink cell), Strahler order по слияниям притоков.
2. **Параметризуемая геометрия:** width/depth/velocity — параметры плагина (коэффициенты, clamp), а не литералы в коде. Формулы proxy остаются [Г], но настраиваются.
3. **Озёра-объекты:** per lake: area_m2, volume_m3 proxy (area * depth_proxy), level_m proxy (max elev lake cells / spill), outlet (downstream mouth), inflow (как сейчас).
4. **Связи бассейнов:** upstream_basins по mouth-переходам (cell A basin X -> cell B basin Y); per-catchment бюджет (precip*area, runoff_m3_day, infil_m3_day, residual). 
5. **Evap:** при отсутствии grid — proxy из surface_temp_c/cloud_fraction (или null если temp нет).
6. **Fluxes:** river discharge mean/max, catchment precip sum.

Совместимость: scalar/grid поля и keys follow-up 2 сохранены; river_network получает reach_id на сегментах, river_reaches полнее.

## Задачи

| ID | Что | Критерий |
|---|---|---|
| D3.1 | План (этот файл) | существует |
| D3.2 | Все реки: Strahler order, связи, cap param | каждый сегмент имеет order, upstream/downstream mouth; cap > default покрывает сеть |
| D3.3 | Параметризуемая width/depth | параметры в ctx.params, clamp работает |
| D3.4 | Lake objects volume/level/outlet | lake записи с volume>0, level, outlet |
| D3.5 | Basin graph + per-catchment budget | upstream_basins или пустой список обоснованно |
| D3.6 | Evap proxy fallback | evap не null при temp grid |
| D3.7 | Тесты | test_drainage зелон (все реки, lake, budget) |
| D3.8 | Contract sync | docs/plans + краткая нота в geology contract |

## Опциональные TODO (не в объёме follow-up 3)

- TODO-OPT-1: Non-hydrostatic CFD/горноволновой решатель вместо proxy blocking + GWD. Опция; делать только по отдельному решению владельца [А].
- TODO-OPT-2: Калибровка width/depth/volume proxy по реальным данным или переход на гидравлику (Manning). Опция; делать только по отдельному решению владельца [А].
