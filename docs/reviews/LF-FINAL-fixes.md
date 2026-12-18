---
id: reviews.lf-final-fixes
title: "LF-FINAL fixes (A-LF3 B1 opt-in гейтинг + M1/M2)"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-19"
executor: "fixer-final (HYAI/Fixer/Executor)"
model: "commandcode/beam-contributor:free"
source: "docs/audits/A-LF3-landforms-implementation-audit.md (B1, M1, M2); задача task_mxthr232_003i_9elczn (LF-FINAL, high)"
---

# LF-FINAL fixes — закрытие B1 (opt-in гейтинг экспериментальных форм) + миноры

## Объём и зона

- `tools/planet-gen/planetgen/landforms/forms/*.py` — добавлен флаг `enabled` в `PARAMETERS` и константа `ENABLED` для всех 14 форм: 12 экспериментальных (`False`), legacy `plateau`/`volcano` (`True`).
- `tools/planet-gen/planetgen/landforms/registry.py` — `apply_landforms` пропускает выключенные формы (status `skipped`, detail `disabled`); M1: сообщение об ошибке переведено на русский.
- `tools/planet-gen/planetgen/params.py` — добавлен общий выключатель `landforms_enabled: bool = True` (+ поле в `to_dict`).
- `tools/planet-gen/planetgen/field.py` — `_run_plugins` уважает `landforms_enabled`.
- `tools/planet-gen/planetgen/plugins.py` — `parse_overrides` распознаёт булевы значения (`true/false/...`), чтобы `plugin.<name>.enabled=true` давал Python `True`.
- `tools/planet-gen/tests/test_landforms_forms.py` — provenance-проверки явно включают экспериментальные формы через overrides `enabled=True`.
- `docs/plans/landforms-journal.md` — M2: исправлена TAB/контроль-символьная порча строк 19–38, смысл сохранён.
- `docs/reviews/LF-FINAL-fixes.md` — этот отчёт.

## B1 — opt-in гейтинг экспериментальных форм

### Решение (КВУ)
12 новых форм (`hills`, `mountain_range`, `depression_basin`, `abyssal_hills`, `mid_ocean_ridge`, `trench`, `rift`, `shelf`, `ridge`, `canyon`, `impact_crater`, `dune_field`) по умолчанию выключены (opt-in); legacy `plateau`/`volcano` остаются включёнными. Добавлен общий выключатель `landforms_enabled`. Включение конкретной формы — через `plugin.<name>.enabled=true`.

### Правки
- Каждая форма получила `"enabled": <bool>` в `PARAMETERS` и `ENABLED` на уровне модуля.
- `apply_landforms` проверяет `landform.parameters.get("enabled", getattr(landform, "enabled", True))`; при `False` добавляет provenance `status="skipped"`, `detail="disabled"`, не применяет форму и не считает ошибкой.
- `_run_plugins` возвращает `[]`, если `params.landforms_enabled` ложно.
- `parse_overrides` теперь корректно приводит `true/false` к Python `bool`, так что override `plugin.hills.enabled=true` реально включает форму.

### Результат
На baseline `test_fullsphere.py` (seed `0x5EED`, 12 плит, grid 120×60) применяются только `plateau` и `volcano`; `coast_max=89.8853 > 85`, тест зелёный. Эталон `test_fullsphere.py` не изменялся, формы не удалялись.

## M1 — registry.py:131
Сообщение `print(f"?????? ...")` заменено на `print(f"плагин {landform.name} упал: {error}")` (русский, как в `plugins.py`).

## M2 — docs/plans/landforms-journal.md (строки 19–38)
Удалены управляющие символы (TAB/ESC/BEL) и восстановлены первые буквы слов (`task_…`, `tools/…`, `tests/…`, `apply_landforms`, `expected_builtin`, `exec-lf7` и т.д.). Смысл записей сохранён.

## Проверки

| Проверка | Команда | Результат |
|---|---|---|
| `test_fullsphere.py` | `python tests/test_fullsphere.py` | rc=0, `OK: полная сфера` |
| `test_landforms.py` | `python tests/test_landforms.py` | rc=0, «все хорошо» |
| `test_landforms_classifier.py` | `python tests/test_landforms_classifier.py` | rc=0, `ALL OK` |
| `test_landforms_forms.py` | `python tests/test_landforms_forms.py` | rc=0, `ALL OK` |
| `test_terrain_wind.py` | `python tests/test_terrain_wind.py` | rc=0, «Итог: всё прошло» |
| `test_terrain_wind_registry.py` | `python tests/test_terrain_wind_registry.py` | rc=0, `ALL OK` |
| `test_mesh_landforms.py` | `python tests/test_mesh_landforms.py` | rc=0, `ALL OK` |
| `test_plugins.py` | `python tests/test_plugins.py` | rc=0, «всё прошло» |
| `test_relief.py` | `python tests/test_relief.py` | rc=0, «итого: всё прошло» |

## Соседний функционал
- Legacy `plateau`/`volcano` остаются включёнными по умолчанию.
- Direct `module.apply` в тестах форм работает независимо от гейтинга (гейтинг действует на уровне `apply_landforms`).
- `landforms_enabled=False` полностью отключает landforms (включая legacy).
- Override `plugin.<name>.enabled=true` включает экспериментальную форму.

## Итог
B1 закрыт opt-in гейтингом: baseline `test_fullsphere.py` зелёный на `plateau`/`volcano` (89.89), 12 новых форм доступны по запросу. M1 и M2 закрыты. Все указанные тесты rc=0.