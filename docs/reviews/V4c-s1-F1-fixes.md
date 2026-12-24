# V4c-s1-F1 — фиксы ревью V4c-s1-R1 (vector sea-ice normalization/projection)

**Слот:** fixer-s1f1 (Fixer | Executor), команда polygonal-climate.  
**Модель (паспорт):** commandcode/glyph-cluster:free (fixer). Независима от автора S1 (commandcode/beam-contributor:free) и ревьюера V4c-s1-R1 (commandcode/flint-v1.1:free) — HYAI-MOD-20. gpt-oss-small не использовался.  
**Репо:** //workstation/e/Sessions/service_sim_topology/repos/Riftfall-SGM-clone, ветка main, база f836583. Коммит/push не делались (коммитит лид).  
**Ограничения соблюдены:** правки только `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`, `tools/planet-gen/planetgen/vector_regions/vector_cli.py`, `tools/planet-gen/tests/test_sea_ice_normalization.py` (+ этот отчёт). Физика/консьюмеры не менялись (`climate/ice.py`, `climate/ocean.py`, `domain_ocean.py`, `state_export.py`, `field_export.py`, `climate/wind.py`, `solver.py` и т.д. не тронуты). Не удалял/не восстанавливал artifacts/currents_lines/regions/terrain_flow/point/physics/mesh/polygons/vector.py; без pip/сети; временных каталогов нет.

## 1. Блокер (честность пустого льда) — было/стало

**Было (f836583):** `vector_pipeline.py:544-555` считал любой dict с `ice_fraction_annual` «реальным льдом»: строил `sea_ice_result` dict и diag со статистикой даже когда annual был весь нулевой (тёплый прогон, все SST > freeze). `vector_cli.py:98-132` при наличии `ice_fraction_annual` строил `ice_block` и писал его в `climate["ice"]`/`climate["climate"]["ice"]`. В результате state_export выбирал реальный источник (`proxy=False`, нули из ice block) и field_export помечал ice available, хотя физически льда нет — ложный «calibrated zero ice block».

**Стало (нормализация provenance/доступности, НЕ физика):**
- `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:531-603` (Stage 6b): после вызова `domain_ocean.sea_ice_fields_domains(...)` annual нормализуется в единой точке.
  - `ice_fraction_annual` отсутствует -> `sea_ice_result=None`, diag `fallback='no_sea_ice'`, note `no ice_fraction_annual` (стр. ~557-560).
  - annual есть, но размер != `n_domains` -> `sea_ice_result=None`, diag `fallback='no_sea_ice'`, note `ice_fraction_annual_shape_mismatch` + фактический size (стр. ~562-571). Молчаливых zeros нет.
  - annual non-finite -> `sea_ice_result=None`, diag `fallback='no_sea_ice'`, note `ice_fraction_annual_non_finite` (стр. ~575-584).
  - annual конечный, но по water-доменам (или по всем, если water-маски нет) весь нулевой (`max(abs)<=1e-9`) -> `sea_ice_result=None`, diag `fallback='all_zero'` со stats (min/max/mean) для трассировки (стр. ~585-597). **Это и закрывает блокер тёплого прогона.**
  - annual конечный и содержит ненулевой реальный лёд -> `sea_ice_result` dict сохраняется, diag без fallback, как раньше (стр. ~598-606).
- `result['sea_ice']` и `stages['sea_ice']` получают уже нормализованный `sea_ice_result` (None при no-ice) — `vector_pipeline.py:868,875`. Поэтому `vector_cli` не строит zero ice block. `stages['sea_ice']`/`diagnostics['sea_ice']` ключи стадии сохраняются всегда (требование test_vector_pipeline выполнено). `fields['sea_ice_fraction']` остаётся нулевым placeholder только при отсутствии валидного annual (существующий контракт, стр. ~839-845).

**Эффект на потребителей (без правок потребителей):** при no-ice/zero-annual `vector_cli` получает `sea_ice_result=None` -> `climate['ice']=None` -> `state_export` идёт по температурному proxy (`cryosphere.sea_ice_fraction.proxy=True`) / field_export помечает ice unavailable. При холодном ненулевом annual сохраняется реальный ice block, `proxy=False`.

## 2. Миноры 1-4

1. **Shape-валидация annual (pipeline):** `vector_pipeline.py:562-571` — `np.asarray(...).reshape(-1)`, сравнение с `n_domains`; mismatch -> `no_sea_ice` fallback + diag (`ice_fraction_annual_size`), `sea_ice_result=None`, без молчаливых zeros.
2. **Сброс dict без валидного annual (pipeline):** `vector_pipeline.py:557-606` — единая точка нормализации: `sea_ice_result` становится None для отсутствующего/нечислового-по-форме/несовпадающего/неfinite/всего-нулевого annual; dict без валидного annual не протекает дальше.
3. **Нет silent resize в проекции (cli):** `vector_cli.py:101-110` (`_proj1`) — длина `arr.reshape(-1)` должна быть ровно `n_dom`, иначе `None` (не `np.resize`/обрезка). Валидные `(n,)` проектируются как раньше через `idx`.
4. **Месячная форма (cli):** `vector_cli.py:112-123` (`_proj12`) — принимает `(12, n_dom)`; допускает транспонированный `(n_dom,12)` только когда неоднозначности нет (`n_dom != 12`); иная/несовпадающая форма -> `None` (компонент пропускается, без resize). Annual обрабатывается независимо (`vector_cli.py:125-151`): если annual невалиден — `ice_block=None` целиком; если annual валиден, невалидные monthly компоненты просто не добавляются.

