# Аудит A5: орбита / сезоны / морской лёд (верхний уровень)

- Слот: `auditor-a5` (HYAI/Auditor/General, software/audit).
- Задача доски: `task_mxrebi8a_009v_7e8a36`.
- Модель: `opencode/iceman-free` (смена по HYAI-MOD-13 от lead: `hy4-flash-free` usage-limit). Модель ≠ исполнителей (subq-savant/beam/glyph-cluster/iceman-contributor/flint/deepseek по плану/коммитам), ≠ ревьюера V06 (subq-savant-1.4-free, `5f1e2d6`), ≠ фиксера F04 (glyph-cluster, `2813f8c`), ≠ ревьюера V06R (opencode-go/iceman-contributor-free, `3a8debe`). HYAI-MOD-20 соблюдён.
- Дата: 2026-12-17.
- Зона: только этот отчёт + чтение/точечные проверки; код не менялся.

## 1. Основание и ворота (проверено)

| Ворота | Факт | Доказательство |
|---|---|---|
| T1 выполнен | e2e орбита/лёд grid+polygon | `9684890 test(climate): T1 e2e orbit/ice ...` (git log) |
| V06 пройден | PASS-WITH-FIXES (1 blocker, 6 major, 7 minor) | `5f1e2d6`, `docs/reviews/V06-orbit-seaice-review.md` |
| F04 выполнен | фиксы B1/M1-M6/m1-m6 | `2813f8c` (git log), `docs/reviews/F04-orbit-seaice-fixes.md` |
| V06R пройден | PASS с residual-рисками | `3a8debe`, `docs/reviews/V06R-recheck-review.md` |
| Обход ворот | не обнаружен | порядок коммитов T1→V06→F04→V06R подтверждён `git log --oneline -8` |
| Зона F04 | только разрешённые climate/orbit/ice/params/export/cli + тесты + docs/contracts/reviews | `git show --name-only 2813f8c` соответствует списку в F04 (15 файлов, чужих отделов нет) |

## 2. Независимые проверки (реальные прогоны)

Среда: Windows, Python 3.11.9, `tools/planet-gen`, `git branch ensemble-riftfall-sgm-polygonal-climate#dr00q2-auditor-a5` @ `3a8debe`. Полный `run_tests.py` и 1440×720 не запускались.

| Команда/тест | rc | Время |
|---|---:|---:|
| `python tests/test_ocean_flow_mask_raster.py` | 0 | ~0.4s |
| `python tests/test_orbit.py` | 0 | ~0.4s |
| `python tests/test_params_orbit_ice.py` | 0 | ~0.2s |
| `python tests/test_climate_insolation_orbit.py` | 0 | ~0.4s |
| `python tests/test_ice.py` | 0 | ~0.4s |
| `python tests/test_moisture_ice.py` | 0 | ~0.7s |
| `python tests/test_state_export_ice.py` | 0 | ~0.4s |
| `python tests/test_field_export_ice.py` | 0 | ~0.5s |
| `python tests/test_cli_orbit_ice.py` | 0 | ~4.9s |
| `python tests/test_orbit_ice_reports.py` | 0 | ~3.0s |
| `python tests/test_pipeline_orbit_season.py` | 0 | 10s |
| `python tests/test_pipeline_ice_feedback.py` | 0 | 14s |
| `python tests/test_mesh_pipeline_orbit_season.py` | 0 | 6s |
| `python tests/test_mesh_pipeline_ice_feedback.py` | 0 | 6s |
| `python tests/test_orbit_ice_e2e.py` | 0 | 13s |

Синтетический пробник (независимо):
- `OrbitConfig` default: `e=0, obliquity=0, period=365.25` (`orbit.py:98-118` + runtime).
- e=0.3 annual mean flux = 357.1257 vs analytic `S0/(4*sqrt(1-e^2))` = 356.6789, rel=0.001253 (<0.1%) — REQ-O2.
- tilt=0,e=0 monthly insolation ptp = 0.0 (equator, 45N) — нет сезонного хода от орбиты.
- tilt=23.44,e=0.0167,ϖ=283°: north max month=5, south max month=11 (противофаза) — REQ-O2/O3.
- `saturation_vapor_pressure(-260.0) == 0.0` (M4 guard, `moisture.py:168-172`).

## 3. Проверка требований

