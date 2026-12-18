---
id: reviews.lf-f2-fixes
title: "LF-F2 fixes (V-LF2 BLOCKER+minors по W-LF2, V-LF3 minors по W-LF3) — cell-сетка class/id, assertions, wiring, writer-check, типы, кодировка, max_drag_fraction"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
executor: "fixer-lf2 (HYAI/Fixer/Executor)"
model: "commandcode/crux-alpha:free (продолжение после исчерпания лимита opencode/mimo-v2.6-flash-free; модель отлична от exec-lf2 glyph-cluster, reviewer-lf2 flint, exec-lf3 subq-savant, reviewer-lf3 iceman)"
source: "docs/reviews/V-LF2-landforms-w2-review.md (BLOCKER V-LF2-BLOCK-01 + MIN-01..06), docs/reviews/V-LF3-landforms-w3-review.md (MIN-01..02); задача task_mxtbg0s1_002r_illme1 (LF-F2)"
---

# LF-F2 fixes — замечания V-LF2 (W-LF2) и V-LF3 (W-LF3)

## Объём и зона

Исправлены замечания:

- **V-LF2 (W-LF2):** BLOCKER V-LF2-BLOCK-01 (форма слоя `landform_class`/`landform_id`), миноры V-LF2-MIN-01..06.
- **V-LF3 (W-LF3):** V-LF3-MIN-01 (mojibake кодировки), V-LF3-MIN-02 (асимметрия legacy-kwargs `max_drag_fraction`).

Файлы, изменённые этим прогоном (точечные правки, минимально необходимые):

- `tools/planet-gen/planetgen/landforms/classifier.py` — node→cell преобразование, явный флаг `input_is_node`, docstring-контракт cell-сетки; документирование extras-only.
- `tools/planet-gen/planetgen/landforms/schema.py` — тип `IS_MASKS` (`Callable`), понятная ошибка `is_landform` для неизвестного имени.
- `tools/planet-gen/planetgen/field.py` — production-wiring: `input_is_node=True` в вызове классификатора; комментарий о контракте cell и extras-only (MIN-03).
- `tools/planet-gen/planetgen/climate/wind.py` — legacy-kwarg `max_drag_fraction` в `apply_terrain_flow` (V-LF3-MIN-02).
- `tools/planet-gen/tests/test_landforms_classifier.py` — усилены assertions (MIN-01), починен печатный итог (MIN-02), добавлены регрессии node→cell, единственного writer, `is_landform` (MIN-04/06).

Без дополнительных правок (проверено, уже чисто в рабочем дереве):

- `tools/planet-gen/planetgen/climate/terrain_flow.py`, `tools/planet-gen/tests/test_terrain_wind_registry.py` — V-LF3-MIN-01 (mojibake). На момент продолжения задачи файлы уже были валидным UTF-8 с читаемой кириллицей (пере-кодировка присутствовала в рабочем дереве после прерванного первого прогона LF-F2). Я независимо подтвердил полноту и отсутствие повреждённых литералов (см. раздел V-LF3-MIN-01); повторно перекодировать не потребовалось.

---

## V-LF2-BLOCK-01 — форма слоя: node `[ny+1][nx+1]` → cell `[ny][nx]`

### Проблема (ревьюер, BLOCKER)

По контракту (`docs/plans/landforms-design.md` §4.1, открытый вопрос Q-LF4) новые геополя (`topography.landform_class`, `topography.landform_id`) — **cell** `[ny][nx]`, тогда как `elevation_m` — **node** `[ny+1][nx+1]`. `build_field`/`solve_planet` формируют node-график (`field.py`: циклы `range(ny + 1)` / `range(nx + 1)`), а `apply_classifier_to_extras`/`classify_landforms` копировали форму входа («same shape as field»). При сквозном прогоне `solve_planet` (grid `(24,12)`, seed `12345`) extras получали `(13,25)` вместо cell `(12,24)`. Синтетический тест T-LF-05 подавал cell-вход `(9,12)` и закреплял «same shape», поэтому расхождение не ловилось.

### Первопричина

У классификатора не было явного контракта сетки и границы node/cell: входной height-слой из генератора — node, а выходные геополя должны быть cell; преобразование нигде не выполнялось. Автоопределение по форме ненадёжно: по `(13,25)` нельзя отличить node-сетку `(12,24)` от настоящего cell-поля `13×25`.

### Правка

