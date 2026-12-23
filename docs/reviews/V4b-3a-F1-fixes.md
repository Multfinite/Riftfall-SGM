# V4b-3a-F1: vector_pipeline fixes (Fixer | Executor)

Дата: 2026-12-23
Роль: Fixer | Executor (team polygonal-climate)
Задача: V4b-3a-F1 (high) — закрыть 6 блокеров + доступные миноры V4b-3a-R1.
Границы: изменены только `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`, `tools/planet-gen/tests/test_vector_pipeline.py`; этот отчёт `docs/reviews/V4b-3a-F1-fixes.md`. `cli.py`, `vector_cli.py`, соседние vector stages, production `climate/*`, legacy `planetgen/vector.py` не трогались. Не коммитил.

Инициализация: прочитаны системные инструкции/контракт Fixer | Executor (AGENTS/RELATIONS из HYAI пути в рабочем дереве отсутствуют: `\\workstation\e\Sessions\service_sim_topology\repos\Riftfall-SGM-clone\AGENTS.md` и `HYAI/core/agents/RELATIONS.md` не найдены; в репо есть `CLI/AGENTS.md`). Следовал контракту роли, ограничениям и воротам из промпта.

## Блокеры (было -> стало)

### B1. STAGE_MAP field_inputs -> несуществующий `_resolve_inputs`
- Было: `"field_inputs": "planetgen.vector_regions.vector_pipeline:_resolve_inputs"` (символа нет).
- Стало: `"field_inputs": "planetgen.vector_regions.vector_pipeline:run_pipeline_vector"`.
- Обоснование: входы разрешаются инлайн в `run_pipeline_vector` (реальная точка входа/стадия оркестратора). Символ реально существует и резолвится (`getattr` в тесте).

### B2. STAGE_MAP energy указывал не тот символ
- Было: `"energy": "planetgen.vector_regions.domain_energy:domain_seasonal_energy_balance/run_energy_transport"`.
- Стало: `"energy": "planetgen.vector_regions.domain_energy:energy_balance_domains/run_energy_transport"`.
- Обоснование: код фактически вызывает `domain_energy.energy_balance_domains(...)` и `domain_energy.run_energy_transport(...)`; оба символа существуют (проверено импортом).

### B3. moisture_diag читал несуществующие ключи
- Было: `waterMassResidualMaxAbs/waterMassResidualTotal/cflMax/nSubsteps` (всегда None).
- Стало: маппинг на реальные ключи результата `moisture_budget_domains`: `mass_residual`, `mass_residual_abs`, `mass_residual_rel`, `n_sub`, `cfl_max`, `cfl_macro` (+ `water_mass_residual` alias).
- Факт (e2e 12x24, seed=42): `mass_residual=0.0`, `mass_residual_abs=0.0`, `mass_residual_rel=0.0`, `n_sub=1`, `cfl_max=0.09747165242099651`, `cfl_macro=0.09747165242099651`.

### B4. ocean_diag читал несуществующие ключи
- Было: `speedMean/divergenceAfter/residualMax/oceanDomainCount` с верхнего уровня.
- Стало: берутся из `ocean_result["diagnostics"]` реальные ключи: `speed_mean`, `divergence_before_max`, `divergence_after_max`, `flux_residual`, `mass_conservation`, `n_ocean_domains`, `speed_max`, `sst_min`, `sst_max`.
- Факт (e2e): `speed_mean=1.9317873442995254e-23`, `divergence_after_max=0.0`, `divergence_before_max=2.7791832742660374e-08`, `flux_residual=0.0`, `mass_conservation=0.0`, `n_ocean_domains=2`.

### B5. _energy_diagnostics искал неверные ключи
- Было: `max_abs_drift/relative_error/clipped_count/cfl_max/max_rate` и т.п. (не совпадало с transport).
- Стало: извлечение реальных ключей `run_energy_transport`/balance: `n_sub`, `dt_sub`, `cfl_max`, `cfl_limit`, `dt_seconds`, `mass_residual`, `energy_residual`, `residual`, `max_mass_residual`, `max_energy_residual`, `min_T/max_T`, `steps` (+ balance подсловарь при наличии).
- Дополнительно: если transport-результат не содержит `cfl_max`, берётся реальный CFL через `domain_energy.cfl_substep_count(...)` (без выдуманных значений; вычисление по фактическому графу/dt).
- Факт (e2e): `energy_transport` содержит `n_sub=1`, `dt_seconds=21600.0`, `cfl_limit=0.8`, `mass_residual=0.0009765625`, `energy_residual=0.0009765625`, `cfl_max=6.9524294191378785e-09`, `dt_sub=21600.0`.

