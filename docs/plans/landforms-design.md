---
id: plans.landforms-design
title: "Дизайн/план: landform-плагины (каталог форм, маски, ветер, тесты)"
type: plan
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-18"
question: "Как добавить landform-плагины (формы рельефа) поверх существующего конвейера planet-gen, не ломая совместимость и не вводя тектонику?"
reader: "КУО/ПУО/исполнители отдела climate+landforms, ревьюер, аудитор"
source: "docs/contracts/phenomenon-plugin-system.md [А]; tools/planet-gen/planetgen/plugins.py [И]; tools/planet-gen/plugins/plateau.py, volcano.py [И]; tools/planet-gen/planetgen/climate/terrain_flow.py [И]; tools/planet-gen/planetgen/climate/wind.py [И]; tools/planet-gen/planetgen/field.py [И]; tools/planet-gen/planetgen/params.py [И]; tests/test_plugins.py, test_terrain_wind.py, test_relief.py [И]; docs/research/landforms-study.md [И]; docs/plans/polygonal-climate-transition-plan.md [А/контекст mesh]"
---

# Дизайн/план: landform-плагины

## 0. Статус, границы, метки

- Документ — **дизайн/план** (draft, `authority: none`). Код не пишется. `approved` не ставится.
- Метки: `[А]` — контракт/решение; `[И]` — факт репозитория; `[Г]` — проектное предложение; `[?]` — открытый вопрос.
- Вход по задаче: `docs/research/landforms-study.md` — существует в репозитории (черновик L1, `docs/research/landforms-study.md`) `[И]`. Каталог ниже сверен с исследованием (§3.1) и контрактом «Сферы и примеры», «Обязательные сущности/эффекты рельефа (topography)»; существующий код — источник поведения [И].
- Не в объёме: **тектоника / движение плит / генерация новых плит** (явный запрет задачи). Нет новых зависимостей без решения владельца `[Г]`.
- Совместимость: старый relief-API (`plugins.py`: `NAME/PARAMETERS/activate/apply/modify_isolines`, native ABI `rf_plugin_*`, `plugin.<name>.<key>=value`) сохраняется адаптером `from_legacy_relief_plugin` (`tools/planet-gen/planetgen/phenomenon_plugins.py:124-152`), sphere=`lithosphere`, phase=`generation_initial` по контракту [А].

## 1. Цели и критерии приёмки (LF-0 задаёт план; реализация — последующие задачи)

1. Каждая форма рельефа — отдельная сущность/плагин домена рельефа (не ad-hoc if/else в атмосферном/океанском коде) [А «Обязательные сущности/эффекты рельефа (topography)»].
2. Каталог форм покрывает процессы/формы из контракта (горы/холмы/впадины/хребты/плато/каньоны + вулкан) и формы из исследования `docs/research/landforms-study.md` §3.1 (абиссальные холмы, срединный хребет, жёлоб, рифт, шельф); каталог зафиксирован в реестре с детерминированным порядком [Г].
3. Плагины дают машинно-читаемые поля: `height_m` (скаляр), `landform_class`/`landform_id` (маска/класс), опционально `slope`/`roughness`/производные — на grid и на Mesh (ячейки) [А «Минимальный контракт влияния рельефа»].
4. Ветровые эффекты используют те же height/slope сущности; terrain-flow плагины сопоставлены с landform-классами (привязка по `landform_class`; факт — плагины читают height/slope/gradients, см. §3.2) [А «Минимальный контракт влияния рельефа», И terrain_flow.py].
5. Параметры — через `PARAMETERS`/`PARAMETERS_SCHEMA` + override `plugin.<id>.<key>=value` (и legacy alias по имени) [А/И].
6. Тесты: детерминизм, активация/skip, конфликт WRITES, применение на grid и на Mesh, влияние на ветер/осадки (proxy) — без тектоники [Г].

## 2. Каталог landform-плагинов (процесс / форма)

