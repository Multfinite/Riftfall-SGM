# Ревью V06R: повторная проверка после F04 (orbit/sea-ice)

Статус: `pass-with-residuals` (B1 и запрошенные M2–M6/m3/m4/m6 закрыты; M1 закрыт как численная митигция, не физическая модель; m1/m2/m5 частично редакционно/границей объёма). Однозначный вердикт по приёмке gate: **PASS** для закрытия blocker B1 и допуск к следующему шагу, при условии, что M1/m7 остаются зафиксированным residual-рискoм (не для 1440/боевого физического прогона без отдельного решения).

Слот: `reviewer-v06r` (`HYAI/Reviewer/Executor`, software/analysis). Задача: `task_mxrwvvrw_00cn_s1lrmg`. Модель: `opencode-go/iceman-contributor-free` (≠ deepseek исполнители, ≠ glyph-cluster F04, ≠ subq-savant V06).
База: `2813f8c` (F04) поверх `5f1e2d6` (V06). Ветка/WT: `ensemble-riftfall-sgm-polygonal-climate#dr00q2-reviewer-v06r`.

## 1. Объём проверки

Проверено по запросу: B1, M1–M6, m1–m6 из `docs/reviews/V06-orbit-seaice-review.md` против фикса `docs/reviews/F04-orbit-seaice-fixes.md` и фактического кода/тестов/контрактов. Код не менял. Полный `run_tests.py` и 1440×720 не запускал.

Прочитано (инициализация): `AGENTS.md` (HYAI global), `HYAI/core/agents/RELATIONS.md`, V06/F04, `docs/contracts/orbit-season.md`, `docs/contracts/sea-ice.md`, `docs/design/orbit-seasons-sea-ice/README.md`, код `ocean.py/ebalance.py/moisture.py/pipeline.py/mesh_pipeline.py/ice.py/params.py/state_export.py/native_kernels.py`, тесты из списка.

## 2. Таблица замечаний V06 → статус

