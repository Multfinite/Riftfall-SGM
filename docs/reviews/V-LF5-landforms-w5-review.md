---
id: reviews.v-lf5-landforms-w5
title: "V-LF5 review — W-LF5 landforms wave 5 (8 new forms)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf5 (HYAI/Reviewer/Executor)"
model: "commandcode/flint-v1.1:free"
task: "task_mxtd6rha_002y_rcdk88 (V-LF5)"
source: "working tree (W-LF5, uncommitted): tools/planet-gen/planetgen/landforms/forms/{hills,mountain_range,depression_basin,abyssal_hills,mid_ocean_ridge,trench,rift,shelf}.py, landforms/registry.py, tests/test_landforms_forms.py"
---

# V-LF5 — ревью W-LF5 (landforms, wave 5)

## Вердикт

**`доработать`** — 1 основное (pole-row инвариант) + 6 минорных.

## Проверено (факты / доказательства)

| Место | Что проверялось | Доказательство |
|---|---|---|
| `tools/planet-gen/planetgen/landforms/registry.py:19-44` | Регистрация 8 новых форм + plateau/volcano | `BUILTIN` содержит все 10 форм (`abyssal_hills`, `depression_basin`, `hills`, `mid_ocean_ridge`, `mountain_range`, `plateau`, `rift`, `shelf`, `trench`, `volcano`); `forms/__init__.py:3-14` экспортирует их; порядок детерминирован (`sorted(BUILTIN)`, `registry.py:84,106`). Override `hills.count=1` применяется. |
| Манифесты новых форм | id/reads/writes | Для всех 8 форм: `id == lithosphere.relief.<name>`, `reads == ("relief.height",)`, `writes == ("relief.height",)`; ни один не пишет `topography.landform_*` (единственный writer — `topography.landform_classifier`, `schema.py:25-27`). |
| `tools/planet-gen/planetgen/landforms/schema.py:30-68,148-164` | Enum и маски для новых классов | Коды 0..14 (`LANDFORM_CLASS_VALUES == tuple(range(15))`); `IS_MASKS` покрывает все 15 имён; `abyssal_hill=8`, `mid_ocean_ridge=11`, `trench=12`, `rift=13`, `shelf=14`; функции `is_*` для новых имён работают. |
| RNG/детерминизм | локальные `random.Random(seed)` | seeds: hills `2203`, mountain_range `3301`, depression_basin `4407`, abyssal_hills `5519`, mid_ocean_ridge `6611`, trench `7723`, rift `8819` (все различны; plateau `2718`/volcano `1717` не конфликтуют); глобальный `random` не используется (grep по `forms/*.py`: только `random.Random(...)`); тест «детерминизм per form» (два прогона равны) — PASS для всех 8; shelf без RNG (детерминирована). |
| Отсутствие тектоники | grep по 8 новым файлам | В коде новых форм нет обращений к плитам/субдукции/спредингу/тектонике; только упоминания в docstring («no tectonic engine» и т.п.). Тест запрещённых токенов (`plate_velocity`, `subduction`, `spreading_rate`, `lithosphere`) проходит для всех 8. |
| Pole-row (constancy) | применение форм к полю с константными строками полюсов | После применения форм строки `0` и `ny` остаются константными (все значения в строке равны); сквозной apply всех 10 встроенных форм — pole rows constant, все значения finite. |
| Совместимость W-LF1/W-LF2 | регрессии | `test_landforms.py`, `test_landforms_classifier.py`, `test_plugins.py`, `test_terrain_wind.py`, `test_relief.py` — 0 `[FAIL]`; `mesh_pipeline.py` компилируется (`py_compile`), `test_relief.py` (28 `[ok]`, 0 FAIL). |
| Тест W-LF5 | `tools/planet-gen/tests/test_landforms_forms.py` | rc=0, `W-LF5 result: ALL OK`, 0 FAIL (регистрация, id/reads/writes, apply-мутации, no-NaN, determinism, no-tectonic tokens, provenance). |

## Замечания