| REQ | Статус | Доказательства (факт) |
|---|---|---|
| REQ-O1 (все вводные — PlanetParams/--set/to_dict/валидация; нет скрытых констант в новом пути) | **частично (принято с residual)** | Поля есть: `params.py:67-84` (orbit/ice), валидация `params.py:505-533`, `to_dict` `params.py:614-655`, `set_field` `params.py:540-574`. Тесты `test_params_orbit_ice.py` rc=0, `test_cli_orbit_ice.py` rc=0. `ECCENTRICITY_DEFAULT` отсутствует в pipeline/mesh_pipeline (grep/import fail) — удалён. Новый сезонный путь использует `c_ocean/c_land` из params (`ebalance.py:599-726` args, pipeline/mesh_pipeline передают `params.heat_capacity_*`). Остаток (не новый seasonal path, но в коде): `C_OCEAN/C_LAND` константы в годовом EBM (`ebalance.py:114-115,130,445`) — legacy annual path; `A_OCEAN_K/A_LAND_K` + `seasonal_amplitude_k` в `surface.py:80-81,133-135` (legacy эвристика, pipeline вызывает `surface_corrections*` но сезонный T берётся из EBM; остаток по V06/m2). M5 tilt выровнен `[0,90]` (`params.py:374-376`). |
| REQ-O2 (эллипс: Кеплер/перигелий/время-взвешенные месяцы/годовой S0/(4√(1−e²)); e=0 регресс) | **выполнен** | `orbit.py:138-296` (Kepler Newton, true anomaly, solar longitude, flux, declination, daily/monthly/annual mean; time-weighted samples). `insolation.py` использует `OrbitConfig`/orbit monthly flux (`insolation.py:28,47,265+` по grep). Тесты `test_orbit.py` rc=0, `test_climate_insolation_orbit.py` rc=0. Синтетика: e=0.3 annual mean rel=0.001253 к аналитике; e=0/tilt=0 ptp=0; perihelion/tilt даёт противофазу. |
| REQ-O3 (T_month из орбиты; tilt=0,e=0 без сезонной аномалии; tilt/e>0 физична/ограничена; grid+mesh согласованы) | **выполнен с ограничением (M1/m7 residual)** | Сезонная надстройка `ebalance.seasonal_energy_balance_cells/mesh` (`ebalance.py:551-729`) питается месячным flux/alpha, C из params, B из params. Clamp: `SEASONAL_ANOMALY_LIMIT_C=120.0`, `SEASONAL_T_MONTH_ABS_LIMIT_C=200.0` (`ebalance.py:551-555`), применяется в ebalance (`:686`) и в pipeline/mesh_pipeline initial+ice-feedback (`pipeline.py:606-614,656-666`; `mesh_pipeline.py:800-807,839-848`) с пересчётом `a_season`. `test_pipeline_orbit_season.py` rc=0, `test_mesh_pipeline_orbit_season.py` rc=0 (V06R видел `tilt23.44 high max=120.000`), `test_orbit_ice_e2e.py` rc=0. Ограничение: нет меридионального переноса D в сезонной линейной аномалии (V06 M1/m7), клэмп — численная защита, не физика; при экстремальных конфигурациях ±200°C может быть нереалистично/ломать влагу (зафиксировано V06R). |
| REQ-I1 (ice.py: месячные ice_fraction/thickness/bridge/flow_mask, годовые агрегаты, enabled/bridge флаги, детерминизм, диапазоны) | **выполнен** | `ice.py:174-261` (12-месячный шаг, `h` от 0, clamp, fraction=h/h_full, bridge/flow masks, annual mean, enabled=False → нули/flow=is_water). Валидация входов/конфига `ice.py:32-171`. `test_ice.py` rc=0. Детерминизм/формы проверены тестом (V06/F04/V06R). |
| REQ-I2 (ice_fraction в альбедо/влаге, flow_mask в OCEAN raster+mesh, ice_ocean_passes реально перезапускает OCEAN, статическая is_water не мутируется) | **выполнен (с ограничением annual-only)** | Альбедо: `albedo._cell_albedo` принимает `ice_fraction` (P4, тест `test_climate_albedo_ice.py` ранее rc=0 по V06; код присутствует). Влага: `_ice_active`/ice path (`moisture.py:505-509`), тест rc=0. OCEAN: raster и mesh принимают `flow_mask` и маскируют скорости (`ocean.py:556-559,627-657,651-657,1567-1570`), B1 закрыт (`test_ocean_flow_mask_raster.py` rc=0). `ice_ocean_passes` rerun OCEAN на промежуточных проходах (`pipeline.py:777-800`, `mesh_pipeline.py:935-958`) — не no-op. Ограничение: monthly `flow_mask_month/sst_month` не прокинуты в annual-only OCEAN/MOISTURE (зафиксировано V06R/F04, контракт sea-ice). |
| REQ-I3 (экспорт field/state/report; fallback без ice; flow_mask не экспортируется) | **выполнен (с документированными отклонениями)** | `field_export.py:144-152,527-565,859-868` экспортирует `ice.sea_ice_fraction`, `ice.thickness_m`, `ice.bridge_mask` (+month.*). `state_export.py` берёт модельный `ice_fraction_annual`/bridge, fallback proxy только при отсутствии (`state_export.py:801-820,893-896`), добавляет `meta.orbit` (`:857-881`). CLI report: `orbit_ice_report_blocks`/`fill_orbit_ice_report` (`cli.py:433-484`), unavailable reason при отсутствии. Тесты `test_field_export_ice.py`, `test_state_export_ice.py`, `test_orbit_ice_reports.py`, `test_cli_orbit_ice.py` rc=0. Отклонения: имена `ice.*` (не `ocean.ice_*` как в раннем тексте REQ-I3, но согласовано с design §5.4 и контрактом); `flow_mask_*` не экспортируется (внутренняя маска океана) — residual, низкий риск; `cryosphere.ice_bridge_mask` экспортируется. |
| REQ-I4/C1 (контракты, тесты, детерминизм, 1440 бюджет, grid+mesh, нет чужих изменений) | **частично (принято с residual)** | Контракты: `docs/contracts/orbit-season.md`, `docs/contracts/sea-ice.md` существуют и в основном соответствуют коду/формам. Grid+mesh e2e зелёный (`test_orbit_ice_e2e.py` rc=0, 13s), mesh/grid pipeline tests rc=0. Детерминизм подтверждён тестами. Чужих отделов нет (diff/коммиты только planet-gen/docs). Residual: 1440×720 замер не выполнялся (запрещён/не сделан) — evidence gap; контракт orbit-season.md содержит редакционные хвосты (m1, строки 246/251 и соседние формулировки) — док-долг, не блокер. |
| C1 (контракты `planet.orbit/1`, `planet.sea-ice/1`, новые поля/параметры/дефолты/ограничения) | **выполнен с док-долгом** | Оба контракта присутствуют; поля/дефолты/ограничения в основном совпадают с кодом. Residual: m1 stale строки в orbit-season.md (Q-ORBIT-02/03/04 хвосты), m2 fallback ice_ocean_passes=1 vs default 2 (код), m5 flow_mask export/bridge connectivity зафиксированы как ограничения. |

