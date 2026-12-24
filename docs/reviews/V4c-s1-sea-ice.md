# V4c-s1 — реальный vector sea-ice (оркестрация V3b-5d hooks)

**Слот:** exec-s1 (Executor | Executor), команда polygonal-climate.  
**Модель:** commandcode/beam-contributor:free (исполнитель); независимое ревью — flint-v1.1:free (HYAI-MOD-20).  
**Ветка:** main (после legacy purge b1e9fad+ce58d03+8e20e5e). Коммит не делался (коммитит лид).

## 1. Найденные hooks (domain_ocean / climate.ice)

- `tools/planet-gen/planetgen/vector_regions/domain_ocean.py:41-43` — импорты `climate.ocean`, `climate.ice`, `SeaIceConfig`.
- `domain_ocean.py:578-590` — `sea_ice_fields_domains(graph, t_month=None, t_sfc=None, is_water=None, cfg=None, params=None, month_days=None, adjacency=None)` — обёртка над `climate.ice.sea_ice_fields` (реальная физика, не заглушка).
- `domain_ocean.py:609-622` — `flow_mask(...)` / `ice_mask` / `sea_ice_mask` (passable mask).
- `domain_ocean.py:632-645` — `ice_bridge_mask_domains(...)` (fast-ice bridge).
- `domain_ocean.py:653-665` — `ice_fraction_domains(...)` / `sea_ice_fraction` → `res["ice_fraction_annual"]` и месячные.
- `tools/planet-gen/planetgen/climate/ice.py:326-412` — `sea_ice_fields(...)` реально считает месячную/годовую фракцию, толщину, bridge/flow masks от `t_month` и `is_water`. Заглушка только при `cfg.enabled=False` (честные нули).

Вывод: hooks — реальная модель (case **a**), новой термодинамики не требуется.

## 2. Что подключено

### Оркестрация (vector_pipeline.py)
- После Stage 6 (ocean) добавлен Stage 6b: вызов `domain_ocean.sea_ice_fields_domains(graph, t_month=None, t_sfc=temp_dom, is_water=is_water, cfg=None, params=None)`.
- Результат сохранён в `stages["sea_ice"]`, top-level `result["sea_ice"]`, `diagnostics["sea_ice"]`.
- `fields["sea_ice_fraction"]` = `ice_fraction_annual` (форма `n_domains`), либо нули при отсутствии hook.

### Проекция (vector_cli.py)
- `vector_result_to_cli_climate` извлекает domain-level sea-ice результат (из `vector_result["sea_ice"]` или `stages["sea_ice"]`).
- Проецирует годовые массивы `(N,)` и месячные `(12,N)` на сетку `(ny,nx)` тем же nearest-domain helper.
- Заполняет `climate["ice"]` (top-level) и `climate["climate"]["ice"]` реальным ice-блоком (`ice_fraction`, `ice_fraction_annual`, `ice_thickness_m`, `ice_thickness_annual`, `fast_ice_mask`, `ice_bridge_mask`, `ice_bridge_mask_annual`, `flow_mask_month`, `flow_mask_annual`) при наличии `ice_fraction_annual`; иначе `None` (честно).

### state_export.py
- Без изменений формулы/proxy: уже потребляет `climate["ice"].ice_fraction_annual` → `cryosphere.sea_ice_fraction` с `proxy=False`; при отсутствии — температурный proxy `np.where(water>0, clip((-2-t)/10),0)` с `proxy=True`, либо пустой слой. Теперь реальный source приходит из vector CLI.

### field_export.py
- Без изменений кода: `_is_unavailable` уже корректно помечает ice-поля unavailable при отсутствии `climate["ice"]`/`None`. При подключённом реальном льде (top-level `climate["ice"]`) поля становятся available.

## 3. Proxy metadata до/после

- До: `climate["ice"] = None` → state_export `sea_ice_proxy=True` (temperature proxy `(-2-t)/10`), field_export ice-поля unavailable.
- После: `climate["ice"]` = реальный block → `sea_ice_proxy=False`, `cryosphere.sea_ice_fraction` из `ice_fraction_annual` (значения `[0,1]`), ice-поля field_export available. При отсутствии реального льда (hook не дал annual) — честно `None`/proxy/unavailable.

## 4. Изменённые файлы

- `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` — Stage 6b sea-ice, fields/stages/diagnostics/top-level.
- `tools/planet-gen/planetgen/vector_regions/vector_cli.py` — проекция sea-ice, `climate["ice"]`/`climate["climate"]["ice"]`.
- `tools/planet-gen/tests/test_vector_pipeline.py` — ожидаемый набор stages (+`sea_ice`).

## 5. Команды и RC тестов (foreground)

- `tests/test_vector_pipeline.py` — RC=0 (4 tests).
- `tests/test_cli_vector_engine.py` — RC=0.
- `tests/test_state_export_ice.py` — RC=0.
- `tests/test_field_export_ice.py` — RC=0.
- `tests/test_vector_climate_export.py` — RC=0.
- `tools/world-sim/tests/test_plan_export_contract.py` — RC=0.
- `tools/world-sim/tests/test_map_l1_l3.py` — RC=0.
- `tools/world-sim/tests/test_real_climate_gen_to_sim_e2e.py` — RC=0.

## 6. Deferred / решение владельца

Новая термодинамика не добавлялась. `climate/ice.py` и `climate/ocean.py` не менялись. Если потребуется месячный океан, учитывающий `flow_mask_month`/`ice_fraction_month` (сейчас ocean считается один раз), это отдельная физическая фича (см. V06 M3) — решение владельца. Внешний мод Riftfall-Topology-Planet и Java не правились. Коммит не выполнялся.