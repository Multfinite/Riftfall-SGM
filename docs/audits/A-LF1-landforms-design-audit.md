# A-LF1: аудит дизайна/плана landforms (LF-A1)

Дата: 2026-12-18
Задача: `task_mxsz88uk_001t_i9pdgz` (LF-A1, high)
Роль: HYAI/Auditor/Department (аудитор отдела climate; архетип: исследователь)
Модель: `commandcode/flint-v1.1:free` (отлична от исполнителя `commandcode/glyph-cluster:free`)
Среда: репозиторий `Riftfall-SGM-clone`; worktree: false (read-only аудит; код не менялся)

## Вход

- План: `docs/plans/landforms-design.md` (draft, v0.1.0).
- Журнал: `docs/plans/landforms-journal.md`.
- Исследование (L1, черновик): `docs/research/landforms-study.md` (файл существует в рабочем дереве; дизайн его считает отсутствующим).
- Контракты: `docs/contracts/phenomenon-plugin-system.md`; `docs/contracts/geology-data-contract.md` (G14).
- Код: `tools/planet-gen/planetgen/plugins.py`; `tools/planet-gen/plugins/plateau.py`; `tools/planet-gen/plugins/volcano.py`; `tools/planet-gen/planetgen/climate/terrain_flow.py`; `tools/planet-gen/planetgen/climate/wind.py`; `tools/planet-gen/planetgen/field.py`; `tools/planet-gen/planetgen/params.py`; `tools/world-sim/plugins/lithosphere_terrain_features.py`.
- Тесты: `tools/planet-gen/tests/test_plugins.py`, `test_terrain_wind.py`, `test_relief.py`.
- Отсутствует: `tools/planet-gen/planetgen/landforms/` (реализация не начата), тесты `test_landforms_*.py`.

## Метод

Регламент аудита исследователя: для ключевых утверждений дизайна проверен источник;
факты отделены от выводов/предложений; расхождения описаны версиями, определениями
или условиями применения. Предыдущие аудиты landforms отсутствуют (это дизайн-аудит;
финальный аудит — после W-LF1..W-LF7). Проверено: код/контракты не изменены
(`git status`: новые только `docs/plans/landforms-design.md`, `docs/plans/landforms-journal.md`,
`docs/research/`); `approved` не ставится.

## Таблица «Утверждение · Источник · Статус»

