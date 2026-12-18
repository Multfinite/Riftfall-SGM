---
id: plans.orbit-seasons-sea-ice
title: "План: орбита, сезоны и морской лёд с перешейками (декомпозиция под бесплатные модели)"
type: plan
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-18"
question: "Как разбить орбитально-сезонную и ледовую модель на атомарные задачи, максимально распараллелить их и провести через ревью/аудит HYAI?"
reader: "Владелец (ревью), ПВУ/ПУО, КВУ/КУО, исполнители и ревьюеры"
source: "docs/design/orbit-seasons-sea-ice/README.md; docs/design/orbit-seasons-sea-ice/01-class.md..05-component.md; tools/planet-gen/planetgen/{params.py,climate/*.py,state_export.py,field_export.py,cli.py}"
---

# План: орбита, сезоны, морской лёд — декомпозиция и параллелизм

## 1. Принцип нарезки

- **Одна задача = один файл (или один новый модуль) + один тестовый файл**; задача
  помещается в контекст бесплатной модели (subq-savant / beam-contributor /
  glyph-cluster / iceman-contributor / flint), без чтения всего репозитория.
- **Файловое владение:** в одной волне никакие две задачи не меняют один файл;
  все тесты — новые файлы (кроме явно указанных), чтобы не было merge-конфликтов.
- **Контракт впереди кода:** интерфейсы и имена полей берутся из
  `docs/design/orbit-seasons-sea-ice/README.md §4–§5`; агент не придумывает свои
  имена и не меняет чужие модули.
- **Модели:** все задачи 1–2 волн — бесплатные модели (ротация пулов, чтобы не
  упираться в квоту): `opencode-go/subq-savant-1.4-free`,
  `commandcode/beam-contributor:free`, `commandcode/glyph-cluster:free`,
  `opencode-go/iceman-contributor-free`, `commandcode/flint-v1.1:free`.
  При 429/недоступности — смена модели через КВУ/КУО по HYAI-MOD-13.
- **Никакой физики/зависимостей вне зоны**; `numpy`/stdlib, без scipy; существующие
  тесты и растровый путь не ломать.
- **Ревью/аудит:** ревьюер и аудитор всегда на модели, отличной от исполнителей
  (HYAI-MOD-20); для дешёвых задач — точечное ревью и финальный аудит.

## 2. Задачи

### Волна 1 — foundation (8 независимых задач, стартуют параллельно)

| ID | Задача | Файлы (владелец) | Модель (старт) | Зависит |
| --- | --- | --- | --- | --- |
| P1 | `OrbitConfig` + Кеплер/месяцы/поток | `planetgen/orbit.py` (новый), `tests/test_orbit.py` (новый) | `subq-savant-1.4-free` | — |
| P2 | Поля/дефолты/валидация новых параметров + `to_dict` | `planetgen/params.py`, `tests/test_params_orbit_ice.py` (новый) | `beam-contributor:free` | — |
| P3 | Чистая модель морского льда и масок | `planetgen/climate/ice.py` (новый), `tests/test_ice.py` (новый) | `glyph-cluster:free` | — |
| P4 | Альбедо с `ice_fraction` (optional) | `planetgen/climate/albedo.py`, `tests/test_climate_albedo_ice.py` (новый) | `iceman-contributor-free` | — |
| P5 | Влага: подавление испарения льдом (optional) | `planetgen/climate/moisture.py`, `tests/test_moisture_ice.py` (новый) | `flint-v1.1:free` | — |
| P6 | Океан: optional `flow_mask_month`/`flow_mask` | `planetgen/climate/ocean.py`, `tests/test_ocean_flow_mask.py` (новый) | `subq-savant-1.4-free` | — |
| P7 | Поверхность: сезонный T из `t_month` + `a_season` diag | `planetgen/climate/surface.py`, `tests/test_surface_seasonal.py` (новый) | `beam-contributor:free` | — |
| P8 | Сезонная линейная аномалия EBM (упрощённо: `C·dT'/dt = dF − B·T'`, без переписывания старого 1D-спектрального EBM) | `planetgen/climate/ebalance.py`, `tests/test_ebalance_seasonal.py` (новый) | `glyph-cluster:free` | — |

### Волна 2 — стыковка стадий и экспорт (после P1–P8)

