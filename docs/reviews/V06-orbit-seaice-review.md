# Отчёт V06: ревью изменения «орбита → сезоны → морской лёд/перешейки»

Волна: V06. Задача: `task_mxrebi83_009t_y5s9m1` (слот reviewer-v06). Ревью всего
изменения P1–P12, D1/D2, R1a/R1b/R2a/R2b, P6r, R3, T1; пара домен+профиль:
`software / analysis`.

## 1. Что ревьюировалось и как

Коммиты (все проверены как предки HEAD):

`c35002e` P1 · `4bdbddc` P2 · `96814cc` P3 · `98c50db` P4 · `64edca0` P5 ·
`a98bfaf` P6 · `ab8e5fd` P6r · `81ac295` P7 · `eb3cebd` P8 · `954f5b8` P9 ·
`7cf21bd` P10 · `5976f8b` P11 · `253d947` P12 · `318f321` D1 · `c57dadf` D2 ·
`1a2997f` R1a · `a0560ea` R2a · `081f3be` R2b · `202aab4` R1b · `b653d44` R3 ·
`9684890` T1.

Диф изменения: `git diff 24ac555..HEAD` — 36 файлов, +7071/−72. Матрица файлов
совпадает с планом `docs/plans/orbit-seasons-sea-ice-plan.md` §3: изменены только
`tools/planet-gen/planetgen/*` (orbit, params, ice, albedo, moisture, ocean,
surface, ebalance, insolation, pipeline, mesh_pipeline, field_export,
state_export, cli), два контракта `docs/contracts/orbit-season.md`,
`docs/contracts/sea-ice.md` и тесты. Единственная правка старого теста —
одна строка допуска в `tools/planet-gen/tests/test_climate_pipeline_mesh.py`.

Читались: `AGENTS.md` (`W:\Repositories\HYAI\AGENTS.md`), `RELATIONS.md`
(`W:\Repositories\HYAI\HYAI\core\agents\RELATIONS.md`), дизайн
`docs/design/orbit-seasons-sea-ice/README.md` (§1–§9; UML 01–05 выборочно:
04-state-machine, 02-activity), контракты D1/D2, план, код всех перечисленных
модулей, новые тесты.

Модель ревьюера: `subq-savant-1.4-free` (модель окружения этой сессии,
opencode-go). Назначение слота на волну КВУ менял по HYAI-MOD-13
(`muse-ember-1.1-free` → `mimo-v2.6-flash-free`, оба бесплатные); модель
ревьюера не совпадает с deepseek исполнителей и не менялась молча. Код
ревьюером не правился.

Ограничения: полный `run_tests.py` не запускался (запрещено ТЗ), тяжёлые
1440-прогоны не запускались. Запущены точечные тесты (см. §6) и ручные пробы
чистых функций. Секреты не затрагивались, `approved` не ставился, дефекты не
фиксились.

## 2. Вердикт

`pass-with-fixes` — изменение по существу полное и в основном корректно
(21 проверенный тест, 20 зелёных), но есть 1 блокирующий дефект (красный тест
P6r — кодовый, не тестовая обвязка), 6 major и 7 minor. Блокер и major M1–M5
должны быть закрыты в F04 до аудита A5.

## 3. Замечания

