---
id: plans.polygonal-climate-transition
title: "План: полный переход климат-конвейера на полигональную сетку"
type: plan
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-16"
question: "Как перевести климатический конвейер planet-gen с регулярной сетки 0.25° на полигональную сетку (ячейки-многоугольники), с распределением задач по ролям и моделям?"
reader: "Владелец (ревью), ПВУ/ПУО, КУО/КУО отдела, исполнители"
source: "tools/planet-gen/planetgen/climate/* (pipeline.py, wind.py, moisture.py, ocean.py, classify.py), tools/planet-gen/planetgen/vector.py, isobands.py; решения владельца 2026-12-16 (полный переход, модели); HYAI/core/kernel/policies/delegation.md, team.md, model-selection.md"
---

# План: полный переход климата на полигональную сетку

## 1. Цель и критерии приёмки

**Цель:** климатический конвейер `planet-gen` считает поля на **полигональной сетке**
(ячейки — многоугольники с графом соседей, площадями и центрами), а не на
регулярной сетке 0.25°. Классы климата (Кёппен, биомы) — нативные полигоны
регионов (слияние ячеек одного класса), без изополосного контурирования.

**Критерии приёмки:**
1. Новая полигональная сетка детерминирована: покрытие сферы без дыр и перекрытий,
   сумма площадей = 4πR², у каждой ячейки ≥3 соседа, поиск ячейки по (lat, lon).
2. Все стадии конвейера работают на полигонах: `INSOLATION → ALBEDO →
   ENERGY_BALANCE → SURFACE_CORRECTIONS → WIND → MOISTURE → OCEAN → CLASSIFY →
   WEATHER`; полевые поля — массивы по ячейкам.
3. Консервативность и устойчивость: баланс влаги на шагах, дивергенция ветра ≈ 0,
   разумные диапазоны T/осадков/скоростей; детерминизм (два прогона совпадают).
4. Сравнение с растровой версией на тех же параметрах: зональные средние
   (T, осадки, скорости) в пределах оговорённых допусков (не хуже 5–10 %).
5. Выход: `maps/climate/koppen.geojson`, `biomes.geojson`,
   `precipitation-annual.geojson`, `temperature-annual.geojson` строятся из
   регионов/полей полигонального конвейера; `climate-points.json` или поиск по
   полигонам отвечает в точке; контракт `planet.climate-map/1` обновлён.
6. Старый растровый путь остаётся доступным (`--climate-mesh grid`) для сверки;
   по умолчанию — `polygon`.
7. Автотесты: новые тесты покрывают меш, перенос, решатели, классификацию,
   выходы; полный прогон `docs/testing.md` зелёный; ревью и аудит пройдены.

**Вне объёма:** изменение математических решений (калибровок) без необходимости;
переписывание `planet-gen` вне климата; изменение SGM/мода (выходные форматы
сохраняются).

## 2. Что меняется в архитектуре

- **Сетка (mesh):** новая подсистема `planetgen/climate/mesh.py` (+ `mesh.py` совместимость):
  - построение полигонов: Вороной на сфере по детерминированным точкам
    (Fibonacci-сфера + адаптивное сгущение у берега/градиента рельефа), либо
    икосаэдрическая геосетка — выбор фиксируется в T01 по результатам спайка;
  - модель данных: ячейки (многоугольник, центр, площадь, соседи, рёбра),
    массив полей по ячейкам (`float64`/`uint8`), сериализация (npz/json);
  - размер: базовая плотность ~0.5–1° с локальным сгущением до 0.25° у
    берегов/гор (параметр `mesh_resolution_deg`), ориентир — 40–160 тыс. ячеек.
- **Стадии:** точечные (`INSOLATION`, `ALBEDO`, `SURFACE`, `CLASSIFY`) —
  локально по центрам; зональный `ENERGY_BALANCE` — по широтным поясам с
  раздачей на ячейки; перенос (`WIND`, `MOISTURE`, `OCEAN`) — finite-volume на
  графе соседей; `WEATHER` — по ячейкам/месяцам.
