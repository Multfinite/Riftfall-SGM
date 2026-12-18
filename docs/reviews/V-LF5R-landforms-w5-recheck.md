---
id: reviews.v-lf5r-landforms-w5-recheck
title: "V-LF5R recheck — W-LF5 после LF-F5 (pole-row, MIN-01..07)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf5r (HYAI/Reviewer/Executor)"
model: "opencode-go/subq-savant-1.4-free"
task: "task_mxtfow07_0035_dd4w27 (V-LF5R)"
source: "docs/reviews/V-LF5-landforms-w5-review.md; docs/reviews/LF-F5-fixes.md; tools/planet-gen/planetgen/landforms/forms/ (8 форм + base.py); tools/planet-gen/tests/test_landforms_forms.py"
---

# V-LF5R — повторная проверка W-LF5 после LF-F5

## Вердикт

**`pass` (принято).** BLOCK-01 закрыт: pole-row восстанавливается по опорным строкам
(offsets 2,3,4), а не по среднему изменённой pole-row; MIN-01..07 закрыты.
Остаточные не-блокирующие замечания вынесены в «Рекомендации».

Проверка выполнялась независимо от LF-F5: код прочитан заново, поведение
воспроизведено собственными скриптами (не отчётом фиксера).

## Проверено (факты / доказательства)

| Место | Что проверялось | Доказательство |
|---|---|---|
| `landforms/forms/base.py:32-56` | Единая реализация pole-collapse | `collapse_poles(ctx, reference_offsets=(2,3,4))`: среднее по строкам `pole_row ± off` (2,3,4), запись константой; fallback на саму строку только если опорных строк нет. Семантика совпадает с `field._flatten_poles` (`field.py:919-928`). |
| `landforms/forms/*.py` | Дедуп `_collapse_poles` | grep: `_collapse_poles` больше нет ни в одном файле; единственное определение — `base.collapse_poles`. Все 8 форм импортируют его из `.base`. |
| BLOCK-01 (поведение) | Pole-row = среднее **опорных** строк, не изменённой pole-row | Независимый скрипт (`Q:\Temp\Multfinite\opencode\vl5r_pole_check.py`), поле с неконстантными полюсными строками: для всех 8 форм `N const=True`, `S const=True`, `val == support_mean` с точностью 1e-6 по обеим полюсным строкам. Пример: hills N 309.5450 == support 309.5450; trench N −4056.2325 == support −4056.2325. Под старым багом значения были бы средним изменённой pole-row (в V-LF5: hills 990.33, trench −1511.67) и с support-средним не совпали бы. |
| MIN-06 (early return) | Восстановление pole-row при пустых кандидатах | Тот же скрипт: hills на поле 5000 (нет кандидатов), depression_basin на −9000 → после apply обе полюсные строки константны. Во всех формах с early-return (`hills`, `mountain_range`, `depression_basin`, `abyssal_hills`, `mid_ocean_ridge`, `trench`, `rift`) перед `return` вызывается `collapse_poles(ctx)`. |
| MIN-01 | Реальная проверка shelf | `tests/test_landforms_forms.py:150`: `check(f"W-LF5 shelf modifies near-coast ocean (changed={changed})", changed > 0, ...)`; no-op строки нет. Прогон: `[ok] ... (changed=148)`. |
| MIN-02 | Гейтинг ocean/land | Независимый скрипт (`vl5r_gating_check.py`): `mid_ocean_ridge` all-land → `activate=False`, изменений 0; all-ocean → `activate=True`, 71 изменённая клетка. `trench` all-land → `False`/0; all-ocean → `True`/15. `mountain_range` all-ocean → `False`/0; all-land → `True`/24. Fallback на «любые клетки» удалён (`mid_ocean_ridge.py:57-60`, `trench.py:55-58`, `mountain_range.py:57-60`). |
| MIN-03 | Дедуп общих утилит | В `base.py` централизованы `cell_value`, `lat_lon`, `wrap_dlon`, `collapse_poles`; локальные копии `cell_value`/`_collapse_poles` из форм удалены. Остаточная дупликация distance-математики отмечена в «Рекомендациях» (R-2), не блокирует. |
| MIN-04 | Dead code shelf | `_is_near_land` в `shelf.py` отсутствует; near-land проверка inline по `original` snapshot (`shelf.py:40-54`). |
| MIN-05 | Defaults activate vs apply | Построчная сверка `ctx.params.get(...)` в каждом файле: activate и apply используют один и тот же default для каждого параметра (hills 18/260, mountain_range 3/1800, depression_basin 3/900, abyssal_hills 40/180, mid_ocean_ridge 2/1200, trench 2/2500, rift 2/700, shelf strength 0.35) и совпадают с `PARAMETERS`. |
| MIN-07 | Anti-tectonics проверка | `test_landforms_forms.py:166-177`: запрещены `plate_velocity, subduction, spreading_rate, lithosphere, plate, tecton, subduct, spread, seism`; ведущий module-docstring отрезается перед проверкой. Ручной grep по `forms/`: запрещённые слова встречаются только в docstring-дисклеймерах. |
| RNG/детерминизм | Изоляция RNG | grep `random.` по `forms/`: только `random.Random(<seed>)` — глобальный `random` не используется; тест «deterministic per form» PASS для всех 8. |
| Регистрация/манифесты | Совместимость W-LF1/W-LF2 | `test_landforms_forms.py` rc=0, `W-LF5 result: ALL OK` (регистрация 8 форм, id/reads/writes = `relief.height`, provenance). |

