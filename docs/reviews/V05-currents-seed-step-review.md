# Отчёт V05: ревью T14 — опция шага затравок `--currents-seed-step` и дефолт 25°

Волна: V05. Задача: T14 (`task_mxr8y4ls_007k_o9iawd`, исполнитель exec-e2), ревью
`task_mxr8y4lv_007l_8ar4nl` (reviewer9).

Проверялись файлы коммита `430b6ec`:
`tools/planet-gen/planetgen/climate/currents_lines.py`,
`tools/planet-gen/planetgen/cli.py`,
`tools/planet-gen/tests/test_currents_lines.py`,
`docs/contracts/climate-map-format.md` §10 (v0.4.0),
`docs/testing.md`.

Контракт: `docs/contracts/climate-map-format.md` §10 (v0.4.0), схема оверлеев
`tools/planet-gen/OVERLAYS.md` + `planetgen/overlays.py`. Контекст:
`docs/reviews/V04-currents-lines-review.md`, `docs/reviews/F02-fixes-report.md`,
`docs/audits/A3-currents-lines-audit.md`.

Модель ревьюера: SubQ Savant 1.4 Free (`opencode-go/subq-savant-1.4-free`) —
отличается от модели исполнителя (deepseek, HYAI-MOD-20). Переключений модели не было.
Код исполнителя ревьюер не правил.

Ограничения ревью: запускался только целевой
`tools/planet-gen/tests/test_currents_lines.py` (64,54 с) плюс точечные пробы
чистой функции на синтетике 1440×720 и writer-а на сетке 36×18. Полный
`run_tests.py` и тяжёлые 1440-генерации не запускались. Одна CLI-проба с валидным
значением `1e-3` непреднамеренно запустила генерацию 1440×720: процесс остановлен
через ~60 с, каталог `Q:\Temp\Multfinite\v05-probe` удалён, результаты не
использовались.

## Вердикт

`pass-with-fixes` — блокирующих замечаний и замечаний major нет; 3 minor (P3).
Код T14 корректен и принимается; minor-ы касаются устаревших чисел в контракте и
усиления тестов (F03 — по усмотрению КУО).

## Замечания

| № | Место | Дефект | Основание | Что исправить | Приоритет |
| --- | --- | --- | --- | --- | --- |
| 1 | `docs/contracts/climate-map-format.md:474-478` (§10.4) | Живые замеры T13 (`generate` polygon 16×8 — 821 линия, grid 16×8 — 872 линии; синтетика 1440×720 — 1204 линии) сделаны при прежнем дефолте 7,5°, но это не помечено. После T14 те же команды по умолчанию дают другие числа: мой прогон `test_currents_lines.py` — polygon 16×8 freq=4 при дефолте 25° = **104** фичи; grid 16×8 при 15° = **258**. | T14 сменил дефолт шага затравок; §10.4 читается как текущее поведение, хотя это исторические числа. | Пометить пункты как «замеры при прежнем дефолте 7,5°» либо перемерить при 25° (и указать шаг у каждого числа). | P3 |
| 2 | `tools/planet-gen/tests/test_currents_lines.py:478-492` | Проверка `-inf` проходит по неверной причине: argparse не съедает `-inf` как значение опции (`error: argument --currents-seed-step: expected one argument`), т.е. валидатор `_positive_finite_float` для этого случая не вызывается (для `0/-5/nan/inf/abc` — вызывается, сообщение про конечное число > 0). Прямых проверок `_positive_finite_float`/`validate_seed_step_deg` на нечисловое/`-inf` нет. | Тест зелёный, но не проверяет заявленную ветку валидации. | Добавить прямые вызовы `cli._positive_finite_float("-inf")` и `validate_seed_step_deg("abc")` (обе → ошибка), оставив CLI-проверку rc 2. | P3 |
| 3 | `tools/planet-gen/tests/test_currents_lines.py:607-660` | Для `--export-only` с разным шагом не проверено утверждение контракта «смена шага меняет только карту течений (и слой `currents.lines`), поля/state/физика не затрагиваются»: сравниваются байты карты и число линий, но не `state.t000000.json`, не `report.fields` и не набор слоёв манифеста между прогонами 15°/30°. | §10.3 контракта; код export-only действительно не зависит от шага (state/fields строятся до `write_currents_lines`), но тестом это не зафиксировано. | Добавить проверку: `state.t000000.json` и `report.fields`/run-manifest одинаковы у export-only 15° и 30° из одного кэша; `overlays.json` отличается только записью `currents.lines` (id-набор тот же). | P3 |

