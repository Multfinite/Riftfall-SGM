---
id: reviews.v07-minor-fixes
title: "V07 minor fixes (X5b) — закрытие M-1/M-2/M-3"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
executor: "fixer-v07 (HYAI/Fixer/Executor)"
model: "commandcode/glyph-cluster:free"
branch: "ensemble-riftfall-sgm-polygonal-climate#dr00q2-fixer-v07"
source: "docs/reviews/V07-orbit-seaice-residual-review.md (§6 M-1..M-3); задача task_mxsvcsxa_000o_wx865a"
---

# V07 minor fixes (X5b)

## Объём

Точечные правки по 3 minor из V07 (pass-with-fixes). Логика/физика/тесты не менялись.
Зона (только эти файлы): `tools/planet-gen/planetgen/climate/mesh_pipeline.py` (комментарии),
`docs/contracts/orbit-season.md`, `docs/plans/orbit-seasons-sea-ice-plan.md`,
`docs/reviews/V07-minor-fixes.md` (этот отчёт).

Инициализация (до работы): прочитаны `W:/Repositories/HYAI/AGENTS.md` (глобальный),
`HYAI/core/agents/RELATIONS.md`, `docs/reviews/V07-orbit-seaice-residual-review.md` (§M-1..M-3),
код `mesh_pipeline.py` (строки ~914-956, 927-939, 968-977) и контракты/план.

## M-1 — устаревшие комментарии `mesh_pipeline.py`

**Проблема (V07):** комментарии над OCEAN (914-915) и блок 7b (953-955) утверждали
«monthly поля не считаем / annual-only, monthly flow_mask не прокидывается», что
противоречит X3b (monthly kwargs :927-934, rerun :968-977) и контракту `sea-ice.md` §Monthly wiring.

**Факт по коду (проверено чтением):**
- при `ice_cfg.enabled` в первый вызов OCEAN передаются `flow_mask`, `flow_mask_month`,
  `u_month`, `v_month`, `t_month` (:927-939);
- в rerun (7b, passes>1) передаются те же monthly-поля + `flow_mask_annual` (:968-977);
- E−P — годовой (`e_minus_p` из годового `moist["evap_mm_year/precip_mm_year"]`, :916-918);
  mesh monthly E−P не прокидывается (MOISTURE отдаёт годовой E−P) — это сохранено.

**Правка (только комментарии):**
- 914-918: уточнено, что E−P годовой; при ice enabled OCEAN вызывается monthly
  (u/v/t_month + flow_mask_month, X3b), `sst_month` обновляет лёд; annual `flow_mask`
  передаётся отдельно; mesh monthly E−P не прокинут, в ocean month используется годовой E−P.
- 953-958: уточнено, что при ice enabled OCEAN вызывается monthly (u/v/t_month + flow_mask_month,
  sst_month обновляет источник льда), annual ключи (`flow_mask`, `t_sfc`) передаются отдельно;
  E−P в mesh годовой; ссылка на `sea-ice.md §Monthly wiring`.

**Доказательство (после правки, grep по смыслу):**
- `Select-String mesh_pipeline.py -Pattern "annual-only; месячный flow_mask"` → нет совпадений.
- `Select-String mesh_pipeline.py -Pattern "monthly-режиме|Monthly wiring|flow_mask_month"` → строки 916, 931, 974 (код/новый комментарий) присутствуют.

## M-2 — журнал плана X4/X4b

**Правка:** в `docs/plans/orbit-seasons-sea-ice-plan.md` §2a:
- строка X4: добавлен коммит `0c7c7da` (контракты);
- добавлена строка X4b: `0f26f6c` (`meta.orbit` из camelCase `planet.orbit/1`, state_export).

**Доказательство:**
```
Select-String orbit-seasons-sea-ice-plan.md -Pattern "X4b|0f26f6c|0c7c7da"
95:| X4 | Обновление docs (orbit-season.md, sea-ice.md, план §2a) | `0c7c7da` (контракты) |
96:| X4b | `meta.orbit` из camelCase `planet.orbit/1` (state_export) | `0f26f6c` |
```

## M-3 — `raw ~488` в `orbit-season.md`

**Проблема (V07):** `raw ~488` не воспроизводится в документированном конфиге теста
(реальный код даёт 550.5 при b=2.09, cycles>=2); 488 соответствует b≈2.43.

**Правка:** оба вхождения (строки контекста §2/§5, тот же конфиг: суша, S0=8710, D-transport X1)
заменены на воспроизводимое значение с явным конфигом:
`raw without D ≈550 K, b=2.09 W/m2/K, cycles=2, alpha=0.2, S0=8710, tilt=23.44°`.
Заголовочные числа (120.0 / 66.8 / 24.3 / 10.4 / 32.94 / 200.0) не менялись.

**Доказательство:**
- `Select-String orbit-season.md -Pattern "488" -SimpleMatch` → совпадений нет.
- Обе строки теперь содержат `raw without D ≈550 K, b=2.09 W/m2/K, cycles=2, alpha=0.2, S0=8710, tilt=23.44°`.

## Ограничения / примечания

- Логику, физику, тесты, approved не трогал.
- Число 550 K взято из V07 §4 (независимая проба ревьюера, тот же конфиг: b=2.09, cycles=2, alpha=0.2, S0=8710, tilt=23.44); отдельный численный прогон не выполнялся (необязателен по задаче).
- `git diff --stat` до добавления отчёта: только 3 файла (mesh_pipeline.py, orbit-season.md, план); с отчётом — 4.

## Итог

Все 3 minor (M-1, M-2, M-3) закрыты. Блокеров/major не вводилось.