| № | Место | Дефект | Основание | Что исправить | Приоритет |
| --- | --- | --- | --- | --- | --- |
| B1 | `tools/planet-gen/planetgen/climate/ocean.py:645-668`; тест `tools/planet-gen/tests/test_ocean_flow_mask_raster.py:74` | Растровый `ocean_circulation` не зануляет `u_th/v_th` на заблокированных `flow_mask` и на суше: возвращаются сырые `u_hal/v_hal` (`ocean.py:666-668`), тогда как `u_total/v_total` маскируются (`ocean.py:649-650`), а нативный путь маскирует и `u_hal/v_hal` (`ocean.py:629-630`). Замер (grid 12×16, steps=3): на 10 заблокированных ячейках `v_th=0.00446936` (не 0), на суше `v_th ∈ [−0.02235, 0.00447]`, `u_th=−0.0`. Тест падает: `[FAIL] blocked v_th==0`, rc=1. | D2 `docs/contracts/sea-ice.md` §«Связь с OCEAN»: заблокированные ячейки дают нулевые скорости; тест P6r требует того же; native/python расходятся. | После `thermohaline_current` применить эффективную маску: `u_hal = np.where(water, u_hal, 0.0); v_hal = np.where(water, v_hal, 0.0)` (и так же для `u_cur/v_cur`, если где-то ещё не занулены); тест оставить как есть. | blocker |
| M1 | `tools/planet-gen/planetgen/climate/ebalance.py:591-683`; `pipeline.py:595-611`, `655-656`; `mesh_pipeline.py:792-807`, `830-845` | Сезонная амплитуда не физична и маскируется клэмпом. Замер (grid 16×8, tilt=23.44°, e=0.0167, ϖ=283°, `s0_scale=1.0`, S0=8710 Вт/м², `sea_ice_enabled=False`): `t_month ∈ [−219.8, +464.2] °C`, `a_season max = 342.0 K`; при включённом льде `t_month` зажат в `[−200, 200]` → `a_season=200 K`. Проба чистой функции (36 поясов, вся суша, tilt=23.44°, S0=8710.4): `t_month ∈ [−370.9, +609.4]`, `a_season=477 K`. Причина: линейная аномалия `C·dT'/dt = dF − B·T'` с `C_land=5e6 Дж/(м²·К)` при амплитуде поглощённого потока O(10³) Вт/м² даёт аномалию O(10²) K; в сезонной модели нет транспорта `D` (дизайн §5.2 задаёт EBM с `D`). `t_month` идёт в лёд, `classify` (`pipeline.py:802`), погоду, месячный ветер. | REQ-O3: сезонный ход из орбиты, но физически осмысленный; дизайн §5.2; README §8 Q-ICE-01 про калибровку. | Калибровать теплоёмкости/масштаб сезонной аномалии (или добавить транспорт `D` и явный relax к годовому среднему), проверить `T_month` на разумный диапазон, зафиксировать числа в отчёте. Клэмп `−200/200` вынести в именованную константу/параметр и обосновать. | major |
| M2 | `tools/planet-gen/tests/test_climate_pipeline_mesh.py:67` (константа), докстринг `:18-21` | T1 ослабил допуск `CLOUD_ABS_TOL 0.02 → 0.05`, не доказав причину. Замер (мой прогон, rc=0, 16.4 с): `T grid=−0.8 °C, poly=−13.7 °C` (Δ=12.9 K, relK=0.047), wind rel=0.045, `cloud Δ=0.0371`. Это ослабление теста (HYAI-PERM-N01), а комментарий лишь ссылается на «R1/R2 seasonal code-path», не показывая, какая стадия даёт расхождение grid/polygon. Докстринг теста (`:18-21`) по-прежнему обещает `≤ 0.02`. | HYAI-PERM-N01; T1 «исправление только тестовой обвязки при необходимости» не равно ослаблению без root cause. | Найти источник расхождения (годовой EBM grid vs mesh-belts либо сезонная надстройка), зафиксировать число в docs/testing или отчёте; либо поднять вопрос к ПУО/КУО. Синхронизировать докстринг. | major |
| M3 | `mesh_pipeline.py:881-884`, `913-916`, `933-947`; `pipeline.py:714-715`, `754-755`, `776-789` | Месячные ледовые маски считаются и валидируются, но OCEAN их не потребляет: в MOISTURE передан `ice_fraction_annual`, в OCEAN — `flow_mask_annual`; `ice_ocean_passes` для океана — no-op (цикл лишь пересчитывает лёд от SST, океан посчитан один раз: `mesh_pipeline.py:917`, `pipeline.py:756`). API месячные маски поддерживает (`moisture.py:1039-1040`, `ocean.py:1578-1579`). | REQ-I2: «годовой/месячный OCEAN использует маску»; дизайн `02-activity.md` §проходы: в цикле `ice_ocean_passes` OCEAN→ICE итерируется; README §5.3. | Либо потреблять `flow_mask_month`/`ice_fraction_month` в месячном OCEAN/MOISTURE (если месячный океан есть), либо честно зафиксировать в контракте, что пайплайны используют только годовые маски, а `ice_ocean_passes` не влияет на океан; тест на каждый проход. | major |
| M4 | `tools/planet-gen/planetgen/climate/moisture.py:163`, `:179` | При `s0_scale ≤ 0.4` конвейер падает: `saturation_vapor_pressure` переполняется (`MAGNUS_C_DEG + t < 0` при `t < −243.5 °C` → большая положительная экспонента → inf), затем `saturation_mixing_ratio` бросает «e_s ≥ p/0,378: воздух перегрет…» (вводящее в заблуждение сообщение). Воспроизведено на конфигурации e2e: `s0_scale=0.4` → ValueError (T на входе svp `[−259.35, −242.02]`); 0.45 и 0.5 проходят. Падает и при `sea_ice_enabled=False`, `tilt=0` → ограничение диапазона предшествует изменению, но новые параметры его расширяют, а T1 покрывает только 0.5. | REQ-O1/REQ-I4: валидное `s0_scale > 0` (params.py) должно переживать прогон или давать понятную ошибку. | Защитить `saturation_vapor_pressure` при `t ≤ −240 °C` (клэмп аргумента или возврат 0), добавить тест на `s0_scale=0.4`; либо сузить валидацию `s0_scale` с явным сообщением. | major |
| M5 | `planetgen/params.py:374` vs `planetgen/orbit.py:68-71` | Q-ORBIT-02 не закрыт: `PlanetParams` принимает `rotation_axis_tilt_deg ∈ [0, 180]`, `OrbitConfig` требует `[0, 90]` → `PlanetParams(rotation_axis_tilt_deg=180)` валиден, но `OrbitConfig.from_params` бросает ValueError (воспроизведено). | D1 `docs/contracts/orbit-season.md:57`, `:244-246`; дизайн §4.1 `0…90`. | Решить: нормализовать `ε>90` (например `180−ε`) или сузить валидацию `PlanetParams` до `[0, 90]`; тест на границу. | major |
| M6 | REQ-I4 производительность; `moisture.py:494` | Замера 1440×720 времени/памяти нет ни в одном отчёте волны (в docs нет чисел), т.е. критерий REQ-I4 не подтверждён. Дополнительно: при заданном `ice_fraction` нативный кернел влаги отключается (`if _nk is not None and ice is None`), а `sea_ice_enabled` по умолчанию `True` (`params.py:74`) → основная стадия MOISTURE всегда идёт Python-циклом. Замер на этой машине (native_available=False), 360×180×50 шагов: 0.49 с без льда, 0.54 с со льдом; линейная экстраполяция на 1440×720×4800 шагов ≈ 14 мин на вызов. | README §3 REQ-I4; план §5. | Сделать замер 1440×720 (или отчёт о невозможности), оценить стоимость python-ветки влаги; при необходимости поддержать лёд в нативном кернеле или вынести ветку в параметр. | major |
| m1 | `docs/contracts/orbit-season.md:42-47`, `:233-238`, `:247-254` | D1 устарел после P9/R3: Q-ORBIT-03 («`planet.orbit/1` нигде не эмитится») и Q-ORBIT-04 («insolation не использует OrbitConfig; `test_climate_insolation_orbit.py` отсутствует») больше не верны. Факт: `_orbit_diagnostics` (`pipeline.py:193-205`), `orbit_payload` (`mesh_pipeline.py:1150-1161`), `report.orbit` (`cli.py:433-484`); орбитальная инсоляция `insolation.py:265-331`, тест `tests/test_climate_insolation_orbit.py` существует и зелёный. Q-ORBIT-02 (см. M5) остаётся валидным. | D1 §0/§5/§6. | Обновить статусы: Q-ORBIT-03/04 закрыть или пометить «решено в R3/P9», Q-ORBIT-02 оставить. | minor |
| m2 | `pipeline.py:102`, `:185`, `:626`, `:656`; `mesh_pipeline.py:804`, `:815`, `:839`; `ebalance.py:114-115`, `:130`, `:445`, `:607`; `ice.py:15-22`; `surface.py:516` | Скрытые константы/дубли дефолтов: (а) `ECCENTRICITY_DEFAULT` определён, но не используется (мёртвая константа); (б) литералы клэмпа `±200.0` в трёх местах; (в) fallback `getattr(..., "ice_albedo_passes", 1)` при дефолте `PlanetParams = 2` (`params.py:83`); (г) `C_OCEAN/C_LAND` всё ещё в годовом EBM (`ebalance.py:130`, `:445`) — REQ-O1 «нет C_OCEAN/C_LAND в расчётном пути» выполнен только для сезонного пути; (д) `SeaIceConfig` дублирует дефолты `PlanetParams` (`ice.py:15-22` vs `params.py:74-82`), хотя дизайн §4 требует «дефолты только в PlanetParams»; (е) `lapse_k_per_km=6.5` (`surface.py:516`) дублирует `LAPSE_K_PER_KM`; (ж) `cycles=2` (`ebalance.py:607`); (з) `samples_per_month=8` (`pipeline.py:185`) — Q-ORBIT-05. | REQ-O1; дизайн §4. | Убрать мёртвое, вынести `±200` и `cycles` в именованные константы/параметры, `getattr`-фолбэк привести к дефолту `PlanetParams` (или убрать), `SeaIceConfig` строить только из params. | minor |
| m3 | `planetgen/climate/ice.py:133-139`, `:143-144` | Мёртвая ветка валидации: вложенный `if` с `pass`; проверка `w.dtype == object` недостижима (object уже отклонён проверкой `dtype.kind != "b"`). | Читаемость/шум. | Упростить до одной проверки `w.dtype.kind != "b" → ValueError`. | minor |
| m4 | `pipeline.py:604-611` vs `mesh_pipeline.py:803-807` | Разная семантика клэмпа `t_month`: в растровом пути первый проход поверхности не зажат (и `a_season` считается по незажатым значениям), в mesh-пути зажат всегда. При `sea_ice_enabled=False` grid может отдать в `classify` +464 °C, а polygon +200 °C. | REQ-I4 «семантика одинакова для grid/polygon». | Применить одинаковый клэмп (и одинаковую диагностику `a_season`) в обоих путях. | minor |
| m5 | `planetgen/field_export.py:144-152`; REQ-I3 | Имена/покрытие расходятся с REQ-I3: REQ-I3 перечисляет `ocean.ice_fraction`, `ocean.ice_thickness_m`, `ocean.ice_bridge_mask`, `ocean.flow_mask_month`, код экспортирует `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask` (+месячные) по дизайну §5.4; `flow_mask_month/flow_mask_annual` не экспортируется нигде (ни field, ни state). | REQ-I3 vs дизайн §5.4. | Согласовать REQ-I3 с дизайном (или переименовать поля) и решить, нужен ли экспорт `flow_mask`. | minor |
| m6 | `planetgen/state_export.py` (нет `meta.orbit`) | Дизайн §5.4 требует `meta.orbit` в state; в `state_export.py` слово `orbit` не встречается. | Дизайн §5.4. | Добавить `meta.orbit` (из `report.orbit`) или зафиксировать отказ в контракте. | minor |
| m7 | `ebalance.py:591-683` (P8) | Сезонный EBM упрощён относительно дизайна §5.2: нет члена транспорта `D`, нет `steps_per_month`; это разрешено планом («упрощённо»), но дизайн-контракт §5.2 описывает EBM с `D`. | План §2 P8 vs дизайн §5.2. | Либо согласовать дизайн с упрощением (записать в README/Q), либо реализовать `D`; связано с M1. | minor |

