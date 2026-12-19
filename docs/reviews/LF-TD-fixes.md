---
id: reviews.lf-td-fixes
title: "LF-TD fixes (A-F: дедуп enum, pole-тесты, helper, ocean-rule, phi provenance, reserved codes)"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-19"
executor: "fixer-final (HYAI/Fixer/Executor)"
model: "commandcode/beam-contributor:free"
source: "сообщение КВУ/лида LF-TD; docs/audits/A-LF3... (миноры M4 и др.)"
---

# LF-TD fixes — техдолг после A-LF3R/W-LF1..W-LF7

## A) Дедупликация `LandformClass`
- `planetgen/climate/terrain_flow.py`: удалён локальный `IntEnum LandformClass`; импортирован канонический `from ..landforms.schema import LandformClass`. Циклического импорта нет (climate -> landforms.schema; landforms не импортирует climate).

## B) Pole invariant тесты
- `tests/test_landforms_forms.py`: добавлены проверки, что после `apply` ridge/canyon/impact_crater/dune_field полюсные строки (row 0 и row N) константны (через `collapse_poles`).

## C) Distance/azimuth helper
- `planetgen/landforms/forms/base.py`: добавлены `local_xy_deg` и `great_circle_deg` (тот же числовой результат).
- `plateau.py` и `volcano.py` переведены на `great_circle_deg` (эталон). Остальные формы оставлены как есть (безопасность/стоимость; их формулы совпадают по конвенции, но точечная замена не обязательна).

## D) mountain_range ocean rule
- `mountain_range.py`: docstring фиксирует land-only (кандидаты `height > 0`, без fallback на океан).
- `tests/test_landforms_forms.py`: тест activate=False и отсутствия изменений на all-ocean поле.

## E) Mesh phi provenance
- `planetgen/climate/wind.py`: добавлен `phiStage='pre-terrain-helmholtz'` в diagnostics (terrain_diag) и комментарий; числа не менялись.

## F) Classifier коды 9/10 reserved
- `landforms/schema.py`: комментарий у `IMPACT_CRATER=9`/`DUNE_FIELD=10`.
- `landforms/classifier.py`: пояснение в docstring.
- `docs/contracts/climate-mesh-contract.md`: короткая заметка о reserved-кодах и масках.

## Проверки (PYTHONIOENCODING=utf-8, из tools/planet-gen)
Все перечисленные тесты rc=0: test_landforms, test_landforms_forms, test_landforms_classifier, test_terrain_wind, test_terrain_wind_registry, test_mesh_landforms, test_fullsphere, test_plugins, test_relief, test_climate_wind_mesh.

## Оставлено
- Остальные формы не переведены на helper (C) — не требуется; поведение не менялось.
- Авто-детекция кратеров/дюн по height/slope не добавлялась (пункт F — только документация reserved).