| # | Утверждение (из дизайна) | Источник | Статус |
|---|---|---|---|
| 1 | Вход по задаче: `docs/research/landforms-study.md` отсутствует | дизайн §0:21; study существует | НЕ СОВПАДАЕТ |
| 2 | Каталог опирается на контракт §102–114 | дизайн §0:21; контракт без нумерованных разделов | НЕ СОВПАДАЕТ |
| 3 | Каталог покрывает процессы/формы из контракта (горы/холмы/впадины/хребты/плато/каньоны + вулкан) | дизайн §1.2; контракт «Обязательные сущности/эффекты рельефа (topography)» | ПОДТВЕРЖДЕНО (контрактный список: горы, холмы, впадины/котловины, хребты, плато, каньоны; volcano — legacy) |
| 4 | Каталог полон относительно исследования | study §3.1; дизайн §2 | НЕ ПОДТВЕРЖДЕНО (нет абиссальные холмы, срединный хребет, жёлоб, рифт, шельф) |
| 5 | Enum `landform_class`: `none=0, mountain_range, hills, plateau, depression_basin, ridge, canyon, volcano, impact_crater, dune_field, other` | дизайн §4.2:99; study §5 | НЕ СОВПАДАЕТ (study задаёт коды 0=none, 1=mountain, 2=hill, 3=plateau, 4=basin, 5=ridge, 6=canyon, 7=volcano, 8=abyssal_hill) |
| 6 | `ReliefPluginAdapter` | дизайн §0:23, §3.1:60, §5.1 | НЕ ТОЧНО (фактический адаптер — `from_legacy_relief_plugin`) |
| 7 | Adapter READS/WRITES = `topography.height_m` и WRITES с `landform_class`/`landform_id` | дизайн §5.1:124; `from_legacy_relief_plugin` | НЕ СОВПАДАЕТ (actual: reads=("relief.height",), writes=("relief.height",)) |
| 8 | terrain-flow плагины сопоставлены с landform-классами (class mountain_range/volcano…, hills + slope>0, depression_basin/canyon, high forms…) | дизайн §3.2; `terrain_flow.py` | НЕ ПОДТВЕРЖДЕНО (плагины читают height_m/slope/dh_dx/dh_dy, не landform_class) |
| 9 | Registry API: `register/discover/list(sphere,phase)/resolve_order()/run_phase()` | дизайн §5:109; `phenomenon_plugins.py` | НЕ СОВПАДАЕТ (register/get/list/resolve_order/validate_write_conflicts) |
| 10 | `height_m` grid `[ny+1][nx+1]` (node) | дизайн §4.1:88; G14 (`geology-data-contract.md:551`) | НЕ СОВПАДАЕТ для новых полей (новые геополя — cell `[ny][nx]`) |
| 11 | Плагины дают поля `height_m`/`landform_class`/`landform_id`/`landform_mask.<class>` на grid и Mesh | дизайн §1.3, §4; код | НЕ РЕАЛИЗУЕТСЯ (нет `landform_*` в коде) |
| 12 | plateau RNG `Random(2718)` | `plateau.py:59` | ПОДТВЕРЖДЕНО |
| 13 | volcano RNG `Random(1717)` | `volcano.py:44` | ПОДТВЕРЖДЕНО |
| 14 | Legacy override `plugin.<name>.<key>=value` (ключ — NAME) | `plugins.py:189-208`; `test_plugins.py:58-65` | ПОДТВЕРЖДЕНО |
| 15 | `thermal_wind` принимает `height_m`, `terrain_influence=True` | `wind.py:300-310` | ПОДТВЕРЖДЕНО |
| 16 | Mesh WIND (`thermal_wind_cells`) не применяет terrain plugins | `wind.py:434` | ПОДТВЕРЖДЕНО |
| 17 | test_terrain_wind: «mountain ridge reduces mean wind speed» | `test_terrain_wind.py:41-42` | ПОДТВЕРЖДЕНО |
| 18 | `test_plugins.py`, `test_terrain_wind.py`, `test_relief.py` существуют | glob по `tools/planet-gen/tests/` | ПОДТВЕРЖДЕНО |
| 19 | Каталог приоритеты ↔ волны согласованы | дизайн §2, §9 | НЕ СОВПАДАЕТ |

## Блокирующие замечания

### B1. Утечка/противоречие о наличии исследования
Дизайн §0:21 и §12:190 утверждают, что `docs/research/landforms-study.md`
отсутствует («поиск по `docs/research/` и `**/*landform*` пуст»), но файл
существует (`docs/research/landforms-study.md`). Задача LF-0 использует его как
вход. Ответственный: владелец (puo1); материал: study (L1).

### B2. Неверные ссылки на разделы контракта
Дизайн ссылочно-цитирует разделы, которых нет в `docs/contracts/phenomenon-plugin-system.md`:
§102–114 (§0:21), §63 (§4.3:103), §99 (§2:36, §5:110), §108 (§3.2:80, §13:233),
§110–111 (§1.3:29), §111 (§3.2:30, §6:128), §112 (§6:131), §105–113 (§1.1).
Исследование также ошибочно ссылается: «Контракт … §103-113» (`landforms-study.md:18`).
Контракт разделами: Цель, Совместимость с текущим рельефным API, Манифест плагина
(новый), Registry, Контексты, Политика ошибок, Сферы и примеры,
«Обязательные сущности/эффекты рельефа (topography)», «Минимальный контракт
влияния рельефа». Материал: `docs/contracts/phenomenon-plugin-system.md`.

### B3. Каталог форм неполный относительно исследования и фактического поля
Исследование §3.1 (`landforms-study.md:27-40`) перечисляет формы:
горы, холмы, плато, впадины/котловины, хребты, каньоны, вулканический конус,
абиссальные холмы, срединный хребет, жёлоб, рифт, шельф.
Дизайн §2 (`landforms-design.md:38-48`) содержит только plateau, volcano,
mountain_range, hills, depression_basin, ridge, canyon, impact_crater, dune_field.
Отсутствуют: абиссальные холмы, срединный хребет, жёлоб, рифт, шельф.
Эти формы имеют фактические источники: `params.py:139-142` (trench, ridge_axis_m,
rift_valley_m, abyssal_hills_m), `params.py:188-196` (land_roughness_m, land_basin_depth_m,
land_fault_m, land_mound_m), `params.py:222-223` (shelf_level_m, transform_ridge_m),
применение в `field.py:766-843`.

