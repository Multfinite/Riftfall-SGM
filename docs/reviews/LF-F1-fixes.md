---
id: reviews.lf-f1-fixes
title: "LF-F1 fixes (LF-A1 B1-B9) — landforms-design.md"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
executor: "fixer-lf1 (HYAI/Fixer/Executor)"
model: "commandcode/flint-v1.1:free"
source: "docs/audits/A-LF1-landforms-design-audit.md (B1-B9); задача task_mxt1gr2d_001v_y5s6p2"
---

# LF-F1 fixes (LF-A1 B1-B9)

## Объём

Точечные правки по 9 блокеров аудита LF-A1 (`docs/audits/A-LF1-landforms-design-audit.md`)
в `docs/plans/landforms-design.md`. Без кода, без текстологии, без изменения контрактов,
`approved` не ставится.

Зона (только эти файлы):

- `docs/plans/landforms-design.md` — основной артефакт (все B1–B9)
- `docs/research/landforms-study.md` — одна строка: ссылка на раздел контракта (упомянута аудитом B2)
- `docs/reviews/LF-F1-fixes.md` — этот отчёт

## B1 — утечка/противоречие о наличии исследования

**Проблема (A-LF1 B1):** дизайн утверждал, что `docs/research/landforms-study.md`
отсутствует («поиск по `docs/research/` и `**/*landform*` пуст»), хотя файл существует.

**Правка:** §0 теперь фиксирует существование исследования (черновик L1) и сверку каталога
с ним; §12 (самопроверка) обновлён («Каталог сверен с study §3.1»); study добавлен в
`source`-фронтматтер дизайна; Q-LF1 переписан (исследование существует, каталог сверен).

**Доказательство (grep):**
```
grep -n "существует в репозитории" docs/plans/landforms-design.md
21: - Вход по задаче: `docs/research/landforms-study.md` — существует в репозитории (черновик L1, `docs/research/landforms-study.md`) `[И]`. ...
```

## B2 — неверные ссылки на разделы контракта

**Проблема (A-LF1 B2):** дизайн ссылочно-цитировал несуществующие разделы контракта
(`§102–114`, `§105–113`, `§110–111`, `§111`, `§112`, `§99`, `§63`, `§108`);
исследование ссылалось «Контракт … §103-113».

**Правка:** все ссылки заменены на фактические названия разделов контракта
(«Сферы и примеры», «Обязательные сущности/эффекты рельефа (topography)»,
«Минимальный контракт влияния рельефа», «Манифест плагина (новый)», «Registry»);
ссылка в `docs/research/landforms-study.md:18` заменена на «раздел «Минимальный контракт
влияния рельефа»».

**Доказательство (grep):**
```
grep -c "контракт §\|\[А §\|\[А контракт" docs/plans/landforms-design.md
0
grep -n "раздел «Минимальный" docs/research/landforms-study.md
18: - Контракт `docs/contracts/phenomenon-plugin-system.md` — раздел «Минимальный контракт влияния рельефа»: ...
```

## B3 — каталог форм неполный относительно исследования

**Проблема (A-LF1 B3):** каталог дизайна содержал только plateau, volcano,
mountain_range, hills, depression_basin, ridge, canyon, impact_crater, dune_field; не было
абиссальных холмов, срединного хребта, жёлоба, рифта, шельфа (есть в study §3.1 и в
`params.py`/`field.py`).

**Правка:** в таблицу каталога (§2) добавлены 5 строк:
`topography.abyssal_hills`, `topography.mid_ocean_ridge`, `topography.trench`,
`topography.rift`, `topography.shelf` с базами (`params.py:139-142,222`, применение в
`field.py:772-779,793-802,852-860`); примечание о сверке с study §3.1; §13 A1 дополнен
файлами `abyssal_hills.py`, `mid_ocean_ridge.py`, `trench.py`, `rift.py`, `shelf.py`.

**Доказательство (grep):**
```
grep -c "topography.abyssal_hills\|topography.mid_ocean_ridge\|topography.trench\|topography.rift\|topography.shelf" docs/plans/landforms-design.md
5 (строки таблицы каталога)
```

## B4 — enum `landform_class` не совпадает с исследованием

**Проблема (A-LF1 B4):** дизайн задавал enum `none=0, mountain_range, hills, plateau,
depression_basin, ridge, canyon, volcano, impact_crater, dune_field, other`; исследование
§5 задаёт коды `0=none, 1=mountain, 2=hill, 3=plateau, 4=basin, 5=ridge, 6=canyon,
7=volcano, 8=abyssal_hill, …` (+ булевы маски `is_mountain`, `is_volcano`).

**Правка:** §4.2 переписан: коды сведены с исследованием; `other` остаётся обязательным;
коды для форм каталога без кода в исследовании (impact_crater, dune_field, …) помечены
как открытые (при утверждении каталога).