1. `classifier.py` — добавлен явный преобразователь:

   ```python
   def node_grid_to_cell(field):
       # [ny+1][nx+1] node -> [ny][nx] cell; среднее 4 углов ячейки:
       # cell[j][i] = 0.25*(node[j][i]+node[j+1][i]+node[j][i+1]+node[j+1][i+1])
   ```

   Та же конвенция 4-углового среднего, что в sampling/preview (`cli.py`: `0.25*(f[:-1,:-1]+f[1:,:-1]+f[:-1,1:]+f[1:,1:])`); cell-центры соответствуют конвенции `lat/lon = центр ячейки` в sampling/pipeline.

2. `classify_landforms(...)` и `apply_classifier_to_extras(...)` получили явный параметр `input_is_node: bool = False`. При `True` node-поле сначала усредняется в cell; выходные `landform_class`/`landform_id` всегда имеют **cell**-форму `[ny][nx]`. Docstring фиксирует: вход по умолчанию cell `[ny][nx]`; node `[ny+1][nx+1]` (как у `build_field`/`solve_planet`) требует `input_is_node=True`; почему преобразование явное (формы недостаточно для авто-детекта).

3. `field.py` (`solve_planet`, единственный production-вызов): node-поле `field` передаётся с `input_is_node=True`. Перед вызовом `_run_plugins` и freeboard не меняют размеры; `field` остаётся `(ny+1, nx+1)` (подтверждается и `_land_mask_from_labels(..., len(field[0])-1, len(field)-1)`).

### Регрессионные проверки

В `tests/test_landforms_classifier.py` добавлены:

- `node_grid_to_cell`: форма `3×3 node -> 2×2 cell`; точное 4-угловое среднее (`cell[0][0]=10.0`, `cell[1][1]=30.0` на известной сетке).
- `classify_landforms(input_is_node=True)` на node `(13,25)` → class/id `(12,24)`.
- путь с флагом даёт тот же результат, что и предварительное усреднение `node_grid_to_cell` + cell-классификация.
- `apply_classifier_to_extras(..., input_is_node=True)` пишет в extras cell `(12,24)` class/id.

Сквозной прогон реального генератора (воспроизведение сценария ревьюера, grid `(24,12)`, seed `12345`, `pcg32`):

```
FIELD_NODE_SHAPE 13 25 (expect ny+1,nx+1 = 13 25)
EXTRAS_HAS_CLASS True ID True
EXTRAS_CLASS_CELL_SHAPE 12 24 (expect ny,nx = 12 24)
EXTRAS_ID_CELL_SHAPE 12 24
E2E_BLOCKER_FIX PASS
CLASSIFIER_ID topography.landform_classifier
rc=0
```

То есть было (по V-LF2) extras `(13,25)` → стало `(12,24)` при node-field `(13,25)`.

---

## V-LF2-MIN-01 — усилить слабые assertions T-LF-05 (не допускать NONE)

**Проблема:** проверки допускали `LandformClass.NONE` и нерелевантные классы, поэтому не могли упасть, если ячейка не классифицирована.

Фактические детерминированные классы проб (прогон текущего классификатора на синтетическом поле теста):

- плато `classes[5][10]` = `PLATEAU` (плоское высокое поле 1200 м, все соседи идентичны; slope≈0, prominence≈0; срабатывает правило plateau, не mountain — нет ни уклона, ни выступа).
- «депрессия» `classes[2][3]` = `SHELF`: замкнутая впадина задана **ниже уровня моря** (`-120` м), поэтому это мелководный океан/внутреннее море; ветка суши (и `BASIN`) не применяется, а по порогу глубины (`z >= shelf_depth_m=-200`) ячейка → `SHELF`.

**Правка (`test_landforms_classifier.py`):**

- `plateau/interior`: `in (PLATEAU, HILL, MOUNTAIN, NONE, RIDGE)` → точное `== LandformClass.PLATEAU`; комментарий почему.
- `depression`: `in (BASIN, CANYON, NONE, HILL, SHELF)` → точное `== LandformClass.SHELF`; проверка переименована в «enclosed below-sea-level hollow classified as shelf» с комментарием, что `BASIN` — только для суши, а ниже уровня моря впадина — это shelf по текущим height/slope-правилам. `NONE` и несовпадающие классы убраны из допусков.

Замечание вне дефекта (остаточное из V-LF2, не блокер): отдельный синтетический случай настоящей **наземной** депрессии (выше уровня моря, ниже соседей) в T-LF-05 не покрыт; текущая фикстура уходит ниже моря и корректно даёт shelf. Это расширение покрытия, а не исправление слабой проверки; в LF-F2 не добавлялось, чтобы не перестраивать детерминированную фикстуру.

---

## V-LF2-MIN-02 — garbled summary print