- **Решатели:** бездивергентная проекция (Poisson на графе) — собственный CG на
  numpy (решение T01: `SOLVER_DECISION="own-cg"`, без scipy), локальный CFL для
  переноса влаги.
- **Выход:** нативные полигоны классов = слияние связных ячеек класса
  (обход графа); непрерывные поля — по-прежнему изополя или показ по ячейкам.

## 3. Задачи (доска ПУО повторит их с зависимостями)

| ID | Задача | Результат | Зависит |
| --- | --- | --- | --- |
| T01 | Спецификация меш-слоя и API: `Mesh` (ячейки, центры, площади, соседи, рёбра), формат полей `planet.climate-mesh/1`, сериализация; выбор стратегии сетки (Вороной/икосаэдр) по спайку | `docs/contracts/climate-mesh-contract.md`, каркас `mesh.py` | — |
| T02 | Генератор полигональной сетки: адаптивная икосаэдрическая геосетка (решение T01: freq=64, красно-зелёное уточнение, порог 0.85), граф соседей, площади/центры, поиск ячейки по (lat, lon) | `mesh.py`, `tests/test_climate_mesh.py` | T01 |
| T03 | Сэмплирование растровых входов на ячейки: рельеф, маска воды/озёр, широта; обратная сверка | `mesh.py`/`sampling.py`, тесты | T01 |
| T04 | Точечные стадии на мешах: `INSOLATION`, `ALBEDO`, `ENERGY_BALANCE` (пояса), `SURFACE_CORRECTIONS` | обновлённые модули, тесты сравнения с сеткой | T02, T03 |
| T05 | `CLASSIFY` на ячейках + слияние классов в связные регионы (граф) | обновлённый `classify.py` + `regions.py`, тесты | T03 |
| T06 | Разреженный решатель бездивергентной проекции/Poisson на полигонах | `solver.py` (+ зависимость), тесты: дивергенция, сверка с FFT | T02 |
| T07 | `WIND` на мешах: термический ветер, Экман, функция тока через T06, месячные ветры | `wind.py`, тесты сравнения зональных сред | T06 |
| T08 | `MOISTURE` на мешах: консервативный перенос по рёбрам, локальный CFL, орография/осадки/облачность | `moisture.py`, тесты баланса/устойчивости | T07 |
| T09 | `WEATHER`/месячные поля на мешах + кэш 1° для превью | `weather.py`, тесты | T07, T08 |
| T10 | `OCEAN` на мешах: вода/суша, течения от функции тока, SST, солёность, E−P | `ocean.py`, тесты | T06, T07 |
| T11 | Полигональный `run_pipeline`: оркестрация, чекпоинты, флаг `--climate-mesh polygon|grid`, отчёты/диагностика | `pipeline.py`/`cli.py`, e2e-тесты | T04, T05, T07, T08, T09, T10 |
| T12 | Выходы и контракты: полигоны классов из регионов, `climate-points`, `overlays`, `planet.state`/`field`-совместимость, обновление `climate-map-format.md` | модули вывода + контракт + тесты | T05, T11 |
| V01–V03 | Ревью по волнам (меш/стадии, перенос/океан, интеграция/выходы) | отчёты ревью | соответствующая волна |
| F01–F0x | Фиксы дефектов по ревью | исправления, повторное ревью | V0x |
| A1 | Аудит отдела (независимый, модель ≠ исполнителей) | вердикт аудита | V01–V03, F* |
| A2 | Финальный аудит АВУ (модель ≠ исполнителей/А1) | вердикт аудита | A1 |

## 4. Роли и модели

