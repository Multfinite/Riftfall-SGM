---
id: contracts.world-sim-budgets
title: "Контракт: бюджеты и проверки для генерации (t=0) и симуляции (tick)"
type: contract
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-09"
question: "Какие физические бюджеты контролировать в начальных условиях и на каждом тике симуляции"
reader: "Разработчики GEN-0/SIM-0, QA"
source: "Требование владельца 2026-12-09; climate pipeline (energy/moisture/ocean mass balance)"
---

# Бюджеты мира (energy / water / mass / ice)

## Зачем

- GEN-0: начальные условия должны быть согласованы (не «красивые», но физически противоречивые).
- SIM-0: каждый тик проверяется на дрейф/взрыв/утечки; ошибка бюджета = сигнал о баге плагина или численной схемы.

## Отчёт `planet.budget-report/1`

```json
{
  "schema": "planet.budget-report/1",
  "t": 0,
  "dtSeconds": 86400,
  "status": "ok|warn|fail",
  "checks": [
    {"id":"water.global.mass", "status":"ok", "value":0.0, "abs":1e-6, "rel":0.0, "limitAbs":1e-3, "units":"kg"}
  ],
  "bySphere": {"atmosphere": {...}, "hydrosphere": {...}}
}
```

## GEN-0 (t=0) минимальные проверки

| Бюджет | Проверка | Допуск (MVP) |
| --- | --- | --- |
| Water mass | `sum(precip) - sum(evap) - Δatmo_water - runoff_to_ocean` ~ 0 (в рамках модели) | относит. <= 1e-3 за расчётный период |
| Energy | EBM/радиационный баланс сошёлся (нет NaN, |TOA imbalance| в ожидаемом коридоре) | диагностический порог в report |
| Ocean salt proxy | средняя солёность в пределах физического диапазона после E-P корректировки | 0..50 psu, drift от ref в лимите |
| Cryosphere | `sea_ice_fraction` в [0,1], `snow_swe>=0`, согласованность с T/albedo | диапазоны + маски |
| Numeric | нет NaN/Inf, значения в диапазонах (T, precip, cloud, moisture, salinity) | 0 нарушений |

## SIM-0 (каждый тик) минимальные проверки

| Бюджет | Формула/инвариант | Действие при fail |
| --- | --- | --- |
| Global water | `Δ(ocean+lake+soil+groundwater+snow+ice+atmo_water) = P-E+external_sources-sinks-residual` | fail (или tolerant warn) |
| Surface water | `soil_moisture>=0`, `lake_level` не отриц., `river_discharge>=0` | clamp запрещён молча; только через плагин с отчётом |
| Energy | `Δ(heat_land + heat_ocean_mixed + latent/phase_terms_accounted) ~= net_radiative_flux*dt*area` | warn/fail по порогу |
| Sea ice/snow | масса/фракция консистентны: melt/freeze сохраняют воду/фазу | fail |
| Salinity | изменение солёности соответствует freshwater flux (E-P-runoff-ice) | warn/fail |
| Mass conservation | суммарная масса воды по всем резервуарам не дрейфует выше лимита | fail |

## Политика порогов

- Пороги задаются конфигом: `budget.energy.rel_tol`, `budget.water.rel_tol`, `budget.abs_tol`.
- MVP дефолты: `rel_tol=1e-3` (water/mass), `energy rel_tol=5e-2` (пока coarse model), `abs_tol` по полю.
- Каждый чек пишет: значение, допуск, норму, виновный плагин/фазу (если локализуемо).

## Диагностика для отладки

- Разбивка по сферам и по плагинам (`provided_fluxes`, `consumed_fluxes`).
- Топ-ячейки по нарушению бюджета (lat/lon/index).
- Тренд дрейфа по тикам (для SIM-0): `cumulative_drift`.
