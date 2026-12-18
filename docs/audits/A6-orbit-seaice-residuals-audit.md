# Аудит A6: остаточные условия A5 после X1–X5b (верхний уровень)

- Слот: `auditor-a6` (HYAI/Auditor/General, software/audit).
- Задача доски: `task_mxskr4lb_00d9_6bxcyk` (X6).
- Модель: `opencode/muse-ember-1.1-free` (по контракту задачи; бесплатная;
  не использовалась исполнителями/ревьюером/фиксером остаточной волны
  X1–X5b — HYAI-MOD-20; замены по 429/лимиту не было).
- Дата: 2026-12-18. База: `0553f56` (HEAD ветки
  `ensemble-riftfall-sgm-polygonal-climate#dr00q2-auditor-a6`).
- Зона: только этот отчёт + обязательный прогон 1440×720 в
  `Q:\Temp\Multfinite\riftfall_export_1440_orbit_ice` + чтение/точечные
  проверки. Код/контракты не правились, `approved` не ставился.
  Старый экспорт `riftfall_export_1440_polygon` не затирался (только чтение
  для сравнения замеров).

## 1. Основание и ворота (проверено по git log)

| Ворота | Факт |
|---|---|
| T1 → V06 → F04 → V06R → A5 | `9684890` → `5f1e2d6` → `2813f8c` → `3a8debe` → `bae8fce` (+ `28a3f40`, журнал плана) — порядок в `git log --oneline` подтверждён, обхода нет |
| X1–X4b | `a1a84c9` (D-транспорт) → `2d75ee0` (связность+flow_mask) → `915b081` (raster wiring) → `62303f5` (mesh wiring) → `0c7c7da` (контракты) → `0f26f6c` (meta.orbit camelCase) |
| V07 → X5b | `6a03d06` (V07 pass-with-fixes, 3 minor) → `0553f56` (X5b, закрытие minor) |
| Диф X1–X5b (`bae8fce..HEAD`) | 19 файлов, только `planetgen/climate/{ebalance,ice,pipeline,mesh_pipeline}.py`, `planetgen/{field_export,state_export}.py`, их тесты, `docs/contracts/{orbit-season,sea-ice}.md`, план, отчёты V07. Файлов чужих отделов, ocean/wind/insolation/albedo/moisture-физики в остаточной волне нет |
| Модели | A6 ≠ deepseek-исполнителей пула, ≠ subq-savant (V06, `5f1e2d6`), ≠ glyph-cluster (F04 `2813f8c`, fixer-v07 `0553f56`), ≠ iceman-contributor (V06R), ≠ iceman-free (A5), ≠ mimo-v2.6-flash-free (V07, `6a03d06`) |

## 2. Остаточные условия A5 (§5, §6) → статус → доказательства

