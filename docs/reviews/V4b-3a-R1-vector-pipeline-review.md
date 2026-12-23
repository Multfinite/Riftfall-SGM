# VEC-V4b-3a-R1: vector pipeline orchestrator review

Дата: 2026-12-23
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-3a-vector-pipeline.md`, `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`, `tools/planet-gen/tests/test_vector_pipeline.py`, эталон оркестрации `tools/planet-gen/planetgen/climate/mesh_pipeline.py`, `tools/planet-gen/planetgen/climate/pipeline.py`, стадии `tools/planet-gen/planetgen/vector_regions/{relief_builder,transport,domain_aggregation,domain_energy,domain_wind,domain_ocean,domain_moisture,domain_transport,domain_climate,vector_export,domain_graph}.py`.

## Вердикт

fail (доработать)

## Блокеры

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:54` | В `STAGE_MAP` для stage `field_inputs` указан символ `planetgen.vector_regions.vector_pipeline:_resolve_inputs`, но такой функции нет (вхождений `_resolve_inputs` в модуль только в этом же `STAGE_MAP`; реальное разрешение входов инлайн в `run_pipeline_vector`, строки 299–311). | Требование «нет фантомных API»; stage->file:symbol mapping должен ссылать на существующие символы. | Заменить на реальный символ (например, `run_pipeline_vector`) либо добавить реальную функцию `_resolve_inputs`. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:58` | Для stage `energy` в `STAGE_MAP` указано `domain_energy:domain_seasonal_energy_balance/run_energy_transport`, но код вызывает `domain_energy.energy_balance_domains` (строка 416); `domain_seasonal_energy_balance` — алиас другой функции (`seasonal_energy_balance_domains`). | Mapping не соответствует фактическим вызовам стадии. | Заменить на `domain_energy:energy_balance_domains/run_energy_transport` (или перечислить оба реальных символа корректно). |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:505-510` | `moisture_diag` строится из ключей `waterMassResidualMaxAbs`, `waterMassResidualTotal`, `cflMax`, `nSubsteps` — их нет в результате `moisture_budget_domains`. Результат содержит `mass_residual`, `mass_residual_abs`, `mass_residual_rel`, `n_sub`, `cfl_max`, `cfl_macro`. | `diagnostics["moisture"]` всегда пустой (`{...null}`), хотя данные есть в stage-результате. | Изменить ключи извлечения на реальные (`mass_residual*`, `n_sub`, `cfl_max`). |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:474-479` | `ocean_diag` читает `speedMean`, `divergenceAfter`, `residualMax`, `oceanDomainCount` с верхнего уровня `ocean_result`; эти данные лежат в `ocean_result["diagnostics"]` (`speed_mean`, `divergence_before_max`, `divergence_after_max`, `flux_residual`, `mass_conservation`, `n_ocean_domains`). | `diagnostics["ocean"]` всегда пустой, хотя у stage-результата есть данные. | Брать значения из `ocean_result["diagnostics"]`. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:216-237` (`_energy_diagnostics`) | Ищет ключи `max_abs_drift`, `relative_error`, `clipped_count`, `clipped_domains`, `cfl_max`, `max_rate`; energy_transport-результат содержит `n_sub`, `dt_seconds`, `cfl_limit`, `mass_residual`, `energy_residual`, `residual`, `max_mass_residual`. | `diagnostics["energy"]` теряет residual/CFL информацию (в примере — только `n_sub`). | Обновить список ключей извлечения под реальные ключи stage-результата. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:605-612` | `"mass_residual": water_diag.get("relative_error", water_diag.get("mass_delta"))` даёт `None` (water_diag содержит `mass_residual=0.0`); `cfl.moisture` берёт несуществующий `cflMax`, `cfl.energy`/`cfl.water_transport` — `None` (источники не извлечены). | Требование: diagnostics содержит residual-ы и CFL. В прогоне: `mass_residual=None`, `cfl` всех значений `null` (кроме `n_sub_water=1`), хотя moisture stage имеет `mass_residual_rel=0.0`, `cfl_max≈0.097`, energy_transport — `mass_residual=0.0009765625`. | Добавить fallback на `mass_residual`; брать `cfl_max`/`n_sub` из moisture stage и residual/cfl — из energy/water stage результатов. |

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:505-510` и `474-479` | `koppen` и `biomes` рассинхронны: koppen = {2: 69, 3: 69, 4: 69}, biomes = {2: 11, 3: 11, 4: 11}. Классификатор вызван без `scheme="biome"`, поэтому биомы — дефолтные id, не совпадающие с кодами Koppen. | «best-effort» по формулировке отчёта, но в одной таблице значения не совпадают. | Вызвать `classify_domains` с явным `scheme` (например, `"biome"`) или заполнять `biomes` из кодов Koppen. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:240` | Неиспользуемая функция `_aggregate_precip`. | Мёртвый код. | Удалить или использовать. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:250` | Неиспользуемая функция `_safe_float`. | Мёртвый код. | Удалить или использовать. |
| `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py:84-96` | Обработка mismatch `width`/`height` — no-op (`pass`/просто записывает `meta` в одной ветке, не в другой); формы (1,4)/(4,1) с «совпадающими» width/height проходят `_coerce_height_water`, а падают позже с «relief graph has no domains». | Нет явной валидации формы. | Добавить явную проверку `width`/`height` против shape или осознанно документировать поведение. |
| `tools/planet-gen/tests/test_vector_pipeline.py:111-115` | Проверка mass_residual допускает `None` (`mr is None or ...`), хотя в прогоне top-level `mass_residual = None`; также тест не проверяет наличие stage-ключей (`r1["stages"]`) и всех ключей `fields`. | Тест не вакуумный: несколько обязательных утверждений отсутствовали. | Добавить assert на stage-ключи и на non-None machine-readable residual (после исправления B6). |
| `tools/planet-gen/tests/test_vector_pipeline.py:117-127` | Кейсы (1,4) и (4,1) дают `ValueError` только из-за «relief graph has no domains», не из явной проверки формы. | Инвалидные входы отклоняются, но не тем, что задумывалось. | Добавить явную проверку формы или скорректировать ожидания. |