В `tests/test_landforms_classifier.py` итоговая строка содержала литералы `?????`/`??? ??`/`?????????` (потерянная при кодировке кириллица). Заменена на читаемый ASCII-итог в стиле остального англоязычного файла:

```python
print(f"\nT-LF-05 result: {'ALL OK' if FAILURES == 0 else str(FAILURES) + ' FAILURE(S)'}")
```

Прогон: `T-LF-05 result: ALL OK`.

---

## V-LF2-MIN-03 — условный wiring классификатора (extras-only)

**Проблема:** классификатор вызывался только при `extras is not None`; без extras слой `landform_class`/`landform_id` не формировался (некуда записать). Ревьюер допускал два варианта: всегда формировать слой либо явно зафиксировать, что он доступен только через extras.

**Правка (выбран вариант «явно зафиксировать», минимальный, без изменения контракта возврата):**

- Комментарий в `field.py` у блока `if extras is not None:` и docstring `apply_classifier_to_extras` явно фиксируют: слой — диагностический, материализуется **только в `extras`**; при `extras=None` классификатор не вызывается (нет выходного канала, а возвращаемый контракт `solve_planet` — `(plates, field)` — не меняется); production-путь `cli.py` всегда передаёт extras.
- `apply_classifier_to_extras` по-прежнему всегда возвращает result-dict (class/id/manifest/stats); в extras записывает только когда он передан. Поведение для `extras=None` не изменилось (раньше вызов вообще не происходил в `field.py`; helper сам по себе уже возвращал result без записи).

---

## V-LF2-MIN-04 — декларативная проверка единственного writer

**Проблема:** единственность writer `topography.landform_classifier` проверялась ревьюером вручную (grep); не было автоматической проверки, что другой манифест не пишет `topography.landform_*`.

**Правка (тест в `test_landforms_classifier.py`):**

```python
all_manifests = [lf.manifest for lf in load_landforms(None, include_builtin=True)]
all_manifests.append(classifier_manifest())
landform_writers = [m.id for m in all_manifests if set(m.writes) & set(CLASSIFIER_WRITES)]
check(... landform_writers == [CLASSIFIER_ID])
for manifest in all_manifests:   # каждый не-classifier манифест не пересекается с CLASSIFIER_WRITES
    ...
# classifier_manifest().id == CLASSIFIER_ID и writes == CLASSIFIER_WRITES
```

`load_landforms(None, include_builtin=True)` детерминированно даёт встроенные `plateau`/`volcano` (их writes = `relief.height`), без обращения к ФС (falsy directory → только builtin, см. LF-F1W1). Проверка падает, если любой другой манифест объявит запись в `topography.landform_class/id`. Прогон:

```
[ok] T-LF-05 only classifier writes topography.landform_*
[ok] T-LF-05 manifest lithosphere.relief.plateau does not write landform_*
[ok] T-LF-05 manifest lithosphere.relief.volcano does not write landform_*
[ok] T-LF-05 classifier manifest id/writes exact
```

---

## V-LF2-MIN-05 — тип `IS_MASKS`

`schema.py`: аннотация `dict[str, callable]` (встроенная функция, не тип; `get_type_hints` не резолвился) заменена на:

```python
from collections.abc import Callable
IS_MASKS: dict[str, Callable[[int], bool]] = { ... }
```

Проверка: `typing.get_type_hints(schema)["IS_MASKS"]` → `dict[str, collections.abc.Callable[[int], bool]]`.

---

## V-LF2-MIN-06 — `is_landform` KeyError на неизвестном имени

**Проблема:** `LANDFORM_CLASS_BY_NAME[name]` бросал непрозрачный `KeyError` для опечатки в имени.

**Правка (`schema.py`):**

```python
try:
    code = LANDFORM_CLASS_BY_NAME[name]
except KeyError:
    valid = ", ".join(sorted(LANDFORM_CLASS_BY_NAME))
    raise KeyError(f"unknown landform class name {name!r}; valid names: {valid}") from None
return int(value) == code
```

Тест: известное имя работает (`is_landform(MOUNTAIN,"mountain") is True`, для HILL — False); опечатка `"mountin"` бросает `KeyError`, сообщение содержит и опечатку, и валидное имя (`mountain`).

---

## V-LF3-MIN-01 — mojibake в terrain_flow.py / test_terrain_wind_registry.py

**Состояние на момент продолжения:** `planetgen/climate/terrain_flow.py` и `tests/test_terrain_wind_registry.py` уже были валидным UTF-8 с читаемой русской кириллицей (докстроки, комментарии, ValueError-сообщения, литералы теста, включая итог `Итог: все прошло`). Повреждённых последовательностей, которые описывал V-LF3, в байтах рабочей копии не осталось (пере-кодировка присутствовала в дереве после прерванного первого прогона LF-F2).