| Роль (id из roles.yaml) | Слоты | Модель | Причина |
| --- | --- | --- | --- |
| `HYAI/Coordinator/General` | КВУ (лид) | `opencode-go/deepseek-v4.1-flash` (текущая) | общение с владельцем, ворота, паспорт, итог |
| `HYAI/Planner/General` | ПВУ (`pvu1`) | `commandcode/beam-contributor:free` | смысловая карта/границы этапов, бесплатная аналитика |
| `HYAI/Coordinator/Department` | КУО (`kuo`) | `commandcode/glyph-cluster:free` | координация отдела, бесплатная |
| `HYAI/Planner/Department` | ПУО (`puo1`) | `opencode/hy4-flash-free` | доска задач и зависимости, бесплатная |
| `HYAI/Head/Department` | ГЛАВА (дежурный) | `opencode/flint-v1.1-free` | эскалация при провале рядовых |
| `HYAI/Executor/Executor` | Исполнитель A (меш/точечные/интеграция) | `opencode-go/deepseek-v4.1-flash` (1214) | разрешено владельцем для разработчиков |
| `HYAI/Executor/Executor` | Исполнитель B (классификация/регионы/выходы) | `opencode-go/deepseek-v4.1-flash` (1214) | то же |
| `HYAI/Executor/Executor` | Исполнитель C (решатель/ветер/океан) | `opencode-go/deepseek-v4.1-flash` (1214) | то же |
| `HYAI/Executor/Executor` | Исполнитель D (влага/погода) | `opencode-go/deepseek-v4.1-flash` (1214) | то же |
| `HYAI/Reviewer/Executor` | Ревьюер | `commandcode/flint-v1.1:free` | бесплатная; ≠ модель исполнителей (deepseek) |
| `HYAI/Fixer/Executor` | Фиксер | `opencode/iceman-free` | бесплатная; ≠ модель исполнителя |
| `HYAI/Auditor/Department` | Аудитор отдела | `commandcode/glyph-cluster:free` | бесплатная; ≠ модель исполнителей |
| `HYAI/Auditor/General` | АВУ | `opencode/mimo-v2.6-flash-free` | бесплатная; ≠ исполнителей и А1 |
| `HYAI/Seeker/*` | не планируется | — | внешний поиск не нужен; при необходимости — бесплатная |

Примечание: id из первых версий плана (`opencode/beam-free`, `opencode-go/hy4-flash-free`,
`opencode/flint-40b-free`) отсутствовали в инвентаре сессии — заменены на доступные
(`opencode models`, 2026-12-16). Alternatives: второй пул для deepseek —
`commandcode/deepseek-v4.1-flash`; NanoGPT-пул (`nano-gpt/deepseek/deepseek-v4.1-flash-1214`)
был разрешён владельцем, но 2026-12-16 отключён («NanoGPT всё») и исключён.
Ревью/аудит — всегда модель, отличная от проверяемых (`HYAI-MOD-20`).

## 5. Волны и распределение

| Волна | Что параллельно | Слоты | Выход |
| --- | --- | --- | --- |
| W0 (план) | ПВУ: смысловая карта этапов и интерфейсов; ПУО: доска задач с зависимостями; КВУ: `team_create`, паспорт моделей, спавн первой волны | ПВУ, ПУО, КУО (дежурный), КВУ | карта ПВУ, доска, паспорт, слоты |
| W1 | T01 (спецификация меша) | Исполнитель A | контракт меша + каркас |
| W2 | T02 (сетка), T03 (сэмплирование) | A, B | меш + тесты |
| W3 | T04 (точечные), T06 (решатель) | A, C | стадии + решатель |
| W4 | T05 (классификация+регионы), T07 (ветер) | B, C | регионы + ветер |
| W5 | T08 (влага), T10 (океан) | D, C | перенос и океан |
| W6 | T09 (погода), T11 (интеграция, после T09) | D, A | погода + e2e |
| W7 | T12 (выходы, после T11), затем ревью V01–V03, фиксы F01, аудит отдела A1, финальный аудит A2 | B, Reviewer, Fixer, Auditor/Department, Auditor/General | выходы + отчёты, вердикты |