| ID | Задача | Файлы | Зависит |
| --- | --- | --- | --- |
| P9 | INSOLATION: OrbitConfig, время-взвешенные месяцы, перигелий | `climate/insolation.py`, `tests/test_climate_insolation_orbit.py` | P1 |
| P10 | `field_export.py`: поля `ice.*` (год/месяцы) | `field_export.py`, `tests/test_field_export_ice.py` | P3 |
| P11 | `state_export.py`: `cryosphere.sea_ice_fraction` из модели + `ice_bridge_mask` | `state_export.py`, `tests/test_state_export_ice.py` | P3 |
| P12 | CLI `--set` проверка/явные параметры + `cli` help | `cli.py`, `tests/test_cli_orbit_ice.py` | P2 |
| D1 | Контракт `docs/contracts/orbit-season.md` | новый docs-файл | P1/P2 |
| D2 | Контракт `docs/contracts/sea-ice.md` | новый docs-файл | P3/P6 |

### Волна 3 — интеграция в оркестраторы (2 параллельные линии, затем ice-проход)

| ID | Задача | Файлы | Зависит |
| --- | --- | --- | --- |
| R1a | Raster pipeline: orbit + сезонный EBM/surface (без ice) | `climate/pipeline.py`, `tests/test_pipeline_orbit_season.py` | P1,P2,P7,P8,P9 |
| R2a | Mesh pipeline: orbit + сезонный EBM/surface (без ice) | `climate/mesh_pipeline.py`, `tests/test_mesh_pipeline_orbit_season.py` | P1,P2,P7,P8,P9 |
| R1b | Raster pipeline: ice feedback (albedo/moisture/ocean mask, ice_ocean_passes) | `climate/pipeline.py`, `tests/test_pipeline_ice_feedback.py` | R1a,P3,P4,P5,P6 |
| R2b | Mesh pipeline: ice feedback + поля `planet.sea-ice/1` | `climate/mesh_pipeline.py`, `tests/test_mesh_pipeline_ice_feedback.py` | R2a,P3,P4,P5,P6 |
| R3 | Сборка `report.orbit`/`report.seaIce` + совместимость state/field | `climate/mesh_pipeline.py`, `pipeline.py` — выполняется только после R1b/R2b (минимальный патч) | R1b,R2b,P10,P11 |

### Волна 4 — проверки, ревью, фиксы, аудит

| ID | Задача | Модель |
| --- | --- | --- |
| T1 | e2e тесты grid+polygon (orbit/ice/поля/контракты), полный planet-gen прогон | тест-раннер/исполнитель |
| V06 | Ревью всего дизайн-кода и тестов (≠ deepseek/free исполнителей) | бесплатная ≠ исполнителей |
| F04 | Фиксы по V06 (если нужны) | бесплатная ≠ ревьюера |
| A5 | Финальный аудит АВУ (после V06/F04) | бесплатная ≠ исполнителей/ревьюера/фиксера |

## 2a. Статус исполнения (журнал)

Все волны исполнены агентами на бесплатных моделях; каждая задача — один файл + свой тест.

| Волна | Задачи | Результат |
| --- | --- | --- |
| 1 | P1–P8 | смержены: `c35002e` (orbit.py, 86 ok), `4bdbddc` (params, ok), `96814cc` (ice.py, 77 ok), `98c50db` (albedo, 31 ok), `64edca0` (moisture, ok), `a98bfaf` (ocean mesh flow_mask, 39 ok), `81ac295` (surface seasonal, ok), `eb3cebd` (ebalance seasonal, 44 ok) |
| 2 | P9–P12, D1, D2 | `954f5b8` (insolation orbit, 29 ok), `7cf21bd` (field_export ice.*, ok), `5976f8b` (state_export ice+fallback, 26 ok), `253d947` (cli --set/dump-params, ok), `318f321` (orbit-season.md), `c57dadf` (sea-ice.md) |
| 3 | R1a, R2a, R2b, P6r, R1b, R3 | `1a2997f` (raster orbit/season), `a0560ea` (mesh orbit/season), `081f3be` (mesh ice feedback, 23 ok), `ab8e5fd` (raster ocean flow_mask, 44 ok), `202aab4` (raster ice feedback, 3.0 с), `b653d44` (report.orbit/seaIce + mesh report proxy, 72 ok) |
| 4 | T1, V06, F04, V06R, A5 | `9684890` (e2e orbit/ice, 72 ok; тестовая правка cloud tolerance), `5f1e2d6` (V06: pass-with-fixes, 1 blocker/6 major/7 minor), `2813f8c` (F04: B1+M1–M6+minor), `3a8debe` (V06R: PASS — B1/M2–M5/m3–m6 closed; M1/M6/m1/m2/m5 partial), `bae8fce` (A5: PASS-WITH-CONDITIONS — B1 закрыт; REQ-O2/O3/I1/I2 закрыты, O1/I3/I4/C1 частично с residual) |
| X1 | D-transport в сезонном EBM | `a1a84c9` — D-транспорт: суша S0=8710 66.8, вода S0=8710 24.3, суши S0=1361 10.4; меш max_high 32.94 при D=3 против 200.0 при D=1e-6 |
| X2 | connectivity ice-bridge (adjacency `grid4`/list) + экспорт `ice.flow_mask` | `2d75ee0` |
| X3a | raster: D, grid4 adjacency, monthly wiring | `915b081` |
| X3b | mesh: D, belts, adjacency list, monthly wiring | `62303f5` |
| X4 | Обновление docs (orbit-season.md, sea-ice.md, план §2a) | `0c7c7da` (контракты) |
| X4b | `meta.orbit` из camelCase `planet.orbit/1` (state_export) | `0f26f6c` |
| X5b | Закрытие 3 minor V07 (docs/comments, годовой E−P в mesh monthly ocean, fallback `ice_ocean_passes`) | `0553f56` |
| A6 | Аудит верхнего уровня A6: остаточные условия A5 после X1–X5b | `1318f32` — PASS-WITH-CONDITIONS; 1440×720 polygon rc=0, wall-clock 1021.527 с, perf total 472.168 с (moisture 212.9 / ocean 95.3 / wind 8.8); currents 55 линий (warm 17 / cold 30 / neutral 8) |

