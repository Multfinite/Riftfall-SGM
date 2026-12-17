# Аудит A3: T13 — векторная карта океанских течений (currents.lines)

Роль: HYAI/Auditor/General (АВУ, auditor3, команда polygonal-climate).
Задача доски: `task_mxr4nw7f_006h_q3obyv`.
Дата: 2026-12-17.
Модель: `opencode-go/iceman-contributor-free` (причина: бесплатная; ≠ deepseek исполнителя exec-e/T13, ≠ subq-savant ревьюера8/V04, ≠ glyph-cluster фиксера3/F02 — HYAI-MOD-20). Переключений модели не было.

## Основание аудита (ворота)

Финальный аудит выполнен строго после аудита отдела (V04) и фикса (F02):
- V04: `docs/reviews/V04-currents-lines-review.md` — вердикт `pass-with-fixes`, 5 minor (P3), блокирующих/major нет.
- F02: `docs/reviews/F02-fixes-report.md` — закрыты 5 minor V04, целевой тест зелёный.
- Коммиты артефактов: `9280d92` (T13, exec-e), `1960dcd` (F02, fixer3). Скоуп коммитов (git show --name-only): только `currents_lines.py`, `cli.py`, `tests/test_currents_lines.py`, `docs/contracts/climate-map-format.md`, `docs/testing.md` (+ отчёт V04/F02 в их коммитах). `ocean.py`, `wind.py`, `field_export.py`, `state_export.py`, `overlays.py`, `mesh_pipeline.py` в 6ca04b3..HEAD не менялись (git diff --name-only — пусто).

## Проверенные материалы

Прочитаны до работы: `P:\AI\opencode\AGENTS.md`, `HYAI/core/agents/RELATIONS.md`, V04, F02, контракт `docs/contracts/climate-map-format.md` §10 (v0.3.0), `docs/testing.md`, план (контекст), код `planetgen/climate/currents_lines.py`, `planetgen/cli.py` (diff T13/F02), тест `tests/test_currents_lines.py`, `planetgen/climate/ocean.py` (сигнатура `classify_current_kind` для проверки recovery). Реальный экспорт `Q:\Temp\Multfinite\riftfall_export_1440_polygon` проверен выборочно (только чтение): каталога нет артефакта T13 (`maps/currents-lines.geojson` отсутствует, в `overlays.json` нет `currents.lines`; присутствуют 10 слоёв до-T13) — экспорт предшествует T13, не менялся.

## (1) Проверка выполнения ТЗ владельца (контракт §10)

| Требование | Факт (код/тест/артефакт) | Статус |
| --- | --- | --- |
| Векторная карта течений — streamlines из годовых `ocean.u/v` + `current_kind` | `write_currents_lines` читает только `climate.ocean.u/v/current_kind` (currents_lines.py:483-508); CLI generate grid/polygon передаёт `climate_outputs`/report_view (cli.py diff 9280d92: write_currents_lines после полигонов); export-only — из `climate` (report_view/compiled). Месячные ключи не читаются. | ok |
| Цвета: 1 warm `#d62728`, 2 cold `#1f4fd8`, 3 neutral `#111111`; `0` (суша/|V|<0.02) не рисуется | Константы `KIND_*` (currents_lines.py:55-66). `kind_at` возвращает только KIND_NAME; остановка/отбраковка при kind not in KIND_NAME и |V|<0.02 (deriv/trace). Тесты: цвета/коды, land/weak excluded, empty — зелёные. Spot-check (python, синтетика 36×18): features=1417, bad_kind=0, bad_jump=0, bad_coord=0, seam_points=836, kinds warm/cold/neutral все присутствуют. | ok |
| Без названий течений | Свойства фичи только `{kind, code, color, level, speed_ms, length_deg}` (код 408-418, тест проверяет exact keys). | ok |
| Файл `maps/currents-lines.geojson`, GeoJSON FeatureCollection LineString | `CURRENTS_FILE="currents-lines.geojson"`, запись `FeatureCollection` с `LineString` (511-515). Тест подтверждает файл/тип/bytes. | ok |
| Overlay `currents.lines` (group climate, order 380, line style colorProperty, properties/legend/producer/button) | `currents_layer_entry` (430-464): id `currents.lines`, group climate, order 380, style line+colorProperty+width 1.6+opacity 0.9, properties color/level/kind, button toggle default false, legend categories из фактически присутствующих цветов, producer stage OCEAN sha256 файла epoch 0. Тест валидирует manifest через `overlays.validate_manifest`. | ok |
| `report.currentsLines` | Блок с file/features/bytes/counts/annual/overlay/params (516-547); CLI кладёт в `report["currentsLines"]` и `report["overlays"]["currentsLines"]` (generate/export-only). | ok |
| `generate` + `export-only` для grid и polygon | CLI diff 9280d92: оба пути generate (grid+polygon) вызывают write_currents_lines после climate polygons; export-only вызывает write_currents_lines + write_currents_overlay. Тест (в) покрывает polygon generate/export-only и grid generate/export-only. | ok |
| `--export-fields none` не отменяет карту | generate: currents пишется вне зависимости от export_fields (до/независимо от field export). export-only: `if not export_fields: export_fields="none"` (не ошибка), field export обёрнут `if export_fields and != "none"`, currents пишутся всегда (cli.py 1229-1343). Тесты: generate polygon/grid с none + export-only none — карта есть, fields==[]. | ok |