## Проверенные пункты

- Scope коммита `903f862` (V4b-3a): только `docs/reviews/V4b-3a-vector-pipeline.md` (A), `tools/planet-gen/planetgen/vector_regions/__init__.py` (M, только re-export `vector_pipeline`, `run_pipeline_vector`, `VECTOR_PIPELINE_STAGE_MAP`), `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` (A), `tools/planet-gen/tests/test_vector_pipeline.py` (A). `cli.py`, production climate (`climate/*`), legacy `planetgen/vector.py`, остальные vector_regions-стадии — без изменений в этом коммите.
- Все остальные `STAGE_MAP`-символы существуют (проверено импортом + `inspect`): `build_relief_domain_graph`, `enrich_boundary_edges`, `sample_inputs_to_domains`, `energy_balance_domains`, `run_energy_transport` (алиас `transport_energy`), `thermal_wind_domains`, `ocean_circulation_domains`, `moisture_budget_domains`, `run_water_transport` (алиас `transport_water`), `classify_domains`, `export_climate_polygons`.
- Порядок выполнения: relief → (enrich) → aggregate → energy → wind → ocean → moisture → water_transport → classify → export; относительный порядок совпадает с relief→aggregate→energy→wind→ocean→moisture→water→classify→export (шаг boundary-enrichment вставлен между relief и aggregate).
- Все стадии (aggregation, energy, energy_transport, wind, ocean, moisture, water_transport, classify, export) реально отработали на синтетическом e2e (12x24, 5 доменов): aggregation (словарь id->info), energy (массив T), energy_transport (dict: T, n_sub=1, dt_seconds=21600.0, cfl_limit=0.8, mass_residual=0.0009765625), wind (u/v/flux/solver, divergenceFinalMax≈1.29e-6), ocean (u/v/t_ocean + diagnostics: speed_mean, flux_residual, mass_conservation...), moisture (массивы + top-level mass_residual=0.0, n_sub=1, cfl_max≈0.097), water_transport (w, mass_residual=0.0, n_sub=1), classify (`_ClimateResult` id->code, land-only), export (GeoJSON FeatureCollection, feature_count=1 < n_domains=5).
- Контракт возврата: ключи `fields`, `koppen`, `biomes`, `polygons`, `provenance`, `diagnostics`, `meta` присутствуют. `fields` содержит 16 ключей (height, height_m, water, is_water, temperature, t_sfc, wind_u, wind_v, u_wind, v_wind, ocean_u, ocean_v, ocean{u,v}, moisture, precip, precipitation). Strategy `relief-anchored` (константа `STRATEGY`, `provenance.strategy`, `builder_strategy`).
- Defaults задокументированы в `provenance.defaults`: dt_seconds=21600.0, steps_*=1, sea_level=0.0, export=True, min_area_m2=0.0, temperature_source="proxy/domain_climate_or_aggregation", precipitation_source="proxy/aggregation_or_zeros", wind_source="derived_by_domain_wind_from_temperature". Proxies помечены: temperature_proxy_used=True, wind_proxy_used=True, precip_proxy_used=True.
- `missing_land=0`; area: domain_area_sum_m2 == sphere_area_m2 (rel_error=0.0, passes_1e_3=True).
- Temp smoke отсутствуют: `mt_out.txt`, `probe10.py`.

## Тесты

- `tests/test_vector_pipeline.py`: `Ran 3 tests ... OK` (13.3s).
- Проверено: required top-level keys; детерминизм 2 прогона (temperature/precip `assert_allclose(rtol=0, atol=0)`; koppen/biomes/polygons равны); polygons — GeoJSON FeatureCollection, feature_count=1 < n_domains=5; land-only Koppen (koppen-ключи ⊆ land id); area rel_error <= 1e-3; missing_land==0.
- Пробный прогон синтетического e2e (12x24, seed=42): koppen {2: 69, 3: 69, 4: 69}, biomes {2: 11, 3: 11, 4: 11}, diagnostics: mass_residual=None, cfl={energy: null, moisture: null, water_transport: null, n_sub_moisture: null, n_sub_water: 1}, energy={energy_transport: {n_sub: 1}}, water={mass_residual: 0.0, n_sub: 1}, moisture={}, ocean={}, wind={divergenceFinalMax: 1.29e-6, ...}.

## Границы / scope

- Коммит `903f862` меняет только: `docs/reviews/V4b-3a-vector-pipeline.md`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`, `tools/planet-gen/tests/test_vector_pipeline.py`.
- Рабочее дерево в момент ревью содержит пост-коммит правки (cli.py, vector_pipeline.py, неотслеживаемые `_tmp_*`) от параллельной задачи V4b-3b; проверка scope выполнена по коммиту, код этой задачи не менялся ревьюером.

## Итоговые числа (проверенные прогоны)

- n_domains=5, n_edges>0, land id в koppen: {2, 3, 4}.
- Top-level `diagnostics.mass_residual` = None (блокер B6).
- Stage-данные, которые не попали в diagnostics: moisture `mass_residual_rel=0.0`, `cfl_max≈0.097`; energy_transport `mass_residual=0.0009765625`; water `mass_residual=0.0`; ocean `flux_residual=0.0`, `speed_mean≈1.93e-23`.
- missing_land=0; area rel_error=0.0.