Ограничение: не более 2 исполнителей одновременно (опыт `climate-spec7`,
поднимать только по указанию владельца). Точные зависимости дублирует ПУО на доске
(`team_tasks_add` с `depends_on`). Одна задача — один слот; `claim_task` на слоте;
незавершённые блокируют зависимые; лид не исполняет задачи (HYAI-DEL-01/07).
Решение по Q-PVU-02 (КВУ, 2026-12-16): T05←T03 (чистые функции классификации по
полям Mesh; реальные `precip`/`T` подставляются в T11 после T08), поэтому T05 не
ждёт T08.

## 6. Риски и решения владельца

- **Численная устойчивость** влаги/океана на нерегулярной сетке: локальный CFL,
  при необходимости больше шагов; тесты массы/энергии.
- **Зависимость**: `scipy.sparse` (или собственный CG). Если владелец против
  новой зависимости — собственный решатель (CG) в T06; решение записать в T01.
- **Производительность**: 40–160 тыс. ячеек × 4800 шагов влаги — оценить на
  спайке T02/T08; при превышении бюджета — уменьшить базовую плотность или
  число шагов (фиксируется в отчёте, не молча).
- **Сравнение с растровой версией**: допуски зональных сред (5–10 %)
  фиксируются в тестах до реализации переноса.
- **Ветка/коммиты**: работа в ветке `agent/climate-spec7-polygons` (текущая)
  до слияния с `agent/climate-spec7`; пуш — через чистый терминал без прокси.

## 7. Ворота

G0 — утверждение плана владельцем → G1 — смысловая карта ПВУ + доска ПУО +
паспорт моделей → работа волн W1–W6 → ревью V01–V03 и фиксы → A1 (аудит отдела)
→ A2 (аудит АВУ) → итоговый отчёт КВУ владельцу.

## 8. Решения КВУ по ходу (журнал)

- 2026-12-16, T01/W1 (принято): стратегия сетки — **адаптивная икосаэдрическая
  геосетка** (контракт `docs/contracts/climate-mesh-contract.md`, каркас
  `tools/planet-gen/planetgen/climate/mesh.py`, спайк
  `tools/planet-gen/spikes/mesh_strategy_spike.py`): freq=64 + 2 уровня красно-зелёного
  уточнения, порог 0.85; N=86 775, E=260 319, ΣA/4πR²=1.0 (error 0), 0.77 с,
  без новых зависимостей (спайк Вороного: N=90 122, 11.3 с, scipy). Контракт T01 —
  источник истины; формулировка T02 на доске («Вороной») считается уточнённой этой
  записью. Решатель T06: собственный CG на numpy (`SOLVER_DECISION="own-cg"`).
- 2026-12-16, Q-PVU-02: `T05←T03` (чистые функции классификации по полям Mesh;
  реальные `precip/T` подаются в T11 после T08).
- 2026-12-16, смена модели КУО по триггеру HYAI-MOD-13 (модель
  `opencode-go/muse-ember-1.1-free` стала недоступна): `opencode/mimo-v2.6-flash-free`,
  основание — бесплатная, координация отдела.
- 2026-12-16, W2 принята: T02 (`mesh.py`, `cf01f58`) и T03 (`sampling.py`, `7fcc6bd`)
  смержены; тесты `test_climate_mesh.py` и `test_climate_sampling.py` на main зелёные.
  Открытые вопросы T02: Q-MESH-02 (сборка адаптивного freq=64 ~4,35 с vs ориентир 2 с),
  Q-MESH-03 (`cell_index` ~95–120 мкс/запрос) — не блокируют, разобрать в T11/V01.
- 2026-12-16, T06 принят (`solver.py`, `b416bcd`): собственный якоби-PCG на numpy
  (`SOLVER_DECISION="own-cg"`), операторы дивергенции/градиента/взвешенного лапласиана,
  проекция Гельмгольца; тесты 80/80 зелёные (tor rel L2 CG vs FFT 5.9e-11; дивергенция
  после проекции ≤1e-8; частоты 8/16/32). Q-T06-01 решён: Mesh не хранит треугольники,
  поэтому T07 использует бездивергентный поток/потенциал Гельмгольца (`project_flux`),
  а не отдельную функцию тока на рёбрах; восстановление velocity из flux приближённое
  (LS) — в T07 учитывать.