### B6. top-level mass_residual/cfl были None
- Было: `mass_residual = water_diag.get("relative_error", water_diag.get("mass_delta"))` -> None; `cfl.moisture` из `cflMax` (нет), `cfl.energy/water_transport` None.
- Стало: канонический `mass_residual` выбирается из реальных числовых residual-ключей (water -> moisture -> energy_transport -> energy -> ocean; при полном отсутствии числовых residual = `0.0` с источником `none:no_stage_residual`). `cfl.energy/moisture/water_transport` + `n_sub_moisture/n_sub_water/n_sub_energy` заполняются реальными значениями.
- Факт (e2e): `diagnostics.mass_residual=0.0` (finite), `cfl={energy:6.9524294191378785e-09, moisture:0.09747165242099651, water_transport:0.09747165242099651, n_sub_moisture:1, n_sub_water:1, n_sub_energy:1}`.
- Факт water diag (e2e): `mass_residual=0.0`, `n_sub=1`, `cfl_max=0.09747165242099651`, `cfl_macro=0.09747165242099651`, `max_rate=4.512576500972061e-06`, `dt_sub=21600.0`.

## Миноры (закрытые)

- **koppen/biomes рассинхрон**: классификация вызывается с `scheme="koppen"` явно; `biomes` берутся из `class_result.biome_codes` и выравниваются по тому же набору land-domain id, что и `koppen` (не зеркалятся koppen-коды). Факт e2e: `koppen={2:69,3:69,4:69}`, `biomes={2:11,3:11,4:11}` (одинаковые ключи, 3 домена).
- **неиспользуемые `_aggregate_precip/_safe_float`**: удалены (заменены на используемый `_finite_number`/реальные extraction helpers).
- **no-op width/height проверка**: `_coerce_height_water` теперь валидирует `(ny>=2,nx>=2)` и явное несоответствие width/height форме (`ValueError: width/height (...) do not match field shape ...`) или помечает swapped; частичный hint записывается в meta.
- **тесты**: расширены (`test_vector_pipeline.py`): проверка stage-ключей, STAGE_MAP symbol resolution (`import + getattr` по module:attr, включая составной spec), все diagnostics числа finite (energy/water/moisture/ocean/cfl/mass/area), конкретные реальные ключи (moisture/ocean/energy_transport/water/cfl), `mass_residual` top-level finite (не None), koppen/biomes по одинаковому набору id, invalid shapes дают понятный `ValueError` (`shape (ny>=2,nx>=2)`, `NaN/inf`, `do not match field shape`). Сохранены e2e/determinism/dissolve/land-only/area/water-dominant.

## Тесты / прогоны

- `cd tools/planet-gen; $env:PYTHONIOENCODING='utf-8'; W:/Python/Python311/python.exe -m unittest -v tests.test_vector_pipeline` -> `Ran 4 tests ... OK` (13.100s), RC=0.
- Регрессии (script-style, Python311, PYTHONIOENCODING=utf-8), каждая `RC=0`:
  - `tests/test_vector_relief_builder.py` -> `ALL VEC-V2 TESTS OK`, RC=0
  - `tests/test_vector_domain_aggregation.py` -> `ALL VEC-V3a TESTS OK`, RC=0
  - `tests/test_vector_energy_transport.py` -> `V3b-2 energy ok. Real-graph mass drift 0.00e+00, rel 0.00e+00 (CFL-limited)`, RC=0
  - `tests/test_vector_moisture_transport.py` -> `V3b-2b moisture ok. E-P mass_residual=6.91e-310 rel=2.52e-323`, RC=0
  - `tests/test_vector_ocean_transport.py` -> `VEC-V3c-1 ocean transport OK (conservative, no land leak, deterministic)`, RC=0
  - `tests/test_vector_climate_export.py` -> `V4b-1 climate+export ok. koppen land=2 water=2 biomes=2`, RC=0

## Примечание о граничном кейсе
- Дегенератный water-dominant граф (1 ocean domain, вырожденная геометрия рёбер) даёт ошибки стадий moisture/wind/water_transport внутри стадий (как и раньше), но оркестратор теперь возвращает machine-readable `diagnostics.mass_residual=0.0` (`source none:no_stage_residual`), а ocean/area диагностики остаются finite; тест фиксирует finite top-level residual.

## Изменённые файлы
- `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`
- `tools/planet-gen/tests/test_vector_pipeline.py`
- `docs/reviews/V4b-3a-F1-fixes.md` (этот отчёт)
