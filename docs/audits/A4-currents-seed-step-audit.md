# Аудит A4: T14 — опция `--currents-seed-step` (дефолт 25°) + F03

Роль: HYAI/Auditor/General (АВУ, auditor4, команда polygonal-climate).
Задача доски: `task_mxr8y4m4_007n_5m3iwg`.
Дата: 2026-12-17.
Модель: `opencode-go/iceman-contributor-free` (причина: бесплатная; ≠ deepseek исполнителя exec-e2/T14, ≠ subq-savant ревьюера9/V05, ≠ glyph-cluster фиксера4/F03 — HYAI-MOD-20). Переключений модели не было.

## Основание аудита (ворота)

Финальный аудит выполнен строго после ревью отдела (V05) и фикса (F03):
- V05: `docs/reviews/V05-currents-seed-step-review.md` — вердикт `pass-with-fixes`, 3 minor (P3), blocker/major нет.
- F03: `docs/reviews/F03-fixes-report.md` — закрыты 3 minor V05 (контракт/тесты), код не менялся.
- Коммиты: `430b6ec` (T14, exec-e2), `ec889c4` (F03, fixer4). Скоуп: только `currents_lines.py`, `cli.py`, `tests/test_currents_lines.py`, `docs/contracts/climate-map-format.md`, `docs/testing.md` (+ отчёт F03). Физика/реестры не затронуты (см. п.4).

Контекст (не переаудировался, наследие): V04/A3 (T13/F02) — принято (A3 pass).

## Проверенные материалы

Прочитаны до работы: `AGENTS.md` (HYAI_DIR) и `HYAI/core/agents/RELATIONS.md`; V05, F03, V04 (контекст), A3 (контекст), `docs/contracts/climate-map-format.md` §10 (v0.4.0), `docs/testing.md`; код `planetgen/climate/currents_lines.py`, `planetgen/cli.py` (точки currents-seed-step/generate/export_only/main), тест `tests/test_currents_lines.py`; `git log/show` для скоупа.

## (1) Выполнение запроса владельца (дефолт «как на картинках» + опция)

| Требование | Факт (код/тест/контракт) | Статус |
| --- | --- | --- |
| Дефолт шага затравок 25° (более чистый рисунок) | `SEED_STEP_DEG = SEED_LON_STEP = SEED_LAT_STEP = 25.0` (`currents_lines.py:79-81`); `_resolve_currents_seed_step(None) -> 25.0` (`cli.py:87-91`). Writer без аргумента даёт `seedSpacingDeg [25,25], seedStepDeg 25` (тест `[ok] (б/T14) дефолт...`). Контракт §10.2 п.1/§10.4 фиксирует 25°. | ok |
| Число линий на реальном 1440-кэше (ориентир) | По таблице §10.3 (контракт, замер 1440×720 polygon freq=64): 25° → **77** линий (warm 32 / cold 32 / neutral 13); старый 7.5° → 796. Точный реальный 1440-прогон в этом аудите не запускался (ограничение); числа в контракте согласованы (суммы сходятся) и подтверждены V05/F03. | ok (по контракту/предыдущим замерам; 1440 не перезапускался) |
| CLI `--currents-seed-step DEG` (float > 0, конечное) | Argparse: `type=_positive_finite_float`, default `None`, help «шаг сетки затравок линий течений, градусы (широта и долгота); default 25°; конечное число > 0» (`cli.py:1474-1476`). `python -m planetgen.cli --help` содержит опцию и текст (проверено). | ok |
| Валидация/ошибки (0/-5/nan/inf/-inf/abc) | `_positive_finite_float` отклоняет 0/-5/nan/inf/-inf/abc (`ArgumentTypeError`, «конечное число > 0» / «ожидается число»). `validate_seed_step_deg` отклоняет 0/-5/nan/inf/-inf/"abc"/"-inf" (`ValueError`). CLI: 0/-5/nan/inf/abc → rc=2 с сообщением валидатора; `-inf` → rc=2 (`error: argument --currents-seed-step: expected one argument`, argparse режет до валидатора) — факт отражён в тесте и V05 №2. Программные `generate`/`export_only`/`write_currents_lines` → `ValueError` до расчёта/чтения кэша/записи (тесты `[ok] (в/T14) generate/export_only отклоняет...`, `[ok] (б/T14) write_currents_lines отклоняет...`). | ok |
| Применяется к seed_lon/lat_step | `write_currents_lines`: при заданном `seed_step_deg` ставит `seed_lon_step=seed_lat_step=step` через `setdefault` (`currents_lines.py:512-515`); затравки идут по обоим (`387-395`). Один шаг на lon/lat, явные lon/lat сохраняют приоритет (тест совместимости). | ok |
| Проброс в `generate` и `--export-only` (grid и polygon) | `generate` → `write_currents_lines(..., seed_step_deg=currents_seed_step)` (`cli.py:1021-1023`); `export_only` → то же + `write_currents_overlay` (`cli.py:1368-1372`); main передаёт `args.currents_seed_step` в обе ветки (`cli.py:1534`, `1625`). Тесты: polygon generate (default 25°) + export-only 15/30/20/повтор на том же polygon-кэше; grid generate 15° + grid export-only без опции (25°) — числа/params различаются как ожидалось. | ok |
| `report.currentsLines.params.seedSpacingDeg/seedStepDeg` | `seedSpacingDeg: [effective_lon, effective_lat]`, `seedStepDeg = step` при равенстве иначе `None` (`currents_lines.py:564-572`). Тесты проверяют [25,25]/25, [15,15]/15, [30,30]/30, [20,20]/20. | ok |
| Контракт/тесты/доки | Контракт §10 v0.4.0 обновлён (шаг/опция/валидация/таблица/замеры). `docs/testing.md` описывает `--currents-seed-step`. Тест `test_currents_lines.py` покрывает дефолт, override, generate/export-only (grid+polygon), валидацию, CLI argparse, детерминизм. | ok |