Единица каталога = плагин с манифестом (`ID`, `SPHERE=lithosphere`, домен `topography` в метаданных; контракт «Манифест плагина (новый)»: сфера `lithosphere`, поддомен `topography`) [А]. Класс хранится как enum+`other` (расширяемо) [Г, по аналогии с Q6 geology]. Канон именования: `sphere="lithosphere"`, `id prefix="topography.*"` (Q-LF5 resolved).

| ID (предлож.) | Форма/процесс | Тип операции | База (существующее) | Фаза | Приоритет внедрения |
| --- | --- | --- | --- | --- | --- |
| `topography.plateau` | плато/плоскогорье (подъём + выравнивание) | modify heights, set class | `plugins/plateau.py` (legacy) [И] | generation_initial | P0 (уже есть, обернуть) |
| `topography.volcano` | вулканический конус/поле | modify heights, set class | `plugins/volcano.py` (legacy) [И] | generation_initial | P0 (уже есть, обернуть) |
| `topography.mountain_range` | горный хребет/пояс (не тектонический uplift-событие, а форма-объект поверх поля) | modify heights+roughness, class | поле уже содержит uplift от границ [И field.py]; плагин — маркер/усиление/класс [Г] | generation_initial | P1 |
| `topography.hills` | холмы/увалистая местность | modify heights+roughness, class | шум/roughness есть в field.py [И]; выделить в объект | generation_initial | P1 |
| `topography.depression_basin` | впадина/котловина (эндорейная) | lower heights, class, basin mask | field.py basin/fault шум [И]; hydro озёра [И] | generation_initial | P1 |
| `topography.ridge` | гряда/водораздельный хребет (локальный) | raise heights ridge-line, class | ridge/transform в field.py [И] | generation_initial | P2 |
| `topography.canyon` | каньон/овраг (эрозионный proxy) | carve heights along flow path, class | hydro flow directions [И] | generation_initial (+опц. sim step proxy) | P2 |
| `topography.impact_crater` | ударный кратер | lower/raise rim, class | нет (новый) | generation_initial | P3 [Г] |
| `topography.dune_field` | дюнное поле (эоловый proxy) | roughness/height micro, class | нет (новый) | generation_initial | P3 [Г] |
| `topography.abyssal_hills` | абиссальные холмы (спрединг; только океаническая кора) | modify heights, class | `params.py:142` (`abyssal_hills_m`), `field.py:852-860` [И] | generation_initial | P1 |
| `topography.mid_ocean_ridge` | срединный хребет (спрединг/излом границ) | modify heights, class | `params.py:140-141` (`ridge_axis_m`, `rift_valley_m`), `field.py:396-465,793-802` [И] | generation_initial | P1 |
| `topography.trench` | жёлоб (субдукция; понижение высот) | lower heights, class | `params.py:139` (`trench_depth_m`), `field.py:793-795` [И] | generation_initial | P1 |
| `topography.rift` | рифт (рифтинг) | lower heights along rift, class | `params.py:141` (`rift_valley_m`), `field.py:797-799` [И] | generation_initial | P1 |
| `topography.shelf` | шельф (пассивная окраина; смена базы высот) | modify heights (shelf offset), class | `params.py:222` (`shelf_level_m`), `field.py:772-779` [И] | generation_initial | P1 |

Примечания:
- Каталог сверен с `docs/research/landforms-study.md` §3.1: формы горы/холмы/плато/впадины/хребты/каньоны/вулкан уже в каталоге; добавлены абиссальные холмы, срединный хребет, жёлоб, рифт, шельф (базовые параметры в `params.py`, применение в `field.py`) [И].
- `mountain_range`/`ridge` здесь — **формы/классификаторы** над уже рассчитанным полем, а не движок тектоники (тектоника вне объёма) [Г].
- Канон имён ID — точечный (`sphere.feature`), стабильный; legacy `NAME` (`plateau`/`volcano`) остаётся alias-ом override [А/И].

## 3. Сопоставление с существующим кодом

### 3.1 Legacy relief plugins (`tools/planet-gen/plugins/*.py`)

