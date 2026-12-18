---
id: reviews.v07-orbit-seaice-residual-review
title: "V07 — независимое residual-ревью X1–X4b (орбита/морской лёд)"
type: review
status: final
authority: audit
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-v07 (HYAI/Reviewer/Executor)"
model: "opencode/mimo-v2.6-flash-free (без замены за сессию; 429/лимитов не было)"
branch: "ensemble-riftfall-sgm-polygonal-climate#dr00q2-reviewer-v07"
source: "docs/audits/A5-orbit-seaice-audit.md (§5 residual, §6 условия 1–5); коммиты a1a84c9, 2d75ee0, 915b081, 62303f5, 0c7c7da, 0f26f6c"
---

# V07 — независимое residual-ревью X1–X4b (орбита/морской лёд)

## 1. Объём и метод

Вход: §5 (residual) и §6 (условия 1–5) аудита `docs/audits/A5-orbit-seaice-audit.md`.
Проверяемые коммиты (git log HEAD):

| Коммит | Задача | Декларированный объём |
| --- | --- | --- |
| `a1a84c9` | X1 — D-транспорт в сезонном EBM | `ebalance.py`, `tests/test_ebalance_seasonal.py`, docs |
| `2d75ee0` | X2 — связность ice-bridge + экспорт `ice.flow_mask` | `ice.py`, `field_export.py`, `state_export.py`, tests |
| `915b081` | X3a — raster: D, grid4, monthly wiring | `pipeline.py`, tests |
| `62303f5` | X3b — mesh: D, belts, adjacency list, monthly wiring | `mesh_pipeline.py`, tests |
| `0c7c7da` | X4 — контракты и журнал плана | `docs/contracts/orbit-season.md`, `sea-ice.md`, `docs/plans/orbit-seasons-sea-ice-plan.md` |
| `0f26f6c` | X4b — `meta.orbit` из camelCase `planet.orbit/1` | `state_export.py`, `tests/test_state_export_ice.py` |

- **Scope-check**: `git show --stat` по каждому коммиту — изменены только
  декларированные файлы (planet-gen + docs); файлов чужих отделов нет.
- **Вне объёма**: условие 2 A5 (замер 1440×720) — задача X6, в этом ревью не
  проверялся; полный `run_tests.py` не запускался.
- **Зона ревью**: только данный файл; код и docs, кроме него, не менялись.
  Общение — через lead/КУО (`team_message`), прямых межотдельных связей нет.

## 2. Таблица residual A5 → статус → evidence

