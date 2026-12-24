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

## V4c-s1-R1 review (независимая проверка f836583)

Verdict: **доработать** (fail).

### Blockers

| Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- |
| tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:544-552 (vector_cli.py:98-132; state_export.py:805-816; field_export.py:1021-1030) | В малом прогоне без холодных доменов (SST > freeze_temp_c = -1.9 °C) hook выдаёт `ice_fraction_annual` из нулей; код всё равно сохраняет sea_ice_result, строит zero ice block и выставляет proxy=false | Тестовый прогон (seed=42, h/w из test_vector_pipeline): temp min/max ≈ -0.019/-0.0149 °C, все домены тёплые → `ice_fraction_annual` все нули (shape (n,)); vector_result_to_cli_climate строит zero-блок (`climate["ice"]` ≠ None); state_export с этим блоком даёт `cryosphere.sea_ice_fraction` zeros с `proxy=False`, baseline без ice — `proxy=True` (проверено: A: proxy False, all zero; B: proxy True); field_export помечает ice-поля available | Treat missing annual or all-zero `ice_fraction_annual` as no ice: sea_ice_result = None + diag fallback `no_sea_ice` (vector_pipeline.py:544-552), `climate["ice"] = None` (vector_cli.py:98-132); state_export остаётся на temperature proxy (proxy=True), field_export ice unavailable. |

### Minors

| Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- |
| tools/planet-gen/planetgen/vector_pipeline.py:544-552 | Отсутствует shape-валидация `ice_fraction_annual` (size != n) | при mismatch diag reports enabled with stats of wrong-size array; fields.sea_ice_fraction молча zeros (vector_pipeline.py:791-796) | проверять size == n; иначе честный error/fallback |
| tools/planet-gen/planetgen/vector_pipeline.py:553-554 | При dict без ice_fraction_annual sea_ice_result не сбрасывается в None | требование: при отсутствии annual — sea_ice=None, fallback no_sea_ice | sea_ice_result = None + diag fallback |
| tools/planet-gen/planetgen/vector_cli.py:101-102 | `_proj1` молча resize-ит массивы не длиной n_dom (через proj, vector_cli.py:36-44) | искажение без ошибки | проверять длину arr == n_dom |
| tools/planet-gen/planetgen/vector_cli.py:104-109 | `_proj12` молча отбрасывает monthly-массивы с неверной формой (returns None) | частичная проекция без сигнала | проверять форму (12, n_dom), иначе error |

### Verified
- Stage 6b реально вызывает domain_ocean.sea_ice_fields_domains (vector_pipeline.py:536-543) → обёртка над climate.ice.sea_ice_fields (domain_ocean.py:578-589, ice.py:326-412); новых термодинамик нет.
- Холодный сценарий (один water-домен при SST=-5.0 °C, freeze_temp_c=-1.9): ice_fraction_annual max 0.964, thickness 1.797 m; через vector_cli ice block: ice_fraction ∈ [0,1], thickness ≥ 0, masks ∈ {0,1}, monthly (12,ny,nx), annual (ny,nx); climate["climate"]["ice"] совпадает с climate["ice"].
- Дефолтный прогон: все SST > -1.9 → ice все нули (физически верно), но код всё равно строит zero ice block и state_export показывает proxy=False (вместо baseline proxy=True) — это и есть blocker.
- Дифф ограничен: только vector_regions/vector_pipeline.py (Stage 6b), vector_regions/vector_cli.py (проекция + climate ice block), tests/test_vector_pipeline.py (stage set +sea_ice), отчёт. domain_ocean.py, climate/ice.py, climate/ocean.py, state_export.py, field_export.py не менялись.
- Тесты (foreground, W:\Python\Python311, PYTHONIOENCODING=utf-8): tests/test_vector_pipeline.py (4) RC=0; tests/test_state_export_ice.py — все ok; tests/test_field_export_ice.py — все passed; tests/test_vector_climate_export.py — ALL VEC-V3b-4 TESTS OK; tools/world-sim tests/test_plan_export_contract.py, test_map_l1_l3.py, test_real_climate_gen_to_sim_e2e.py — rc=0.

## V4c-s1-R1R review (подтверждение 2b13641)

