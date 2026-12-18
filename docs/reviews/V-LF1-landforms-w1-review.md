---
id: reviews.v-lf1-landforms-w1
title: "V-LF1 review — W-LF1 landforms system (wave 1)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf1 (HYAI/Reviewer/Executor)"
model: "opencode-go/iceman-contributor-free"
task: "task_mxt632oe_002b_vrbtbr (V-LF1)"
source: "working tree (W-LF1, uncommitted): planetgen/landforms/*, plugins/plateau.py, plugins/volcano.py, planetgen/field.py, tests/test_landforms.py"
---

# V-LF1 — ревью W-LF1 (landforms, wave 1)

## Вердикт

**`доработать`** (1 блокирующее замечание по совместимости/поведению + 2 минорных).

Базовая структура (registry/adapter/context/schema/forms/base), перенос plateau/volcano в канонические формы, legacy-обёртки `plugins/*.py`, provenance и wiring в `field.py` реализованы и подтверждены тестами T-LF-01..04,08 + регрессией `test_plugins.py`. Детерминизм, изоляция RNG, отсутствие тектоники и конфликтов WRITES в пределах заявленного scope выдержаны. Блокер — изменение семантики отключения плагинов (`plugin_dir` falsy/None) и риск загрузки из CWD при `plugin_dir=""`.

## Проверено (факты / доказательства)

- Изменённые/новые файлы (git status): `M tools/planet-gen/planetgen/field.py`, `M tools/planet-gen/plugins/plateau.py`, `M tools/planet-gen/plugins/volcano.py`, `?? tools/planet-gen/planetgen/landforms/` (`__init__`, `schema.py`, `registry.py`, `context.py`, `adapter.py`, `forms/{__init__,base,plateau,volcano}.py`), `?? tools/planet-gen/tests/test_landforms.py`.
- Тесты выполнены:
  - `python tools/planet-gen/tests/test_landforms.py` → **OK** (`Итого: все хорошо`, 24 проверки T-LF-01..04,08).
  - `python tools/planet-gen/tests/test_plugins.py` → **OK** (`итого: всё прошло`, регрессии legacy plugin loader/apply/overrides/activation/error isolation).
- Старый модуль `planetgen/plugins.py` не изменён (совместимый loader/parse_overrides/apply остаётся).

## Соответствие критериям задачи

| Критерий | Статус | Основание |
|---|---|---|
| Детерминизм | PASS | `load_landforms` сортирует builtins по имени и сортирует итоговый список (`registry.py:57-62,78-79`). `apply_landforms` применяет в порядке списка (`registry.py:85-96`). Формы не зависят от порядка dict/FS кроме явной сортировки. |
| RNG изоляция | PASS | `plateau` использует локальный `random.Random(2718)` (`forms/plateau.py:52`), `volcano` — `random.Random(1717)` (`forms/volcano.py:41`). Глобальный `random`/seed не мутируется; внешние RNG не читаются. |
| Отсутствие тектоники | PASS | Формы меняют только `ctx.field[j][i]` (высоты). Нет обращений к плитам/границам/движению/океанической тектонике; manifest/reads/writes ограничены `relief.height` (`schema.py:11-12,22-23`, `default_manifest`). |
| Конфликты WRITES | PASS (с оговоркой) | Оба built-in пишут только `("relief.height",)`. Применение последовательное, порядок детерминирован (plateau → volcano). Реестр не проверяет конфликты reads/writes декларативно — но фактического неразрешённого конфликта нет (одинаковый канал, явный порядок). |
| Совместимость API | PASS (с блокером поведения) | `plugins/plateau.py` и `plugins/volcano.py` — тонкие обёртки, реэкспортируют `NAME, PARAMETERS, activate, apply` (+ best-effort `modify_isolines`) из канонических форм. `LandformContext` = dataclass с тем же контрактом; `PluginContext = LandformContext` alias (`context.py:31-32`). `parse_overrides` делегирует в старый `plugins.parse_overrides` (`registry.py:28-31`). `field.py` сохраняет `extras["pluginSummaries"]` и `pluginsApplied`; добавляет `landformProvenance`/`landforms`. |

## Замечания

| Место | Дефект | Основание | Что исправить | Адресат |
|---|---|---|---|---|
| `tools/planet-gen/planetgen/field.py:1051-1058`, `tools/planet-gen/planetgen/landforms/registry.py:53-66` | **[BLOCKER]** Изменена семантика отключения landforms: раньше `_run_plugins` возвращал `[]` при falsy `plugin_dir` (`if not directory: return []`), теперь builtins грузятся/применяются всегда (`include_builtin=True`). Дополнительно `plugin_dir=""` (пустая строка, falsy в старой логике) теперь не трактуется как `None`: `load_landforms` пройдёт в `Path("")` (существует как CWD) и попробует загрузить legacy-плагины из CWD. | Старое поведение: `field.py` (прежняя версия) — ранний return при falsy directory. Новое: `field.py:1051-1058` передаёт `directory` как есть; `registry.py:60-66` возвращает early только на `directory is None`, а для `""` идёт в `Path(directory).exists()` и `load_legacy`. Это ломает «отключить плагины через plugin_dir=None/""» и может дать неожиданные загрузки. | Восстановить совместимость: трактовать falsy `directory` как отсутствие внешнего каталога (как раньше) **и** явно определить политику для builtins. Варианты: (A) если `directory` falsy — не грузить внешние плагины, но применять builtins (задокументировать как осознанное изменение) и отдельно дать выключатель; (B) полностью сохранить старое поведение при falsy. Плюс: `if not directory: directory = None` / нормализация перед `load_landforms`. | exec-lf1 (W-LF1) |
| `tools/planet-gen/planetgen/landforms/` (`__pycache__/*.pyc`) | **[MINOR]** В рабочем дереве появились неотслеживаемые `__pycache__` артефакты. | `git status` показывает `?? tools/planet-gen/planetgen/landforms/` (каталог целиком); в нём есть `__pycache__`. | Удалить `__pycache__` из рабочей копии/не коммитить; убедиться, что ignore покрывает (обычно уже покрыто, но каталог сейчас untracked целиком). | exec-lf1 / fixer-lf1 |
| `tools/planet-gen/planetgen/field.py:1057`, `tools/planet-gen/planetgen/landforms/registry.py:95` | **[MINOR]** Сообщения об ошибках/недоступности landforms переключены на английский, тогда как соседний legacy-код использует русские сообщения (`plugins.py` печатает «плагин ... не загружен/упал»). | `field.py:1057` → `"Landform directory unavailable: ..."`, `registry.py:95` → `"Landform {name} failed: ..."`. Функционально не влияет. | Необязательно, но лучше унифицировать стиль сообщений в пределах модуля/пайплайна (или оставить как есть, если команда принимает английский). | fixer-lf1 (по желанию) |

## Проверки, которые не делал (ограничение ревью)

- Не запускал полный набор тестов `tools/planet-gen/tests/` (только `test_landforms.py` и `test_plugins.py` по критериям задачи).
- Не запускал генерацию/рендер планеты end-to-end (проверка на уровне кода + unit/regression тестов).
- Не сравнивал с дизайн-документом LF-0 построчно (ревью сфокусировано на критериях задачи: детерминизм, RNG, отсутствие тектоники, WRITES, API compat).

## Итог

W-LF1 закрывает заявленную структуру landforms и перенос plateau/volcano без регрессии существующих plugin-тестов. Для приёмки нужно уточнить/зафиксировать поведение при falsy `plugin_dir` (особенно `""`/`None`) — это единственный блокер.
