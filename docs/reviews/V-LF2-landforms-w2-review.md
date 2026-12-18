---
id: reviews.v-lf2-landforms-w2
title: "V-LF2 review — W-LF2 landform_class/landform_id слой + classifier (wave 2)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf2 (HYAI/Reviewer/Executor)"
model: "commandcode/flint-v1.1:free"
task: "task_mxt9q788_002m_3jezts (V-LF2)"
source: "working tree (W-LF2, uncommitted): tools/planet-gen/planetgen/landforms/{schema,classifier}.py, tools/planet-gen/planetgen/landforms/__init__.py, tools/planet-gen/planetgen/field.py (apply_classifier_to_extras wiring), tests/test_landforms_classifier.py; регрессии test_landforms.py, test_plugins.py, test_relief.py, test_terrain_wind.py"
---

# V-LF2 — ревью W-LF2 (landform_class/landform_id слой + classifier)

## Вердикт

**`доработать`** (1 блокирующее замечание + 6 минорных).

Блокер — форма слоя `landform_class`/`landform_id` не соответствует контракту
«cell [ny][nx]»: при сквозном прогоне `solve_planet` слой получается node-формой
`[ny+1][nx+1]`. Остальные критерии (enum 0..14, маски `is_*`, единственный
writer `topography.landform_classifier`, детерминизм, отсутствие тектоники,
совместимость с W-LF1) подтверждены тестами и проверками.

## Проверено (факты / доказательства)

| Место | Что проверялось | Доказательство |
|---|---|---|
| `tools/planet-gen/planetgen/landforms/schema.py:24-26,185-192` | Единственный writer | `CLASSIFIER_ID = "topography.landform_classifier"`; `CLASSIFIER_WRITES = ("topography.landform_class", "topography.landform_id")`. Загрузка всех manifests (builtin plateau/volcano + `classifier_manifest()`) показала: ни один landform не пишет `topography.landform_*`; только classifier. |
| `tools/planet-gen/planetgen/landforms/schema.py:29-68` | Enum 0..14 | Коды 0..14 (`none`…`shelf`) совпадают с `docs/plans/landforms-design.md:105` и Q-LF1; `LANDFORM_CLASS_VALUES == tuple(range(0, 15))` (тест, `tests/test_landforms_classifier.py:48-55`). |
| `tools/planet-gen/planetgen/landforms/schema.py:71-152` | Маски `is_*` | 15 функций `is_<name>` + `IS_MASKS` (ключи = имена классов); каждая пара (код, функция) согласована; тест проверяет все 15 (`tests/test_landforms_classifier.py:59-66`). |
| `tools/planet-gen/planetgen/landforms/classifier.py:163-254` | Детерминизм | Без RNG; `label_components` детерминирован (сканирование j→i, flood fill с фиксированным порядком соседей); повторный прогон идентичен (тест 121-124; дополнительно два прогона `solve_planet` дали одинаковые `landform_class`/`landform_id`). |
| `tools/planet-gen/planetgen/field.py:1006-1018` | Порядок и wiring | Плагины (height-модификаторы) применяются до classifier; `apply_classifier_to_extras(field, extras, width=width, height=height)` (field.py:1013) записывает в `extras`: `landform_class`, `landform_id`, `landform_classifier` (manifest id `topography.landform_classifier`). |
| `tools/planet-gen/planetgen/landforms/classifier.py:1-11,60-160` | Отсутствие тектоники | Сигнатура `classify_landforms(field, *, width, height, radius_m, thresholds)` без тектонических аргументов; grep по `planetgen/landforms/` — нет обращений к плитам/границам/движению. |
| `tools/planet-gen/tests/test_landforms_classifier.py` | Тест T-LF-05 | rc=0, 43 `[ok]`, 0 `[FAIL]`. |
| `tools/planet-gen/tests/test_landforms.py` | Регрессия W-LF1 | rc=0, 29 `[ok]`, 0 `[FAIL]` (T-LF-01..04,08 + LF-F1W1). |
| `tools/planet-gen/tests/test_plugins.py`, `tools/planet-gen/tests/test_relief.py`, `tools/planet-gen/tests/test_terrain_wind.py` | Регрессии W-LF1/legacy | rc=0, без `[FAIL]`. |