| Существующее | Роль | Переход |
| --- | --- | --- |
| `plateau.py` [И] | `activate(ctx)` (есть суша) → поднимает/выравнивает пятно, пишет `ctx.field` | Обернуть через `from_legacy_relief_plugin` → `topography.plateau`. Добавить запись в feature-mask/class (см. §4). Сохранить детерминированный `random.Random(2718)` как локальный RNG плагина. |
| `volcano.py` [И] | `activate` (суша, count>0) → конус, пишет `ctx.field` | Обернуть через `from_legacy_relief_plugin` → `topography.volcano`. RNG `Random(1717)`. Добавить class=`volcano` в маску. |
| `plugins.py` [И] | загрузка .py/.dll/.so, overrides `plugin.<name>.<k>=v`, порядок по имени, ошибка не роняет прогон | Сохранить как legacy-слой. Новый registry (manifest) живёт рядом; `load_legacy_relief_plugins` + `from_legacy_relief_plugin` дают обратную совместимость. Конфликт имён/ID: ошибка конфигурации [А]. |

### 3.2 Terrain flow / wind (`planetgen/climate/terrain_flow.py`, `wind.py`)

| Существующее (terrain_flow) | Что делает [И] | Landform-класс/источник |
| --- | --- | --- |
| `MountainBarrierPlugin` | drag по высоте (`height_m`, `block_height_m=3000`) | факт: плагин читает `height_m`, не читает `landform_class`; соответствие форм ↔ плагину — предложение [Г] (см. «Правило соответствия») |
| `HillSlopeDragPlugin` | drag по slope | факт: плагин читает `slope`; не читает `landform_class`; соответствие форм ↔ плагину — предложение [Г] |
| `DepressionBasinChannelPlugin` | deflection/uphill penalty по градиенту, channeling | факт: плагин читает `dh_dx`/`dh_dy`/`slope`/`lat_deg`, не читает `landform_class`; соответствие форм ↔ плагину — предложение [Г] |
| `LowLevelBlockingPlugin` | blocking по Froude proxy (h, speed, N) | факт: плагин читает `height_m` (и скорость u/v), не читает `landform_class`; соответствие форм ↔ плагину — предложение [Г] |
| `OrographicGravityWaveDragPlugin` | GWD proxy по h*slope*N | факт: плагин читает `height_m`/`slope`, не читает `landform_class`; соответствие форм ↔ плагину — предложение [Г] |

| wind.py [И] | Связь |
| --- | --- |
| `apply_terrain_flow()` строит фиксированный список 5 плагинов и вызывает `apply_terrain_flow_plugins` | Перевести на регистрацию через terrain-flow registry (или маппинг из landform class → набор flow-плагинов) [Г]. |
| `thermal_wind` принимает `height_m`, `terrain_influence=True` | Без изменения сигнатуры: источник `height_m` = поле высот (в т.ч. после landform-плагинов) + опц. `landform_class` для параметризации (terrain-flow плагины должны читать `landform_class`; см. «Правило соответствия») [Г, И]. |
| Mesh WIND (`thermal_wind_cells/mesh`) не применяет terrain plugins (пометка в коде) [И] | Для Mesh terrain-влияние — отдельная задача: применять по cell class/slope (см. §6). |

**Правило соответствия [Г]:** landform-плагин публикует класс/маску; terrain-flow плагины должны читать `landform_class` (и не знают о «тектонике»); привязка форм ↔ набор flow-плагинов выполняется через `landform_class` при внедрении terrain-flow registry (W-LF3). Текущий код (terrain_flow.py) читает `height_m`/`slope`/`dh_dx`/`dh_dy`/`lat_deg` и не читает `landform_class` — это [И]; привязка по класс — [Г]. Это снимает ad-hoc связь (контракт «Обязательные сущности/эффекты рельефа (topography)»).

## 4. Модель данных: height / class / mask (grid + Mesh)

### 4.1 Поля (контрактные ID предложения)