## 4. Статус замечаний V06 после F04 (по V06R + факт-контроль)

| ID | Статус | Факт-контроль |
|---|---|---|
| B1 | **закрыто** | `ocean.py:627-634,651-657` маскирует `u_cur/v_cur/u_hal/v_hal/u_total/v_total/psi` по effective water mask; `test_ocean_flow_mask_raster.py` rc=0. |
| M1 | **закрыто как численная mitigation, residual физики открыт** | Именованные лимиты `ebalance.py:551-555`, clamp в ebalance/pipeline/mesh_pipeline; тесты orbit/season/mesh rc=0. Нет D-транспорта (m7) — residual. |
| M2 | **закрыто (док/допуск обоснован)** | `test_climate_pipeline_mesh.py` обновлён F04 (docstring/tolerance 0.05) — по F04/V06R; V06R прогон rc=0 (22.88s). В этой сессии не перезапускался (долгий, но <90s; не критично после V06R). |
| M3 | **закрыто (annual rerun), monthly wiring residual** | `pipeline.py:777-800`, `mesh_pipeline.py:935-958` перезапускают OCEAN на промежуточных проходах с обновлённым `flow_mask_annual`; fallback default=1 при отсутствии атрибута (m2 minor). |
| M4 | **закрыто** | `moisture.py:168-176` clamp -240C/0; `native_kernels.py:333-344` аналог; `test_moisture_ice.py` rc=0; пробник `svp(-260)=0.0`. |
| M5 | **закрыто** | `params.py:374-376` tilt `[0,90]`; `test_params_orbit_ice.py` rc=0. |
| M6 | **частично закрыто (код есть, 1440 замера нет)** | `moisture.py:505-509` `_ice_active` gating; native разрешён для no-ice/zero-ice. 1440×720 не измерен. |
| m1 | **частично (редакционный хвост)** | `docs/contracts/orbit-season.md:246,251` содержат противоречивые старые строки. |
| m2 | **частично** | ECCENTRICITY_DEFAULT удалён; лимиты именованы; albedo_passes fallback=2. Остаток: `ice_ocean_passes` fallback=1 в `pipeline.py:781`, `mesh_pipeline.py:940` при default=2 в params. C_OCEAN/C_LAND/A_OCEAN_K/A_LAND_K legacy остались вне нового seasonal path. |
| m3 | **закрыто** | `ice.py:136-140` одна проверка bool dtype. |
| m4 | **закрыто** | grid/mesh clamp одинаковый в обоих проходах. |
| m5 | **закрыто как documented limitation** | flow_mask не экспортируется; bridge connectivity threshold-only; задокументировано в contract. |
| m6 | **закрыто** | `state_export.py:857-881` добавляет `meta.orbit` (`planet.orbit/1`) при наличии `climate['orbit']`; тест rc=0. |
| m7 | **не закрыто (residual, осознанно)** | Нет меридионального D в сезонной EBM; только clamp. |