## (2) Закрытие 5 minor V04

| V04 | Замечание | Проверка по коду/тесту | Статус |
| --- | --- | --- | --- |
| 1 | `params` не использовался / нет shape guard по grid | `write_currents_lines` валидирует `params.grid` (478-482) и проверяет форму `u` (ny,nx) + совпадение u/v/current_kind + совпадение с grid; понятный `ValueError` (490-507). Тест `(а/V04-1)` ловит mismatch grid→ValueError с текстом `params.grid`. | закрыт |
| 2 | export-only: старый кэш без `current_kind` → traceback | cli.py export_only (1960dcd): при наличии `u/v/t_anomaly` и отсутствии `current_kind` восстанавливает через `ocean.classify_current_kind(speed, t_anomaly, is_water)` (с fallback is_water=ones), пишет `report["currentsLinesRecovered"]="current_kind"`, затем пишет линии. Сигнатура `classify_current_kind(speed_ms, delta_t_k, is_water)` подтверждена в ocean.py:384. Тест `(в/V04-2)`: cache stripped of current_kind → rc=0, geojson есть, report содержит `currentsLinesRecovered=="current_kind"`. | закрыт (см. риск ниже) |
| 3 | битый/чужой overlays.json молча перезаписывался; layers не фильтровались | `write_currents_overlay` (569-613): парсит JSON, проверяет dict/schema/layers list; при ошибке — `ValueError` с причиной, файл не перезаписывается. Merge фильтрует только dict с id!=currents.lines; при layer None и пустых layers не пишет манифест. Тесты `(б/V04-3)` broken JSON и чужая схема — ValueError, файл неизменён. | закрыт |
| 4 | `kind==0` сегменты влияли на `total_len`/порог minLengthDeg | `classify_piece` (327-357): веса/длина суммируются только для `code in {1,2,3}`; `kind==0` не влияет на цвет и не засчитывается в порог. Контракт §10.2 п.5 обновлён («в веса и в длину не входят… суммарной длиной ненулевых сегментов»). Spot-check half-land: линии классифицированы cold, длины ненулевых сегментов считаются корректно. | закрыт |
| 5 | Нет тестов: пустая карта, merge в существующий манифест, state в export-only | Тесты добавлены: `(б) всесуша` (пустой GeoJSON, layer=None, manifest не пишется), `(в/V04-5)` merge в существующий манифест (чужой слой сохранён, currents.lines добавлен), `(в/V04-5)` export-only пишет `state.t000000.json` и `report.state`, плюс `(в/V04-2)` recovery. Все зелёные. | закрыт |

## (3) Реальный запуск теста и выборочная проверка

Команда (запуск из `tools/planet-gen`, Python из PATH; venv-sgm в worktree не найден):
```powershell
cd W:\opencode\worktrees\ensemble-riftfall-sgm-polygonal-climate#dr00q2-auditor3\tools\planet-gen
python tests/test_currents_lines.py
```

Результат (фактический запуск аудитором): `RC=0`, `31 [ok]`, `0 [FAIL]`, итог `все прошло (73.50 с)`. Повторный контрольный запуск для фиксации стабильности: `RC=0`, `31 [ok]`, `0 [FAIL]`, `53.66 с`. Оба < 90 с.

Наблюдаемые числа из прогона (первый запуск): синтетика 72×36 features=1417 (2.21 с); polygon generate 16×8 freq=4 features=821 (34.59 с); grid generate 16×8 features=872 (25.11 с); export-only grid/polygon/merge/state/recovery — rc=0.