Блокирующие: нет. Major: нет. Minor: 1–3 (все P3). Доработка адресована
исполнителю T14 (exec-e2) через задачу F03.

## Проверка по приёмке

### (1) Опция `--currents-seed-step`

- **CLI help:** `python -m planetgen.cli --help` содержит
  `[--currents-seed-step DEG]` и строку «шаг сетки затравок линий течений,
  градусы (широта и долгота); default 25°; конечное число > 0»
  (`cli.py:1474-1476`).
- **Дефолт 25°:** argparse default `None` → `_resolve_currents_seed_step(None) =
  float(SEED_STEP_DEG) = 25.0` (`cli.py:87-91`); константы
  `SEED_STEP_DEG = SEED_LON_STEP = SEED_LAT_STEP = 25.0`
  (`currents_lines.py:79-81`). Writer без аргументов даёт
  `seedSpacingDeg [25,25], seedStepDeg 25` (проверено и тестом, и вручную).
- **`float > 0`:** два уровня — argparse-тип `_positive_finite_float`
  (`cli.py:74-84`) и программный `validate_seed_step_deg`
  (`currents_lines.py:92-108`); оба требуют `math.isfinite` и `> 0`.
- **Ошибки/exit code:** реальные запуски CLI: `0`, `-5`, `nan`, `inf`, `abc` →
  `rc=2` с сообщением про конечное число > 0 / число; `-inf` → `rc=2`
  (`expected one argument`, см. замечание 2). Программные
  `generate`/`export_only`/`write_currents_lines` → `ValueError` до расчёта,
  до чтения кэша и до записи файла (тест; `cli.py:490`, `cli.py:1250`).
- **Один шаг на lon/lat:** в `write_currents_lines`
  `kwargs.setdefault("seed_lon_step", seed_step)` и то же для `seed_lat_step`
  (`currents_lines.py:512-515`); затравки строятся по обоим шагам
  (`currents_lines.py:387-395`).
- **Проброс:** `generate` → `write_currents_lines(..., seed_step_deg=...)`
  (`cli.py:1021-1023`); `--export-only` → то же (`cli.py:1368-1369`); CLI main
  передаёт `args.currents_seed_step` в обе ветки (`cli.py:1534`, `cli.py:1625`).
  Export-only берёт override из того же кэша: тесты 15°/30°/20° против дефолта
  25° на одном и том же polygon-кэше.
- **Report:** `seedSpacingDeg: [effective_lon, effective_lat]` и
  `seedStepDeg` (значение при равенстве, `null` при разных) —
  `currents_lines.py:564-571`; проверено в блоках generate и export-only.
- **Совместимость явных шагов:** `seed_lon_step=20, seed_lat_step=20` →
  `[20,20]/20` (тест); вручную: `[20,10]` → `seedStepDeg: null`;
  `seed_step_deg=15` + явные 20 → `[20,20]/20` (явные имеют приоритет,
  `setdefault`).

### (2) Новый дефолт

- Константы 25.0; остаточного 7,5 как дефолта нет: `grep` по
  `tools/planet-gen/**/*.py` находит 7,5 только в историческом комментарии
  `currents_lines.py:76` и в не связанных с течениями модулях.
- Число линий: таблица контракта внутренне согласована (суммы warm/cold/neutral
  равны итогам: 796, 198, 118, 77, 55) и монотонна по шагу. Точно воспроизвести
  её на реальном кэше в рамках ревью нельзя (1440-кэш не использовался) —
  выборочно проверено на синтетике 1440×720 тем же алгоритмом:
  **7,5° → 1354, 15° → 359, 20° → 214, 25° → 129, 30° → 99** линий (монотонно
  убывает). На сетке 36×18 тест проверяет `15 > 25 > 30`.