### B4. Enum `landform_class` не совпадает с исследованием
Дизайн §4.2:99 задаёт enum `none=0, mountain_range, hills, plateau, depression_basin,
ridge, canyon, volcano, impact_crater, dune_field, other`.
Исследование §5 (`landforms-study.md:68-72`) задаёт коды:
0 = none/не классифицировано, 1 = mountain, 2 = hill, 3 = plateau, 4 = basin,
5 = ridge, 6 = canyon, 7 = volcano, 8 = abyssal_hill, … (+ булевы маски
`is_mountain`, `is_volcano`).
Дизайн не свёл свой enum с исследованием; несогласован и существующий
классификатор `lithosphere.terrain_features` (`tools/world-sim/plugins/lithosphere_terrain_features.py:53-87`: коды -1/1/2/3, slope, roughness).

### B5. Псевдоним `ReliefPluginAdapter` и неверные READS/WRITES адаптера
Дизайн называет адаптер `ReliefPluginAdapter` (`landforms-design.md:23,60,206`);
в коде такого класса нет. Фактический адаптер — `from_legacy_relief_plugin`
(`tools/planet-gen/planetgen/phenomenon_plugins.py:124-152`): id =
`<sphere>.relief.<name>` (например `lithosphere.relief.plateau`), name = NAME
(plateau/volcano), sphere = lithosphere, phases = (generation_initial,).
Дизайн §5.1:124 задаёт READS/WRITES из `topography.*`; фактические
READS=("relief.height",), WRITES=("relief.height",).

### B6. Таблица сопоставления terrain-flow ↔ landform-классов не подтверждается кодом
Дизайн §3.2 (`landforms-design.md:66-72`) утверждает, что плагины terrain-flow
(MountainBarrierPlugin, HillSlopeDragPlugin, DepressionBasinChannelPlugin,
LowLevelBlockingPlugin, OrographicGravityWaveDragPlugin) ссылаются на
landform-классы (class mountain_range/volcano…, class hills + slope>0, …).
`terrain_flow.py:19-140` показывает: плагины читают `height_m`, `slope`,
`dh_dx`, `dh_dy`, `lat_deg`; `landform_class` не читают. Это проекция/предложение
[Г], а не факт [И].

### B7. API реестра в дизайне не существует
Дизайн §5:109 требует `register/discover/list(sphere,phase)/resolve_order()/run_phase()`.
Фактический `PhenomenonRegistry` (`phenomenon_plugins.py:54-102`) имеет
`register/get/list/resolve_order/validate_write_conflicts`; `discover` и
`run_phase` отсутствуют.

### B8. Grid layout для `height_m` против G14
Дизайн §4.1:88 фиксирует grid `[ny+1][nx+1]` (node) для `topography.height_m`.
G14 (`docs/contracts/geology-data-contract.md:551`): `elevation_m` — node
`[ny+1][nx+1]`; **новые геополя — cell `[ny][nx]`. Дизайн не разъясняет, что
новая поле `topography.height_m` должна быть cell (либо признаёт node как новое
расхождение, которое нужно снять по G14).

### B9. Волны не покрывают формы каталога
Каталог приоритеты (дизайн §2): mountain_range/hills/depression_basin — P1;
ridge/canyon — P2; impact_crater/dune_field — P3.
Волны (дизайн §9): W-LF5 покрывает только hills, mountain_range; depression_basin
(P1) не имеет волны; impact_crater/dune_field (P3) не имеют волны вообще.
(Дополнительно отсутствуют формы B3.)

## Неблокирующие замечания (для владельца)

- N1. Новые поля `topography.height_m`, `topography.landform_class`,
  `topography.landform_id`, `topography.landform_mask.<class>` (дизайн §1.3, §4)
  не реализованы; на момент аудита существуют `static.elevation_m`
  (node-grid) и `diagnostic.terrain.class/slope/roughness`
  (`tools/world-sim/plugins/lithosphere_terrain_features.py:13-15,53-87`).
  Дублирование классификации (B4) нужно снять при выборе канона.
