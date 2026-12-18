---
id: reviews.v-lf2r-landforms-w2-recheck
title: "V-LF2R recheck - W-LF2 after LF-F2 (node->cell, input_is_node, e2e 24x12, V-LF2 MIN-01..06, V-LF3 minors)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf2r (HYAI/Reviewer/Executor)"
model: "opencode-go/iceman-contributor-free"
task: "task_mxtcgy2f_002u_j8qjyi (V-LF2R)"
source: "working tree (uncommitted): planetgen/landforms/{schema,classifier}.py, field.py, climate/wind.py, climate/terrain_flow.py, tests/test_landforms_classifier.py, tests/test_terrain_wind_registry.py; reports: docs/reviews/V-LF2-landforms-w2-review.md, V-LF3-landforms-w3-review.md, LF-F2-fixes.md"
---

# V-LF2R - повторная проверка W-LF2 после LF-F2

## Итог

**`принято`** (PASS).

Блокер V-LF2-BLOCK-01 закрыт: node-grid `[ny+1][nx+1]` явно преобразуется в cell-grid `[ny][nx]` при `input_is_node=True`, production wiring в `field.py` передаёт `input_is_node=True`, e2e `solve_planet` на grid `(24,12)` даёт `field (13,25)` / `landform_class (12,24)` / `landform_id (12,24)`. Миноры V-LF2 MIN-01..06 и V-LF3 MIN-01..02 подтверждены как исправленные.

## Проверки (факт / свидетельства)

| Проверка | Результат | Свидетельство |
|---|---|---|
| V-LF2-BLOCK-01 node->cell контракт | PASS | `classifier.node_grid_to_cell` усредняет 4 угла узла (`classifier.py:60-99`); `classify_landforms` принимает `input_is_node: bool = False` и при True делает `field = node_grid_to_cell(field)` до классификации (`classifier.py:163-215`); docstring фиксирует контракт cell `[ny][nx]` / node `[ny+1][nx+1]` и явный флаг (`classifier.py:1-11,169-200`). |
| V-LF2-BLOCK-01 wiring | PASS | `field.py:1020-1023`: `apply_classifier_to_extras(field, extras, width=width, height=height, input_is_node=True)`. |
| V-LF2-BLOCK-01 e2e 24x12 | PASS | `solve_planet(12345, 360, 180, PlanetParams(grid=(24,12)), 'pcg32', extras)` => `FIELD_NODE_SHAPE 13 25`, `EXTRAS_CLASS_CELL_SHAPE 12 24`, `EXTRAS_ID_CELL_SHAPE 12 24`, `CLASSIFIER_ID topography.landform_classifier`, `E2E_24x12_PASS True`. |
| V-LF2-MIN-01 слабые assertions | PASS | `tests/test_landforms_classifier.py:116-124`: plateau/interior закреплён как `== LandformClass.PLATEAU`; ниже-уровня-моря впадина закреплена как `== LandformClass.SHELF` с пояснением причины; `NONE` из допуска исключён. |
| V-LF2-MIN-02 итоговая строка | PASS | `test_landforms_classifier.py:229`: `T-LF-05 result: {'ALL OK' if FAILURES == 0 else str(FAILURES) + ' FAILURE(S)'}`; фактический запуск печатает `T-LF-05 result: ALL OK`. |
| V-LF2-MIN-03 условный wiring / extras-only | PASS (документированно) | wiring остаётся под `if extras is not None` (`field.py:1006-1023`), но контракт явно задокументирован: `apply_classifier_to_extras` всегда возвращает result dict, пишет в extras только при наличии dict (`classifier.py:256-293`); `solve_planet` сохраняет контракт `(plates, field)`. Решение соответствует допустимой альтернативе из замечания ("документировать или всегда материализовать слой"). |
| V-LF2-MIN-04 декларативная проверка writer | PASS | `test_landforms_classifier.py:177-199`: собирает builtin manifests + classifier manifest, проверяет что только `topography.landform_classifier` пишет `topography.landform_*`, и что каждый non-classifier manifest не пересекается с `CLASSIFIER_WRITES`. |
| V-LF2-MIN-05 тип IS_MASKS | PASS | `schema.py:11,136-152`: `from collections.abc import Callable`; `IS_MASKS: dict[str, Callable[[int], bool]] = ...`. |
| V-LF2-MIN-06 is_landform unknown name | PASS | `schema.py:117-133`: unknown name -> `KeyError` с перечислением валидных имён (`from None`); тест фиксирует typo `mountin` и наличие `mountain` в сообщении (`test_landforms_classifier.py:201-215`). |
| V-LF3-MIN-01 mojibake | PASS | `terrain_flow.py` и `tests/test_terrain_wind_registry.py` читаются как чистый UTF-8; проверка байтов: `utf8_ok replacement_chars 0 triple_q 0` для обоих файлов. |
| V-LF3-MIN-02 max_drag_fraction legacy kwarg | PASS | `wind.apply_terrain_flow` принимает `max_drag_fraction: float = 0.6` (`wind.py:272-283`) и пробрасывает в legacy `TerrainFlowConfig(..., max_drag_fraction=max_drag_fraction)` (`wind.py:306-313`); docstring фиксирует поведение (`wind.py:295-299`). |

## Команды / результаты

Запуск из `tools/planet-gen` (python 3.11.9):

| Команда | Результат |
|---|---|
| `python tests/test_landforms_classifier.py` | rc=0, `T-LF-05 result: ALL OK` (включая node->cell регрессию, writer-check, unknown-name check) |
| `python tests/test_landforms.py` | rc=0, `Итого: все ОК` |
| `python tests/test_terrain_wind_registry.py` | rc=0, `Итог: все ОК` |
| `python tests/test_terrain_wind.py` | rc=0, `Итог: все ОК` |
| `python tests/test_plugins.py` | rc=0, `Итог: всё ОК` |
| `python tests/test_relief.py` | rc=0, `Итог: всё ОК` |
| e2e `solve_planet(12345,360,180,PlanetParams(grid=(24,12)),'pcg32',extras)` | rc=0, field `(13,25)`, class/id `(12,24)`, classifier `topography.landform_classifier`, `E2E_24x12_PASS True` |

## Замечания

Новых блокеров/миноров не выявлено. Незакрытый NOTE из V-LF3 (дублирование `LandformClass` в `terrain_flow.py` vs `landforms/schema.py`, сознательно для развязки волн) остаётся не-дефектом и не входил в LF-F2/V-LF2R.

## Вердикт

`pass` - V-LF2-BLOCK-01 и V-LF2 MIN-01..06 закрыты; V-LF3 MIN-01..02 закрыты; целевые тесты и e2e 24x12 проходят.