**Независимая проверка полноты (этот прогон):** побайтовое сканирование 15 файлов контура (`climate/terrain_flow.py`, `climate/wind.py`, `field.py`, `params.py`, `landforms/*.py`, `plugins/plateau.py`, `plugins/volcano.py`, затронутые тесты):

- ошибок декодирования UTF-8: 0;
- символов замены `U+FFFD`: 0;
- классических mojibake-биграмм двойной кодировки: 0;
- прогонов `?{3,}` (потерянная кириллица): 0.

Тесты `test_terrain_wind_registry.py` и `test_terrain_wind.py` зелёные (см. таблицу). Дополнительной правки кодировки не потребовалось; замечание считается закрытым по фактическому состоянию дерева.

---

## V-LF3-MIN-02 — legacy kwargs path: `max_drag_fraction`

**Проблема:** `wind.apply_terrain_flow` в legacy-режиме (`terrain_config is None`) не принимал `max_drag_fraction`, хотя config/params-путь (`TerrainFlowConfig.max_drag_fraction`, `terrain_gwd_max_drag_fraction`) его поддерживал; асимметрия двух способов конфигурации.

**Правка (`climate/wind.py`):**

- в keyword-only сигнатуру `apply_terrain_flow` добавлен `max_drag_fraction: float = 0.6` (дефолт = прежний `TerrainFlowConfig`/`OrographicGravityWaveDragPlugin`);
- в legacy-сборку `TerrainFlowConfig(...)` проброшен `max_drag_fraction=max_drag_fraction`;
- докстрока фиксирует, что параметр доступен и в legacy-kwargs, и через `terrain_config`/`terrain_params`.

Поведение по умолчанию не изменилось (0.6). Проверка:

```
legacy kwarg accepted; maxDragFraction cap=0.05 -> 0.05
config path matches legacy kwarg: True   (u/v array_equal + summary)
default 0.6 maxDragFraction -> 0.1079 (>= capped: True)
signature has max_drag_fraction: True
rc=0
```

---

## Регрессия / тесты

Команды из `tools/planet-gen` (`python tests/<t>.py`), `PYTHONIOENCODING=utf-8`:

| Тест | Назначение | Результат |
|---|---|---|
| `test_landforms_classifier.py` | T-LF-05: enum/маски/classifier + новые регрессии BLOCKER/MIN-04/06 | rc=0, **56 `[ok]`, 0 `[FAIL]`**, `T-LF-05 result: ALL OK` |
| `test_terrain_wind_registry.py` | T-LF-06: registry/config/class-binding + V-LF3-MIN-02 | rc=0, `Итог: все прошло` |
| `test_terrain_wind.py` | регрессия legacy terrain wind (mountain/depression) | rc=0, `Итог: все прошло` |
| `test_landforms.py` | W-LF1 + LF-F1W1 (loader/adapter/legacy) | rc=0, `Итого: все хорошо` |
| `test_plugins.py` | legacy plugin loader (битый .dll — ожидаемая обработка) | rc=0, `итого: всё прошло` |
| `test_relief.py` | relief/берег | rc=0, `итого: всё прошло` |
| e2e `solve_planet(12345, 360, 180, PlanetParams(grid=(24,12)), "pcg32", extras)` | BLOCKER: node field → cell extras | `E2E_BLOCKER_FIX PASS`, field `(13,25)`, extras class/id `(12,24)`, rc=0 |

Полный набор `tools/planet-gen/tests/` и полноразмерная генерация 1440×720 в рамках LF-F2 не запускались (ревью V-LF2/V-LF3 также были точечными); сквозной BLOCKER-воспроизведение выполнено на малой сетке 24×12, целевые и ближайшие регрессионные наборы зелёные.

## Не входит в LF-F2 (остаточные замечания V-LF2, не блокеры)

Без изменений, как и было отмечено V-LF2 как не блокирующие: семантика `landform_id` (id связной компоненты, 0 для `none`) стоит отдельно зафиксировать в контракте; маски `topography.landform_mask.<class>` допустимо вычислять, а не материализовывать; пороги `LandformThresholds` не owner-approved (Q-LF6 open); downstream-передача class/id из extras в terrain-flow — зона W-LF3/W-LF4 (opt-in через аргумент `landform_class`, не через extras). Эти пункты не являются дефектами LF-F2 и в назначенный объём правок не входили.