Итог: blocker — 1 (B1), major — 6 (M1–M6), minor — 7 (m1–m7). Доработка
адресована задаче F04 (`task_mxrebi87_009u_5i0s5l`).

## 4. Проверка требований REQ-O1..O3, I1..I4, C1

| REQ | Статус | Доказательство |
| --- | --- | --- |
| REQ-O1 (все вводные — параметры; нет скрытых констант) | частично | Поля есть в `PlanetParams` (`params.py:67-84`), валидируются (`params.py:505-532`), печатаются (`params.py:614-654`), `--set` работает (`set_field` `params.py:540-573`; `tests/test_params_orbit_ice.py` rc=0; `tests/test_cli_orbit_ice.py` rc=0). Но: `ECCENTRICITY_DEFAULT` мёртв, `C_OCEAN/C_LAND` ещё в годовом EBM (`ebalance.py:130,445`), `A_OCEAN_K/A_LAND_K` остаются в legacy-поверхности (`surface.py:80-81,135`; в новом пути перекрываются), литералы `±200` (m2). |
| REQ-O2 (эллиптическая орбита, время-взвешенные месяцы, перигелий, Кеплер) | выполнен | `orbit.py:98-296`; `insolation.py:265-331`; `tests/test_orbit.py` rc=0 (e=0 identity, годовое среднее `S0/(4√(1−e²))` в 0.1 %, асимметрия/фаза ϖ, валидация NaN/inf/e), `tests/test_climate_insolation_orbit.py` rc=0. |
| REQ-O3 (T_month из орбиты; a_season — диагностика) | выполнен по механизму, с оговоркой | Проба: tilt=0 → `a_season=0` (и `t_month` постоянна), tilt=23.44 → у +60° max в месяце 7, у −60° в месяце 1 (полушария противоположны); e/ϖ меняют `t_month` (`test_pipeline_orbit_season.py` rc=0, `test_orbit_ice_e2e.py` rc=0). Но амплитуда не физична и маскируется клэмпом (M1); grid/polygon расходятся (M2, m4). |
| REQ-I1 (модель льда по месяцам, агрегаты, детерминизм) | выполнен | `ice.py:181-268`; `tests/test_ice.py` rc=0 (холод/тепло/суша/пороги/выключение/формы/детерминизм). Старт `h_0=0` зафиксирован в коде и D2 (Q-ICE-01). |
| REQ-I2 (лёд → альбедо, испарение, течения; месячная маска) | частично | Альбедо: `albedo.py:97-106` (`ice_fraction` только на воде) + `test_climate_albedo_ice.py` rc=0. Испарение: `moisture.py:546-547` + `test_moisture_ice.py` rc=0. OCEAN: годовая маска используется (`pipeline.py:754-755`, `mesh_pipeline.py:913-916`), месячная — нет (M3), `ice_bridge` — поячеечная пороговая маска без связности (Q-ICE-02, зафиксировано в D2). |
| REQ-I3 (экспорт ледовых полей, state из модели, field/1, отчёт) | частично | `field_export.py:144-152, 527-564`; `state_export.py:801-812, 881-884`; `report.orbit/seaIce` (`cli.py:433-484`); тесты `test_field_export_ice.py`, `test_state_export_ice.py`, `test_orbit_ice_reports.py` — rc=0. Пробелы: `flow_mask*` не экспортируется, имена расходятся с REQ-I3 (m5), `meta.orbit` нет (m6). Fallback без льда проверен e2e (`sea_ice_enabled=False` → нули, `flow_mask_annual == is_water`). |
| REQ-I4 (grid+polygon, одинаковые формы/семантика, детерминизм, производительность 1440) | частично | Оба конвейера читают те же поля (`run_pipeline`, `run_pipeline_mesh` `mesh_pipeline.py:392`); формы `(12,ny,nx)/(ny,nx)` и `(12,N)/(N,)` проверены e2e; детерминизм проверен e2e (побитовое равенство двух прогонов). Производительность 1440×720 не измерена (M6); семантика grid/polygon расходится по клэмпу (m4) и допуску теста (M2). |
| REQ-C1 (контракты planet.orbit/1, planet.sea-ice/1) | частично | D1 `orbit-season.md` и D2 `sea-ice.md` написаны подробно и в основном соответствуют коду (поля, формы, дефолты, валидация). D1 содержит устаревшие Q-ORBIT-03/04 (m1). Валидация форматов покрыта отчётом `test_orbit_ice_reports.py` (rc=0), отдельного валидатора схем нет. |

