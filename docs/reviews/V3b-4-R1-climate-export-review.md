# VEC-V3b-4-R1: domain climate classification + dissolved vector export

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-4 (commit `337e60b`), отчёт `docs/reviews/V3b-4-climate-export.md`, код `tools/planet-gen/planetgen/vector_regions/domain_climate.py`, `tools/planet-gen/planetgen/vector_regions/vector_export.py`, тест `tools/planet-gen/tests/test_vector_climate_export.py`.

## Проверенные пункты
- Классификация: закрыто (B1, B4, B5 как TO-BE, B7).
- Экспорт: закрыто (B2, B3, B6).
- Тесты: закрыто (B8, 19 тестов).
- Границы: да.
- Нет network/pip/git/push: да.

## Блокеры
Нет открытых блокеров.

## Миноры
Нет открытых миноров.

## Проверенные факты
- `tests/test_vector_climate_export.py` — rc=0, 19 тестов, `ALL VEC-V3b-4 TESTS OK`.
- Basic export: 2 features; water excluded: 3 land domains; precipitation banded: 3 features.
- Antimeridian crossing: разности долгот <= 180°; новый кейс `test_export_antimeridian_crossing` проверяет кольцо, пересекающее антimerидиану.
- JSON валиден.
- Dissolve и antimeridian используют реальные V1b функции.
- Production climate и legacy `vector.py` не изменены.

## Вердикт
`pass` — V3b-4 domain climate classification + dissolved vector export ACCEPTED для V3b-5/V4.

## V3b-4-R1R (подтверждение)
- B1 закрыт: label aridity = `f"aridity-{code}"`.
- B2 закрыт: `"unit": units`.
- B3 закрыт: 2D water mask поддерживается через domain_aggregation.
- B4 закрыт: 2D raster aggregation ошибки пробрасываются как ValueError.
- B5 закрыт как TO-BE: константа sbar_month=300.0 явно документирована.
- B6 закрыт: пустевые fallback удалены; `all_pieces` пустой → `continue`, иначе raise ValueError с контекстом.
- B7 закрыт: исключение вокруг `classify_cells` пробрасывается как ValueError.
- B8 закрыт: 7 новых тестов (aridity scheme, units parameter, 2D water mask, 2D raster failure, antimeridian crossing, polygon count << domains, area coverage land-only); всего 19 тестов.

## V3b-4-R1R2 (подтверждение)
- M1 закрыт: sea_level используется функционально (домены с height_mean < sea_level помечаются как water).
- M4 закрыт: `Domain` удалён из `domain_climate.py`; `Sequence` удалён из `domain_climate.py` и `vector_export.py`; `height_arr` удалён из `_coerce_per_domain`; `_precip_list` теперь raises ValueError вместо silent None.

## От кого адресована доработка
Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor (exec-v3b4).
