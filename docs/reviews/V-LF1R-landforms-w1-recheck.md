---
id: reviews.v-lf1r-landforms-w1-recheck
title: "V-LF1R recheck review — W-LF1 landforms after LF-F1W1"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf1r (HYAI/Reviewer/Executor)"
model: "opencode-go/subq-savant-1.4-free"
task: "task_mxt90gvq_002j_cggmb5 (V-LF1R)"
source: "working tree (uncommitted): tools/planet-gen/planetgen/landforms/{registry,adapter}.py, tools/planet-gen/planetgen/field.py, tools/planet-gen/tests/test_landforms.py; fixes report docs/reviews/LF-F1W1-fixes.md"
---

# V-LF1R — повторная проверка W-LF1 после LF-F1W1

## Вердикт

**`принято` (pass).** Блокер V-LF1 закрыт: falsy `plugin_dir`/`directory` (`None` и `""`)
трактуется как «нет внешнего каталога», `Path("")`/CWD больше не используется, политика
встроенных лендформов явно задокументирована. Оба minor закрыты: язык сообщений выровнен
по русскому стилю `plugins.py`, неотслеживаемые `__pycache__` удалены, а вновь создаваемые
покрыты `.gitignore`. Регрессий не обнаружено.

## Проверено (факты / доказательства)

| Место | Что проверялось | Доказательство |
|---|---|---|
| `tools/planet-gen/planetgen/landforms/registry.py:52-70` | **[BLOCKER]** falsy `directory` → только встроенные | `if not directory: return landforms` (строка 68) стоит после загрузки builtins и до `Path(directory)`; `""` не доходит до `Path("")`/CWD. Docstring (56-60) фиксирует семантику: falsy = нет внешнего каталога; builtins при `include_builtin=True`; выключатель — `include_builtin=False`. |
| `tools/planet-gen/planetgen/field.py:1042-1074` | Проброс `plugin_dir` без изменения | `directory = getattr(params, "plugin_dir", None)` (1057) передаётся как есть в `load_landforms(directory, overrides, include_builtin=True)` (1060); семантика кратко повторена в docstring (1049-1053). |
| `tools/planet-gen/tests/test_landforms.py:104-143` | Воспроизведение блокера | В tmp-каталоге с `rogue.py` и CWD=tmp: `load_landforms(None)` и `load_landforms("")` → `{plateau, volcano}`; `load_landforms(None, include_builtin=False)` → `[]`; `load_landforms(str(tmp))` → `{plateau, rogue, volcano}`; сквозной `field._run_plugins(..., plugin_dir="")` → applied `{plateau, volcano}`. Все 5 проверок `[ok]`. |
| `tools/planet-gen/planetgen/landforms/registry.py:104`, `adapter.py:41`, `field.py:1062` | **[MINOR]** язык ошибок | Все сообщения русские, как в legacy `plugins.py`: `плагин {name} упал: {error}`, `плагин {name}: нет функции apply`, `каталог landforms недоступен: {error}`. Английских сообщений в `landforms/*` не осталось (grep `raise`/`print(` — только эти строки и `NotImplementedError` в `forms/base.py`). |
| `__pycache__` | **[MINOR]** неотслеживаемые артефакты | `git status --porcelain --untracked-files=all` не показывает `__pycache__`; `.gitignore` покрывает (`__pycache__/`, `*.py[cod]` — корневой `.gitignore:17-18`; `tools/planet-gen/.gitignore:1`); `git check-ignore` подтверждает игнор для `landforms/__pycache__`. |
| `tools/planet-gen/planetgen/landforms/forms/*.py`, `plugins/{plateau,volcano}.py` | Отсутствие побочных изменений | Формы не тронуты правкой: локальные `random.Random(2718)` / `random.Random(1717)` (изоляция RNG), правки только `ctx.field[j][i]` (нет тектоники), manifest reads/writes = `relief.height`; `plugins/*.py` по-прежнему делегируют канонические `NAME/PARAMETERS/activate/apply` (+ best-effort `modify_isolines`). |

## Регрессия (выполнено в корне репозитория)

| Проверка | Команда | Результат |
|---|---|---|
| Landforms (T-LF-01..04,08 + LF-F1W1) | `python tools/planet-gen/tests/test_landforms.py` | rc=0, 29 `[ok]`, 0 `[FAIL]` |
| Legacy plugin loader | `python tools/planet-gen/tests/test_plugins.py` | rc=0, без FAIL |
| Relief | `python tools/planet-gen/tests/test_relief.py` | rc=0, без FAIL |
| Terrain wind | `python tools/planet-gen/tests/test_terrain_wind.py` | rc=0, без FAIL |

## Остаточные замечания (не блокирующие)

- Выключатель встроенных лендформов существует только на уровне API `load_landforms(include_builtin=False)`; через `PlanetParams`/CLI его нет (`plugin_dir` falsy теперь отключает лишь внешние плагины). Это соответствует варианту (A), разрешённому в V-LF1, и задокументировано; если потребуется полное отключение из конфигурации, стоит добавить параметр (например, `landforms_enabled` или sentinel в `plugin_dir`).

## Ограничения ревью

- Проверял только замечания V-LF1 (блокер + 2 minor) и регрессию вокруг них; полный набор `tools/planet-gen/tests/` и end-to-end генерация планеты не запускались (как и в V-LF1).
- Диффа против состояния, которое ревьюил V-LF1, нет (изменения не закоммичены); проверка велась по текущему рабочему дереву и отчёту `docs/reviews/LF-F1W1-fixes.md`.

## Итог

Все три замечания V-LF1 закрыты, поведение falsy `plugin_dir` восстановлено и зафиксировано тестами, существующие тесты проходят. W-LF1 может быть принят.