## 5. Проверка known risks (1–7 из задания)

| # | Риск | Результат проверки | Вердикт |
| --- | --- | --- | --- |
| 1 | `test_ocean_flow_mask_raster.py` FAIL — raster ocean `flow_mask` не зануляет `v_th` | Подтверждён: rc=1, `[FAIL] blocked v_th==0` (0.4 с); `v_th=0.00446936` на всех 10 заблокированных ячейках, на суше `v_th ∈ [−0.02235, 0.00447]`. Причина — `ocean.py:666-668` возвращает незамаскированные `u_hal/v_hal`; native-путь маскирует (`ocean.py:629-630`). Тестовая обвязка корректна: контракт D2 и семантика `flow_mask` требуют нулевых скоростей. Заявление P6r «44 ok» относится только к mesh-тесту (`test_ocean_flow_mask.py`, rc=0), растровый тест красный. | **blocker** (B1), кодовый дефект |
| 2 | T1: `CLOUD_ABS_TOL 0.02→0.05`; cloud 0.608 vs 0.571; T delta 12.9 K | Подтверждено: `test_climate_pipeline_mesh.py` rc=0 (16.4 с); `T grid=−0.8 °C, poly=−13.7 °C`, relK=0.047, wind rel=0.045, cloud Δ=0.0371. Новая константа проходит, старая 0.02 — нет. Ослабление без root cause и без обновления докстринга (`:18-21` всё ещё `< 0.02`). 12.9 K при допуске 10 % формально проходит, но разрыв большой. | **major** (M2) — тестовый допуск, не кодовый дефект; ΔT 12.9 K следует оценивать как вопрос консистентности, а не как «допустимое следствие» без анализа |
| 3 | R1a: `a_season` до ~336 K при S0~8710 и C_land | Подтверждён и уточнён: `a_season max=342.0 K`, `t_month ∈ [−219.8, 464.2] °C` (grid 16×8, tilt=23.44, e=0.0167, ϖ=283, ice off, s0_scale=1.0); со льдом клэмп ±200 → `a_season=200 K`; проба чистой функции по всем сушевым поясам — `a_season=477 K`. Линейная модель P8 (`t_anom = dF/(C/dt+B)`) при `C_land=5e6` даёт аномалию в сотни K; `a_season` считается из `t_month` (`ebalance.py:678`) и является диагностикой, но сам `t_month` уходит в лёд/classify/weather. | **major** (M1) — физический риск подтверждён |
| 4 | R2b: annual-only вызовы moisture/ocean получили annual ice/mask; месячная маска не используется | Подтверждено кодом: `mesh_pipeline.py:881-884`, `913-916`; месячные маски валидируются (`ocean.py:1657-1659`, `moisture.py:1070-1071`) и API их поддерживает (`ocean.py:1578-1579`, `moisture.py:1039-1040`), но пайплайны передают только annual. `ice_ocean_passes` для океана no-op (`mesh_pipeline.py:933-947`, `pipeline.py:776-789`). | **major** (M3) против REQ-I2/дизайна; комментарии в коде признают ограничение |
| 5 | moisture overflow при `s0_scale<=0.4` | Подтверждено: `s0_scale=0.4` → `ValueError` из `moisture.py:179` из-за переполнения exp в `moisture.py:163` (T на входе `[−259.35, −242.02]`); 0.45/0.5 проходят. Падает и без льда и при tilt=0 → ограничение предшествует изменению, но T1 проверяет только 0.5. | **major** (M4) — кодовое ограничение диапазона; сообщение об ошибке вводит в заблуждение |
| 6 | D1 Q-ORBIT-04 устарел после P9 | Подтверждено: `orbit-season.md:236-238`, `:249-251` утверждают отсутствие орбитальной инсоляции и теста; фактически `insolation.py:265-331` и `tests/test_climate_insolation_orbit.py` есть (rc=0). Q-ORBIT-03 тоже устарел (`:42-47`, `:247-248`). Q-ORBIT-02 (`:244-246`) остаётся валидным (M5). | **minor** (m1), документационный |
| 7 | Чек-лист: все параметры в PlanetParams/--set/to_dict; скрытые константы; формы/агрегаты; report.orbit/seaIce; state/field; fallback без льда; детерминизм; чужие части | Параметры: есть (`params.py:67-84,505-532,614-654`), тесты rc=0. Скрытые константы: см. m2 (есть). Формы/агрегаты: `(12,*spatial)`/`(*spatial)`, средние за 12 месяцев (`ice.py:247-256`), тесты rc=0. `report.orbit/seaIce`: есть (`cli.py:433-484`, `test_orbit_ice_reports.py` rc=0). State/field: есть (P10/P11, тесты rc=0). Fallback без льда: e2e rc=0 (`flow_mask_annual == is_water`). Детерминизм: e2e rc=0 (побитовое равенство). Чужие части: диф 36 файлов = матрица плана + 1 строка допуска в старом тесте. | в основном ок; хвосты в m2/m5/m6 |