## (2) Закрытие 3 minor V05 (F03)

| V05 № | Замечание | Проверка | Статус |
| --- | --- | --- | --- |
| 1 (P3) | §10.4: исторические 821/872/1204 (замер при 7.5°) не помечены; после T14 дефолт 25° даёт иные числа | Контракт §10.4 помечает 1204/821/872 как «при прежнем дефолте 7,5° (T13)» и добавляет актуальные 25°: polygon 16×8 freq=4 — **104** (V05/test), grid 16×8 — **106** (F03). Текущий прогон подтвердил polygon default 25° = 104 features (см. вывод теста). Таблица §10.3 (7.5..30°, 1440×720) не менялась. | закрыт |
| 2 (P3) | `-inf` в тесте проходил по ветке argparse «expected one argument», не через валидатор; не было прямых unit-проверок `_positive_finite_float`/`validate_seed_step_deg` | В тесте добавлены прямые проверки: `_positive_finite_float` на `0,-5,nan,inf,-inf,"abc"` → `ArgumentTypeError`; `validate_seed_step_deg` на `0,-5,nan,inf,-inf,"abc","-inf"` → `ValueError`. CLI-проверки оставлены, уточнены (`-inf` = argparse expected one argument). Все зелёные (`[ok] (б/T14,F03) ...`). | закрыт |
| 3 (P3) | export-only с разным шагом не проверял неизменность state/fields/прочих overlays | Добавлены проверки на одном polygon-кэше (15° и 30°, `--export-fields none`): `state.t000000.json` побайтово одинаков; `report.fields`/`fieldsSkipped` одинаковы и пусты; `run-manifest fields/state` совпадают; `overlays.json` отличается только записью `currents.lines`. Все зелёные (`[ok] (в/T14,F03) ...`). | закрыт |

## (3) Реальный запуск теста + выборочные проверки

Команда (точечно, из `tools/planet-gen`, Python PATH):
```powershell
cd tools/planet-gen
python tests/test_currents_lines.py
```

Фактический запуск (этот аудит): **RC=0**, итог `все прошло (49.28 с)`, строк `[FAIL]` нет, все проверки `[ok]` (в тесте 56 вызовов `check()`). Стена 49.76 с, лимит 90 с не превышен.

Наблюдаемые числа из прогона:
- синтетика 72×36: features=143, 0.11 с.
- polygon generate 16×8 freq=4 (default 25°): 19.07 с, **features=104**.
- grid generate 16×8 (step 15°, по сценарию теста): 26.29 с, **features=258**.
- export-only polygon/grid, 15°/30°/20°, повтор, merge, state, recovery current_kind — rc=0.