| ID | Статус | Доказательство |
|---|---|---|
| B1 | **закрыто** | `tools/planet-gen/planetgen/climate/ocean.py:627-634` (native path) и `:651-657` (python path) маскируют все компоненты по effective water mask: `u_cur/v_cur/u_hal/v_hal/u_total/v_total/psi` через `np.where(water, ..., 0.0)`; `water` уже включает `flow_mask` (`ocean.py:558-559` raster, `:1568-1570` mesh). Тест `tests/test_ocean_flow_mask_raster.py` rc=0 (0.4s) — в т.ч. `blocked u/v/u_wind/v_wind/u_th/v_th/psi==0`, `blocked kind==0`, scalar 0, determinism, no-mutation. `tests/test_ocean_flow_mask.py` rc=0 (4.6s). |
| M1 | **частично (численная митигция, не физика)** | Именованные лимиты: `ebalance.py:551-555` `SEASONAL_ANOMALY_LIMIT_C=120.0`, `SEASONAL_T_MONTH_ABS_LIMIT_C=200.0`; клэмп аномалии `ebalance.py:686`; клэмп месячной T + пересчёт `a_season` из clamped monthly в grid `pipeline.py:606-614` и `:656-666`; в mesh `mesh_pipeline.py:800-807` и `:839-848` (оба прохода, ice-feedback тоже). Поведение подтверждено: `test_mesh_pipeline_orbit_season.py` rc=0 выводит `tilt23.44 high max=120.000` (было 342K по V06). Проба (16x32, tilt=23.44, e=0.0167, ϖ=283°, s0=1.0, ice off, 5/5/2 шагов): `t_month min/max = -199.64 / 200.0`, `a_season min/max = 0.0 / 120.0` — в границах клэмпа, но физически экстремально (±200°C). Остаток: нет меридионального переноса `D` в сезонном EBM (m7) — задокументирован в F04 как deferred; дополнительно +200°C всё ещё может ломать влажность по кипению (`e_s >= p/0.378`) в краевом конфиге (см. Риски). |
| M2 | **закрыто** | `tests/test_climate_pipeline_mesh.py:20-23` docstring фиксирует root cause (расхождение grid/polygon после сезонного пути: annual/seasonal T сборка + влагоперенос по маскам) и ссылается на `docs/reviews/F04-orbit-seaice-fixes.md`; `:74` `CLOUD_ABS_TOL = 0.05` (было 0.02) с комментарием; проверка `:494-497`. Прогон: `test_climate_pipeline_mesh.py` rc=0 (22.88s), факт из вывода: `grid T=-0.8 C, poly=-13.7 C, relK=0.047, wind rel=0.045, cloud Δ=0.0371` — в допусках. Ослабление допуск осознанный, обоснованный, не скрытый. |
| M3 | **закрыто (с документированным ограничением)** | `pipeline.py:777-800` и `mesh_pipeline.py:935-958`: цикл `ice_ocean_passes` реально пересчитывает `ice_fields` и на промежуточных проходах (`_ice_oc < _ice_ocean_passes - 1`) перезапускает OCEAN с `flow_mask=ice_fields["flow_mask_annual"]`; источник T для льда — `sst_month` если доступен, иначе `t_month`. Значит pass не no-op. Ограничение annual-only/monthly wiring задокументировано в коде (комментарии в тех же блоках) и в `docs/contracts/sea-ice.md` (примечания о monthly flow_mask не прокинутом в pipeline). Тесты: `test_pipeline_ice_feedback.py` rc=0 (14.79s), `test_mesh_pipeline_ice_feedback.py` rc=0 (6.02s), `test_orbit_ice_e2e.py` rc=0 (13.17s). |
| M4 | **закрыто** | Guard в Python: `moisture.py:154-176` (`t_safe` clamp at -240°C, `denom` guard, `e_s=0` при `t < -240C`) + ранний смысловой возврат нуля. Guard в native reference: `native_kernels.py:333-344` (тот же clamp). Регрессия в тесте: `test_moisture_ice.py` rc=0 содержит `M4: cold T (-260C) no overflow, evap finite` и `M4: cold T gives near-zero saturation` (прошли). Проба s0_scale=0.4 (ранее ValueError по V06): `PlanetParams(s0_scale=0.4, sea_ice_enabled=False, tilt=0), grid 16x32, 5/5/2` → rc=0, `t_sfc min/max = -283.37 / -257.99` (конечно, без overflow). |
| M5 | **закрыто** | `params.py:375-376`: `if not 0.0 <= self.rotation_axis_tilt_deg <= 90.0: raise ValueError("наклон оси задаётся в [0, 90] градусах")`. Контракт `docs/contracts/orbit-season.md:57` и `:247` фиксирует `[0,90]` (Q-ORBIT-02 закрыт). Тест `test_params_orbit_ice.py` rc=0 включает `tilt>90 raises`, `tilt<0 raises`, `tilt=90 valid`. |
| M6 | **частично (код исправлен, 1440-замер не выполнен)** | `moisture.py:507-509`: `_ice_active = ice is not None and bool(np.any(np.asarray(ice) != 0.0))`; native путь разрешён только когда `not _ice_active` (комментарий M6). Семантика ненулевого льда сохранена на Python-пути. Тесты: `test_moisture_ice.py` rc=0, `test_climate_outputs_mesh.py` не запускал (долгий, не в списке), но смежные `test_climate_albedo_ice`/pipeline тесты зелёные. 1440×720 замер не выполнялся (запрещён задачей; F04 тоже не делал — честно указано). Числа производительности не подтверждены мной; кодовая причина (ice всегда active при default True) устранена для no-ice/zero-ice случая. |
| m1 | **частично (смысл обновлён, редакционно грязно)** | `docs/contracts/orbit-season.md:247-255`: Q-ORBIT-02/04 помечены закрытыми, Q-ORBIT-03/05 уточнены. Но под Q-ORBIT-02/03/04 остались старые противоречивые строки («Нужно решение...», «REQ-O2 не выполнен», «tests/test_climate_insolation_orbit.py в дереве отсутствует») — редакционный хвост, вводит в заблуждение при чтении контракта. |
| m2 | **частично** | Закрыто: `ECCENTRICITY_DEFAULT` отсутствует в `pipeline.py`/`mesh_pipeline.py` (grep). Именованные лимиты используются (см. M1). `mesh_pipeline.py:816` fallback `ice_albedo_passes=2` выровнен. Не закрыто/остаток: `ice_ocean_passes` fallback = 1 в `pipeline.py:781` и `mesh_pipeline.py:940` при дефолте `PlanetParams=2` (`params.py:83`) — мелкая несогласованность. Прочие пункты V06 m2 (дубли C_OCEAN/C_LAND в ebalance, dead A_OCEAN_K/A_LAND_K, lapse 6.5) F04 сознательно не трогал (минимальный фикс) — остаток объёма, не регрессия. |
| m3 | **закрыто** | `ice.py:136-140`: единственная проверка `if w.dtype.kind != "b": raise ValueError(...)`; мёртвая ветка/избыточная проверка удалены. `test_ice.py` rc=0 (1.12s). |
| m4 | **закрыто** | Grid и mesh оба клэмпят `t_month` и пересчитывают `a_season` после клэмпа в initial и ice-feedback проходах (`pipeline.py:606-614,656-666`; `mesh_pipeline.py:800-807,839-848`). Единый лимит через `_ebalance.SEASONAL_T_MONTH_ABS_LIMIT_C`. |
| m5 | **закрыто (документировано)** | `docs/contracts/sea-ice.md` обновлён: bridge/fast_ice threshold-per-cell, connectivity не реализована (Q-ICE-02); monthly flow_mask wiring ограничение зафиксировано. Имена полей в реализации/экспорте `ice.*` согласованы с контрактом/экспортом (field_export/state_export тесты зелёные). |
| m6 | **закрыто** | `state_export.py:857-881` добавляет `meta["orbit"]` (`schema: planet.orbit/1`, period_days/eccentricity/obliquity_deg/perihelion_longitude_deg/s0_wm2) при наличии `climate['orbit']`. `test_state_export_ice.py` rc=0. |