Остаточные условия после A6 (не блокеры уже смерженного кода, см. `docs/audits/A6-orbit-seaice-residuals-audit.md` §8):
- числовой бюджет 1440 не зафиксирован: wall-clock 1021.527 с против perf total 472.168 с (разрыв — неотаймированные сезонно-ледовые проходы и CLI-стадии);
- замеры grid 1440×720 и ice-off 1440 не сняты;
- пиковый RSS 1440 не измерен;
- абсолютный предохранитель `±200 °C` на экстремумах D-пути оставлен осознанно.

Отложено осознанно (residual, зафиксировано в отчётах V06/F04/V06R/A5, вердикт A5 PASS-WITH-CONDITIONS):
- физическое значение абсолютного предохранителя на экстремумах — `±SEASONAL_T_MONTH_ABS_LIMIT_C = ±200` °C (если применимо к модели);
- замер/бюджет 1440×720 не снят (входит к задаче X6).

Условия A5 до продуктового/краевого использования: (1) замер 1440×720.

## 3. Матрица файлового владения

| Файл | Владелец в волне |
| --- | --- |
| `planetgen/orbit.py` | P1 |
| `planetgen/params.py` | P2 |
| `planetgen/climate/ice.py` | P3 |
| `planetgen/climate/albedo.py` | P4 |
| `planetgen/climate/moisture.py` | P5 |
| `planetgen/climate/ocean.py` | P6 |
| `planetgen/climate/surface.py` | P7 |
| `planetgen/climate/ebalance.py` | P8 |
| `planetgen/climate/insolation.py` | P9 |
| `planetgen/field_export.py` | P10 |
| `planetgen/state_export.py` | P11 |
| `planetgen/cli.py` | P12 |
| `planetgen/climate/pipeline.py` | R1a → R1b → R3 |
| `planetgen/climate/mesh_pipeline.py` | R2a → R2b → R3 |
| `docs/contracts/orbit-season.md` | D1 |
| `docs/contracts/sea-ice.md` | D2 |

## 4. Критерии готовности волны 1

- Каждый агент отчитался, тесты его файла зелёные, diff не выходит за зону.
- P1–P8 слиты в `main` (по очереди, fast-forward/merge), после слияния — быстрый
  smoke всех новых тестов.
- После P1–P8 создаются задачи волны 2 (уже с зависимостями на конкретные ID
  доски) и запускаются параллельно; P9/P10/P11/P12/D1/D2 не пересекаются по файлам.
- Вопросы/блокеры — через КУО/КВУ; модель при 429 меняется только с отметкой
  (HYAI-MOD-13).

## 5. Критерии приёмки итога

- `REQ-O1..O3`, `REQ-I1..I4`, `REQ-C1` из `README.md §3` закрыты тестами и
  отчётами ревью/аудита.
- `python tools/run_tests.py --include planet-gen` зелёный (полный прогон),
  e2e grid+polygon и экспорт полей/state/контрактов подтверждены.
- Ревью V06 и аудит A5 пройдены; ограничения/открытые Q зафиксированы.
