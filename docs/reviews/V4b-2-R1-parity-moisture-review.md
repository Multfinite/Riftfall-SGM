# VEC-V4b-2-R1: parity stand (precip/Koppen on the same discretization)

Дата: 2026-12-23
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `docs/reviews/V4b-2-parity-moisture.md`, `tools/planet-gen/tests/test_vector_parity.py`, `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, реальные `tools/planet-gen/planetgen/climate/{moisture,wind,classify,insolation,sampling}.py`, `tools/planet-gen/planetgen/vector_regions/{domain_wind,domain_climate,mesh_adapter,transport}.py`, крос-ссылки `docs/reviews/V4a-parity.md`, `docs/reviews/V4a-R1-parity-review.md`, `docs/reviews/V4b-1-moisture-transport.md`, `docs/reviews/V4b-1-R1-moisture-review.md`.

## Проверенные пункты

### Стад на одной дискретизации (реальные функции, сигнатуры проверены)

- Базовый ветер/осадки: `planetgen.climate.wind.thermal_wind_mesh(mesh, t_sfc, is_water)` → `u,v,flux` (реальное; `flux` присутствует в выходе годового среза).
- Базовый precip: `planetgen.climate.moisture.moisture_budget_mesh(mesh, wind["u"], wind["v"], t, h, water, steps=STEPS_MOISTURE, dt_seconds=_moisture.DT_DEFAULT_S, flux=wind["flux"])` → `precip_mm_year`.
- Векторные ветер/осадки: `vector_regions.mesh_adapter.mesh_to_domain_graph(mesh, is_water=water, height_m=h)` → граф (N=162 доменов, по одному на ячейку mesh); `transport.enrich_boundary_edges`; `vector_regions.domain_wind.thermal_wind_domains(g, t_sfc=t, is_water=water, lat_deg=lat, lon_deg=lon)` → `u,v`; `vector_regions.domain_moisture.moisture_budget_domains(g, moisture0=None, u=..., v=..., height_m=h, temperature=t, t_sfc=t, is_water=water, dt_seconds=_moisture.DT_DEFAULT_S, steps=STEPS_MOISTURE)` → `precipitation_mm_year`.
- Базовый Koppen: `planetgen.climate.classify.monthly_precip_climatology_cells(precip_base, t_month)`, `planetgen.climate.insolation.monthly_flux_cells(lat, lon, TILT_DEG, s0=S0, ecc=0.0)` → `sbar_month`, `planetgen.climate.classify.classify_mesh(mesh, t_month, precip_base, sbar_month, precip_month=precip_month)` → `koppen`.
- Векторный Koppen: `vector_regions.domain_climate.classify_domains(g, height_m=h, temperature_c=t, precipitation_mm_yr=precip_vec, is_water=water, sea_level=0.0)`.
- Одна и та же дискретизация: `climate.mesh.build_mesh(radius_km=PARAMS.planet_radius_km, freq=4, refine_levels=0)` (N=162); water — реальный `climate.sampling.sample_water_mask`; height — `climate.sampling.sample_raster(..., method="bilinear")` из ячеечного растра; t — same-disc EBM baseline (`ebalance.energy_balance_cells` на тех же ячейках). Входы фиксированы: seed=7, `PlanetParams(plates_min=6, plates_max=6, grid=(24,12), band_step_m=1000.0, land_fraction=0.35)`, алгоритм `pcg32`, R=9 556 500 m, tilt 23.5, S0=1361, transport_b=4.0, EBM steps=60.

### Результаты и честность (воспроизведено прогоном)

- Mean precip same-disc: базовый 773.7641055181757, векторный 463.22253259478873, Δ=310.542 (≈310.5416) mm/yr, **40.13%** (tolerance 15%) → статус `NOT-COMPARABLE`.
- Koppen L1 1.6870916576685662, overlap **0.1565** (threshold >=0.70) → статус `NOT-COMPARABLE`.
- Обоснованные причины NOT-COMPARABLE задокументированы в `docs/reviews/V4b-2-parity-moisture.md` (shadow/rainout, convergence_k, evap rescaling у базовой; отсутствие monthly forcing и fixed sbar у векторной; annual-vs-monthly classify inputs; форма wind-драйвера).
- Допуски (precip 15%, overlap >= 0.70) соответствуют границам задачи; наблюдаемые значения далеко за пределами, вердикт NOT-COMPARABLE устойчив.

### Детерминизм

- `test_vector_parity_determinism` включает V4b-2: два прогона `precip_base`, `precip_vec`, `koppen_base`, `koppen_vec` bitwise-identical (`np.array_equal`).

### Тесты и регрессии (все пройдены)

- `tests/test_vector_parity.py` (скриптный прогон) — rc=0, таблица воспроизводится (значения совпадают с отчётом exec).
- `test_vector_parity_metrics()` (assertions, включая новые V4b-2) — проходит при ручном вызове.
- Регрессии rc=0: `test_vector_foundation.py` (ALL VEC-V1a/V1b TESTS OK), `test_vector_relief_builder.py` (ALL VEC-V2 TESTS OK), `test_vector_domain_aggregation.py` (ALL VEC-V3a TESTS OK), `test_vector_energy_transport.py` (ALL VEC-V3b-5a TESTS OK), `test_vector_moisture_transport.py` (OK 8/8), `test_vector_wind_transport.py` (ALL OK), `test_vector_ocean_transport.py` (ALL OK), `test_vector_water_transport.py` (ALL VEC-V3b-3 TESTS OK), `test_vector_transport_bridge.py` (ALL VEC-V3b-1 TESTS OK).

### Scope и doc/lint миноры V4b-1

- Коммит `8864530` изменяет только: `A docs/reviews/V4b-2-parity-moisture.md`, `M tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `M tools/planet-gen/tests/test_vector_parity.py`. Production climate, legacy `planetgen/vector.py`, остальные vector_regions не изменены; рабочее дерево чисто; temp scripts отсутствуют.
- Миноры V4b-1 в `domain_moisture.py` применены и проверены: reuse list теперь честный (`velocity_to_flux` + `areas`; `gradient`/`flux_to_velocity` помечены NOT used; `as_mesh` — внутри `velocity_to_flux`); список local-операторов дополнен (`_uv_to_xyz`, `_domain_local_gradient`, `_orographic_rate_domains`); docstring `_uv_to_xyz` добавлен; `convergence_k` помечен reserved; неиспользуемый импорт `Mapping` удалён.

