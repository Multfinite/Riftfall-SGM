# VEC-V3b-4-R1: domain climate classification + dissolved vector export

Дата: 2026-12-22
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3b-4 (commit `337e60b`), отчёт `docs/reviews/V3b-4-climate-export.md`, код `tools/planet-gen/planetgen/vector_regions/domain_climate.py`, `tools/planet-gen/planetgen/vector_regions/vector_export.py`, тест `tools/planet-gen/tests/test_vector_climate_export.py`.

## Проверенные пункты
- Классификация: частично — B1 (label для aridity), B4 (2D raster ошибки молча), B5 (sbar=300), B7 (classify_cells исключение поглощено).
- Экспорт: частично — B2 (unit жёстко mm/year, игнорируется units), B3 (2D water mask не поддерживается), B6 (молчаливый fallback dissolve/antimeridian).
- Reuse V1b: да (dissolve + _antimeridian_safe_pieces), но B6.
- Тесты: нет (B8).
- Границы: да.
- Нет network/pip/git/push: да.

## Блокеры
1. `tools/planet-gen/planetgen/vector_regions/domain_climate.py:446-449` — для aridity label через koppen_str; все label = '?'.
2. `tools/planet-gen/planetgen/vector_regions/vector_export.py:347` — unit жёстко 'mm/year', игнорируется units.
3. `tools/planet-gen/planetgen/vector_regions/vector_export.py:90-139` — _is_water_list не поддерживает 2D water mask.
4. `tools/planet-gen/planetgen/vector_regions/domain_climate.py:78-84` — при ошибке агрегации 2D raster значения молча становятся None/0.
5. `tools/planet-gen/planetgen/vector_regions/domain_climate.py:416-417` — sbar_month = 300.0 (фейк).
6. `tools/planet-gen/planetgen/vector_regions/vector_export.py:305-336` — молчаливый fallback на исходные pieces при ошибке dissolve/antimeridian.
7. `tools/planet-gen/planetgen/vector_regions/domain_climate.py:418-424` — except вокруг classify_cells молча ставит placeholder коды.
8. `tools/planet-gen/tests/test_vector_climate_export.py` — не покрыты aridity scheme, units parameter, 2D water mask, провал 2D-растра, antimeridian crossing, polygon count << domains, area coverage land-only.

## Миноры
- sea_level не используется (`tools/planet-gen/planetgen/vector_regions/domain_climate.py:295-298`, `:466`).
- Неиспользуемые импорты: Sequence (`tools/planet-gen/planetgen/vector_regions/domain_climate.py:20`, `tools/planet-gen/planetgen/vector_regions/vector_export.py:12`), Domain (`tools/planet-gen/planetgen/vector_regions/vector_export.py:17`).
- Странная ветка `_is_water_list` для объектов с codes (`tools/planet-gen/planetgen/vector_regions/vector_export.py:126-127`).
- Параметр height_arr не используется в `_coerce_per_domain` (`tools/planet-gen/planetgen/vector_regions/domain_climate.py:57`).
- `_precip_list` молча возвращает None при ошибке агрегации 2D precip (`tools/planet-gen/planetgen/vector_regions/vector_export.py:149-161`).

## Проверенные факты
- `tests/test_vector_climate_export.py` — rc=0, 12 тестов, `ALL VEC-V3b-4 TESTS OK`.
- Basic export: 2 features; water excluded: 3 land domains; precipitation banded: 3 features.
- Antimeridian-safe: разности долгот <= 180°, но crossing polygon не создан.
- JSON валиден.
- Dissolve и antimeridian используют реальные V1b функции.
- Production climate и legacy `vector.py` не изменены.

## Вердикт
`fail` (доработать) — блокеры B1–B8.

## От кого адресована доработка
Доработка от исполнителя (Executor | Executor, зона «Сам»).