| Residual / условие A5 | Статус по X1–X4b | Evidence (файл:строка / команда / число) |
| --- | --- | --- |
| **M1/m7** (условие 1): нет меридионального D в сезонной линейной аномалии; `±120/±200` — численная защита | **закрыто (X1)**; физический residual `±200 °C` осознанно отложен (план §2a:97-99) | `ebalance.py:553` (`SEASONAL_ANOMALY_LIMIT_C=120.0`), `:753` (клэмп только в legacy `None`-пути), `:793` (поясной `c_belt`, area-weighted; `D_h = D·r²`, `dy=MERIDIAN_SCALE·π·r/b`), `:818-827` (псевдоспектральный решатель Лапласа для неоднородного C), `:833-834` (в D-пути остаётся только `SEASONAL_T_MONTH_ABS_LIMIT_C=200.0`), `:878-898` (mesh-обёртка передаёт areas+radius только при D). Ввод: `params.py:111` (`transport_d_w_m2_k=3.0`), `:403-404` (валидация `>0`). Прокидывание: `pipeline.py:594-604, 648-658`; `mesh_pipeline.py:792-799, 835-842` (+`belts=eff_belts`). Числа §4 ниже; тест `test_ebalance_seasonal.py:324-390` rc=0. |
| **M3** (условие 4): `flow_mask_month`/`sst_month` не прокинуты в OCEAN/MOISTURE | **закрыто (X3a/X3b)** | Raster: 12 месячных проходов MOISTURE с `wind_month`+`ice_fraction` (`pipeline.py:729-761`, агрегаты `:747-756` включая `precip_mm_year_month`/`evap_mm_year_month`); `_run_ocean_monthly` = 12 вызовов `ocean_circulation` с `flow_mask_month[_mi]`, `t_month[_mi]`, `wind_month`, месячным E−P (`:794-824`), годовые — агрегаты + `classify_current_kind`; лёд из `sst_month` при форме `(12,ny,nx)` (`:869-871`); `adjacency="grid4"` на всех 4 вызовах `sea_ice_fields` (`:629, 671, 874, 882`). Mesh: monthly kwargs MOISTURE (`mesh_pipeline.py:890-903`) и OCEAN (`:927-939`, rerun `:968-977`), лёд из `sst_month` (`:960-962`), `ice_adjacency=[mesh.neighbors(i)…]` (`:814`, вызовы `:818, 854, 966, 983`), classify по `precip_mm_year_month` при `(12,n)` (`:995-1001`). Подтверждено API: `ocean.py:1582-1745`, `moisture.py:1037-1173`. Тесты `test_pipeline_ice_feedback` rc=0 (48.2 с), `test_mesh_pipeline_ice_feedback` rc=0 (2.8 с). |
| **M6** (условие 2): нет замера 1440×720 | **вне объёма X1–X4b** — остаётся за задачей X6 | A5 §6.2; план §2a:99 («замер 1440×720 не снят (входит к задаче X6)»). В этом ревью не выполнялся. |
| **m1** (условие 3): stale строки в `orbit-season.md` (Q-ORBIT-02/03/04 хвосты) | **закрыто (X4)** | Диф `0c7c7da`: удалены блок «Что ещё не реализовано» (Q-ORBIT-03/04) и строка «тесты формата ещё не написаны, REQ-C1»; сейчас `orbit-season.md:38-43` (эмиттеры, Q-ORBIT-03/04 закрыты), `:291-296` (Q-ORBIT-02/03/04/05 — «закрыт» с корректными фактами), `:240-248` (список тестов дополнен). Grep «не реализован / нет эмиттера / (open» по контракту — 0 совпадений. |
| **m2** (условие 3): fallback `ice_ocean_passes=1` vs default=2 | **закрыто (X3a/X3b)** | `pipeline.py:865` и `mesh_pipeline.py:956`: `max(1, int(getattr(params, "ice_ocean_passes", 2)))` → fallback **2**; `params.py:84` default `2`, `:532-533` валидация целое `>=1`. Legacy-константы `C_OCEAN/C_LAND` (`ebalance.py:114-115`) остаются в годовом legacy-пути — вне нового seasonal path, A5 условием 3 не требовалось. Зафиксировано в `sea-ice.md:53`. |
| **m5 / Q-ICE-02** (условие 5): связность ice-bridge + экспорт `flow_mask` | **закрыто (X2 + docs X4)** | `ice.py:138-198` (`grid_adjacency`), `:201-233` (`_resolve_adjacency`: `None`/`'grid4'`/список), `:236-271` (`_apply_bridge_connectivity`: BFS, компонента остаётся, если касается ≥2 различных земляных ячеек), `:274-323` (`ice_bridge_mask` c adjacency; `None` → прежнее пороговое поведение), `:389, :396` (применение к месячной и годовой маске), `:406-411` (возврат `flow_mask_month`/`flow_mask_annual`). Экспорт: `field_export.py:153-155` (реестр `ice.flow_mask`, `ice.flow_mask.month.*`), `:548-580` (извлечение), `:881-890` (availability); `state_export.py:804-816, 932-934` (`cryosphere.flow_mask`, без льда — без падения). Тесты: `test_ice.py:234-291` (цепочка/изолированная/одна сторона/legacy None/1D-список/детерминизм), `test_ocean_flow_mask`, `test_ocean_flow_mask_raster`, `test_field_export_ice`, `test_state_export_ice` — все rc=0. Док: `sea-ice.md:84-92` (связность, «Q-ICE-02 закрыт»), `:154-169` (экспорт), `:197-201`. |
| **meta.orbit** (C1 / Q-ORBIT-03 / m6): `state.meta.orbit` из `planet.orbit/1` | **закрыто (X4b)** | `state_export.py:868-909`: чтение camelCase-ключей `planet.orbit/1` (`eccentricity, obliquityDeg, perihelionLongitudeDeg, periodDays, solarConstantWm2, months, monthBoundariesDays, monthWeights, timeWeighted`) со snake-fallback (`:880-885`), отсутствующие ключи — `continue` (без zero-fill), `meta["orbit"]` только при наличии `climate['orbit']` как dict. Эмиттеры уже camelCase: `pipeline.py:194`, `mesh_pipeline.py:1188`. Тест `test_state_export_ice.py:187-258` (camelCase, snake-fallback, absent-orbit, JSON roundtrip) rc=0. Контракт: `orbit-season.md:170-219` (формат, валидация), `:292` (Q-ORBIT-03 закрыт, включая `state.meta.orbit`). |

**Итог по условиям A5**: условия 1, 3, 4, 5 закрыты; условие 2 (1440×720) — вне
объёма (X6). Новых блокирующих дефектов не найдено.

## 3. Запуски тестов

Все запуски — поштучно `python tests/<имя>.py` из `tools\planet-gen`
(без `run_tests.py`, без 1440×720); выход сохранён в `tools/planet-gen/out_<имя>.txt`.

| Тест | rc | Время | Выходная строка |
| --- | --- | --- | --- |
| `test_ebalance_seasonal` | 0 | 0.9 с | «итого: всё прошло» |
| `test_ice` | 0 | 0.2 с | «ALL ICE TESTS OK» |
| `test_field_export_ice` | 0 | 0.3 с | «All ice field_export checks passed.» |
| `test_state_export_ice` | 0 | 0.2 с | «Итог: всё прошло» (кодировка вывода — cp1251) |
| `test_pipeline_orbit_season` | 0 | 53.3 с | «Итог: все прошло (53.3 с)» |
| `test_mesh_pipeline_orbit_season` | 0 | 4.3 с | «Итог: все прошло (4.33 с)» |
| `test_pipeline_ice_feedback` | 0 | 48.2 с | «Итог: все прошло (48.23 с)» |
| `test_mesh_pipeline_ice_feedback` | 0 | 2.8 с | «Итог: все прошло (2.79 с)» |
| `test_ocean_flow_mask` | 0 | 1.9 с | «итого: всё прошло (1.93 с)» |
| `test_ocean_flow_mask_raster` | 0 | 0.2 с | «Итог: все ок» |
| `test_moisture_ice` | 0 | 0.3 с | «итого: всё прошло» |
| `test_orbit_ice_reports` | 0 | 9.7 с | «Итог: все прошло (9.65 с)» |
| `test_orbit_ice_e2e` | 0 | 34.4 с | «Summary: failures=0, time=34.40s» |
| `test_field_export` (регресс) | 0 | **382.9 с** | «Итог: все прошло» |
| `test_state_export` (регресс) | 0 | 0.2 с | rc=0 |
| `test_climate_pipeline_mesh` (регресс) | 0 | 46.7 с | rc=0 |

- 16/16 запусков rc=0; точечных падений и зависаний нет.
- **Оговорка (процедурное)**: `test_field_export` занял 382.9 с — сверх
  ориентира «прерывать точечные тесты >90 с». Остановлен не был (шел в фоне и
  завершился rc=0); сетки в нём — 48×24 и 96×48 (`test_field_export.py:58, 166,
  179`), запрещённого 1440×720 там нет; долгий шаг — рендер шапок карт
  («823592 пикселей»). Факт фиксирую честно; на вердикт не влияет.

## 4. Независимая проба X1 (числа)

Пробник: `Q:\Temp\Multfinite\opencode\v07_probe_x1.py` (вне репозитория),
плюс контрольные запуски с реальным кодом (клэмп снят monkeypatch-ем
`ebalance.SEASONAL_ANOMALY_LIMIT_C`). Конфигурация — как в
`test_ebalance_seasonal.py:72-75, 326-342`: `lat=linspace(-89,89,180)`,
`c_ocean=2e8`, `c_land=5e6`, `b=2.09`, `month_days=365.25/12`, `cycles=2`,
`alpha=0.2`, орбитальная инсоляция `OrbitConfig`.

| Число (заявлено в X1/контракте) | Замер V07 | Совпадение |
| --- | --- | --- |
| суша S0=8710 legacy: `a_season`=120.0 (клэмп) | 120.0 | да |
| суша S0=8710 D=3: 66.8 | 66.8 | да |
| вода S0=8710 legacy: 37.7 → D=3: 24.3 | 37.7 → 24.3 | да |
| суши S0=1361 (Земля): 86.0 → D=3: 10.4 | 86.0 → 10.4 | да |
| монотонность D=1,3,6 | суша 138.53/66.80/47.12; вода 30.66/24.29/18.71 — строго убывание | да |
| tilt=0: аномалия ~0 | max\|anomaly\|=9.9e-15 | да |
| меш: max_high `a_season` 32.94 при D=3 против 200.0 при D=1e-6 | **вывод официального теста**: `max D=3=32.9403 D=1e-6:200.0000; mean_high 31.9436 / 197.6879` (`out_test_mesh_pipeline_orbit_season.txt`) — дословно как в `orbit-season.md:160-161` | да |
| суша raw до клэмпа ~488 | **550.5** (реальный путь, клэмп снят; cycles≥2 стабильно) | **нет — см. M-3** |

Разбор расхождения raw: величина конфиг-чувствительна по `transport_b`:
`b=2.09 → 550.5`, `b=2.5 → 476.4`, `b=3.0 → 408.0`. Заявленные «~488»
попадают в интервал `b≈2.43`, т.е. цифра получена при ином `b`, чем в
документированном конфиге теста (2.09). Все **заголовочные** числа (120/66.8/
37.7/24.3/86.0/10.4 и меш 32.94/200) воспроизводятся точно.

Дополнительно: собственная меш-проба (частота 4, S0=8710, свой конфиг) дала
D=3 max `t_month` 26.96 против 59.0 при крошечном D (и 22.19 против 34.57 на
синтетическом потоке) — абсолютные числа отличаются от тестовых из-за другого
конфигурации меша/поясов, но **направление эффекта** (D понижает амплитуду)
воспроизводится; официальные 32.94/200 подтверждены выводом самого теста.

## 5. Документация (X4) против кода

- `orbit-season.md`: §2 «Д-transport в сезонном EBM (X1)» (`:141-161`) —
  согласовано с `ebalance.py` (None/`±120`/D-путь/`±200`, пояса, `D_h`, `dy`);
  эмиттеры `planet.orbit/1` (`:170-176`) — сверены с `pipeline.py:194`,
  `mesh_pipeline.py:1188`, `state_export.py:868-909`; Q-ORBIT-02…05 помечены
  «закрыт» (`:291-296`) корректно; список тестов (`:240-248`) дополнен и
  реален (все перечисленные запущены rc=0).
- `sea-ice.md`: вход `adjacency` (`:56-…`), семантика связности «≥2 земляных
  ячеек, Q-ICE-02 закрыт» (`:84-92`), fallback проходов = 2 (`:53`), раздел
  «monthly wiring» (`:134-152`) — по пунктам совпадает с кодом X3a/X3b,
  экспорт `ice.flow_mask`/`cryosphere.flow_mask` (`:154-169`) — с
  `field_export.py`/`state_export.py`; V06 fix notes (`:210-…`) переписаны под
  факты X3 (старые формулировки «monthly не прокидывается / wiring отложен»
  удалены). Grep по контрактам «не прокидыва / annual-only / wiring отложен /
  ещё не написан / нет эмиттера» — 0 совпадений.
- `orbit-seasons-sea-ice-plan.md` §2a: строки X1–X4 (`:91-95`) с числами X1
  совпадают с замерами; отложенные residual и условие A5 (1440 → X6)
  зафиксированы (`:97-101`). Недочёты журнала — см. M-2.

## 6. Замечания

### Blocker
Нет.

### Major
Нет.

### Minor

| ID | Место | Дефект | Основание | Что исправить |
| --- | --- | --- | --- | --- |
| M-1 | `tools/planet-gen/planetgen/climate/mesh_pipeline.py:914-915` и `:953-955` | Устаревшие комментарии: «месячные поля не считаем (как в растровом конвейере — годовой срез)» и «месячный flow_mask не прокидывается в monthly ocean (API поддерживает, пайплайн — нет), что зафиксировано в контракте sea-ice.md» — противоречат соседнему коду X3b (monthly kwargs на `:927-934`, rerun `:968-977`) и контракту (`sea-ice.md:134-152` теперь документирует wiring как реализованный) | Комментарий прямо ссылается на контракт, которого больше нет; будущий читатель может «починить» код по ложному комментарию | Переписать оба комментария под фактическое поведение (E−P в mesh — годовой, но monthly-поля прокидываются; wiring реализован) — точечная правка, отдать фиксеру/docs-X4 через lead |
| M-2 | `docs/plans/orbit-seasons-sea-ice-plan.md:95` и §2a целиком | Строка X4 содержит «—» вместо существующего коммита `0c7c7da`; строка **X4b отсутствует** (коммит `0f26f6c` в журнале не зафиксирован; grep `X4b\|0f26f6c\|0c7c7da` по плану — 0 совпадений) | Журнал §2a — обязательный след исполнения задач X; пропуск X4b ломает трассируемость | Дописать хэши: X4 → `0c7c7da`, новая строка X4b → `0f26f6c` (map camelCase → `meta.orbit`) |
| M-3 | `docs/contracts/orbit-season.md:157, :277` | «raw до клэмпа ~488» не воспроизводится в документированном конфиге теста: реальный код даёт **550.5** (`b=2.09`, cycles≥2); 488 соответствует `b≈2.43` | Цитируется как факт «из теста», но тест (`test_ebalance_seasonal.py`) такой цифры не проверяет и не выводит | Уточнить конфигурацию замера или заменить на «raw ≈550 при b=2.09 (чувствительно к b)»; заголовочные числа не трогать — они верны |

### Наблюдения (не требуют действий)

- N-1: параллельный docs-коммит `c9f3a94` (ветка `docs-x4`) содержит то же
  содержимое, что `0c7c7da` (`git diff c9f3a94 0c7c7da -- docs/` пуст) —
  дубликат на неслитой ветке; на reviewed-ветке и `main` — `0c7c7da`.
- N-2: `test_field_export` 382.9 с > 90 с (процедурный ориентир) — раскрыто в
  §3; сетки малые, 1440×720 не задет.
- N-3: legacy-константы `C_OCEAN/C_LAND` (`ebalance.py:114-115`) и годовой
  legacy-путь сохранены — вне seasonal-пути, A5 m2 этим условием не покрывал.

## 7. Вердикт

**pass-with-fixes**

- Условия A5 1, 3, 4, 5 закрыты кодом X1/X2/X3a/X3b/X4b и документацией X4;
  условие 2 (1440×720) остаётся за X6 и в это ревью не входит.
- 16/16 точечных и регрессионных запусков rc=0; независимая проба
  воспроизводит все заголовочные числа X1.
- Блокирующих и major-замечаний нет; три minor (M-1 устаревшие комментарии
  `mesh_pipeline.py`, M-2 пропуски журнала плана X4/X4b, M-3 цифра raw ~488)
  — документационные, не влияют на поведение. Фиксация minor обязательна при
  следующем docs-касании (адресация: исполнитель X4/docs или фиксер — через
  lead; мне, reviewer-v07, правки кода и docs вне данного файла запрещены зоной).

## 8. Ограничения метода

- Модель ревьюера: `opencode/mimo-v2.6-flash-free` (по правилам — отлична от
  моделей исполнителей X1–X4b); замены модели не было (429/лимитов не
  возникало).
- Не выполнялось (по условиям задачи): полный `run_tests.py`, прогон
  1440×720, правки вне `docs/reviews/V07-orbit-seaice-residual-review.md`.
- Меш-проба X1 — конфиг-зависимая (см. §4); официальные меш-числа подтверждены
  выводом теста, а не моим реконструированным конфигом.