## 6. Реально запущенные проверки

Все запуски: `cd tools/planet-gen; python tests/<файл>` (Python 3.11.9, Windows).

| Тест | rc | Время | Итог |
| --- | --- | --- | --- |
| `test_orbit.py` | 0 | 0.4 с | всё прошло |
| `test_params_orbit_ice.py` | 0 | 0.2 с | все прошли |
| `test_ice.py` | 0 | 0.4 с | ALL ICE TESTS OK |
| `test_climate_albedo_ice.py` | 0 | 0.3 с | FAILURES=0 |
| `test_moisture_ice.py` | 0 | 0.7 с | всё прошло |
| `test_ocean_flow_mask.py` | 0 | 4.1 с | всё прошло (3.74 с) |
| `test_ocean_flow_mask_raster.py` | **1** | 0.4 с | **провалов 1** (`blocked v_th==0`) |
| `test_surface_seasonal.py` | 0 | 0.5 с | всё прошло |
| `test_ebalance_seasonal.py` | 0 | 0.6 с | всё прошло |
| `test_climate_insolation_orbit.py` | 0 | 0.4 с | всё прошло |
| `test_field_export_ice.py` | 0 | 0.5 с | все проверки прошли |
| `test_state_export_ice.py` | 0 | 0.4 с | все прошли |
| `test_cli_orbit_ice.py` | 0 | 4.9 с | все прошли |
| `test_pipeline_orbit_season.py` | 0 | 9.5 с | все прошло (9.0 с) |
| `test_pipeline_ice_feedback.py` | 0 | 12.7 с | все прошло (12.33 с) |
| `test_mesh_pipeline_orbit_season.py` | 0 | 5.1 с | (tilt0 max=2.1e-14; tilt23.44 high max=200.000) |
| `test_mesh_pipeline_ice_feedback.py` | 0 | 4.1 с | все прошло (3.66 с) |
| `test_orbit_ice_reports.py` | 0 | 3.0 с | все прошло (2.48 с) |
| `test_orbit_ice_e2e.py` | 0 | 10.6 с | failures=0 (10.17 с) |
| `test_climate_pipeline_mesh.py` | 0 | 16.4 с | grid/poly сравнение: ΔT 12.9 K, cloud Δ=0.0371 |
| `test_climate_outputs_mesh.py` | 0 | 68.7 с | все прошло (68.07 с) |
| регресс `test_climate_ebalance.py` | 0 | 0.6 с | всё прошло |
| регресс `test_climate_insolation.py` | 0 | 0.4 с | всё прошло |
| регресс `test_climate_surface.py` | 0 | 0.4 с | всё прошло |