- N2. `PARAMETERS_SCHEMA` упоминается (дизайн §1.5, §7:138) — в коде нет;
  только пример в контракте (`docs/contracts/phenomenon-plugin-system.md:46).
- N3. Mesh-перенос масок/классов и terrain influence для mesh wind — план W-LF4
  (Q-LF3); текущий mesh WIND подтверждён без terrain plugins (`wind.py:434`).
- N4. Units slope/roughness не определены: slope — m/m (или rad), roughness у
  существующего `diagnostic.terrain.roughness` units "1".
- N5. «Параметры брать из PlanetParams/override» для wind terrain-flow —
  не так: `wind.apply_terrain_flow` принимает явные kwargs с дефолтами
  (`wind.py:273-275`: drag_coeff=0.35, slope_coeff=0.15, block_height_m=3000.0,
  channel_coeff=0.10, gwd_coeff=0.015, blocking_coeff=0.8, stability_n=0.012).

## Проверка по разделам дизайна

- §0/границы: без кода, без текстония, без изменения контрактов — соблюдено
  (git status: новые только docs; дизайн §0:22). §0 устарел по B1.
- §1 критерии: критерий 1–2 частично не выполнены как план (реестр landform
  отсутствует); критерий 3 — поля не существуют (N1); критерии 4–6 — планы,
  частично подтверждены по коду (параметры, RNG, thermal_wind, mesh).
- §2 каталог: неполный (B3), enum/ID несогласованы (B4, B5).
- §3 сопоставление: legacy plateau/volcano подтверждены (параметры, RNG,
  activate/apply, запись в `ctx.field`); сопоставление terrain-flow ↔ класс —
  не подтверждено (B6).
- §4 модель данных: layout против G14 (B8); поля grid+Mesh не реализованы (N1).
- §5 регистрация: API реестра (B7); адаптер (B5); конфликт WRITES — реализован
  как `validate_write_conflicts` (`phenomenon_plugins.py:95-102`), дубликат ID —
  `register` бросает (`phenomenon_plugins.py:58-61`).
- §6 ветровые эффекты: подтверждено (thermal_wind + height_m + terrain_influence;
  apply_terrain_flow строит список из 5 плагинов; Mesh без terrain plugins).
  «Параметры из PlanetParams» — нет (N5).
- §7 параметры: legacy override по имени — подтверждено; manifest `plugin.<id>.<key>`
  — по `phenomenon_plugins.py:105-121`; alias по NAME частично (plugin_from_module
  проверяет overrides по id и по имени).
- §8 тесты: существующие тесты перечислены верно; T-LF-01 (golden hash) не найден;
  T-LF-05/T-LF-07 — «после реализации».
- §9 волны: несогласованы (B9).
- §10 риски: Q-LF1 устарел (study появился); остальные — планы/открытые.
- §12 самопроверка: устарела (B1).
- §13 целевая раскладка `planetgen/landforms/` — отсутствует в коде (ожидаемо).

## Вердикт

**`rejected`** — блокирующие замечания B1–B9.

## Основание вердикта

Проверены материалы: `docs/plans/landforms-design.md`, `docs/plans/landforms-journal.md`,
`docs/research/landforms-study.md`, `docs/contracts/phenomenon-plugin-system.md`,
`docs/contracts/geology-data-contract.md` (G14), код
`tools/planet-gen/planetgen/plugins.py`, `plugins/plateau.py`, `plugins/volcano.py`,
`planetgen/climate/terrain_flow.py`, `planetgen/climate/wind.py`,
`planetgen/field.py`, `planetgen/params.py`, `tools/world-sim/plugins/lithosphere_terrain_features.py`,
реестр `PhenomenonRegistry` (`planetgen/phenomenon_plugins.py`), тесты
`test_plugins.py`, `test_terrain_wind.py`, `test_relief.py`.
Ключевые факты: study существует (`docs/research/landforms-study.md`); каталог
неполный относительно study/поля (B3); enum не совпадает с study (B4);
адаптер — `from_legacy_relief_plugin`, не `ReliefPluginAdapter` (B5);
плагины terrain-flow не читают `landform_class` (B6); API реестра без
discover/run_phase (B7); layout новых полей против G14 (B8); волны не покрывают
каталог (B9).
Вердикт не выставляет `approved`; отчёт не подписан владельцем.