- 2026-12-16, W5 принята: T07 (`wind.py`, `8ef150d`), T08 (`moisture.py`, `b35f780`),
  T09 (`weather.py`, `363c5d5`), T10 (`ocean.py`, `2a3ce99`) смержены; тесты *_mesh и
  растровые зелёные. V01 принят без блокеров (`docs/reviews/V01-mesh-pointwise-review.md`,
  `3ae0819`); 7 неблокирующих замечаний — в F01. V02 запущен (reviewer2, T07–T10).
- 2026-12-16, смена модели КУО по триггеру HYAI-MOD-13: `opencode/mimo-v2.6-flash-free`
  упёрлась в лимит бесплатного использования → `commandcode/glyph-cluster:free`.
- 2026-12-16, запущены W6: T11 (`exec-a4`, run_pipeline polygon, e2e) и V02 (`reviewer2`).
- 2026-12-16, владелец разрешил NanoGPT deepseek для агентов: доступен пул
  `nano-gpt/deepseek/deepseek-v4.1-flash-1214` (инвентарь сессии). Использовать как
  альтернативу `opencode-go/deepseek-v4.1-flash` для исполнителей при квотах/429;
  ревью/аудит по-прежнему на моделях ≠ исполнителей (HYAI-MOD-20). Смена ревьюера:
  `opencode/flint-v1.1-free` → `commandcode/flint-v1.1:free` по лимиту free-пула.
- 2026-12-16, владелец: «*flash версии желательно». Для всех новых слотов-исполнителей
  брать flash-модель (deepseek-v4.1-flash: opencode-go / nano-gpt /
  commandcode); для вспомогательных ролей — бесплатные flash-модели там, где доступны
  (opencode/hy4-flash-free, opencode/mimo-v2.6-flash-free), при free-лимите —
  ближайшая доступная бесплатная модель другого пула.
- 2026-12-16, владелец: NanoGPT недоступен («NanoGPT всё, меняй модели»). T12 (`exec-b3`)
  переключён по HYAI-MOD-13 на `opencode-go/deepseek-v4.1-flash`; NanoGPT-пул из
  приоритетов исключён, fallback — `commandcode/deepseek-v4.1-flash`.
- 2026-12-17, T13/V04/F02/A3 — экспорт векторной карты течений (задача владельца):
  T13 (`exec-e`, `9280d92`): `currents_lines.py`, `maps/currents-lines.geojson` (streamlines
  из годовых `ocean.u/v` + `current_kind`), overlay `currents.lines` (group climate,
  order 380, line), `report.currentsLines`, CLI generate/export-only grid+polygon,
  контракт `climate-map-format.md` §10 (v0.3.0), `test_currents_lines.py`.
  Цвета: warm `#d62728`, cold `#1f4fd8`, neutral `#111111`; kind 0/суша/|V|<0.02 — пропуск.
  V04 (`reviewer8`, `2a11bd0`): pass-with-fixes, 5 minor P3; F02 (`fixer3`, `1960dcd`):
  все 5 minor закрыты (shape guard, export-only recovery current_kind, битый manifest →
  ValueError без перезаписи, kind=0 вне веса, тесты), `test_currents_lines.py` 29 ok на
  main; A3 (`auditor3`, `74f53c8`): PASS (тест 31 ok/0 fail, 73.5 с). Реальный
  `--export-only` на `Q:\Temp\Multfinite\riftfall_export_1440_polygon` (132,3 с, rc=0):
  `maps/currents-lines.geojson` 796 линий (warm 317, cold 335, neutral 144), 1 019 805 Б,
  слой `currents.lines` в `maps/overlays.json` (11 слоёв), `report.currentsLines` записан.