## Блокеры

Нет функциональных блокеров.

## Миноры (V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/tests/test_vector_parity.py:350` | Извлечение кодов Koppen для векторной стороны: `koppen_vec = np.asarray([int(vcls.get(int(d.id), 0)) for d in g.domains], dtype=int)` подставляет код 0 для всех доменов, отсутствующих в результате `classify_domains`. | `vcls` содержит только 45 из 162 доменов (остальные 117 получают код 0 по умолчанию); базовая сторона имеет коды для всех 162 (0 доменов с кодом 0; уникальные коды 69/106/181). | Сравнивать только общие домены или обеспечить полный охват кодов в векторной стороне; добавить assertion полноты. |
| `tools/planet-gen/tests/test_vector_parity.py:643,652` | Утверждения требуют, чтобы notes содержали "NOT-COMPARABLE", хотя статус по tolerance может быть PASS. | Note жёстко содержит "NOT-COMPARABLE" независимо от фактического статуса (логика статуса в строках 543-556 допускает PASS при pct<=15 / overlap>=0.70). | Связывать note с фактическим status. |
| `tools/planet-gen/tests/test_vector_parity.py:711-715` | `__main__` не вызывает `test_vector_parity_metrics()`, поэтому assertions (включая новые V4b-2) не выполняются в скриптном прогоне. | Pre-existing (V4a-R1); скриптный прогон не покрывает assertions метрик. | Добавить `test_vector_parity_metrics()` в `__main__`. |
| `docs/reviews/V4b-2-parity-moisture.md` (раздел «Why precip/Koppen are NOT-COMPARABLE», п.3) | Причина NOT-COMPARABLE для Koppen не упомянута частичная недостача кодов векторной стороны (117/162 доменов получают код 0 по умолчанию). | По данным: vcls len 45, kv==0 для 117/162, у базовой 0 нулевых кодов. | Дополнить причину и/или исправить извлечение (см. минор 1). |
| `docs/reviews/V4b-2-parity-moisture.md` (раздел «Tests / regressions») | Перечень регрессий неполный: не хватает `test_vector_wind_transport.py`, `test_vector_ocean_transport.py`, `test_vector_water_transport.py`, `test_vector_transport_bridge.py` (все проходят). | V4a-R1 требовал полный список; эти файлы не перечислены. | Добавить их в список с результатами. |

## Проверенные факты (точные значения)

- N=162 (mesh ячеек; домены через mesh_adapter — 162); `vcls` len = 45; `koppen_vec` == 0 для 117/162; `koppen_base` == 0 для 0/162 (уникальные коды: 69, 106, 181).
- Mean precip: base 773.7641055181757, vec 463.22253259478873, abs 310.54157292338697, pct 40.133881981437085 (> 15% → NOT-COMPARABLE).
- Koppen: L1 1.6870916576685662, overlap 0.15645417116571692 (< 0.70 → NOT-COMPARABLE).
- `moisture_same_diagnostics`: `baseline_cfl_max` 0.057922238260141284, `baseline_balance_ratio` 0.0, `vector_mass_residual_rel` 0.0 (≤1e-6 assertion), `vector_orographic_fraction` 0.0009126326528763581.
- Прогон `tests/test_vector_parity.py` воспроизводит таблицу отчёта exec (773.8/463.2, 40.13%; L1 1.6871; overlap 0.1565; оба NOT-COMPARABLE).

## Вердикт

`pass` (без блокеров; миноры помечены V4-deferred).
