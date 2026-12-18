---
id: reviews.v-lf4-landforms-w4
title: "V-LF4 review — W-LF4 mesh landforms transfer + terrain influence (wave 4)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf4 (HYAI/Reviewer/Executor)"
model: "opencode-go/iceman-contributor-free"
task: "task_mxtdm38w_0030_16fzqg (V-LF4)"
source: "working tree (W-LF4, uncommitted): planetgen/climate/mesh_pipeline.py, planetgen/climate/wind.py, planetgen/climate/terrain_flow.py, planetgen/field.py, planetgen/params.py, plugins/plateau.py, plugins/volcano.py, planetgen/landforms/*, tests/test_mesh_landforms.py (+ regressions test_climate_wind_mesh.py, test_climate_wind.py, test_terrain_wind.py, test_terrain_wind_registry.py, test_climate_mesh.py)"
---

# V-LF4 — ревью W-LF4 (mesh landforms + terrain influence для mesh wind)

## Вердикт

**`принято`** (блокирующих дефектов не найдено; 1 minor замечание, 1 note).

Проверены перенос `landform_class/mask/height/slope` на ячейки Mesh `(N,)`, terrain influence для mesh wind (drag/blocking/GWD через те же плагины/коэффициенты, что grid), wiring в `mesh_pipeline`, диагностика и тесты `test_mesh_landforms.py`. Регрессий grid/mesh wind по прогнанным тестам нет.

## Проверено (факты / свидетельства)

- Файлы (факт): `git diff --stat` показывает изменения `climate/mesh_pipeline.py`, `climate/terrain_flow.py`, `climate/wind.py`, `field.py`, `params.py`, `plugins/plateau.py`, `plugins/volcano.py` и untracked `planetgen/landforms/*`, `tests/test_mesh_landforms.py` (а также другие LF-тесты/ревью в worktree). Ревью сфокусировано на W-LF4 (mesh transfer + mesh wind terrain influence + pipeline wiring + тест).
- Тесты (запуск, `python <test>` из `tools/planet-gen`):
  - `tests/test_mesh_landforms.py` (T-LF-05/06 Mesh) — **ALL OK**.
  - `tests/test_climate_wind_mesh.py` — **OK** («итого: всё прошло»).
  - `tests/test_climate_wind.py` (grid) — **OK**.
  - `tests/test_terrain_wind.py` (grid regression) — **OK**.
  - `tests/test_terrain_wind_registry.py` (T-LF-06 grid registry/config) — **OK**.
  - `tests/test_climate_mesh.py` — **OK** (`ALL CLIMATE MESH TESTS OK`).
- Grep по `climate/wind.py`, `climate/terrain_flow.py`, `climate/mesh_pipeline.py`: упоминаний `tecton`/`plate_`/`lithosphere` нет.

## Соответствие требованиям задачи