## 5. Residual-риски (оценка)

| Residual | Оценка | Основание |
|---|---|---|
| M1/m7: нет D-транспорта в сезонной линейной аномалии; `±120/±200` — численная защита | **Принято как ограничение на текущий этап; требует действия перед продуктовым/1440 физическим использованием** | Физически нереалистичные экстремумы возможны на краевых S0/tilt (V06R проба +200°C); штатные тесты зелёные. |
| M3: monthly `flow_mask_month`/`sst_month` не прокинуты в annual-only OCEAN/MOISTURE | **Принято как ограничение; действие при переходе на monthly ocean coupling** | Annual rerun реальный (`ice_ocean_passes` не no-op), API поддерживает маски. |
| M6: нет замера 1440×720 (время/память) | **Требует действия (evidence gap)** | REQ-I4 требует фиксации замера; кодовый путь для no-ice/zero-ice включён, но число не подтверждено. |
| m1: stale строки в `orbit-season.md` (Q-ORBIT-02/03/04 хвосты) | **Док-долг, не блокер** | Ломает читаемость контракта; фактический статус закрыт кодом/тестами. |
| m2: `ice_ocean_passes` fallback 1 vs params default 2; legacy C_OCEAN/C_LAND/A_OCEAN_K/A_LAND_K | **Низкий риск / док-долг** | При нормальном пути поле есть (default 2). Legacy константы не в новом seasonal path, но присутствуют. |
| m5: `flow_mask_*` не экспортируется; bridge connectivity threshold-only | **Принято как ограничение** | Зафиксировано в контракте/ревью; для OCEAN достаточно маски. |
| Диапазон moisture при экстремальном `t_month=+200°C` (следствие M1) | **Residual, связанный с M1/m7** | V06R подтвердил риск перегрева насыщения на краевом конфиге. |

## 6. Вердикт

**PASS-WITH-CONDITIONS** (не blocker).

Основание: B1 закрыт фактически (код+тест). REQ-O2/O3/I1 выполнены; REQ-O1/I2/I3/I4/C1 выполнены по сути с документированными residual-ограничениями, не ломающими штатный сценарий и подтверждёнными зелёными тестами. Ворота T1→V06→F04→V06R соблюдены. Регрессий в прогнанном наборе не найдено.

Условия/действия (не блокируют приёмку текущего изменения, но обязательны до продуктового/краевого использования):
1. M1/m7: спроектировать/внедрить физический сезонный перенос D или безопасную модель амплитуды; убрать зависимость от `±200°C` как от нормы.
2. M6: выполнить и зафиксировать замер 1440×720 (время/память) для grid+mesh с ice on/off.
3. m1/m2: подчистить stale строки в `orbit-season.md`; выровнять fallback `ice_ocean_passes` с default=2.
4. M3: при необходимости monthly ocean coupling — прокинуть `flow_mask_month/sst_month` в месячный путь.
5. m5/Q-ICE-02: отдельно решить связность ice-bridge и экспорт `flow_mask` при потребности downstream.