Дополнительно (сквозной прогон, grid `(nx, ny) = (24, 12)`, seed `12345`):
- `field` имеет форму `[ny+1][nx+1]` = `(13, 25)` (`field.py:712,718` — циклы `range(ny + 1)` / `range(nx + 1)`);
- `extras["landform_class"]` / `extras["landform_id"]` имеют ту же форму `(13, 25)`, а не cell-форму `(12, 24)`;
- маски `IS_MASKS` согласованы с классом: 0 расхождений по всем ячейкам.

## Соответствие критериям задачи

| Критерий | Статус | Основание |
|---|---|---|
| schema enum 0..14 | PASS | `schema.py:29-68`; тест 48-55 |
| маски is_* | PASS | `schema.py:71-152`; тест 59-66 |
| один writer `topography.landform_classifier` | PASS | `schema.py:24-26`; проверено manifests |
| детерминизм | PASS | `classifier.py:224-254`; тест 121-124, два прогона |
| field.py wiring | **FAIL** (форма) | `field.py:1013` + node-форма `[ny+1][nx+1]` вместо контракта cell `[ny][nx]` |
| тесты T-LF-05 (grid class/mask) | PASS (с замечаниями) | 43 `[ok]`, 0 `[FAIL]`; но есть слабые assertions (V-LF2-MIN-01/02) |
| отсутствие тектоники | PASS | grep + сигнатура без тектонических аргументов |
| отсутствие конфликтов WRITES | PASS | только classifier пишет `topography.landform_*` |
| совместимость с W-LF1 | PASS | `test_landforms.py`, `test_plugins.py`, `test_relief.py`, `test_terrain_wind.py` без `[FAIL]` |

## Замечания