| Требование | Статус | Основание |
|---|---|---|
| Перенос landform class/mask/height/slope на Mesh `(N,)` | PASS | `mesh_pipeline.sample_landform_fields_mesh`: `height_m`/`slope` — `sampling.sample_raster(..., method="bilinear")`; `landform_class`/`landform_id` — `sample_raster(..., method="nearest")` с проверкой целых неотрицательных кодов; `is_water` — `sample_water_mask` (nearest). Маски строятся как `codes64 == LANDFORM_CLASS_BY_NAME[name]` по всем `schema.IS_MASKS` (`mesh_pipeline.py:229-283`). Тест (а) подтверждает формы, bilinear/nearest совпадение, разбиение масок, детерминизм, валидацию. |
| Class/mask из классификатора W-LF2 + wiring | PASS | `_landform_fields_for_mesh` при отсутствии готовой сетки вызывает `classify_landforms(height_raster, width=360.0, height=180.0, radius_m=...)` (без тектоники) и переносит класс/id nearest-сэмплингом (`mesh_pipeline.py:286-311`). Pipeline вызывает его безусловно, передаёт `landform_class_grid`/`terrain_influence`, кладёт `landform_class/landform_masks/landform_id` в выход и счётчики/terrain info в `diagnostics.landforms` (`mesh_pipeline.py:721-739, 1330-1387, 1389-1408`). Тесты (б),(е) подтверждают согласование grid→mesh nearest и wiring/diagnostics. |
| Terrain influence для mesh wind (drag/blocking/GWD) | PASS | `wind.apply_terrain_flow_mesh` считает `dh_dx/dh_dy/slope` по графу Mesh (`_mesh_surface_gradient`, LS-восстановление градиента) и применяет те же плагины/`TerrainFlowConfig` через `terrain_flow.apply_terrain_flow_cells` (общий `_apply_plugin_loop` с grid). После эффектов — предел `|V|<=speed_limit`, диагностика `dragMean/blockedFraction/maxDragFraction/clippedCells/slope/divergence*` (`wind.py:566-676`). `_mesh_wind_core` применяет terrain после проекции/клипа, пересчитывает `vel_out/flux` из модифицированного u/v (`wind.py:838-867`). Месячный режим агрегирует `terrainDragMean/BlockedFraction/MaxDragFraction_month` (`wind.py:1052-1090`). |
| Default mesh wind побитово прежний без `height_m` | PASS | Terrain-блок выполняется только при `terrain_influence and height_m is not None` (`wind.py:842`); без `height_m` не меняются вычисления, не добавляются месячные terrain-ключи (`terrain_months` ложен). Тест (в) фиксирует `array_equal` для `u,v,flux,phi,velocity,wind_kind,clipped_cells` при `height_m=None` vs base. |
| Отсутствие тектоники | PASS | В `mesh_pipeline._landform_fields_for_mesh` вызов `classify_landforms` содержит только height/width/height/radius_m; в diff/коде mesh wind/terrain_flow/mesh_pipeline нет `tecton/plate_`. |
| Детерминизм | PASS | Новые функции чистые (без RNG/времени/IO). Тесты проверяют побитовое равенство повторных прогонов для sampling, mesh wind terrain и pipeline-ветки. |
| Согласованность flux/u/v | PASS (с оговоркой note) | В terrain-ветке `vel_out = cells_velocity(lon,lat,u_out,v_out)` и `flux_terrain = solver.velocity_to_flux(mesh, vel_out)`, затем `flux = flux_terrain` — flux соответствует итоговым u/v. В non-terrain ветке поведение прежнее (см. note). |
| Отсутствие регрессий grid | PASS | Сигнатуры grid-функций расширены обратно-совместимо (дефолты). Прогнанные grid-регрессии `test_climate_wind.py`, `test_terrain_wind.py`, `test_terrain_wind_registry.py` — OK. |

## Замечания

| ID | Severity | Место | Дефект | Основание | Как исправить | Кому |
|---|---|---|---|---|---|---|
| V-LF4-MIN-01 | minor | `tools/planet-gen/planetgen/climate/wind.py:829-867` (`_mesh_wind_core`) | После terrain-прохода обновляются `u/v/velocity/flux`, но `phi` остаётся потенциалом Гельмгольца от pre-terrain проекции. Пара `phi/flux` перестаёт описывать одно и то же разложение для финального (уже не бездивергентного после drag) поля. | Код фиксирует `divergenceAfterTerrainMax/Ratio` (это хорошо), но возвращаемый `phi` формально stale относительно финального `flux`. На согласованность `flux/u/v` не влияет (flux пересчитан из u/v). | Либо явно задокументировать в docstring/diagnostics, что `phi` — потенциал pre-terrain проекции (а не финального поля), либо при включённом terrain возвращать `phi=None`/помечать provenance; не пересчитывать проекцию повторно (это убрало бы terrain-эффект). | fixer-lf* / exec-lf4 (документация/контракт) |

## Note (не дефект W-LF4)

- В non-terrain ветке после финального клипа скорости масштабируются `u_out/v_out/vel_out`, но `flux` не пересчитывается из клипнутого `vel_out` (`wind.py:831-837`) — небольшая pre-existing несогласованность flux vs clipped u/v при срабатывании лимита. W-LF4 это не ухудшил; в terrain-ветке flux наоборот становится согласованным.
- `mesh_pipeline.run_pipeline_mesh` теперь по умолчанию считает/переносит landform поля и (при `terrain_influence=True`, default) применяет terrain к mesh wind — это ожидаемое поведение W-LF4, но меняет pipeline-выход по сравнению с до-W-LF4; прямой «бит-в-бит» инвариант зафиксирован на уровне функции `thermal_wind_mesh` при `height_m=None`.

## Ограничения ревью

- Не запускались тяжёлые e2e/полные пайплайны (`test_climate_pipeline_mesh.py`, `test_climate_outputs_mesh.py` и т.п.) — только целевые wind/terrain/mesh/новый тест.
- Изменения `field.py/params.py/plugins/*` и другие LF-волны присутствуют в worktree, но оценивались только на предмет отсутствия grid-регрессий в затронутых wind/terrain тестах; их предметная приёмка — в V-LF1/2/3.