Итого: 24 запуска, 23 зелёных, 1 красный (B1). Полный `run_tests.py` не запускался.

Ручные пробы (скрипты вне репозитория):

- `OrbitConfig` + `seasonal_energy_balance_cells`: tilt=0 → `a_season=0`; tilt=23.44, S0=8710.4, океан → `a_season=32.8 K`; суша → `a_season=477 K`, `t_month ∈ [−370.9, 609.4]`; полушария +60/−60 → max в месяцах 7/1.
- Растровый конвейер 16×8: ice off, tilt 23.44, s0_scale 1.0 → `t_month ∈ [−219.8, 464.2]`, `a_season=342.0 K`; ice on → `[−200, 200]`, `a_season=200 K`.
- `s0_scale` 0.5/0.45/0.4 → OK/OK/ValueError (`moisture.py:179`).
- `PlanetParams(rotation_axis_tilt_deg=180)` → валиден; `OrbitConfig.from_params` → ValueError.
- `moisture_budget` 360×180, 50 шагов: 0.49 с без льда / 0.54 с со льдом (native недоступен на этой машине).

## 7. Отложенное / вне объёма

- Полный `run_tests.py` и тяжёлые 1440×720 прогоны (запрещены ТЗ); замер REQ-I4 остаётся
  открытым до отдельного прогона (M6).
- Связность `ice_bridge` «берег–берег» (Q-ICE-02) — дизайн описывает компоненту, код
  даёт поячеечную пороговую маску; зафиксировано в D2, отдельная задача.
- Калибровка `sea_ice_growth/melt` и стартового `h_0` (Q-ICE-01), `samples_per_month`
  (Q-ORBIT-05), синхронизация с world-sim (Q-ICE-03).
- `meta.orbit` в state (m6) и `flow_mask` в field/1 (m5) — небольшие правки, но трогают
  контракты, поэтому вынесены как minor для решения F04/КУО.
- Физическая калибровка сезонной амплитуды (M1) может потребовать правки дизайна
  (§5.2), а не только кода.

## 8. Источники

- `docs/design/orbit-seasons-sea-ice/README.md`, `01..05`
- `docs/contracts/orbit-season.md`, `docs/contracts/sea-ice.md`
- `docs/plans/orbit-seasons-sea-ice-plan.md`
- `tools/planet-gen/planetgen/**` (см. §3), `tools/planet-gen/tests/**`
- `W:\Repositories\HYAI\AGENTS.md`, `W:\Repositories\HYAI\HYAI\core\agents\RELATIONS.md`