| Условие A5 | Статус A6 | Доказательства (факт) |
|---|---|---|
| **1. M1/m7: D-транспорт в сезонном EBM** | **закрыто (X1+X3a/X3b)**, абсолютный предохранитель `±200 °C` осознанно оставлен | `ebalance.py:737` (`None` → legacy 1:1, клэмп аномалии `±120` только там, `:753`); D-путь `:762-836` (поясной `D_h=D·r²`, `:801`, псевдоспектральный решатель `:818-827`, клэмпа аномалии нет, только `SEASONAL_T_MONTH_ABS_LIMIT_C=200` `:833-834`); mesh-обёртка `:880-898` (areas/radius только при D). Параметр `params.py:111` (`transport_d_w_m2_k=3.0`), валидация `:403-404`, `to_dict` `:639`. Проброс: `pipeline.py:467,602,647,656`, `mesh_pipeline.py:640-642,797,834,840` (+`belts=eff_belts` `:798,841`). Независимая проба A6 (§4): суша S0=8710 120.0→66.80 при D=3, монотонность D=1/3/6, tilt=0/e=0 аномалия ~1e-14. Тест `test_ebalance_seasonal` rc=0; меш-тест вывел `a_season tilt23.44 high max=32.961` (лог A6) |
| **2. M6: замер 1440×720** | **код+замер закрыты для polygon (этот аудит)**; grid 1440 и ice-off 1440 не измерены (см. условия вердикта) | Свежий прогон §5: rc=0, wall-clock **1021.527 с**, `climatePipeline.perf.totalSeconds=472.168`. До A6 числа не было ни в одном отчёте (A5 §5, V07 §2) |
| **3. m1/m2: stale-строки, fallback** | **закрыто (X4+X5b)** | Grep по `orbit-season.md`/`sea-ice.md`: «не прокидыва/annual-only/wiring отложен/ещё не написан/нет эмиттера/не реализован/~488» — 0 совпадений; `raw without D ≈550` присутствует 2× (`orbit-season.md:157,277`, M-3 закрыт). Fallback `ice_ocean_passes`: `pipeline.py:865`, `mesh_pipeline.py:960` — `getattr(params,"ice_ocean_passes",2)`, default params `params.py:84` = 2. Журнал плана `orbit-seasons-sea-ice-plan.md:91-96` содержит X1/X2/X3a/X3b/X4/X4b хэши. Остаток-nit: хэш X5b (`0553f56`) в §2a отсутствует (самoreференция; см. §7) |
| **4. M3: monthly wiring** | **закрыто (X3a/X3b)** | Raster: `adjacency="grid4"` (`pipeline.py:629,671,874,882`), 12 месячных MOISTURE с `precip_mm_year_month` (`:755`), `_run_ocean_monthly` (`:794-824`, `flow_mask_month[_mi]` `:810`, `sst_month` `:822`), лёд из `sst_month` (`:869-874`), rerun (`:876-882`). Mesh: `ice_fraction_month` (`mesh_pipeline.py:894`), `flow_mask_month` (`:934,978`), `sst_month`→ice (`:964-970`), adjacency-список (`:814,818,854,966,987`), belts (`:798,841,1151`). В 1440 checkpoint нативные `(12,40962)` `sst_month`/`precip_mm_year_month` присутствуют (§5). Тесты pipeline/mesh ice_feedback rc=0. Известное ограничение: mesh E−P в monthly ocean — годовой (комментарии `mesh_pipeline.py:915-916,957`, X5b M-1) |
| **5. m5/Q-ICE-02 + meta.orbit** | **закрыто (X2+X4b)** | Связность: `ice.py:236-271` (BFS, компонента остаётся при ≥2 различных земляных соседях), `_resolve_adjacency` `:201-233` (`None`/`grid4`/list), применение `:386-411`. Экспорт: `field_export.py:144-155` (`ice.sea_ice_fraction/thickness_m/bridge_mask/flow_mask` annual + `month.*`), извлечение `:530-580`, availability `:875-890`; `state_export.py:804-816,928-934` (`cryosphere.sea_ice_fraction/ice_bridge_mask/flow_mask`). meta.orbit: `state_export.py:868-909` (camelCase `planet.orbit/1` + snake fallback) — в реальном 1440 state присутствует со значениями (§5). Тесты `test_ice/test_field_export_ice/test_state_export_ice` rc=0 |

**Итог по условиям A5**: условия 1, 3, 4, 5 закрыты кодом X1–X5b и
подтверждены независимыми запусками A6; условие 2 закрыто настоящим замером
для polygon, но без числового бюджета приёмлемости и без grid-замера (см. §8).

## 3. Проверка требований