**Доказательство (grep):**
```
grep -n "0=none" docs/plans/landforms-design.md
105: Коды enum согласованы с исследованием `docs/research/landforms-study.md` §5: `0=none`, `1=mountain`, ...
```

## B5 — псевдоним `ReliefPluginAdapter` и неверные READS/WRITES

**Проблема (A-LF1 B5):** в дизайне упоминался `ReliefPluginAdapter` (нет такого класса
в коде); фактический адаптер — `from_legacy_relief_plugin`
(`tools/planet-gen/planetgen/phenomenon_plugins.py:124-152`), READS/WRITES =
`("relief.height",)` / `("relief.height",)`.

**Правка:** `ReliefPluginAdapter` заменён на `from_legacy_relief_plugin` (§0, §3.1, §13 A1);
маппинг legacy приведён к фактическому: id = `<sphere>.relief.<name>`
(например `lithosphere.relief.plateau`), name = NAME, sphere = lithosphere,
phases = (generation_initial,); READS = `("relief.height",)`, WRITES = `("relief.height",)`;
добавлено пояснение, что id каталога (`topography.<name>`) — отдельное id-пространство
(предложение [Г]).

**Доказательство (grep):**
```
grep -c "ReliefPluginAdapter" docs/plans/landforms-design.md
0
grep -c "from_legacy_relief_plugin" docs/plans/landforms-design.md
6
```

## B6 — terrain-flow плагины должны читать `landform_class`

**Проблема (A-LF1 B6):** дизайн утверждал, что terrain-flow плагины «ссылаются на
landform-классы»; факт (`terrain_flow.py`): плагины читают `height_m`, `slope`,
`dh_dx`, `dh_dy`, `lat_deg`; `landform_class` не читают.

**Правка:** таблица §3.2 приведена к факту (колонка «Landform-класс/источник» теперь
говорит, что привязка форм ↔ плагину — предложение [Г]); «Правило соответствия»
переформулировано: landform-плагин публикует класс/маску; terrain-flow плагины **должны
читать `landform_class`**; привязка по класс выполняется при внедрении terrain-flow
registry (W-LF3).

**Доказательство (grep):**
```
grep -n "должны читать `landform_class`" docs/plans/landforms-design.md
83: | `thermal_wind` ... (terrain-flow плагины должны читать `landform_class`; см. «Правило соответствия»)
86: **Правило соответствия [Г]:** ... terrain-flow плагины должны читать `landform_class` ...

grep -c "не читает `landform_class`" docs/plans/landforms-design.md
6
```

## B7 — API реестра discover/run_phase

**Проблема (A-LF1 B7):** дизайн требовал `register/discover/list(sphere,phase)/resolve_order()/run_phase()`;
фактический `PhenomenonRegistry` имеет `register/get/list/resolve_order/validate_write_conflicts`.

**Правка:** §5 заменён на фактический API с явным указанием, что `discover` и
`run_phase` в коде отсутствуют (выполнение фаз — через handlers `init_state`/`step` и
`run_generation_plugins`).

**Доказательство (grep):**
```
grep -n "validate_write_conflicts" docs/plans/landforms-design.md
115: - Реестр по контракту phenomenon-plugin-system [А] («Registry»): фактический API `PhenomenonRegistry` ... `register(plugin) / get(id) / list(sphere, phase) / resolve_order() / validate_write_conflicts()`. `discover` и `run_phase` из контракта-описания отсутствуют в коде; ...
```

## B8 — grid layout нового height_m против G14

**Проблема (A-LF1 B8):** дизайн фиксировал `topography.height_m` как grid `[ny+1][nx+1]`
(node); G14: `elevation_m` — node `[ny+1][nx+1]`, новые геополя — cell `[ny][nx]`.

**Правка:** строки полей §4.1 приведены к cell `[ny][nx]` для всех новых полей `topography.*`
(включая `topography.height_m`); после таблицы добавлено замечание по G14: новые геополя —
cell `[ny][nx]`; существующее `elevation_m` — node `[ny+1][nx+1]`. Q-LF4 закрыт как
resolved (см. §10).

**Доказательство (grep):**
```
grep -n "новое геополя по G14" docs/plans/landforms-design.md
94: | `topography.height_m` | scalar | m | cell `[ny][nx]` (новое геополя по G14) и mesh `(N,)` | ...
grep -n "По G14 новые геополя" docs/plans/landforms-design.md
101: ... По G14 новые геополя (`topography.*`) — cell `[ny][nx]`; существующее `elevation_m` — node `[ny+1][nx+1]` [И/А G14]. ...
```

## B9 — волны не покрывают каталог

