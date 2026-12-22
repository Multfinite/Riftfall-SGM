# VEC-V3b-5c-R1: ocean surface transport на произвольных vector-доменах

Дата: 2026-12-22 (обновлено после recheck коммитом `3d352b4`)
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-5c (коммит `3d352b4` — фикс V3b-5c-F1), отчёт `docs/reviews/V3b-5c-ocean-transport.md`, код `tools/planet-gen/planetgen/vector_regions/domain_ocean.py`, тест `tools/planet-gen/tests/test_vector_ocean_transport.py`, источники `tools/planet-gen/planetgen/vector_regions/` (`domain_graph.py`, `transport.py`, `relief_builder.py`), реальные `tools/planet-gen/planetgen/climate/ocean.py`, `climate/solver.py`, дизайн `docs/plans/vector-regions-design.md` (§4 OCEAN-строка, §6, §9).

## Проверенные пункты

- Океан/маска: да. Базовая маска только `kind in ("ocean", "shelf")`
  (`domain_ocean.py:64-72`); домен `kind='lake'` с `is_water=True`
  исключается (проверено: synthetic-грейк kinds `ocean, ocean, lake, land`
  -> `water_mask=[True, True, False, False]`). Ява `is_water` override
  по-прежнему intersect-ится с базовой маской.
- Ветровое напряжение -> flux по shared BoundaryEdges, Helmholtz-проекция:
  да. `as_mesh`/`_MeshLike`-мост, реальный `climate.ocean.ocean_circulation_mesh`;
  длина flux == `g.n_edges`; max|div(flux)| после проекции ~1e-22; flux_residual = 0.
- u/v на центрах доменов: да (массивы длины n).
- SST/salinity/E-P: да (`t_ocean`/`sst`, `salinity_ppt`, `e_minus_p_kgm2`).
- Mixed layer clamp (1..1e4): да (0.0 -> 1.0, 1e9 -> 10000.0, 500.0 -> 500.0).
- Диагностика: да — flux_residual, divergence before/after, speed mean/max,
  sst min/max, salinity min/max (фильтр по `water_eff`, `domain_ocean.py:387`),
  n_water, n_ocean_domains, mass_conservation.
- Monthly (12,N): да; тест покрывает все monthly-формы
  (u/v/u_wind/v_wind/u_th/v_th/t_ocean/sst/t_anomaly/salinity/current_kind
  `(12,N)`, flux/flux_th/flux_total `(12,E)`, phi `(12,N)`) плюс
  детерминизм по u_month, v_month, flux_month, flux_total_month,
  t_ocean_month, salinity_ppt_month.
- Хуки: да. `external_flux` применяется во всех режимах
  (size n -> `u[water] += ef`; size E -> `flux_total += ef`);
  `thermohaline_flux` применяется только при `thermohaline=True`;
  wind-only zeroing (`u_total = np.where(water_eff, u_total, 0.0)`,
  domain_ocean.py:368) больше не стирает добавки хуков.
- Нет фантомных API; scope read-only (production climate и legacy `vector.py` не изменены).
- Пакет: `vector_regions/__init__.py` подключает `domain_ocean`
  (`from . import domain_ocean`, `from .domain_ocean import *`,
  `__all__`-расширение через `_do`); `ocean_circulation_domains` и aliases
  (`run_ocean`, `ocean_transport`, ...) доступны после `import planetgen.vector_regions`.

## Блокеры

Нет открытых блокеров. Закрыты в `3d352b4`:
1. thermohaline default `False` (`domain_ocean.py:177`), k_th -> 1e-12
   при wind-only (`:253`); по умолчанию u ≈ u_wind, u_th ≈ 0
   (проверено на t = linspace(5,25), u=3, v=0).
2. external_flux всегда применяется; thermohaline_flux только при
   thermohaline=True; wind-only reset (строки 368-370) не стирает
   добавки хуков.
3. Базовая маска только ocean/shelf (`:64-72`); lake с is_water=True
   исключён.
4. `domain_ocean` подключён в `vector_regions/__init__.py`.

## Остающиеся миноры (V3b-5d/V4-deferred)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/tests/test_vector_ocean_transport.py:95` | assert `speed <= 100.0` вместо реального лимита ветра 25 м/с (`climate/wind.py:86`); лимит ветра в ocean-ядре на этом уровне не применяется. | Слабая проверка «speed limit». | Уточнить/действительно проверить лимит (или задокументировать, что лимит задаётся на входе ветрового этапа). |
| `tools/planet-gen/tests/test_vector_ocean_transport.py:121` | Комментарий в тесте маски называет домен 2 «land», хотя это lake (kinds `ocean, ocean, lake, land`). | Мёртвая нет. | Поправить комментарий. |

## Проверенные факты

- Прогон `W:\Python\Python311\python.exe tools/planet-gen/tests/test_vector_ocean_transport.py` — rc=0, 10 тестов, `ALL OK`.
- max|div(flux)| после проекции ≈ 1e-22 (< 1e-6); `flux_residual` = 0.0; длина `flux` == `g.n_edges`.
- salinity min/max = диапазон по `water_eff` (проверено на emp=[10,-10,0,0,0]).
- График relief: kinds `['ocean','shelf','land','land','highland']` -> `water_mask=[True, True, False, False, False]`.
- external_flux: size n -> `u[water] += ef`; size E -> `flux_total += ef`; в т.ч. в wind-only режиме.
- thermohaline_flux: применяется только при `thermohaline=True` (`u[water] += th`); в wind-only режиме игнорируется (assert в тесте).
- `git diff --name-only 0c58459..3d352b4` = `docs/reviews/V3b-5c-F1-fixes.md`, `docs/reviews/V3b-5c-ocean-transport.md`, `domain_ocean.py`, `__init__.py`, тест. Production climate и legacy `planetgen/vector.py` не изменены.

## Вердикт

`pass` — строка: **V3b-5c ocean surface currents ACCEPTED для V3b-5d/V4**.

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b5c-r1).