| REQ | Статус | Доказательства |
|---|---|---|
| REQ-O1 (параметры в PlanetParams/--set/to_dict; нет скрытых констант в seasonal) | **выполнен** (legacy вне seasonal — документированно) | Поля `params.py:67-84,111-112`, валидация `:374-404,505-533`, `set_field/to_dict` (тесты `test_params_orbit_ice` rc=0, `test_cli_orbit_ice` rc=0). Grep: `ECCENTRICITY_DEFAULT` — 0 в `planetgen/`; `C_OCEAN/C_LAND` только `ebalance.py:114-115,130,445` (годовой `effective_heat_capacity`/`energy_balance_*`, не seasonal: seasonal получает `c_ocean/c_land` обязательными kwarg `ebalance.py:638,714-722`); `A_OCEAN_K/A_LAND_K` только legacy `surface.py:80-81,133-135,219,472` (промежуточный `surface_corrections*`, финальные `t_month/a_season` перезаписываются seasonal в `pipeline.py:605-615,659-667`, `mesh_pipeline.py:800-810,843-850`). Численные `cycles=2`/`samples_per_month=8` — задокументированные константы качества (`orbit-season.md:91-94`, Q-ORBIT-05), не вводные |
| REQ-O2/O3 (+M1/m7) | **выполнен** с абсолютным предохранителем `±200 °C` на экстремумах | `orbit.py` Кеплер/время-взвешенные месяцы; тесты `test_orbit`, `test_climate_insolation_orbit`, `test_pipeline_orbit_season`, `test_mesh_pipeline_orbit_season` rc=0. Проба A6 (§4): D монотонность, tilt=0/e=0 → 0, raw без D = 550.5 при b=2.09 (совпадает с исправленным контрактом) |
| REQ-I1/I2 (+M3) | **выполнен** | `ice.py:274-411` поля/маски/агрегаты, disabled → нули; тесты `test_ice`, `test_moisture_ice`, `test_ocean_flow_mask`, `test_ocean_flow_mask_raster`, `test_pipeline_ice_feedback`, `test_mesh_pipeline_ice_feedback`, `test_orbit_ice_e2e` rc=0, вкл. disabled-ветки e2e (`flow_mask_annual == is_water`) |
| REQ-I3/C1 (+m5/meta) | **выполнен** | Экспорт §2 строка 5; `report.orbit/seaIce` (`cli.py:433-484`, тест `test_orbit_ice_reports` rc=0); контракты `orbit-season.md`/`sea-ice.md` без stale (§2). В 1440-прогоне `--export-fields none`, поэтому `field_export` в CLI-артефактах пуст (`report.fields=[]`) — покрытие только тестами + state/report_view |
| REQ-I4 (grid+mesh, детерминизм, 1440) | **выполнен для polygon-замера; бюджет не задан** | e2e grid+polygon rc=0 (детерминизм по T1). 1440 polygon §5. Нормативного числа бюджета в дизайне/контрактах нет («приемлема» качественно, `README.md:71`) — приёмлемость 1021.5 с выносится владельцу как условие (§8), а не как кодовый дефект |

## 4. Независимая синтетическая проба (A6, не отчёты)

Скрипт `Q:\Temp\Multfinite\a6_probe.py`, конфиг как в
`test_ebalance_seasonal.py:326-342` (180 широт, c_ocean=2e8, c_land=5e6,
b=2.09, cycles=2, alpha=0.2):

| Конфиг | Замер A6 |
|---|---|
| S0=8710 суша | legacy 120.0000; D=1/3/6 → 138.5261 / **66.7954** / 47.1192 (монотонно) |
| S0=8710 вода | legacy 37.7248; D=1/3/6 → 30.6611 / **24.2890** / 18.7077 |
| S0=1361 суша | legacy 86.0206; D=1/3/6 → 21.6457 / **10.4373** / 7.3627 |
| S0=1361 вода | legacy 5.8948; D=3 → 3.7953 |
| tilt=0, e=0, D=3 суша | max\|аномалия\| = 9.916e-15 |
| raw без D (клэмп снят monkeypatch), суша S0=8710 | **550.5069** — воспроизводит `≈550` контракта (V07 M-3 закрыт верно) |

## 5. Обязательный прогон 1440×720 (M6 evidence)

Команда (cwd `tools/planet-gen`, свежий каталог, не `--export-only`):

```text
python -X utf8 -m planetgen.cli --seed 0x5eed --out Q:\Temp\Multfinite\riftfall_export_1440_orbit_ice --grid 1440 720 --export-fields none --moisture-prepass fast --climate-mesh polygon
```

- **rc=0, wall-clock (Stopwatch) = 1021.527 с** (~17.0 мин). Кросс-чек
  `progress.json`: started `2026-12-18T11:08:51Z`, finished `11:25:47Z`,
  `finalize.seconds=1016.234` (разница ~5 с — старт интерпретатора до прогресса).