- 2026-12-17, T14/V05/F03/A4 — опция шага затравок и дефолт 25° для карты течений:
  T14 (`exec-e2`, `430b6ec`): `--currents-seed-step DEG` (float>0/finite, default 25°),
  seed_lon_step=seed_lat_step, generate+export-only для grid/polygon,
  `report.currentsLines.params.seedSpacingDeg`/`seedStepDeg`, контракт §10 v0.4.0,
  docs/testing; 7.5°=796 линий → 25°=77 (32 warm / 32 cold / 13 neutral).
  V05 (`reviewer9`, `aea7895`): pass-with-fixes, 3 minor; F03 (`fixer4`, `ec889c4`):
  3 minor закрыты (`_positive_finite_float`/`validate_seed_step_deg` unit-тесты,
  контракт §10.4 исторические числа 7.5° vs актуальные 25°, export-only не меняет
  state/fields); A4 (`auditor4`, `50b3171`): PASS (test_currents_lines rc=0,
  49 ok, 49.3 с). Реальный `--export-only` 1440 (100,7 с, rc=0): `currents-lines.geojson`
  77 линий (32/32/13), 103 347 Б, seedStepDeg=25.0; SVG обновлён
  (`maps/currents-lines.svg`, 471 КБ; копия `Q:\Temp\Multfinite\currents-lines-1440.svg`).
- 2026-12-17, A2 завершён (`auditor2`, `commandcode/beam-contributor:free`):
  `docs/audits/A2-general-audit.md` (`c8b47fe`) — вердикт **PASS**: критерии плана §1
  7/7, ворота V01→V02→V03(fail)→F01→V03R→F01R→V03R2→cf0cfd1→V03R3(PASS)→A1
  (conditional)→C1 (41/41, 525.6 с) подтверждены; B1/B2/B3 закрыты; R-1 (phi нативный,
  psi/zetaTau unavailable), climate-points grid+опц. mesh, CLI default polygon/API
  default grid; точечные тесты outputs_mesh 42.39 с, pipeline_mesh 12.77 с (1 skip);
  grep psi=phi/helmholtzPhi=0. Отложенные неблокирующие (Q-MESH-02/03, Q-T08-1,
  Q-T12-1/3/4, V01/V02/V03-API-default doc) — владельцу/ПУО, не блокируют.
  Итог перехода: принято; закрытие команды — после подтверждения владельца.
- 2026-12-16, A1 завершён (`auditor1`, `opencode-go/subq-savant-1.4-free`):
  `docs/audits/A1-department-audit.md` (`c78d345`) — вердикт **conditional**
  (pass-with-conditions); блокеры V03/V03R/V03R2/V03R3 закрыты (19 тестовых файлов,
  1026 `[ok]`, 0 `[fail]`). Условие C1 — полный `run_tests.py --include planet-gen`
  на итоговом main; выполнено КВУ: **41/41 прошли за 525.6 с** (exit 0), лог
  `Q:\Temp\Multfinite\opencode\full_planet_gen_tests_after_A1.log`, запись
  `docs/audits/A1-C1-full-run.md` (`4caf272`). Запущен A2 (`auditor2`,
  `opencode-go/iceman-contributor-free`, ≠ deepseek/A1), отчёт
  `docs/audits/A2-general-audit.md`.
- 2026-12-16, V03R2 (`reviewer6`, `cd5d8cf`): B1/B2 pass, B3 — остаточный докстринг
  `mesh_pipeline.py:414` + nit Q-T12-1. КВУ выполнен L0 `literal_edit` (`cf0cfd1`,
  исключение HYAI-DEL-01): исправлены докстринг и контракт §9; V03R3 (`reviewer7`,
  `f537607`) — **PASS**, блокеры V03/V03R/V03R2 закрыты. Запущен A1 (`auditor1`,
  `opencode-go/subq-savant-1.4-free`, ≠ deepseek/ревьюеров/фиксеров), отчёт
  `docs/audits/A1-department-audit.md`.