## Регрессия (выполнено)

| Проверка | Команда | Результат |
|---|---|---|
| T-LF5 (формы W-LF5) | `python tests/test_landforms_forms.py` | rc=0, `ALL OK` |
| Landforms W-LF1 | `python tests/test_landforms.py` | rc=0, всё прошло |
| Classifier W-LF2 | `python tests/test_landforms_classifier.py` | rc=0, `ALL OK` |
| Legacy plugin loader | `python tests/test_plugins.py` | rc=0, всё прошло |
| Terrain wind W-LF3 | `python tests/test_terrain_wind.py` | rc=0, всё прошло |
| Relief | `python tests/test_relief.py` | rc=0, всё прошло |
| Mesh landforms (W-LF4) | `python tests/test_mesh_landforms.py` | rc=0, `ALL OK` |
| Terrain wind registry | `python tests/test_terrain_wind_registry.py` | rc=0 |
| Compile | `python -m py_compile planetgen/climate/mesh_pipeline.py` | rc=0 |

## Рекомендации (не блокируют)

| ID | Место | Замечание | Что сделать |
|---|---|---|---|
| R-1 | `tests/test_landforms_forms.py` | Pole-row поведение (константность и источник среднего) не закреплено тестом; V-LF5 явно отмечал это ограничение, LF-F5 тест не добавил. | Добавить в T-LF5 проверку: после apply полюсные строки константны и равны среднему строк 2,3,4 от полюса; включить кейс early-return с неконстантными полюсами. |
| R-2 | 8 форм | Distance/azimuth математика (dlat/dlon/dist) по-прежнему вычисляется inline в каждой форме; MIN-03 просил базовые distance/azimuth хелперы. Pole-collapse, cell access и wrap уже централизованы. | При следующей волне вынести `angular_distance(ctx, j, i, lat0, lon0)` в `base.py` и перевести формы на него. |
| R-3 | `mountain_range.py:73-97` | Посев кандидатов теперь land-only, но геометрия хребта по-прежнему добавляет высоту клеткам океана, попадающим в полосу (это следствие распространения Gaussian от берегового центра, а не fallback). | Зафиксировать правило: разрешено ли хребту заходить в океан; при запрете — гейтировать наложение по `value > 0.0`. |

## Ограничения

- Полный набор `tools/planet-gen/tests/` не запускался; запущены целевые тесты и регрессии landforms/plugins/classifier/relief/terrain_wind + mesh landforms.
- end-to-end генерация планеты не выполнялась.
- Значение pole-row после apply равно среднему опорных строк (не исходной константе) — это принятый контракт (`field._flatten_poles`), а не дефект.

## Итог

Все замечания V-LF5 (BLOCK-01 и MIN-01..07) закрыты; BLOCK-01 подтверждён независимым
воспроизведением, MIN-02 — проверкой гейтинга на вырожденных полях. Регрессий не
обнаружено. Остаточные пункты R-1..R-3 не блокируют принятие W-LF5.