Выборочные проверки кода/CLI (без 1440):
- `python -m planetgen.cli --help` → содержит `--currents-seed-step DEG` и «default 25°; конечное число > 0».
- `git show --name-only 430b6ec` / `ec889c4` — только заявленные файлы (5 / 3), без physics/field/state/overlays/mesh_pipeline.
- `git diff --name-only 430b6ec^..HEAD -- tools/planet-gen/planetgen/climate/ocean.py tools/planet-gen/planetgen/climate/wind.py tools/planet-gen/planetgen/field_export.py tools/planet-gen/planetgen/state_export.py tools/planet-gen/planetgen/overlays.py tools/planet-gen/planetgen/climate/mesh_pipeline.py` → пусто.
- Код: `_positive_finite_float`/`validate_seed_step_deg`/`_resolve_currents_seed_step` проверяют finite > 0; `write_currents_lines` применяет `seed_step_deg` к обоим шагам и пишет `seedSpacingDeg/seedStepDeg`; generate/export_only валидируют шаг до расчёта/чтения кэша и пробрасывают в writer; export-only строит state/fields до записи currents и не зависит от шага (подтверждено тестом F03).

## (4) Сохранность T13/F02 и отсутствие правок физики

- Диф T14 (`currents_lines.py`) — только константы шага (25°), валидация, проброс seed_step/params; не трогает трассировку, классификацию, цвет, шов, `classify_piece`, `currents_layer_entry`, `write_currents_overlay`. F03 менял только контракт §10.4 и тесты.
- Целевой тест зелёный по унаследованному поведению T13/F02: цвета 1/2/3 (#d62728/#1f4fd8/#111111), пропуск kind==0/слабого, overlay `currents.lines` (manifest валиден), report block, пустая карта, recovery `current_kind` (export-only), битый/чужой manifest → ValueError без перезаписи, merge без потери слоёв, детерминизм байтов, `--export-fields none`, `state.t000000.json` в export-only.
- `ocean.py`, `wind.py`, `field_export.py`, `state_export.py`, `overlays.py`, `mesh_pipeline.py` — без изменений (git diff пуст). Растровый/state путь не менялся (export-only по-прежнему пишет state/fields до currents; полевая ветка gated `export_fields != none`).

## (5) Вердикт

**Вердикт: pass** (принять).

Основание: запрос владельца выполнен (дефолт 25°, опция `--currents-seed-step DEG` с валидацией finite>0, проброс generate+export-only grid+polygon, один шаг lon/lat, report params, контракт/тесты обновлены). Все 3 minor V05 закрыты F03 (контракт помечен/дополнен, прямые unit-проверки валидаторов, инварианты export-only state/fields/overlays). Тест реально запущен: RC=0, все [ok], 0 FAIL, 49.28 с (<90 с). Физика/реестры field/state/overlays/mesh_pipeline не затронуты. Ворота соблюдены (V05/F03 до A4).

### Остаточные замечания / риски (не блокируют)

1. **P3 (наследие V05, вне scope T14/F03):** нет практического нижнего предела шага (`0.1`/`1e-3` → очень большая нагрузка/зависание) — отдельное продуктовое решение.
2. **Info:** точные числа таблицы §10.3/реальный 1440-кэш в этом аудите не перегенерировались (ограничение); проверены согласованность/монотонность по контракту и фактические малые прогоны (polygon 104 при 25°, grid 258 при 15°).
3. **Info:** grid-generate сценарий теста использует шаг 15° (258 features) — это соответствует имени проверки; дефолт 25° отдельно подтверждён polygon-generate (104) и grid export-only без опции.

### Рекомендации

- Принять T14/F03 (pass). Отдельный фикс не требуется.
- При желании позже: добавить мягкий нижний предел/предупреждение для экстремально малого шага.

## Команды/факты (воспроизводимость)

- `git log --oneline -5` → `ec889c4`, `aea7895`, `430b6ec`, `98d4f06`, `74f53c8`.
- `git show --name-only 430b6ec -- tools/planet-gen/planetgen/climate/ocean.py ... mesh_pipeline.py` → (пусто).
- `git show --name-only ec889c4` → `docs/contracts/climate-map-format.md`, `docs/reviews/F03-fixes-report.md`, `tools/planet-gen/tests/test_currents_lines.py`.
- `cd tools/planet-gen && python tests/test_currents_lines.py` → RC=0, все `[ok]`, 0 `[FAIL]`, итог `все прошло (49.28 с)`, стена 49.76 с.
- `python -m planetgen.cli --help | Select-String currents-seed-step` → опция есть, default 25°, finite > 0.