Verdict: **принято** (pass).

Строка: V4c-s1 real vector sea-ice + F1 ACCEPTED (existing V3b-5d hooks orchestrated with honest no-ice normalization; monthly/flow-coupled ice deferred).

### Blockers

Нет.

### Minors (не блокирующие)

- tools/planet-gen/planetgen/vector_cli.py:101-106 — non-gate annual ключи (ice_thickness_annual, ice_bridge_mask_annual, flow_mask_annual) с длиной != n_dom молча отбрасываются (`_proj1` возвращает None, ключ не попадает в ice_block), при этом валидный ice_fraction_annual оставляет блок частичным. Требование R1R задаёт поведение только для ice_fraction_annual (invalid annual -> ice_block=None целиком) и monthly (bad skipped, валидный annual/thickness сохраняются); для остальных annual не специфицировано.
- tools/planet-gen/planetgen/vector_pipeline.py:567 — edge n_domains == 0: `np.max` на пустом `_check` упадёт, исключение перехватится, diag станет error. Не воспроизводимо в реальных прогонах (n_domains >= 1).

### Verified

- Stage 6b нормализация (vector_pipeline.py:540-600): отсутствие annual / size != n_domains / non-finite / all-zero по water-доменам (eps 1e-9) нормализуются в sea_ice_result=None; diag: fallback `no_sea_ice` (note `no ice_fraction_annual`), `shape_mismatch` (+ `ice_fraction_annual_size`), `non_finite` (note `ice_fraction_annual_non_finite`), `all_zero` (+ stats min/max/mean). stages['sea_ice'] и diagnostics['sea_ice'] ключ сохранён (None/diag); result['sea_ice']=None; fields['sea_ice_fraction'] остаётся placeholder zeros.
- vector_cli (vector_cli.py:101-151): invalid annual (missing/wrong len) -> ice_block=None, climate['ice']=None, climate.climate.ice=None; _proj1 строг (длина != n_dom -> None, без resize/truncation); _proj12 принимает (12,n_dom) и однозначный (n_dom,12) (n_dom != 12), иначе None; битый monthly пропускается, валидный annual/thickness сохраняются.
- Прогон тёплого сценария (дефолтный, все SST > freeze_temp_c=-1.9): climate['ice'] None, state_export на temperature proxy (proxy=True), bridge отсутствует.
- Прогон холодного сценария (один water-доман SST=-5.0): реальный ice block (ice_fraction_annual shape (ny,nx), значения в [0,1] с nonzero; monthly (12,ny,nx); thickness >= 0), state_export proxy=False.
- Тесты (foreground, W:\Python\Python311, PYTHONIOENCODING=utf-8): test_sea_ice_normalization.py (RC=0; all-zero -> None + proxy=true/no bridge; nonzero -> ice block + proxy=false; bad monthly skipped, annual kept; cli wrong annual len -> ice None), test_vector_pipeline.py (4) RC=0, test_state_export_ice.py, test_field_export_ice.py, test_vector_climate_export.py, test_cli_vector_engine.py — RC=0; world-sim test_plan_export_contract.py, test_map_l1_l3.py — rc=0.
- Дополнительно независимый зонд (probe_r1r_e2e.py) подтвердил pipeline-у: wrong-shape annual -> diag shape_mismatch + sea_ice None; non-finite (NaN) -> diag non_finite + sea_ice None; dict без ice_fraction_annual -> diag note no ice_fraction_annual + sea_ice None; _proj12: (n_dom,12) принят (проецируется в (12,ny,nx)), (11,n_dom) пропускается.
- Скоуп: изменены только vector_regions/vector_pipeline.py, vector_regions/vector_cli.py, tests/test_sea_ice_normalization.py, отчёты (docs/reviews/V4c-s1-F1-fixes.md, docs/reviews/V4c-s1-sea-ice.md). domain_ocean.py, climate/ice.py, climate/ocean.py, state_export.py, field_export.py, wind/solver/moisture/ebalance/classify, artifacts/currents_lines, regions/terrain_flow/point/physics/mesh/polygons/vector.py — без изменений. Мод Riftfall-Topology-Planet чист; нет commit/push ревьюером.