| field_id | kind | units | layout | источник | примечание |
| --- | --- | --- | --- | --- | --- |
| `topography.height_m` | scalar | m | cell `[ny][nx]` (новое геополя по G14) и mesh `(N,)` | field.py + landform plugins | новое поле (не `elevation_m`); единое имя для mesh-пути [Г] |
| `topography.slope` | scalar | m/m (или rad) | cell `[ny][nx]` (grid) и mesh `(N,)` | производное | вычисляется из height_m (общая утилита) [Г] |
| `topography.roughness` | scalar | m | cell `[ny][nx]` (grid) и mesh `(N,)` | field/плагины | proxy шероховатости |
| `topography.landform_class` | categorical (enum int/str) | — | cell `[ny][nx]` (grid) и mesh `(N,)` | landform plugins | основная классификация |
| `topography.landform_id` | id/ref | — | cell `[ny][nx]` (grid) и mesh `(N,)` | landform plugins | id конкретного объекта (для вулкана/плато/озёрной впадины) |
| `topography.landform_mask.<class>` | mask | bool/0..1 | cell `[ny][nx]` (grid) и mesh `(N,)` | производное/плагин | опционально, для удобства выборок; можно не материализовать, а вычислять [Г] |

Grid layout должен быть явным (`nodeGrid`/cell) как в geology-contract [А]. По G14 новые геополя (`topography.*`) — cell `[ny][nx]`; существующее `elevation_m` — node `[ny+1][nx+1]` [И/А G14]. Для Mesh — массив по ячейкам `(N,)` (и рёбра `(E,)` при необходимости), совместимо с `planet.climate-mesh/1` [А/контекст].

### 4.2 Enum `landform_class` (расширяемый)

Коды enum согласованы с исследованием `docs/research/landforms-study.md` §5 и утверждены владельцем (2026-12-18): `0=none`, `1=mountain`, `2=hill`, `3=plateau`, `4=basin`, `5=ridge`, `6=canyon`, `7=volcano`, `8=abyssal_hill`, `9=impact_crater`, `10=dune_field`, `11=mid_ocean_ridge`, `12=trench`, `13=rift`, `14=shelf` (расширяемо, новые коды — только через утверждение). Плюс булевы маски `is_mountain`, `is_volcano` и т.д. [И]. Значение `other` обязательно для расширяемости (аналогично Q6). Коды зафиксированы owner-approved (Q-LF1 закрыт).

### 4.3 Правило записи маски

- Плагин **не перезаписывает** чужой `landform_id` без явного режима `merge/priority` (по умолчанию запрещён конфликт WRITES; конфликт WRITES на одном поле в одной фазе запрещён, кроме явно объявленного режима `merge`) [А «Registry» контракта].
- Для `landform_class` при наложении: фиксированный приоритет по `ID` топосорта или явное поле `class_priority` (меньше = сильнее), но детерминированно [Г]. Рекомендация: один writer-плагин `topography.landform_classifier` собирает class из тегов/высоты после height-модификаторов (избегает конфликта WRITES).
- `height_m` модифицируют height-плагины по порядку; classifier читает финальную высоту [Г].

## 5. Регистрация и выполнение

- Реестр по контракту phenomenon-plugin-system [А] («Registry»): фактический API `PhenomenonRegistry` (`tools/planet-gen/planetgen/phenomenon_plugins.py:54-102`) — `register(plugin) / get(id) / list(sphere, phase) / resolve_order() / validate_write_conflicts()`. `discover` и `run_phase` из контракта-описания отсутствуют в коде; выполнение фаз — через handlers (`init_state`/`step`) плагинов и `run_generation_plugins` [И].
- Sphere: `lithosphere` (канон), domain=`topography` в метаданных, id prefix=`topography.*` [А «Манифест плагина (новый)»]. Рекомендация реализована: `sphere="lithosphere"`, `domain="topography"`, `id prefix="topography.*"` [Г]. Q-LF5 resolved.
- Phases: `generation_initial` (обязательно), `simulation_tick` (опционально для эрозии/вулканического события — позже, не в P0).
- Порядок: depends_on (`topography.height_base`/field готов) + topo-sort, tie-break по ID [А].
- Provenance: id, version, sphere, phase, params, status, diagnostics, duration_ms, reads, writes [А].
- Ошибки: activate=False → skip; ошибка → report; GEN default `skip` (degraded), SIM default `fail` [А].