### (3) Сохранение поведения T13/F02

Диф `430b6ec` по `currents_lines.py` не трогает классификацию цвета, трассировку,
шов, `classify_piece`, `currents_layer_entry`, `write_currents_overlay` — только
константы шага, валидацию, проброс и поля отчёта. Целевой прогон (49 проверок,
см. ниже) зелёный по: цветам `1 #d62728 / 2 #1f4fd8 / 3 #111111`, пропуску
`kind == 0`, overlay `currents.lines` (id/group/order/style/properties/button/
legend/producer), блоку `report.currentsLines`, пустой карте, recovery
`current_kind`, битому/чужому манифесту, merge без потери слоёв, детерминизму
байтов, `--export-fields none`, наличию `state.t000000.json` в export-only.

### (4) Отсутствие правок физики

`git diff --name-only 430b6ec^..HEAD -- planetgen/climate/ocean.py
planetgen/climate/wind.py planetgen/field_export.py planetgen/state_export.py
planetgen/overlays.py planetgen/climate/mesh_pipeline.py` → пусто. Коммит
`430b6ec` затрагивает ровно 5 файлов: контракт, `docs/testing.md`, `cli.py`,
`currents_lines.py`, тест.

### (5) Реальный запуск

```powershell
cd tools/planet-gen
python tests/test_currents_lines.py
```

Факт: **RC=0, 49 `[ok]`, 0 `[FAIL]`, 64,54 с** (стена 65,46 с; лимит 90 с не
превышен). Числа из прогона: polygon generate 16×8 freq=4 при дефолте 25° —
21,58 с, 104 фичи; grid generate 16×8 при 15° — 34,19 с, 258 фич; export-only
polygon/grid, повторные прогоны, merge, state, recovery — rc=0. Контракт
заявляет 49 проверок и 49,3 с (базовый прогон до T14 — 75,1 с); число проверок
совпало, время в пределах разброса машины (V04: 54,06 с, A3: 73,50/53,66 с).

### (6) Вердикт

`pass-with-fixes` (см. выше): функционально T14 соответствует контракту §10,
замечаний blocker/major нет; minor 1–3 не блокируют принятие.

## Риски и наблюдения

- **Нет практического нижнего предела шага:** контракт допускает любое конечное
  `> 0`, поэтому `--currents-seed-step 0.1` даёт ~5,4 млн затравок, а `1e-3` —
  фактически зависание. Это не дефект T14 (требование «только > 0» явное), но
  защита (предупреждение/предел) — кандидат на отдельное решение.
- Точные числа таблицы §10.3 на реальном 1440-кэше ревьюером не воспроизведены;
  проверены монотонность, согласованность сумм и поведение на синтетике.
- `-inf` отклоняется argparse как «пропущенное значение»; результат для
  пользователя тот же (rc 2), но ветка finite-валидатора для него не исполняется
  (замечание 2).
- В polygon-режиме на грубых сетках карта может быть монохромной (наследие V04,
  не связано с T14).

## Не проверено

Полный `run_tests.py`; тяжёлые 1440-генерации через CLI; точные числа таблицы
§10.3 на реальном кэше; визуальная оценка карты в просмотрщике; регрессия
`test_climate_outputs_mesh.py` (не относится точечно к изменению, диф смежных
модулей пуст).

## Источники

- `docs/contracts/climate-map-format.md` §10 (v0.4.0), `docs/testing.md`
- `docs/reviews/V04-currents-lines-review.md`, `docs/reviews/F02-fixes-report.md`,
  `docs/audits/A3-currents-lines-audit.md`
- `tools/planet-gen/planetgen/climate/currents_lines.py`,
  `tools/planet-gen/planetgen/cli.py`,
  `tools/planet-gen/tests/test_currents_lines.py`
- Коммит `430b6ec`; прогон `python tests/test_currents_lines.py` 2026-12-17
  (RC=0, 49 ok, 64,54 с); синтетические пробы 1440×720 и 36×18.
