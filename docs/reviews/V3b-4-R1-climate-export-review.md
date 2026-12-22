# VEC-V3b-4-R1: domain climate classification + dissolved vector export

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-4 (commit `337e60b`), отчёт `docs/reviews/V3b-4-climate-export.md`, код `tools/planet-gen/planetgen/vector_regions/domain_climate.py`, `tools/planet-gen/planetgen/vector_regions/vector_export.py`, тест `tools/planet-gen/tests/test_vector_climate_export.py`.

## Проверенные пункты
- Классификация: частично — B1 закрыт; B4 закрыт; B5 закрыт как TO-BE; B7 закрыт; B8 открыт.
- Экспорт: частично — B2 закрыт; B3 закрыт; B6 частично закрыт (исключения теперь raise, но остаются пустевые fallback в `vector_export.py:327` и `:341`); B8 открыт.
- Reuse V1b: частично — B6 не полностью закрыт.
- Тесты: не закрыты (B8).
- Границы: да.
- Нет network/pip/git/push: да.

## Блокеры
1. B1 — закрыт: aridity label использует `f"aridity-{code}"` (`domain_climate.py:446-449`).
2. B2 — закрыт: `"unit": units` (`vector_export.py:350-355`).
3. B3 — закрыт: `_is_water_list` поддерживает 2D water mask через `_da.sample_inputs_to_domains` (`vector_export.py:96-120`).
4. B4 — закрыт: `_coerce_per_domain` и `_precip_list` пробрасывают ошибки агрегации 2D raster (`domain_climate.py:78-84`; `vector_export.py:168-184`).
5. B5 — закрыт как TO-BE: `sbar_month=300.0` документирован комментарием (`domain_climate.py:412-416`).
6. B6 — частично закрыт: исключения dissolve/antimeridian теперь пробрасываются с контекстом, но остаются пустевые fallback в `vector_export.py:327` и `:341`.
7. B7 — закрыт: исключение вокруг `classify_cells` пробрасывается как ValueError (`domain_climate.py:418-424`).
8. B8 — открыт: тесты не покрывают aridity scheme, units parameter, 2D water mask, провал 2D-растра, antimeridian crossing, polygon count << domains, area coverage land-only.

## Миноры
- M1 открыт: sea_level парсится, но не используется (`domain_climate.py:294-297`, `:468`, `:477`).
- M4 открыт: `Domain` неиспользуем в `domain_climate.py:25`.

## Проверенные факты
- `tests/test_vector_climate_export.py` — rc=0, 12 тестов, `ALL VEC-V3b-4 TESTS OK`.
- Basic export: 2 features; water excluded: 3 land domains; precipitation banded: 3 features.
- Antimeridian-safe: разности долгот <= 180°, но crossing polygon не создан.
- JSON валиден.
- Dissolve и antimeridian используют реальные V1b функции.
- Production climate и legacy `vector.py` не изменены.

## Вердикт
`fail` (доработать) — B6 частично открыт, B8 открыт, M1/M4 открыты.

## V3b-4-R1R (подтверждение)
- B1 закрыт: label aridity = `f"aridity-{code}"`.
- B2 закрыт: `"unit": units`.
- B3 закрыт: 2D water mask поддерживается через domain_aggregation.
- B4 закрыт: 2D raster aggregation ошибки пробрасываются как ValueError.
- B5 закрыт как TO-BE: константа sbar_month=300.0 явно документирована.
- B6 частично закрыт: исключения dissolve/antimeridian пробрасываются с контекстом; остаются пустевые fallback на `vector_export.py:327` и `:341`.
- B7 закрыт: исключение classify_cells пробрасывается как ValueError.
- B8 открыт: тесты не расширены.
- M1 открыт: sea_level не используется.
- M4 открыт: `Domain` неиспользуем в `domain_climate.py:25`.

## От кого адресована доработка
Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b4).