| ID | Severity | Место | Дефект | Основание | Что исправить | Адресат |
|---|---|---|---|---|---|---|
| V-LF2-BLOCK-01 | BLOCKER | `tools/planet-gen/planetgen/field.py:1013`, `tools/planet-gen/planetgen/landforms/classifier.py:176` | Форма слоя `landform_class`/`landform_id` = форму входного height-поля | По контракту (`docs/plans/landforms-design.md:97-99`, Q-LF4: «новые геополя (`topography.*`) — cell `[ny][nx]`; `elevation_m` — node `[ny+1][nx+1]») слой должен быть cell `[ny][nx]`. `build_field` формирует node-график `[ny+1][nx+1]` (`field.py:712,718`); `apply_classifier_to_extras` копирует форму input (`classifier.py:176`: «same shape as field»), поэтому при `grid=(24,12)` слой получается `(13, 25)` вместо `(12, 24)`. Тест T-LF-05 использует синтетический cell-вход (9×12) и закрепляет «same shape as field», поэтому рассхождение не ловится. | Передать в classifier cell-grid (вывести cell из node по существующему правилу, напр. усреднение 4 углов как в `cli.py:813-816`) либо явно зафиксировать node-форму и обновить контракт. | exec-lf2 (W-LF2) |
| V-LF2-MIN-01 | MINOR | `tools/planet-gen/tests/test_landforms_classifier.py:116-117` | Слабые семантические проверки | «plateau/interior classified as landform» допускает `LandformClass.NONE`; «depression classified» допускает `BASIN, CANYON, NONE, HILL, SHELF` — проверка не может упасть, если ячейка `NONE`. | Убрать `NONE` (и прочие несовпадающие классы) из допусков; проверять конкретный ожидаемый класс. | exec-lf2 (тесты) |
| V-LF2-MIN-02 | MINOR | `tools/planet-gen/tests/test_landforms_classifier.py:144` | Итоговая строка печати «?????» | Тест печатает мусор вместо читаемого результата (заметка V-LF3-MIN-01 по той же проблеме в соседних файлах). | Исправить вывод итога (`OK`/`FAIL + счётчики`). | exec-lf2 (тесты) |
| V-LF2-MIN-03 | MINOR | `tools/planet-gen/planetgen/field.py:1010-1013` | Классификатор подключён только при `extras is not None` | `solve_planet` без `extras` не формирует слой `landform_class`/`landform_id` (нет куда записать). | Либо всегда формировать слой (в `field`/результат), либо явно зафиксировать, что слой доступен только через `extras`. | exec-lf2 (W-LF2) |
| V-LF2-MIN-04 | MINOR | `tools/planet-gen/planetgen/landforms/` (нет кода) | Нет автоматической проверки единственного writer | Конфликт WRITES (другой плагин пишет `topography.landform_class/id`) не проверяется декларативно; проверен вручную grep'ом. | Добавить проверку: только `classifier_manifest()` пишет `topography.landform_*`. | exec-lf2 / fixer |
| V-LF2-MIN-05 | MINOR | `tools/planet-gen/planetgen/landforms/schema.py:136` | Аннотация `IS_MASKS: dict[str, callable]` | `callable` — встроенная функция, не тип (с `from __future__ import annotations` не падает, но `get_type_hints` не работает). | `dict[str, Callable[[int], bool]]`. | exec-lf2 |
| V-LF2-MIN-06 | MINOR | `tools/planet-gen/planetgen/landforms/schema.py:131-133` | `is_landform(value, name)` падает с `KeyError` на неизвестном имени | Непредсказуемая ошибка для опечатки имени. | Явно проверять `name in LANDFORM_CLASS_BY_NAME` или давать понятное сообщение. | exec-lf2 |

## Регрессия (выполнено)

| Проверка | Команда | Результат |
|---|---|---|
| T-LF-05 (классификатор, enum, маски, детерминизм, extras) | `python3 tools/planet-gen/tests/test_landforms_classifier.py` | rc=0, 43 `[ok]`, 0 `[FAIL]` |
| Landforms W-LF1 (T-LF-01..04,08 + LF-F1W1) | `python3 tools/planet-gen/tests/test_landforms.py` | rc=0, 29 `[ok]`, 0 `[FAIL]` |
| Legacy plugin loader | `python3 tools/planet-gen/tests/test_plugins.py` | rc=0, без `[FAIL]` |
| Relief | `python3 tools/planet-gen/tests/test_relief.py` | rc=0, без `[FAIL]` |
| Terrain wind (регрессия) | `python3 tools/planet-gen/tests/test_terrain_wind.py` | rc=0, без `[FAIL]` |

## Остаточные замечания (не блокирующие)

- Семантика `landform_id`: `label_components` присваивает id компонента связной
  области одного класса (0 — для `none`). Дизайн говорит «id конкретного
  объекта (для вулкана/плато/озёрной впадины)» — наблюдаемое соответствие не
  описано в контракте; стоит зафиксировать.
- Маски `topography.landform_mask.<class>` не материализованы (design: «можно
  не материализовать, а вычислять»); `IS_MASKS` покрывают выборку классов.
- Пороги классификации (`LandformThresholds`) не owner-approved (Q-LF6 open).
- Слой `landform_class`/`landform_id` не потребляется downstream (wind-биндинг
  opt-in через параметр `landform_class`); сквозная передача из `extras` в
  terrain-flow отсутствует — это зона W-LF3/W-LF4.

## Ограничения ревью

- Проведены целевые тесты W-LF2 и регрессии W-LF1; полный набор
  `tools/planet-gen/tests/` и end-to-end генерация не запускались.
- Изменения W-LF3 (terrain_flow.py, wind.py, params.py, test_terrain_wind_registry.py)
  рассматривались как отдельная волна; их замечания — по отчёту V-LF3.

## Итог

W-LF2 реализует enum 0..14, маски `is_*`, единственного writer
`topography.landform_classifier`, детерминизм и wiring в `field.py`; без
тектоники и конфликтов WRITES. Блокер — форма слоя class/id (node вместо
cell `[ny][nx]`). Миноры: слабые assertions в T-LF-05, условный wiring,
отсутствие декларативной проверки единственного writer, мелкие дефекты в
тесте и аннотациях.
