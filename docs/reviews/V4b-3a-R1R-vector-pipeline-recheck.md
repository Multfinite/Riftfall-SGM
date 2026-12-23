# VEC-V4b-3a-R1R: повторная проверка закрытия блокеров (vector pipeline orchestrator)

Дата: 2026-12-23
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`, `tools/planet-gen/tests/test_vector_pipeline.py`, предыдущий отчёт `docs/reviews/V4b-3a-R1-vector-pipeline-review.md`.

## Вердикт

pass

Строка: `V4b-3a vector pipeline orchestrator ACCEPTED.`

## Проверено (по 6 блокерам)

1. **STAGE_MAP** (vector_pipeline.py:53-65): все символы резолвятся (тест `test_stage_map_symbols_resolve`). `field_inputs -> planetgen.vector_regions.vector_pipeline:run_pipeline_vector`; `energy -> planetgen.vector_regions.domain_energy:energy_balance_domains/run_energy_transport`. Остальные записи (`relief_graph`, `transport_enrich`, `aggregation`, `wind`, `ocean`, `moisture`, `water_transport`, `classify`, `export`) не изменены.
2. **moisture_diag** (vector_pipeline.py:547-555 + `_mass_residual`, строки 204-238): ключи `mass_residual`, `mass_residual_abs`, `mass_residual_rel`, `n_sub`, `cfl_max`, `cfl_macro`, `water_mass_residual` — реальные ключи из stage-результата moisture (коллектор `_mass_residual` копирует реальные ключи из domain_transport.run_water_transport, а не плейсхолдеры).
3. **ocean_diag** (vector_pipeline.py:510-521): собирается из `ocean_result["diagnostics"]` ключами `speed_mean`, `divergence_after_max`, `divergence_before_max`, `flux_residual`, `mass_conservation`, `n_ocean_domains`, `speed_max`, `sst_min`, `sst_max`.
4. **_energy_diagnostics** (vector_pipeline.py:241-279): реальные ключи из `energy_result`/`energy_transport` (`n_sub`, `dt_sub`, `cfl_max`, `cfl_limit`, `dt_seconds`, `max_abs_drift`, `relative_error`, `mass_residual`, `energy_residual` и т.д.); при отсутствии `cfl_max`/`n_sub` в `energy_transport_result` заполняются из `domain_energy.cfl_substep_count` (vector_pipeline.py:451-459).
5. **top-level mass_residual** (vector_pipeline.py:665-700): finite число (не None; выбирается из первого доступного stage-резидула, иначе 0.0); `cfl` заполнен реальными значениями: `energy`/`moisture`/`water_transport` из `cfl_max` соответствующих diag, `n_sub_moisture`/`n_sub_water`/`n_sub_energy` из `n_sub`.
6. **koppen/biomes**: `biomes` строится только для id из `koppen` (тот же множественный набор land-domain id); лишние helper'ы удалены (комментарий: "removed unused _aggregate_precip/_safe_float"). width/height/shape валидируются с понятным `ValueError` (строки 79-85, 94-95, 341, 353, 109).

## Тесты

- `python -m unittest tests.test_vector_pipeline -v`: `Ran 4 tests ... OK` (12.98s) — `test_e2e_shape_determinism_and_polygons`, `test_small_invalid_input_raises`, `test_stage_map_symbols_resolve`, `test_water_dominant_graceful`.
- `py_compile` для `vector_pipeline.py`: OK.
- Дополнительные утверждения в тесте: stage keys present/stable; поля stage finite; determinism (koppen/biomes/polygons равны между прогонами); polygons — FeatureCollection; koppen keys ⊆ land domain ids; диагностики: top-level `mass_residual` finite; секции `energy`, `water`, `moisture`, `ocean`, `wind`, `cfl` присутствуют и числа конечны; moisture содержит `mass_residual`, `mass_residual_rel`, `cfl_max`, `n_sub`; ocean содержит `speed_mean`, `mass_conservation`, `flux_residual`, `n_ocean_domains`, `divergence_before_max`; energy содержит `energy_transport` с `mass_residual` и `n_sub`; cfl содержит `energy`, `moisture`, `water_transport`, `n_sub_moisture`, `n_sub_water`, `n_sub_energy`.

## Неблокирующие остатки (V4-deferred)

Нет выявленных.

## Историческое примечание

Этот документ фиксирует повторную проверку после V4b-3a-F1 (коммит a4ad6fa). Предыдущий отчёт `docs/reviews/V4b-3a-R1-vector-pipeline-review.md` описывал промежуточное состояние (fail по 6 блокерам); все 6 блокеров закрыты.