Выборочная проверка (python spot-check, без записи файлов проекта):
- синтетика 36×18 zonal: 1417 features, bad_jump=0, bad_coord=0, bad_kind=0, seam_points=836, присутствуют warm/cold/neutral.
- half-land (kind=0 на половине): 20 features, классификация cold, длины ненулевых сегментов (6.0/12.0) — подтверждает V04-4.

Полный `run_tests.py` / тяжёлые 1440-генерации не запускались (по ограничению).

## (4) Отсутствие изменений физики/реестров field/state и регресса растрового пути

- `git diff --name-only 6ca04b3..HEAD -- tools/planet-gen/planetgen/climate/ocean.py tools/planet-gen/planetgen/climate/wind.py tools/planet-gen/planetgen/field_export.py tools/planet-gen/planetgen/state_export.py tools/planet-gen/planetgen/overlays.py tools/planet-gen/planetgen/climate/mesh_pipeline.py` → пусто. Физика/реестры field/state/mesh_pipeline/overlays не менялись.
- T13+F02 меняли только: `currents_lines.py` (новый модуль карт), `cli.py` (точечная вставка вызова записи карт + guard export-fields none + recovery current_kind в export-only), `tests/test_currents_lines.py`, контракт §10/тестинг/отчёты.
- Растровый путь полей: export-only по-прежнему пишет поля только при `export_fields != none` (ветка сохранена), state пишется как раньше; generate добавляет только currents block/layer и не меняет field/state export. Тест (в) подтверждает `fields==[]` при none и наличие state в export-only.

## (5) Вердикт

**Вердикт: pass** (принять).

Основание: ТЗ §10 выполнено (файл/слой/свойства/цвета/0-исключение/без названий/report/generate+export-only grid+polygon/--export-fields none). Все 5 minor V04 закрыты кодом и тестами. Целевой тест реально запущен и зелёный (31 ok / 0 fail / 73.50 с, повтор 53.66 с). Скоуп ограничен картой течений; физика и реестры field/state/overlays/mesh_pipeline не затронуты. Ворота соблюдены (V04 до A3).

### Оставшиеся замечания / риски (не блокируют)

1. **P3 (наследие V04-2/F02):** recovery `current_kind` в export-only при отсутствии `is_water` в кэше использует `ones` (всё вода). Для очень старого/неполного кэша это может классифицировать сушу как warm/cold/neutral вместо 0. Риск низкий (нормальные кэши содержат `is_water`; при отсутствии `t_anomaly` recovery не срабатывает и остаётся прежняя понятная ошибка). Улучшение: если `is_water` отсутствует — предпочесть пропуск/понятную ошибку вместо all-water fallback.
2. **P3 (наблюдение, не дефект T13):** в export-only при recovery добавляется `report.currentsLinesRecovered` (не описано в контракте) — прозрачно и полезно, но стоит при необходимости зафиксировать в контракте/схеме отчёта.
3. **Info:** реальный `Q:\Temp\Multfinite\riftfall_export_1440_polygon` не содержит T13-артефактов (pre-T13 экспорт). Для демонстрации на полном разрешении нужен новый export/generate.
4. **Не проверялось:** полный `run_tests.py`, тяжёлые 1440 CLI-генерации, визуальная оценка в просмотрщике. Покрытие регрессии вне T13 опирается на существующие тесты и отсутствие diff в смежных модулях.

### Рекомендации владельцу

- Принять T13/F02 (pass). Отдельный фикс не требуется.
- При желании усилить V04-2: сделать fallback без `is_water` безопасным (не рисовать «течения» по суше) — отдельная малая задача.
- Для полного артефакта на 1440×720 выполнить штатный export/generate по `scripts/export_maps.ps1` (вне этого аудита).

## Команды/факты (для воспроизведения)

- `git log --oneline -5` → 1960dcd, 2a11bd0, 9280d92, 6ca04b3, c8b47fe.
- `git diff --name-only 6ca04b3..HEAD -- tools/planet-gen/planetgen/climate/ocean.py tools/planet-gen/planetgen/climate/wind.py tools/planet-gen/planetgen/field_export.py tools/planet-gen/planetgen/state_export.py tools/planet-gen/planetgen/overlays.py tools/planet-gen/planetgen/climate/mesh_pipeline.py` → (пусто).
- `python tests/test_currents_lines.py` (cwd `tools/planet-gen`) → RC=0, 31 ok, 0 FAIL, 73.50 с (повтор 53.66 с).
- Spot-check (python, currents_lines_collection) → bad_jump=0, bad_coord=0, bad_kind=0.