- Стадии CLI (`progress.json`): source 126.172 с, relief ~218 с по стенке
  (поле `seconds=0.0` — давний учётный артефакт, не орбита), climate 478.297 с,
  artifacts 185.078 с.
- `report.climatePipeline.perf`: **meshBuildSeconds=3.3064, totalSeconds=472.168**;
  stageSeconds: insolation 0.437, moisture_prepass 0.125, albedo_ebalance 1.641,
  surface 0.641, wind 8.797, **moisture 212.937, ocean 95.343**, classify 3.86,
  weather 4.234 (сумма 328.015; разрыв до total ~144.2 с — сезонно-ледовые
  проходы между таймированными стадиями, `mesh_pipeline.py:1084-1088`).
- Сравнение с до-орбитальным polygon 1440 (`riftfall_export_1440_polygon`,
  только чтение): весь прогон ~399 с, climate total 44.22 с (moisture 13.031,
  ocean 5.297). Новый прогон: **×2.56 весь, ×10.68 climate, moisture ×16.3,
  ocean ×18.0** — цена monthly wiring (12 мес MOISTURE+OCEAN) и ice rerun.
  Пиковый RSS не измерялся; объём каталога прогона **6 900 462 642 байт (~6.90 ГБ)**.
- Mesh: `freq=64, refineLevels=0, refineThreshold=0.85, nCells=40962,
  nEdges=122880, radiusKm=9556.5`, validate ok (neighborsMin 5, mean 5.9997).
- Параметры (report.params): tilt=0, e=0, ϖ=0, P=365.25, S0=8710.4 Вт/м²,
  transportD=3.0, B=2.09, C_ocean=2e8, C_land=5e6, seaIceEnabled=true,
  iceAlbedoPasses=2, iceOceanPasses=2. `report.orbit` — полный `planet.orbit/1`.
- Лёд нативный mesh (`checkpoint/stages/climate.pkl` → `climate.ice`, формы `(12,40962)/(40962,)`):
  ice_fraction max=1.0, mean=0.0314383, nonzero 16136 клетко-месяцев;
  ice_fraction_annual: nonzero **1455 ячеек** (3.55% всех, средняя по водным
  ячейкам 0.04443), max=1.0; ice_thickness_annual max=2.89983 м;
  ice_bridge_mask_annual nonzero=**1062**; flow_mask_annual nonzero=**27921**
  (water=28983, разница ровно 1062 моста); flow_mask_month nonzero=332899.
  Сводка `climatePipeline.seaIce` совпадает: `{enabled:true, albedoPasses:2,
  oceanPasses:2, iceFractionAnnualMax:1.0, iceThicknessAnnualMaxM:2.8998,
  bridgeMaskAnnualCount:1062, flowMaskAnnualCount:27921}`.
- Растровый report_view (`report.seaIce`, проекция nearest-center
  `mesh_pipeline.py:1328-1348`): формы `(12,720,1440)/(720,1440)`;
  ice_fraction_annual nonzero=117691, max=1.0; thickness_annual max=2.89983;
  bridge_annual=97759; flow_annual=586247. Числа отличаются от нативных из-за
  проекции mesh→grid (дублирование ячеек), это не второе поле.
- Monthly поля нативные mesh: `surface.t_month (12,40962)` min=-29.7256,
  max=54.5797; финальный `surface.a_season` max=**2.22e-16** (дефолты tilt=0/e=0 —
  сезонности в этом прогоне нет по построению; промежуточный stage-checkpoint
  `climate_surface_result.pkl` с legacy a_season 5.625–18 перезаписывается
  seasonal на `mesh_pipeline.py:808-810`); `ocean.sst_month (12,40962)`
  min=-29.7256, max=54.5797, mean=32.2409; `ocean.u_month/v_month` присутствуют;
  `moisture.precip_mm_year_month (12,40962)` max=47531.5, mean=12457.4,
  `evap_mm_year_month` присутствует, `budget_month` — 12 словарей.