Дополнительно (внутри того же блока, минимально): non-finite annual трактуется как no-ice fallback (не даём NaN/inf утечь в «реальный» блок).

## 3. Регрессионные тесты

Новый `tools/planet-gen/tests/test_sea_ice_normalization.py` (script-style, без полной тяжёлой симуляции; monkeypatch hook `domain_ocean.sea_ice_fields_domains` + сфокусированный pipeline/CLI/state_export harness).

- **(a) warm/all-zero annual -> None/no fake ice:** hook возвращает `ice_fraction_annual=zeros(n)` (валидная форма). Проверено: `result['sea_ice'] is None`, `stages['sea_ice'] is None`, `diagnostics['sea_ice']` содержит `fallback=all_zero` и stats, стадия `sea_ice` присутствует; `fields['sea_ice_fraction']` — конечный нулевой placeholder. `vector_cli` даёт `climate['ice']=None` и `climate.climate.ice=None`. `state_export` на этом climate даёт `cryosphere.sea_ice_fraction.proxy=True` и нет `cryosphere.ice_bridge_mask` (не proxy=False / не «реальный» нулевой блок).
- **(b) cold/nonzero annual -> real ice preserved:** hook возвращает annual с ненулевым значением на реальном water-домене (`0.9`) + thickness/masks/monthly. Проверено: `result['sea_ice']` dict, diag без fallback, `max>0`; `climate['ice']` present, `ice_fraction_annual` в [0,1] и содержит nonzero, thickness finite/non-negative, masks subset {0,1}. `state_export` (на фактической grid-форме ice block) даёт `cryosphere.sea_ice_fraction.proxy=False`, fraction в [0,1].
- **(c) wrong shapes/lengths:** annual длины != n_dom -> `climate['ice']=None` (no silent resize). Bad monthly shape (11 месяцев / неверный n_dom) -> компонент пропущен, но валидный annual + валидный annual-thickness сохраняются; ice block присутствует только на основе валидного annual.

Существующий `test_vector_pipeline.py` не менялся: он проверяет наличие стадии `sea_ice` в stages (стр. 66) — стадия сохранена; структура `result['sea_ice']` им не ассертится.

## 4. Команды и RC (foreground, W:\Python\Python311\python.exe, PYTHONIOENCODING=utf-8, cwd tools/planet-gen)

- `tests/test_vector_pipeline.py` — **RC=0** (4 tests, OK)
- `tests/test_cli_vector_engine.py` — **RC=0** (все ok)
- `tests/test_state_export_ice.py` — **RC=0** (все прошло)
- `tests/test_field_export_ice.py` — **RC=0** (All ice field_export checks passed)
- `tests/test_vector_climate_export.py` — **RC=0** (ALL VEC-V3b-4 TESTS OK)
- `tests/test_sea_ice_normalization.py` (новый) — **RC=0** (все прошло)

World-sim `test_plan_export_contract`/`test_map_l1_l3`/`test_real_climate_gen_to_sim_e2e` не запускались: общий контракт/физика не менялись, правка только в vector pipeline/cli нормализации и тестах planet-gen.

## 5. Что оставлено deferred

- **Monthly/flow-coupled ocean/ice** (ocean считается один раз, без месячного `flow_mask_month`/`ice_fraction_month`) — отдельная физическая фича (V06 M3), решение владельца; не трогал.
- **Nit:** `vector_cli.py` неиспользуемый `def proj()` (dead local helper) — не цель блокера, не правил.
- **Annual-mean forcing limit:** по факту cold probe flint (SST=-5C, freeze -1.9C -> ice_fraction_annual max 0.964, thickness 1.797m) подтвердил, что hook считает лёд; тёплый нулевой annual в прогоне — физически честный ноль при текущем annual forcing, а не артефакт. Значит нужна была именно нормализация нулей/форм/доступности (сделано), а не новая физика. Реальный monthly sea-ice при annual-mean forcing, не дающем зимний лёд в конкретном прогоне, остаётся ограничением модели (owner decision / отдельная физическая фича).

## 6. Файлы

- `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` — Stage 6b: нормализация annual (missing/wrong-shape/non-finite/all-zero -> `sea_ice_result=None`, diag fallback; nonzero -> реальный dict). Ключ стадии `sea_ice` сохранён.
- `tools/planet-gen/planetgen/vector_regions/vector_cli.py` — строгая проекция (`_proj1` no-resize, `_proj12` shape (12,n_dom)/(n_dom,12) no-resize), invalid annual -> `ice_block=None`, invalid monthly component skipped.
- `tools/planet-gen/tests/test_sea_ice_normalization.py` — новый регрессионный тест (all-zero + nonzero + wrong-shape).
- `docs/reviews/V4c-s1-F1-fixes.md` — этот отчёт.