### 5.1 Маппинг legacy → manifest (адаптер)

```text
legacy plateau.py  -> id=lithosphere.relief.plateau,  NAME alias=plateau,  phase=generation_initial
legacy volcano.py  -> id=lithosphere.relief.volcano,  NAME alias=volcano,  phase=generation_initial
native rf_plugin_* -> тот же adapter (kind=native)
```

Адаптер — `from_legacy_relief_plugin` (`tools/planet-gen/planetgen/phenomenon_plugins.py:124-152`): id = `<sphere>.relief.<name>`, name = NAME (plateau/volcano), sphere = lithosphere, phases = (generation_initial,), READS = `("relief.height",)`, WRITES = `("relief.height",)` [И]. Предложение каталога (§2) использует id `topography.<name>` — это отдельный id пространство (legacy relief layer vs topology domain entities) [Г].

## 6. Ветровые эффекты (интеграция)

1. **Источник истины** — `height_m`/`slope`/`landform_class` (grid или mesh) [А «Минимальный контракт влияния рельефа»].
2. **Grid path (текущий):** `wind.thermal_wind(..., height_m=..., terrain_influence=True)` → `apply_terrain_flow` → 5 плагинов [И]. Изменение: сделать список плагинов конфигурируемым/регистрируемым; параметры брать из `PlanetParams`/override; diagnostics уже возвращаются.
3. **Mesh path:** `thermal_wind_cells/mesh` сейчас без terrain plugins [И]. План: добавить `terrain_influence_mesh` (отдельная задача) — по cell `height_m`, `slope` (из gradient), `landform_class` применять те же коэффициенты drag/blocking/GWD; результат — модифицированный `u/v/flux` с ограничением |V| и фиксацией дивергенции до/после в diagnostics [Г].
4. **Окружающая среда/влага:** орографические осадки и тень используют те же height/slope сущности (контракт «Минимальный контракт влияния рельефа») — согласовать с `moisture`/`orography` при реализации, не дублировать поле высот [Г].
5. **Подпараметры (предложение, калибровка позже):** вынести в параметры terrain-flow плагинов/PlanetParams: `block_height_m`, `drag_coeff`, `slope_coeff`, `channel_coeff`, `stability_n`, `gwd_coeff`, `max_drag_fraction` (уже есть в коде как dataclass-поля) [И].

## 7. Параметры и overrides

- Legacy: `--set plugin.<name>.<key>=value` → `parse_overrides` [И]. Сохранить.
- Manifest: `plugin.<id>.<key>=value` + alias по legacy NAME [А].
- Схема (`PARAMETERS_SCHEMA`) — тип/мин/макс/описание; валидация при загрузке (ошибка конфигурации) [Г].
- Параметры landform по умолчанию остаются детерминированными; RNG плагина — изолированный (не сдвигает генератор мира) [И volcano.py:44].

## 8. План тестов (без тектоники)

| ID | Тест | Критерий |
| --- | --- | --- |
| T-LF-01 | Legacy plateau/volcano через adapter | результат идентичен текущему (golden hash height field на фикс. seed) [Г] |
| T-LF-02 | Registry: duplicate ID / conflict WRITES | ошибка конфигурации [А] |
| T-LF-03 | activate=False / exception | skip/degraded, прогон не падает молча, запись в report [А/И] |
| T-LF-04 | Детерминизм | два прогона (grid) побайтово/численно идентичны; RNG изолирован |
| T-LF-05 | Grid+Mesh class/mask | `landform_class`/`height_m` присутствуют на grid и на Mesh выборке; форма/length совпадают |
| T-LF-06 | Terrain-wind связь | mountain ridge снижает скорость (существующий тест) + класс mountain даёт тот же эффект через registry [И test_terrain_wind.py] |
| T-LF-07 | Canyon/depression proxy | понижение/каналирование меняет height/flow mask детерминированно (после реализации) |
| T-LF-08 | Provenance | manifest содержит id/version/params/status/diagnostics/writes |