- Влажность: флага backend в report нет; `native_available()=False` на этой
  машине (проверено), а mesh-путь `moisture_budget_cells`
  (`moisture.py:960+`, вызовы из `:1101,1141`) нативной ветки не имеет —
  прогон шёл python/numpy-путём; стадия moisture 212.937 с при
  `substepsTotal=4800` (12×400).
- Артефакты: `report.json` 71105 б; `state.t000000.json`/`state.latest.json`
  по 1 122 347 801 б; `cache.pkl` 3 953 591 429 б; `maps/currents-lines.geojson`
  81694 б, **55 линий LineString** (warm 17 / cold 30 / neutral 8; seedSpacing
  [25,25]°, overlay `currents.lines` в `maps/overlays.json` есть);
  `maps/climate/`: biomes.geojson 3028193, koppen.geojson 3027705,
  precipitation-annual.geojson 3027732, temperature-annual.geojson 433760,
  temperature-annual.json 105815, climate-points.json 8019904,
  climate-points-mesh.json 28540141, layers.json 439.
- State (чанковый поиск по `state.t000000.json`): `meta.orbit` на смещении
  ~239 б — `schema=planet.orbit/1`, camelCase, `solarConstantWm2=8710.4`,
  `monthBoundariesDays` 13 чисел, веса 1/12; `cryosphere.flow_mask` (~527.3 МБ
  в файле) с `proxy:false`, `cryosphere.ice_bridge_mask` и
  `cryosphere.sea_ice_fraction` присутствуют.

## 6. Запуски тестов A6 (точечно, без run_tests.py)

Все из `tools/planet-gen`: `python -X utf8 tests/<имя>.py`, логи
`Q:\Temp\Multfinite\a6_<имя>.log`. **22/22 rc=0**, ни одного >90 с.

| Тест | rc | с | Тест | rc | с |
|---|---:|---:|---|---:|---:|
| test_params_orbit_ice | 0 | 0.12 | test_field_export_ice | 0 | 0.22 |
| test_cli_orbit_ice | 0 | 4.55 | test_state_export_ice | 0 | 0.21 |
| test_ebalance_seasonal | 0 | 0.28 | test_orbit_ice_reports | 0 | 10.65 |
| test_orbit | 0 | 0.21 | test_pipeline_orbit_season | 0 | 53.59 |
| test_climate_insolation_orbit | 0 | 0.19 | test_mesh_pipeline_orbit_season | 0 | 4.87 |
| test_ice | 0 | 0.17 | test_pipeline_ice_feedback | 0 | 46.63 |
| test_moisture_ice | 0 | 0.33 | test_mesh_pipeline_ice_feedback | 0 | 3.17 |
| test_ocean_flow_mask | 0 | 4.05 | test_orbit_ice_e2e | 0 | 35.95 |
| test_ocean_flow_mask_raster | 0 | 0.25 | test_climate_ebalance (регресс) | 0 | 5.11 |
| test_climate_insolation (регресс) | 0 | 0.29 | test_climate_surface (регресс) | 0 | 0.28 |
| test_climate_albedo_ice (регресс) | 0 | 0.17 | test_surface_seasonal (регресс) | 0 | 6.44 |

Не запускались: полный `run_tests.py` (запрещён задачей), grid-1440,
ice-off-1440, `test_field_export` (>90 с ориентир; прошлый замер V07 382.9 с rc=0 принят как история, не воспроизводился).

## 7. Замечания (не блокирующие код)

| ID | Место | Факт |
|---|---|---|
| N-1 | `docs/plans/orbit-seasons-sea-ice-plan.md:91-96` | Журнал содержит X1–X4b; строки X5/V07/X5b и хэш `0553f56` нет. Самoreференция хэша в том же коммите невозможна — закрывается только следующим docs-коммитом. Трассируемость не ломает: `0553f56` есть в git log и в `V07-minor-fixes.md` |
| N-2 | `pipeline.py:467`, `mesh_pipeline.py:640-642` | Fallback `transport_d` для duck-typed params без поля: `1.1e13/r²` (=D_H/r², для r=9556.5 км → 0.12) вместо дефолта `PlanetParams` 3.0. На CLI/PlanetParams-пути не срабатывает (report прогона: 3.0); класс тот же, что чинили для `ice_ocean_passes` в m2 |
| N-3 | `mesh_pipeline.py:1084-1088` | `stageSeconds` сумма (328.0) заметно меньше `totalSeconds` (472.2): сезонно-ледовые проходы не таймируются отдельно. Прозрачность perf, не корректность |
| N-4 | 1440 defaults | Прогон с tilt=0/e=0 не упражняет сезонную амплитуду против D в масштабе (a_season≈0 §5); D-закрытие опирается на синтетику §4 и меш-тесты, что по задаче A6 и предписано |

