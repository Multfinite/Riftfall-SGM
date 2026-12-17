# Отчёт F03: исправления по V05 (T14 `--currents-seed-step`, дефолт 25°)

Задача доски: `task_mxr8y4m0_007m_8bgqmf` (волна F03, слот fixer4).
Вход: `docs/reviews/V05-currents-seed-step-review.md` (3 замечания P3).
Роль: HYAI/Fixer/Executor (software/code). Код `currents_lines.py`/`cli.py` не менялся (реальных дефектов не найдено).

## Замечания V05 → исправления

| № | Приоритет | Место (file:line) | Что было | Что изменено | Проверка |
| --- | --- | --- | --- | --- | --- |
| 1 | P3 | `docs/contracts/climate-map-format.md:474-483` (§10.4) | Исторические числа 821/872/1204 (замеры при дефолте 7.5°) не были помечены как исторические; при дефолте 25° числа иные. | Помечены как «при прежнем дефолте 7,5° (T13)». Добавлены актуальные числа при дефолте 25° (T14, те же команды): polygon 16×8 freq=4 — **104 линии** (замер V05/test_currents_lines.py), grid 16×8 — **106 линий** (замер F03, 2026-12-17, seed 0x5eed, grid 16×8, export-fields none). Для синтетики 1440×720 1204 помечено как «при 7.5°» + ссылка на таблицу §10.3 (25° → 77 линий на polygon freq=64 1440×720). Таблица замеров 7.5..30° (§10.3) не менялась. | Ручная сверка текста §10.3/§10.4; факт. замер grid 16×8 default 25° (F03): 106 линий, counts warm=0/cold=7/neutral=99, rc=0. |
| 2 | P3 | `tools/planet-gen/tests/test_currents_lines.py:430-527` (блок `test_seed_step_option`) | `-inf` отклонялся argparse как «expected one argument» (валидатор `_positive_finite_float` не вызывался); прямых проверок `_positive_finite_float`/`validate_seed_step_deg` не было. | Добавлены прямые unit-проверки: `_positive_finite_float` на `0, -5, nan, inf, -inf, "abc"` → `ArgumentTypeError` (ветка конечное число > 0 / число). `validate_seed_step_deg` на `0, -5, nan, inf, -inf, "abc", "-inf"` → `ValueError`. CLI-argparse проверки оставлены (rc=2), но уточнены без ложного ожидания: для `-inf` ожидается `expected one argument` (argparse режет до валидатора); для `abc` — сообщение валидатора «ожидается число»; для числовых невалидных — «конечное число > 0». | `python tests/test_currents_lines.py` — `[ok] (б/T14,F03) _positive_finite_float отклоняет 0/-5/nan/inf/-inf/abc`, `[ok] (б/T14,F03) validate_seed_step_deg отклоняет 0/-5/nan/inf/-inf/abc/'-inf'`, `[ok] (в/T14) CLI --currents-seed-step: 0/-/NaN/inf/нечисло → rc 2 (валидатор; -inf — argparse expected one argument)`. |
| 3 | P3 | `tools/planet-gen/tests/test_currents_lines.py:607-700` (export-only polygon 15°/30°) | Не проверялось, что при export-only с разным шагом state/fields не меняются (только карта/число линий). | Добавлены проверки на том же polygon-кэше (15° и 30°, `--export-fields none`): `state.t000000.json` побайтово одинаков; `report.fields`/`fieldsSkipped` одинаковы и пусты; `run-manifest.json` fields/state совпадают; `overlays.json` отличается, но не-`currents.lines` слои идентичны (меняется только запись `currents.lines`). | `[ok] (в/T14,F03) export-only step=15/30: state.t000000.json побайтово одинаков (физика/state не меняются)`, `[ok] (в/T14,F03) export-only step=15/30: fields/fieldsSkipped одинаковы и пусты (--export-fields none, state не меняется)`, `[ok] (в/T14,F03) export-only step=15/30: run-manifest fields/state совпадают (карта течений не трогает экспорт полей/state)`, `[ok] (в/T14,F03) export-only step=15/30: overlays отличаются только записью currents.lines (прочие слои не меняются)`. |

## Проверки

Команда (точечная, без полного `run_tests.py`/тяжёлых 1440):

```powershell
cd tools/planet-gen
python tests/test_currents_lines.py
```

Результат: `EXIT:0`, итог `все прошло (79.94 с)`, провалов 0 (< 90 с). Все `[ok]`, включая новые F03-проверки и существующие проверки T13/T14 (polygon/grid generate+export-only, детерминизм, валидация, merge, state, recovery).

Факт. замер для §10.4 (малый, не 1440): grid 16×8, seed 0x5eed, default 25°, export-fields none → `features=106`, counts `warm=0 cold=7 neutral=99`, rc=0.

## Ограничения / что не менялось

- Физика/алгоритм трассировки/цвета/overlays/state/field-реестры не трогались.
- `currents_lines.py` и `cli.py` не менялись (дефектов не найдено).
- Полный `run_tests.py` и тяжёлые 1440 не запускались.
- Статус `approved` не ставился.

## Остаток / риски

- Числа §10.4 для 16×8 при 7.5° оставлены как исторические (из V05/T13), не перемерялись; актуальные 25° подтверждены замером (polygon 104 по V05/test, grid 106 по F03).
- Риск из V05 остаётся вне scope: нет практического нижнего предела шага (`0.1`/`1e-3` дают огромную нагрузку) — это отдельное решение, не P3-фикс V05.