Существующие тесты не ломать: `test_plugins.py`, `test_terrain_wind.py`, `test_relief.py` — регрессия обязательна.

## 9. Волны работ (декомпозиция для ПУО/КУО)

| Волна | Задачи | Зависимости | Параллельно |
| --- | --- | --- | --- |
| W-LF0 | (этот документ) дизайн/каталог/маппинг | — | — |
| W-LF1 | Manifest+registry adapter для legacy (plateau/volcano) + provenance/report + сохранение старого API | W-LF0 | 1 исполнитель |
| W-LF2 | Ввести `landform_class/landform_id` слой (grid) + classifier pass (без конфликта WRITES) | W-LF1 | A |
| W-LF3 | Terrain-flow registry/конфиг + привязка к height/slope/class (grid wind) | W-LF1 | B (параллельно W-LF2) |
| W-LF4 | Mesh-перенос масок/классов (cell arrays) + terrain influence для mesh wind | W-LF2, mesh contract | C |
| W-LF5 | Новые формы P1: hills, mountain_range (классификатор/усилитель), depression_basin, abyssal_hills, mid_ocean_ridge, trench, rift, shelf (базовые формы из исследования) | W-LF2 | D/E |
| W-LF6 | Новые формы P2: ridge, canyon (связка с hydro flow) | W-LF5, hydro | F |
| W-LF7 | Новые формы P3: impact_crater, dune_field + тесты/аудит/документация | W-LF1..6 | QA |

Каталог §2 покрыт волнами: plateau/volcano → W-LF1; mountain_range/hills/depression_basin/abyssal_hills/mid_ocean_ridge/trench/rift/shelf → W-LF5; ridge/canyon → W-LF6; impact_crater/dune_field → W-LF7.

Критический путь: W-LF0 → W-LF1 → W-LF2 → W-LF4. W-LF3 параллелен W-LF2.

## 10. Риски и открытые вопросы

| # | Риск/вопрос | Метка | Митигация |
| --- | --- | --- | --- |
| Q-LF1 | resolved: коды enum утверждены владельцем (2026-12-18): 0=none,1=mountain,2=hill,3=plateau,4=basin,5=ridge,6=canyon,7=volcano,8=abyssal_hill,9=impact_crater,10=dune_field,11=mid_ocean_ridge,12=trench,13=rift,14=shelf; расширяемо через утверждение | `[?]` | Q-LF1 закрыт (owner-approved); impact_crater/dune_field получили коды 9/10 |
| Q-LF2 | Конфликт WRITES при нескольких height-плагинах/классификаторе | `[Г]` | height-плагины пишут только height_m по порядку; class — отдельный classifier; маска — merge-режим только явно |
| Q-LF3 | Mesh terrain influence сейчас отсутствует | `[И]` | отдельная задача W-LF4; не ломать текущий mesh wind |
| Q-LF4 | resolved: новые геополя (`topography.*`) — cell `[ny][nx]`; `elevation_m` — node `[ny+1][nx+1]` (G14) | `[И/А]` | layout зафиксирован в §4.1 |
| Q-LF5 | resolved: именование sphere — `lithosphere` (канон), domain=`topography`, id prefix=`topography.*` | `[А/Г]` | зафиксировано (owner-approved 2026-12-18); двусмысленность снята |
| Q-LF6 | Пороги slope/height для class | `[Г]` | параметры с дефолтами + provenance; калибровка после тестов |

## 11. Артефакты/изменения (планируемые, не в этом PR)

- Код (будущие задачи): `tools/planet-gen/planetgen/landforms/` (registry+adapter+classifier) или расширение `plugins.py`; `plugins/*.py` манифесты; `climate/terrain_flow.py` registry hook; `params.py` schema.
- Тесты: `tests/test_landforms_*.py`, обновление `test_plugins.py`.
- Док: этот файл + обновление `docs/contracts/phenomenon-plugin-system.md` только если появятся новые поля контракта (cross_scope, через владельца) [А].