## 8. Вердикт

**pass-with-conditions** (принятие изменения X1–X5b; условия — для признания
бюджета 1440 и продуктового использования, не блокеры уже смерженного кода).

Основание: ворота §1 соблюдены; условия A5 1, 3, 4, 5 закрыты кодом и
независимыми тестами/пробой A6 (§2–§4, §6: 22/22 rc=0); условие 2 закрыто
реальным замером polygon 1440×720 rc=0 (§5) с нативными monthly/ice полями и
meta.orbit в state. Блокеров и major не найдено.

Условия (до рутинного/продуктового 1440):
1. **Бюджет**: владелец/ПВУ фиксирует числовой бюджет (wall-clock/память/ диск)
   или принимает измеренные **1021.5 с / 6.90 ГБ / climate ×10.68** к
   до-орбитальному polygon; при меньшем бюджете — оптимизация monthly
   moisture (212.9 с) и ocean (95.3 с), прежде всего native-путь влаги при льде.
2. **Покрытие замеров**: grid 1440×720 и ice on/off замеры не сняты (A6-прогон
   по задаче — только polygon defaults) — снять перед утверждением «1440 для
   обоих путей».
3. Minor N-1/N-2 (§7) — починить при следующем docs/code касании.

Остаток после аудита (принятые ограничения, не условия закрытия):
`±200 °C` абсолютный предохранитель D-пути на экстремумах (план §2a:99);
legacy-константы вне seasonal path; mesh monthly ocean использует годовой E−P;
пиковый RSS 1440 не измерен.

## 9. Ограничения метода

- Не выполнялись: полный `run_tests.py`, grid/ice-off 1440, правки вне этого
  отчёта. `--export-fields none` в предписанной команде ⇒ `field_export`
  покрыт тестами, не CLI-прогоном.
- State 1.12 ГБ проверен чанковым поиском ключей, не полным JSON-парсингом;
  нативные поля — из `checkpoint/stages/climate.pkl`, report_view — из report.json.
- Числа старого polygon-сравнения взяты из его `progress.json`/`report.json`
  (только чтение), машина и день те же, что у нового прогона — 2026-12-17/18.

## 10. Источники

- `docs/audits/A5-orbit-seaice-audit.md` (§5–§6), `docs/reviews/V06-orbit-seaice-review.md`,
  `V06R-recheck-review.md`, `F04-orbit-seaice-fixes.md`,
  `V07-orbit-seaice-residual-review.md`, `V07-minor-fixes.md`
- `docs/design/orbit-seasons-sea-ice/README.md`, `docs/contracts/orbit-season.md`,
  `docs/contracts/sea-ice.md`, `docs/plans/orbit-seasons-sea-ice-plan.md` (§2a)
- Код HEAD `0553f56`: `planetgen/{orbit,params,cli,field_export,state_export}.py`,
  `planetgen/climate/{ebalance,ice,albedo,moisture,ocean,surface,insolation,pipeline,mesh_pipeline}.py`
- Прогон: `Q:\Temp\Multfinite\riftfall_export_1440_orbit_ice` (report.json,
  progress.json, checkpoint/stages/*.pkl, state.t000000.json — чанковый поиск);
  сравнение: `Q:\Temp\Multfinite\riftfall_export_1440_polygon` (только чтение)
- Логи тестов и проб: `Q:\Temp\Multfinite\a6_*.log`, `a6_probe.py`, `a6_inspect*.txt`