- 2026-12-16, F01 принят (`fixer1`, `1d2b9ad`): R-1 исправлен — wind/ocean Mesh выдают
  нативный `phi` с provenance `helmholtz-phi` (без psi-алиаса); `field_export` для mesh
  помечает `wind.psi_annual`/`currents.psi_annual`/`currents.zetaTau_annual` как
  unavailable (skip+reason, без нулей/ValueError), grid не тронут; `climate-points.json`
  — контрактная grid-форма `planet.climate-points/1` (nearest-center из Mesh),
  mesh-форма вынесена в опциональный `climate-points-mesh.json`; контракт
  `climate-map-format.md` синхронизирован; `test_climate_outputs_mesh.py` 46 с OK;
  отчёт `docs/reviews/F01-fixes-report.md`. Отложенные неблокирующие V01/V02/Q-T12
  перечислены в отчёте. Запущен V03R (`reviewer5`, `task_mxqelyt5_004v_y5nsyf`,
  `commandcode/flint-v1.1:free`, ≠ deepseek/glyph-cluster) — re-review блокеров.
- 2026-12-16, V03 завершён (`reviewer4`, `commandcode/flint-v1.1:free`):
  `docs/reviews/V03-integration-outputs-review.md` (`a467886`), вердикт **fail**,
  3 блокера: (R-1) `psi=phi` алиас/фейковые psi-поля и `zetaTau` ValueError вместо
  null+provenance (ошибочная реализация, исправлено F01/R-1: phi нативный, psi/zetaTau unavailable);
  `climate-points.json` записан mesh-формой поверх контрактной grid-формы `planet.climate-points/1` (исправлено F01);
  контракт v0.2 противоречив по psi/§8.
  `commandcode/glyph-cluster:free`, ≠ deepseek/ревьюеров), отчёт
  `docs/reviews/F01-fixes-report.md`; после F01 — повторная проверка блокеров
  (re-review, модель ≠ deepseek/фиксера) → A1 (аудит отдела) → A2 (АВУ).
- 2026-12-16, T12 принят (`71eaea9`): нативные выходы polygon — koppen/biomes
  как MultiPolygon регионов Mesh (без изополос, внутренние границы не растворены),
  precipitation-annual полосатый по суше, temperature-annual канон 72×37, mesh
  climate-points (`cell_index`), overlays/layers.json, state/field-совместимость,
  контракт `climate-map-format.md` v0.2; тест `test_climate_outputs_mesh.py` на main
  47 с OK. Запущен V03 (`reviewer4`). Открытые вопросы: Q-T12-1 (climate-points mesh
  28.6 МБ при freq=64), Q-T12-2 (psi/phi), Q-T12-3 (растворение границ), Q-T12-4
  (кэш mesh в РФП); R-1 — в T12 `psi=phi` как алиас было ошибочно (исправлено F01/R-1):
  решение КВУ (d) реализовано: phi — нативный, psi/zetaTau = null+provenance/skip+reason; исправить
  в F01 по итогам V03.
- 2026-12-16, T11 принят (`mesh_pipeline.py`, `pipeline.py`, `cli.py`,
  `test_climate_pipeline_mesh.py`, `511e00e`): все 9 стадий на Mesh, чекпоинты/резюм,
  `--climate-mesh polygon|grid`. Решение Q-T08-1: дефолт `refine_levels=0`
  (freq=64 → N=40 962, 4800 шагов ≈20 с; адаптивный freq=64 refine=2 — ~1616 с, дороже
  бюджета), адаптивность — явно `mesh_refine_levels>0`. Прямой API `run_pipeline`
  default `grid` (совместимость), CLI default `polygon`. Compat-мосты T11
  (`psi<-phi`, `zetaTau<-0`) — заглушки, заменяются нативными выходами в T12.
  T12 запущен: `exec-b3` на `nano-gpt/deepseek/deepseek-v4.1-flash-1214`.
