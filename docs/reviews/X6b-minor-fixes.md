---
id: reviews.x6b-minor-fixes
title: "X6b minor fixes (A6) — журнал плана §2a и fallback transport_d"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
executor: "fixer-a6 (HYAI/Fixer/Executor)"
model: "opencode-go/subq-savant-1.4-free"
branch: "ensemble-riftfall-sgm-polygonal-climate#dr00q2-fixer-a6"
source: "docs/audits/A6-orbit-seaice-residuals-audit.md (§7 N-1, N-2); задача task_mxswpiug_0011_pjgosw"
---

# X6b minor fixes (A6)

## Объём

Точечные правки по 2 minor из аудита A6 (pass-with-conditions). Логика/физика/тесты
не менялись. Зона (только эти файлы):
`tools/planet-gen/planetgen/climate/pipeline.py`,
`tools/planet-gen/planetgen/climate/mesh_pipeline.py`,
`docs/plans/orbit-seasons-sea-ice-plan.md`,
`docs/reviews/X6b-minor-fixes.md` (этот отчёт).

Инициализация (до работы): прочитаны глобальный `AGENTS.md`, `HYAI/core/agents/RELATIONS.md`
(граф связей и ворота), `docs/audits/A6-orbit-seaice-residuals-audit.md` (§7 N-1/N-2, §8),
`docs/plans/orbit-seasons-sea-ice-plan.md` (§2a), код `pipeline.py:454-470` и
`mesh_pipeline.py:625-650`, формат отчёта `docs/reviews/V07-minor-fixes.md`.

## N-1 — журнал плана: нет строк X5b и A6

**Проблема (A6 §7 N-1):** `docs/plans/orbit-seasons-sea-ice-plan.md:91-96` содержал журнал
только до X4b; строк X5b/V07 и хэша `0553f56` не было, аудита A6 (`1318f32`) тоже.

**Правка:** в §2a таблицу дополнены две строки:
- `X5b` → `0553f56` (закрытие 3 minor V07: docs/comments, годовой E−P в mesh monthly
  ocean, fallback `ice_ocean_passes`);
- `A6` → `1318f32` (аудит верхнего уровня, PASS-WITH-CONDITIONS; 1440×720 polygon rc=0,
  wall-clock 1021.527 с, perf total 472.168 с; moisture 212.9 / ocean 95.3 / wind 8.8;
  currents 55 линий warm 17 / cold 30 / neutral 8).

Ниже таблицы добавлен блок «Остаточные условия после A6»: числовой бюджет 1440 не
зафиксирован (wall-clock 1021.527 с против perf total 472.168 с), grid 1440×720 и
ice-off 1440 не измерены, пиковый RSS не измерен, `±200 °C` предохранитель оставлен.

**Доказательство (grep):**
```
grep -n "0553f56\|1318f32" docs/plans/orbit-seasons-sea-ice-plan.md
97:| X5b | Закрытие 3 minor V07 (...) | `0553f56` |
98:| A6 | Аудит верхнего уровня A6: остаточные условия A5 после X1–X5b | `1318f32` — PASS-WITH-CONDITIONS; ...
```

## N-2 — fallback `transport_d` не согласован с дефолтом PlanetParams

**Проблема (A6 §7 N-2):** в `pipeline.py:467` и `mesh_pipeline.py:640-642` fallback для
duck-typed params без поля был `1.1e13 / max(radius_m*radius_m, 1.0)` (= D_H/r², для
r=9556.5 км → ~0.12), тогда как дефолт `PlanetParams.transport_d_w_m2_k` = 3.0
(`params.py:111`). На CLI/PlanetParams-пути не срабатывает, но класс тот же, что чинили
для `ice_ocean_passes` в m2.

**Правка (только fallback-значение):**
```python
# pipeline.py:467
transport_d = float(getattr(params, 'transport_d_w_m2_k', 3.0))
# mesh_pipeline.py:640-641
transport_d = float(getattr(
    params, "transport_d_w_m2_k", 3.0))
```
Для настоящего `PlanetParams` (поле есть) поведение не меняется; duck-params без поля
получают дефолт 3.0. Остальная логика D-транспорта (поясной `D_h=D·r²` в `ebalance.py`)
не тронута.

**Доказательство (grep, после правки):**
```
grep -rn "1.1e13" planetgen/climate/pipeline.py planetgen/climate/mesh_pipeline.py   → нет совпадений
grep -n "transport_d_w_m2_k" planetgen/climate/pipeline.py planetgen/climate/mesh_pipeline.py
pipeline.py:467:    transport_d = float(getattr(params, 'transport_d_w_m2_k', 3.0))
mesh_pipeline.py:641:        params, "transport_d_w_m2_k", 3.0))
```

`git diff --stat` до добавления отчёта: 3 файла, +8/−1 план, +1/−1 mesh_pipeline, +1/−1 pipeline.

## Проверки

| Проверка | Команда | Результат |
|---|---|---|
| Компиляция | `python -m py_compile planetgen/climate/pipeline.py planetgen/climate/mesh_pipeline.py` | rc=0 |
| Параметры | `python -X utf8 tests/test_params_orbit_ice.py` | rc=0, 0.19 с |
| Raster pipeline | `python -X utf8 tests/test_pipeline_orbit_season.py` | rc=0, 54.63 с (внутренний таймер 54.3 с) |
| Mesh pipeline | `python -X utf8 tests/test_mesh_pipeline_orbit_season.py` | rc=0, 4.81 с (внутренний таймер 4.52 с; `a_season tilt0 max=3.553e-15; tilt23.44 high max=32.961`) |

Соседний функционал не затронут: обе правки меняют только default-аргумент `getattr`
(диф выше), тесты растрового и меш-пути зелёные, `test_params_orbit_ice` зелёный.

## Ограничения / примечания

- Полный `run_tests.py` и прогон 1440×720 не запускались: 1440 уже измерен в A6, кодовый
  путь `PlanetParams` (поле есть) не меняется, fallback касается только duck-params.
- Логику, физику, тесты, `approved` не трогал; других файлов вне зоны не менял.

## Итог

Оба minor (N-1, N-2) закрыты. Блокеров/major не вводилось.