| ID | Severity | Место | Дефект | Основание | Что исправить | Адресат |
|---|---|---|---|---|---|---|
| V-LF5-BLOCK-01 | BLOCKER | `tools/planet-gen/planetgen/landforms/forms/{hills,depression_basin,mid_ocean_ridge,trench,rift}.py` (`_collapse_poles`) | `_collapse_poles` перезаписывает строки полюсов значением = среднему строки **после** модификации, т.е. значение константы строки полюса меняется; для hills строка row0: 500.0 → 990.33; depression_basin rowN: 440.0 → −1257.29; mid_ocean_ridge row0: 500.0 → 1479.19; trench rowN: 440.0 → −1511.67; rift rowN: 440.0 → −89.24 | Инвариант pole-row требует, чтобы строки полюсов оставались константными; текущая реализация гарантирует константность, но не сохранность значений (строка полюса перезаписывается средом изменённой строки) | Сохранить значения строк полюсов до модификаций и восстанавливать их после (или исключить jj=0/ny из модификационных циклов); зафиксировать контракт: pole row = прежнее значение | exec-lf5 |
| V-LF5-MIN-01 | MINOR | `tools/planet-gen/tests/test_landforms_forms.py:150` | Строка `check` без вызова (no-op); `changed` считается, но нигде не проверяется | Проверка «shelf modifies near-coast ocean» фактически не утверждается (используется `out != coast`, что может быть выполнено за счёт изменений не у поближённых к берегу) | Заменить на `check(f"W-LF5 shelf modifies near-coast ocean (changed={changed})", changed > 0, ...)` | exec-lf5 / fixer |
| V-LF5-MIN-02 | MINOR | `tools/planet-gen/planetgen/landforms/forms/{mid_ocean_ridge,trench,mountain_range}.py` | Гейтинг неоднороден: `mid_ocean_ridge` (`activate` не проверяет наличие ocean-кандидатов) и `trench` при отсутствии ocean-кандидатов падают в fallback на **любые** клетки (`mid_ocean_ridge.py:60-62`, `trench.py:58-60`) и изменяют земли, хотя задокументированы как океанские; `mountain_range` (`activate` без требования land-клеток, `mountain_range.py:53-58` fallback на любые клетки в полосе) может создавать хребт на океане; у `hills`/`depression_basin`/`abyssal_hills` активация требует matching cells | Семантика форм (ocean-only / land-based) нарушается в вырожденном поле | Убрать fallback на все клетки для ocean-only форм (`mid_ocean_ridge`, `trench`); требовать matching cells в `activate` для `mountain_range`; зафиксировать правила | exec-lf5 |
| V-LF5-MIN-03 | MINOR | `tools/planet-gen/planetgen/landforms/forms/*.py` (8 файлов) | Дублирование `_collapse_poles` (2 копии в каждом файле) и общей геометрии (задумка A1: общая математика — в `forms/base.py`, без дублирования) | Дизайн `docs/plans/landforms-design.md` §A1: «общая математика (distance/azimuth/smooth falloff) — в forms/base.py или utils.py, без дублирования» | Вынести общий pole-collapse и базовые distance/azimuth хелперы в `forms/base.py` | exec-lf5 / fixer |
| V-LF5-MIN-04 | MINOR | `tools/planet-gen/planetgen/landforms/forms/shelf.py:20-31` | `_is_near_land` определён, но не используется (в `apply` дублируется inline-логика с `original`) | Мёртвый код | Удалить `_is_near_land` или использовать его | exec-lf5 |
| V-LF5-MIN-05 | MINOR | `tools/planet-gen/planetgen/landforms/forms/{hills,depression_basin,abyssal_hills,trench,rift,mid_ocean_ridge}.py` | Расхождение defaults между `activate` и `apply`: activate проверяет `count>0`/`depth/height_m>0` (defaults 0), apply берёт defaults 18/260.0 (hills), 3/900.0 (depression_basin), 40/180.0 (abyssal_hills), 2/2500.0 (trench), 2/700.0 (rift), 2/1200.0 (mid_ocean_ridge) | При вызове без params activate говорит "выключена", а apply по умолчанию включён с другими параметрами | Привести defaults в activate и apply к одному набору | exec-lf5 |
| V-LF5-MIN-06 | MINOR | `tools/planet-gen/planetgen/landforms/forms/{hills,depression_basin,abyssal_hills}.py` (`if not pts: return`) | При пустых candidates формы с early-return не вызывают `_collapse_poles`, поэтому pole-row инвариант не восстанавливается (в т.ч. для ввода с непустыми (non-constant) строками полюсов) | Инвариант применяется не для всех форм | Вызывать восстановление pole-row и при раннем return (или не модифицировать строки полюсов в первую очередь) | exec-lf5 |
| V-LF5-MIN-07 | MINOR | `tools/planet-gen/tests/test_landforms_forms.py:166-170` | Защита от тектоники слишком узкая: запрещены только `plate_velocity`, `subduction`, `spreading_rate`, `lithosphere`; не ловятся `plate`, `tectonic`, `spreading` по-общему | Проверка не покрывает реальное требование «без тектоники» | Расширить список запрещённых токенов (grep на `plate|tecton|subduct|spread|seism`) | exec-lf5 / fixer |

## Регрессия (выполнено)

| Проверка | Команда | Результат |
|---|---|---|
| T-LF5 (новые формы) | `python tools/planet-gen/tests/test_landforms_forms.py` | rc=0, `ALL OK`, 0 FAIL |
| Landforms W-LF1 (+LF-F1W1) | `python tools/planet-gen/tests/test_landforms.py` | rc=0, 0 FAIL |
| Classifier (W-LF2) | `python tools/planet-gen/tests/test_landforms_classifier.py` | rc=0, 0 FAIL |
| Legacy plugin loader | `python tools/planet-gen/tests/test_plugins.py` | rc=0, 0 FAIL |
| Terrain wind (W-LF3) | `python tools/planet-gen/tests/test_terrain_wind.py` | rc=0, 0 FAIL |
| Relief | `python tools/planet-gen/tests/test_relief.py` | rc=0, 28 `[ok]`, 0 FAIL |
| mesh_pipeline.py | `python -m py_compile tools/planet-gen/planetgen/climate/mesh_pipeline.py` | OK (IndentationError отсутствует в текущем дереве) |

Дополнительно проверено скриптами: `load_landforms(None)` возвращает 10 форм в порядке `sorted`; override `hills.count=1` применяется; применение всех 10 встроенных форм к синтетическому полю не падает, все значения finite, pole rows constant.

## Ограничения

- Полный набор `tools/planet-gen/tests/` не запускался (только целевые W-LF5-тесты + регрессии landforms/plugins/classifier/relief/terrain_wind, как требовалось задачей).
- end-to-end генерация планеты не выполнялась.
- Значения строк полюсов после форм (V-LF5-BLOCK-01) не закреплены тестом — тест W-LF5 не проверяет pole-row поведение; требуется тест на сохранность значений.

## Итог

W-LF5 закрывает регистрацию 8 форм, детерминизм/RNG изоляцию, отсутствие тектоники и совместимость с W-LF1/W-LF2; основное — неверное восстановление строк полюсов (`_collapse_poles` перезаписывает их средом изменённой строки) и миноры (no-op проверка в тесте, неоднородный гейтинг, дублирование, dead code, слабая anti-tectonics проверка).