## 12. Проверка LF-0 (самопроверка)

- [x] Входы изучены (контракт, plugins.py, plateau/volcano, terrain_flow, wind, field, params, тесты, `docs/research/landforms-study.md`). Каталог сверен с study §3.1.
- [x] Каталог форм/процессов + сопоставление с plateau/volcano и terrain_flow.
- [x] Регистрация/маски/class grid+Mesh описаны.
- [x] Параметры, ветровые эффекты, тесты, волны, риски.
- [x] Без кода, без тектоники, без изменения контрактов/approved. 

## 13. Дополнение A — нормализация в модули `planetgen/landforms/` (уточнение владельца)

Уточнение (2026-12-18): **нормализовать landforms в папке/модулях `planetgen/landforms/`** и завести **отдельные сущности для каждого вида форм рельефа** (не держать всё россыпью в `plugins/`/`field.py`).

### A1. Целевая раскладка (предложение, реализация — W-LF1+)

```text
tools/planet-gen/planetgen/landforms/
  __init__.py              # публичный API: load/register/run, catalog
  registry.py              # LandformRegistry (manifest, toposort, conflicts, provenance)
  adapter.py               # from_legacy_relief_plugin для legacy plugins/*.py и native ABI
  context.py               # LandformContext (height field / mesh arrays, rng, params, masks)
  classifier.py            # финальный проход: height/slope -> landform_class/landform_id
  schema.py                # enum LandformClass, field ids, PARAMETERS_SCHEMA helpers
  params.py                # дефолты/валидация параметров landforms (или реэкспорт в PlanetParams)
  forms/
    __init__.py
    base.py                # LandformPlugin protocol/base (id,name,phase,reads/writes,apply)
    plateau.py             # сущность плато (перенос логики из plugins/plateau.py)
    volcano.py             # сущность вулкана (перенос логики из plugins/volcano.py)
    mountain_range.py      # сущность горного пояса/хребта (классификатор+усилитель)
    hills.py               # сущность холмов
    depression_basin.py    # сущность впадины/котловины
    ridge.py               # сущность гряды
    canyon.py              # сущность каньона
    abyssal_hills.py       # сущность абиссальных холмов
    mid_ocean_ridge.py     # сущность срединного хребта
    trench.py              # сущность жёлоба
    rift.py                # сущность рифа
    shelf.py               # сущность шельфа
    impact_crater.py       # (P3) сущность кратера
    dune_field.py          # (P3) сущность дюн
```

Примечания [Г]:
- `plugins/plateau.py` и `plugins/volcano.py` остаются как **legacy entrypoints** (совместимость/overrides по имени) и делегируют в `landforms/forms/*` либо оборачиваются адаптером — чтобы старые `--set plugin.plateau.*` продолжили работать.
- Один файл = один вид формы (сущность) + её параметры/activate/apply/diagnostics; общая математика (distance/azimuth/smooth falloff) — в `forms/base.py` или `utils.py`, без дублирования.
- `field.py` не обрастает if/else по формам: он отдаёт базовое `height_m`, дальше landforms-проход по registry.

### A2. Правило для исполнителей

- Новый landform добавляется **только** как `landforms/forms/<name>.py` + запись в каталоге/registry + тест.
- Нельзя добавлять форму как ad-hoc ветку в `field.py`/`wind.py`/`moisture`/`ocean` [А «Обязательные сущности/эффекты рельефа (topography)»].
- Для wind/moisture используется чтение `height_m/slope/landform_class`, не прямой импорт конкретной формы (кроме registry wiring).

### A3. Обновление волн

- W-LF1 уточняется: создать `planetgen/landforms/` (registry/adapter/context/schema/base) + перенести plateau/volcano в `forms/` с legacy-совместимостью.
- W-LF2..W-LF6: каждая новая форма — отдельный модуль в `forms/` + тест + регистрация. 

Проверено: документ обновлён (A1–A3), код не менялся.