**Проблема (A-LF1 B9):** W-LF5 покрывал только hills, mountain_range, depression_basin;
depression_basin не имела волны; impact_crater/dune_field не имели волны вообще;
отсутствуют формы B3.

**Правка:** W-LF5 расширен (abyssal_hills, mid_ocean_ridge, trench, rift, shelf добавлены
в список P1-форм); W-LF7 расширен (impact_crater, dune_field + тесты/аудит/документация);
после таблицы добавлено замечание «Каталог §2 покрыт волнами: ...».

**Доказательство (grep):**
```
grep -n "Каталог §2 покрыт волнами" docs/plans/landforms-design.md
175: Каталог §2 покрыт волнами: plateau/volcano → W-LF1; mountain_range/hills/depression_basin/abyssal_hills/mid_ocean_ridge/trench/rift/shelf → W-LF5; ridge/canyon → W-LF6; impact_crater/dune_field → W-LF7.
```

## Проверки

Команды (в корне репозитория `Riftfall-SGM-clone`):

| Проверка | Команда | Результат |
|---|---|---|
| `ReliefPluginAdapter` в дизайне | `grep -c "ReliefPluginAdapter" docs/plans/landforms-design.md` | 0 |
| `from_legacy_relief_plugin` в дизайне | `grep -c "from_legacy_relief_plugin" docs/plans/landforms-design.md` | 6 |
| Несуществующие ссылки на разделы контракта в дизайне | `grep -c "контракт §\|\[А §\|\[А контракт" docs/plans/landforms-design.md` | 0 |
| Новые строки каталога (B3) | `grep -c "topography.abyssal_hills\|topography.mid_ocean_ridge\|topography.trench\|topography.rift\|topography.shelf" docs/plans/landforms-design.md` | 5 |
| Enum по исследованию (B4) | `grep -c "0=none" docs/plans/landforms-design.md` | 1 |
| Сверка каталога с волнами (B9) | `grep -n "Каталог §2 покрыт волнами" docs/plans/landforms-design.md` | 1 (строка 175) |
| Отсутствие утверждения «study отсутствует» | `grep -c "отсутствует в репозитории" docs/plans/landforms-design.md` | 0 |

Дополнительные проверки по фактам (grep по коду/контракту):

| Проверка | Команда | Результат |
|---|---|---|
| `from_legacy_relief_plugin` READS/WRITES | `grep -n 'reads=("relief.height"\|writes=("relief.height"' tools/planet-gen/planetgen/phenomenon_plugins.py` | `reads=("relief.height",)`, `writes=("relief.height",)` (строки 143-144) |
| API реестра | `grep -n "def register\|def get\|def list\|def resolve_order\|def validate_write_conflicts" tools/planet-gen/planetgen/phenomenon_plugins.py` | register/get/list/resolve_order/validate_write_conflicts (строки 58,63,66,74,95) |
| G14 layout | `grep -n "новые геополя — cell" docs/contracts/geology-data-contract.md` | G14: `elevation_m` — node `[ny+1][nx+1]`, новые геополя — cell `[ny][nx]` |
| Параметры новых форм | `grep -n "trench_depth_m\|ridge_axis_m\|rift_valley_m\|abyssal_hills_m\|shelf_level_m" tools/planet-gen/planetgen/params.py` | 139-142, 222 (`trench_depth_m`, `ridge_axis_m`, `rift_valley_m`, `abyssal_hills_m`, `shelf_level_m`) |

## Соседний функционал

Код, контракты, тесты не менялись (`git status` — новые файлы: дизайн landforms,
журнал landforms, исследование landforms, аудит LF-A1; изменений в код/контрактах нет).
Неблокирующие замечания аудита (N1–N5) не тронуты;
поля `topography.*` и enum-коды форм impact_crater/dune_field остаются открытыми
(отмечено в §4.2 и §10 Q-LF1).

## Ограничения / примечания

- Полный `run_tests.py` не запускался: изменены только документы; кодовых/тестовых
  регрессий нет.
- `docs/contracts/phenomenon-plugin-system.md:31` всё ещё называет `ReliefPluginAdapter`;
  правка контракта вне зоны задачи LF-F1 (требует синхронизации с владельцем).
- `docs/plans/landforms-journal.md:7` сохраняет историческую запись LF-0 («study
  отсутствует»); журнал не переписывался (исторический лог).
- `updated` в фронтматтере дизайна оставлен `2026-12-18` (документ остаётся draft).

## Итог

Блокеры B1–B9 аудита LF-A1 закрыты в `docs/plans/landforms-design.md`
(каталог доведён до покрытия study, enum согласован с study, адаптер и READS/WRITES
приведены к факту, привязка terrain-flow ↔ landform_class переформулирована,
API реестра описан по факту, layout новых полей — cell по G14, волны покрывают каталог).
Отчёт: `docs/reviews/LF-F1-fixes.md`.
