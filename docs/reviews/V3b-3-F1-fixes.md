# V3b-3-F1 — закрытие блокеров V3b-3-R1 (E-P source/sink + water transport hardening)

Дата: 2026-12-20. Исполнитель фикса: `fixer-vec3` (commandcode/beam-contributor:free); lead-приёмка и коммит — лид. Контекст: серверный рестарт и таймаут транспорта слота в конце работы; правки на диске завершены и проверены лидом статически + import/compile, отчёт дописан лидом, т.к. слот не успел создать файл.

Ревью: `docs/reviews/V3b-3-R1-sources-sinks-review.md` (verdict fail → B1/B2 + M1–M8).

## Закрыто

- **B1 — отсутствующий `Mapping` (NameError на aggregation/domain_inputs):**
  в `planetgen/vector_regions/domain_transport.py` добавлен `from collections.abc import Mapping`;
  исправлено нечитаемое/ошибочное полевое условие isinstance на корректное
  `isinstance(agg, Mapping) and agg and any(not isinstance(v, Mapping) for v in agg.values())`.
  Лид-проверка: `py_compile` domain_transport.py / __init__.py / теста — `COMPILE_RC=0`;
  `import planetgen.vector_regions.domain_transport` — `IMPORT_OK True True True`
  (`water_transport_step`, `transport_water`, `upwind_mass_flux`).

- **B2 — sink не ограничен доступной массой (молчащая потеря / нарушение бюджета):**
  source/sink применяются после transport; доступная для снятия масса
  `available_state = w + dt*source_arr`; `max_sink_rate = where(available_state>0, available_state/dt, 0)`;
  `sink_actual = minimum(sink_arr, max_sink_rate)`; превышение запроса sink над доступным
  не снимается молча — считается `sink_unmet_rate/sink_unmet_mass`, поле добавлено в результат шага;
  `sink_mass` учитывает только фактически снятое. Неотрицательность сохранена.

- **Миноры/чистка, которые фиксер успел внести:**
  - валидация длин границ и `area>0` в `cfl_substep_count` (finite `length_m`/`shared_length_m`/`normal_azimuth`);
  - ручной override `force_n_sub`: пересчёт/безопасный clamp до требуемого `n_sub` + `cfl_warning`, без молчащей потери массы;
  - дополнен docstring `transport_water`/`water_transport_step` (E-P, source/sink, clamp, CFL, substeps, инварианты);
  - убран дублирующий `from . import domain_transport` в `vector_regions/__init__.py` (M7);
  - упрощён сложный field-mapping if (часть M1/M2).

## Не закрыто в этом микро-фиксе (отложено на V3b-4 test/lint hardening, не блокеры)

- **M8 — новые явные тест-кейсы** (domain_inputs/aggregation путь, source_rate, sink_rate, negative E-P,
  sink > available mass, edge length validation, прямые проверки mass_balance/upwind-значений/antisymmetry):
  таймаут слота не позволил добавить; существующие E-P/source-sink тесты из exec-v3b3
  (`test_vector_water_transport.py`, +135 строк в коммите 21d2673) и регрессии
  transport_bridge/domain_aggregation/relief_builder/foundation, по отчёту фиксера и независимого
  ревьюера flint, зелёные `rc=0`; post-F1 полный прогон лида был медленным и ушёл в фон
  (`sh_29950c97`), import/compile зелёные. Новые кейсы и проверка clamp-поведения — первый пункт V3b-4.
- **M4 — неиспользуемые параметры `mass_balance(flux, dt_seconds)`:** использовать в расчёте либо
  убрать при V3b-4; текущая mass_balance helper-функция не ломает вызовы.

## Границы

Production climate (`mesh/solver/wind/moisture/ocean/mesh_pipeline/sampling/regions/polygons/field/hydro/isobands`),
legacy `planetgen/vector.py` и прочие vector_regions модули поведенчески не менялись; правки
аддитивны в `domain_transport.py` + `__init__.py` (экспорт) + тест. Сеть/pip/рекурсивные сканы `Q:\`/git push
агентом не выполнялись; spherely 0.1.1 глобально в `W:\Python\Python311`.

Файлы: `domain_transport.py`, `vector_regions/__init__.py`, `tests/test_vector_water_transport.py`,
ревью `docs/reviews/V3b-3-R1-sources-sinks-review.md`. Коммит лида — после приёмки; independent
re-review V3b-3-R1R — финальное подтверждение B1/B2.
