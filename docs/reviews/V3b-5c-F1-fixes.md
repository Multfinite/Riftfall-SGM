# V3b-5c-F1 fixes: domain_ocean blockers + minors

Дата: 2026-12-22
Исполнитель: Fixer | Executor (fixer-v5c), команда polygonal-climate.
Вход: отчёт ревью `docs/reviews/V3b-5c-R1-ocean-transport-review.md`.
Изменённые файлы:
- `tools/planet-gen/planetgen/vector_regions/domain_ocean.py`
- `tools/planet-gen/planetgen/vector_regions/__init__.py`
- `tools/planet-gen/tests/test_vector_ocean_transport.py`
- `docs/reviews/V3b-5c-ocean-transport.md`

Production climate и legacy `planetgen/vector.py` не изменены.

## Блокер 1 — thermohaline default

- Место: `domain_ocean.py:178` (параметр `_run_ocean(... thermohaline=...)`).
- До: `thermohaline=True`.
- После: `thermohaline=False` (wind-driven only по умолчанию; `k_th -> 1.0e-12`).
- Проверка: `grep -n "thermohaline=" tools/planet-gen/planetgen/vector_regions/domain_ocean.py` -> `thermohaline=False, thermohaline_flux=None, external_flux=None,`.

## Блокер 2 — хуки в wind-only

- Место: `domain_ocean.py:334-372`.
- До: блок `if not thermohaline:` перезаписывал `res["u"]/res["v"]` через `u_wind/v_wind` и сбрасывал `u_total`, отбрасывая `thermohaline_flux`/`external_flux`.
- После: wind base из результата ядра; `thermohaline_flux` применяется только при `thermohaline=True`; `external_flux` применяется всегда (n -> u на water, E -> flux_total); wind-only zeroing `np.where(water_eff, u_total, 0.0)` без замены на u_wind/v_wind.
- Проверка тестом `test_hooks_flux`: external_flux size n/E работают в wind-only; thermohaline_flux игнорируется в wind-only.

## Блокер 3 — маска океана

- Место: `domain_ocean.py:65-69` (`_coerce_ocean_water`).
- До: `base = kind in ("ocean","shelf") or is_water`.
- После: `base = kind in ("ocean","shelf")` only; `is_water` только как intersect-оверайд.
- Проверка: `_synthetic_graph` с доменом `kind='lake'`, `is_water=True`; `test_ocean_mask_excludes_land_inland` -> `wm=[True,True,False,False]`.

## Блокер 4 — подключение в пакет

- Место: `vector_regions/__init__.py`.
- До: нет `domain_ocean`.
- После: `from . import domain_ocean`, `from .domain_ocean import *`, расширение `__all__`.
- Проверка: `import planetgen.vector_regions as vr; vr.domain_ocean` и `'ocean_circulation_domains' in vr.__all__` -> True, без ImportError.

## Миноры

- `SPEED_LIMIT_MS` удалён из `domain_ocean.py` (строка 42 и `__all__`).
- `salinity_min/max` фильтруется по `water_eff` единообразно (broadcast скаляра).
- Удалён мёртвый `pass` в `test_flux_divergence_conservation`.
- Тест маски дополнен доменом `kind='lake'`.
- Monthly тест расширен: дополнительные поля (u_wind/v_wind/u_th/v_th/sst/t_anomaly/flux_th/flux_total/phi) + finite + determinism.
- Добавлен тест `test_hooks_flux` для external_flux/thermohaline_flux (обе размерности, wind-only).
- Отчёт `V3b-5c-ocean-transport.md` приведён в соответствие (result keys/aliases, hook behavior, monthly diag).

## Результаты тестов

- `W:\Python\Python311\python.exe tools/planet-gen/tests/test_vector_ocean_transport.py` -> rc=0, 10 тестов, `ALL OK`.
- Регрессии: energy, wind, water, transport bridge, domain aggregation, relief builder, foundation -> rc=0.
- `import planetgen.vector_regions` -> без ImportError.

Не коммитить (лид коммитит).