## 3. Результаты запусков (точечные)

| Тест | rc | Время/примечание |
|---|---:|---|
| `tests/test_ocean_flow_mask_raster.py` | 0 | ~0.4s, все ok (B1) |
| `tests/test_ocean_flow_mask.py` | 0 | ~4.6s, всё прошло |
| `tests/test_moisture_ice.py` | 0 | всё прошло (вкл. M4 cold-T регрессия) |
| `tests/test_params_orbit_ice.py` | 0 | всё прошло (вкл. tilt 90 valid / >90,<0 raise) |
| `tests/test_state_export_ice.py` | 0 | все ок |
| `tests/test_pipeline_orbit_season.py` | 0 | 10.2s |
| `tests/test_pipeline_ice_feedback.py` | 0 | 14.79s |
| `tests/test_mesh_pipeline_orbit_season.py` | 0 | 6.92s (`a_season tilt0 max=2.132e-14; tilt23.44 high max=120.000`) |
| `tests/test_mesh_pipeline_ice_feedback.py` | 0 | 6.02s |
| `tests/test_orbit_ice_e2e.py` | 0 | 13.17s, failures=0 |
| `tests/test_field_export_ice.py` | 0 | All ice field_export checks passed |
| `tests/test_orbit_ice_reports.py` | 0 | 3.95s, все прошло |
| `tests/test_climate_pipeline_mesh.py` | 0 | 22.88s, cloud Δ=0.0371, relT=0.047, wind rel=0.045 |
| `tests/test_ice.py` (доп., m3 smoke) | 0 | 1.12s |

Не запускались: `run_tests.py`, 1440×720, `test_climate_outputs_mesh.py` (не в обязательном списке; >60s но <90s — можно было, но не требовалось).

## 4. Проверка зоны/регрессий

- Diff F04 (`2813f8c`, 15 файлов): только `docs/contracts/orbit-season.md`, `docs/contracts/sea-ice.md`, `docs/reviews/F04-orbit-seaice-fixes.md`, `tools/planet-gen/planetgen/climate/{ebalance,ice,mesh_pipeline,moisture,ocean,pipeline}.py`, `planetgen/{native_kernels,params,state_export}.py`, `tests/{test_climate_pipeline_mesh,test_moisture_ice,test_params_orbit_ice}.py`. Чужие отделы/внешние подсистемы не затронуты.
- Старые API/формы вывода сохранены (тесты орбиты/льда/экспорта/mesh pipeline зелёные). Новый guard M4 возвращает 0 для нефизичного холодного хвоста — безопаснее, чем прежний overflow.
- M6 меняет выбор backend только для no-ice/zero-ice; ненулевой лёд остаётся на Python-пути.

## 5. Остаточные риски

1. **M1/m7 (major residual):** сезонный EBM без меридионального `D`; клэмп `±120K/±200°C` — численная защита, не физика. `+200°C` физически нереален и может ломать moisture (`saturation_mixing_ratio`) на краевых конфигурациях (подтверждено пробой: 16x32, tilt=23.44, s0=1.0, ice off → `e_s >= p/0.378`). Для штатных тестовых конфигов проходит.
2. **M3 (known limitation):** месячный `flow_mask_month` не прокинут в monthly OCEAN/MOISTURE — только annual rerun. Задокументировано, не молчит.
3. **M6 (evidence gap):** 1440×720 perf/идентичность не измерены в этой проверке (запрет задачи) и не были измерены F04. Кодовый путь включён.
4. **m1:** редакционные хвосты в `orbit-season.md` (старые строки после «закрыт») могут ввести в заблуждение.
5. **m2 minor:** fallback `ice_ocean_passes=1` в pipeline/mesh_pipeline расходится с `PlanetParams` default 2 (низкий риск, поле всегда есть).
6. **m5/Q-ICE-02:** `ice_bridge_mask` по-прежнему порог по ячейке, без связности «берег-берег» (зафиксировано).

## 6. Итоговый вердикт

**PASS (с residual-рисками M1/m7, M3 monthly wiring, M6 perf evidence).**

Blocker B1 закрыт подтверждённо кодом и тестом. M2–M5 закрыты. M6 закрыт по коду, но без 1440-замера. m3/m4/m6 закрыты; m1/m2/m5 частично (редакция/граница объёма). Новых регрессий по прогнанному набору не найдено. Перед 1440/продуктовым прогоном нужен отдельный физический фикс M1/m7 (D-член или безопасный диапазон для moisture).
