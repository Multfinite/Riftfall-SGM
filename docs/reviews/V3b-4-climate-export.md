---
id: reviews.v3b-4-climate-export
title: "VEC-V3b-4 — domain-level климатическая классификация + прямой векторный экспорт dissolve-регионов"
type: review
status: draft
authority: none
visibility: internal
---

# VEC-V3b-4 — domain-level климатическая классификация + прямой векторный экспорт

## 1. Что сделано

Добавлены новые аддитивные модули:

- `tools/planet-gen/planetgen/vector_regions/domain_climate.py` — классификация доменов
  (Кёппен u8 по умолчанию, либо биом Уиттекера, либо аридитет) на основе
  агрегированных атрибутов домена.
- `tools/planet-gen/planetgen/vector_regions/vector_export.py` — прямой экспорт
  dissolved MultiPolygon FeatureCollection по классам.
- `tools/planet-gen/tests/test_vector_climate_export.py` — тесты.
- Опциональный re-export в `vector_regions/__init__.py`.

Производственный климат (mesh/solver/wind/moisture/ocean/mesh_pipeline/regions/
polygons/export), старый `planetgen/vector.py` и прочие `vector_regions`-модули
поведенчески не изменялись.

## 2. API

### 2.1 `classify_domains`

```python
classify_domains(graph, *, height_m=None, temperature_c=None,
                 precipitation_mm_yr=None, is_water=None,
                 sea_level=0.0, thresholds=None,
                 scheme="koppen", ...)
```

Гибкий ввод: raster 2D (list-of-lists/ndarray), 1D per-domain массивы, mapping
domain_id -> value, скаляры. Если `height_m`/`temperature_c`/`precipitation_mm_yr`
не переданы, используются атрибуты `Domain` (`elevation_mean_m`, `is_water`,
`kind`, `centroid_lat`).

Возвращает `_ClimateResult` (подкласс `dict`): `domain_id -> code` для land-доменов,
плюс атрибуты `codes`, `labels`, `biome_codes`, `palette`, `summary`, `stats`,
`provenance`, `temperatureSource`, `precipitationSource`, `scheme`. Поддерживает
`result["codes"]` и итерацию как mapping.

Proxy (явно документированный, не физика):

- температура при отсутствии входа: `T = (28 - 0.6*|lat|) - 0.0065*h` °C
  (sea-level база по широте минус лапс-рейт 6.5 °C/км), `temperatureSource=proxy-lapse`;
- при наличии входа: `temperatureSource=provided`;
- осадки при отсутствии входа: `precipitationSource=none`, в классификации
  используется 0 мм/год (все домены становятся аридными). При наличии входа:
  `precipitationSource=provided`.

Классификация выполняется через `planetgen.climate.classify.classify_cells`
(Кёппен u8 / биом Уиттекера / аридитет Харгривса). Водные домены
(`is_water`/`kind in {ocean,shelf,lake,water}`) исключаются — land-only.

`thresholds` (Mapping) позволяет параметризовать proxy: `base_temp_c`,
`lapse_rate`/`lapse_rate_c_per_m`, `seasonal_amplitude_c`.

`scheme`: `"koppen"` (default), `"biome"`/`"biomes"`, `"aridity"`.

Алиасы: `classify_domain`, `classify`, `domain_classify`, `climate_classify_domains`,
`classify_domains_climate`, `classify_climate_domains`.

### 2.2 `export_climate_polygons`

```python
export_climate_polygons(graph, codes=None, *, is_water=None, water=None,
                        water_mask=None, labeler=None, palette=None, colors=None,
                        precip=None, precipitation=None, precipitation_mm_yr=None,
                        units="mm/year", antimeridian_safe=True, **kwargs)
```

Возвращает GeoJSON `FeatureCollection`. Один feature на уникальный код (класс):
геометрия — dissolve всех доменов класса через V1b `dissolve.dissolve_pieces` +
`spherely` (sequential union), затем `_antimeridian_safe_pieces` для antimeridian-safe
колец. Свойства:

- категориальный режим: `code`, `label`, `color`, `level`, `domains`;
- полосатый режим осадков (если передан `precip`): `level`, `high`, `label`,
  `color`, `unit`, `band`, `domains`.

Порядок features по ключу кода/полосы. Водные домены исключаются. Детерминизм:
одинаковый вход -> одинаковый вывод.

Алиасы: `export_climate`, `export_vector_climate`, `climate_export`, `export_polygons`,
`vector_climate_export`, `dissolve_export`, `export_climate_regions`, `export_regions`.

## 3. Proxy-честность

- `temperatureSource` ∈ {`provided`, `proxy-lapse`}.
- `precipitationSource` ∈ {`provided`, `none`}.
- При proxy температуры это явно lapse-rate по широте/высоте, помечено в
  `provenance.proxy.note = "documented proxy; not physical climate"`.
- При отсутствии осадков классификация использует 0 мм/год и помечается `none`;
  физика не выдаётся за реальную.

## 4. Переиспользование dissolve

- `dissolve.dissolve_pieces` (sequential union, robust to touching polygons),
  `dissolve.geography_to_pieces` для обратного преобразования в кольца,
  `climate.polygons._antimeridian_safe_pieces` для antimeridian-safe split.
- Проверка: число features (классов) << число доменов; на small grid
  features <= domains.

## 5. Тесты и регрессии

Новый тест `tests/test_vector_climate_export.py`:

- базовая классификация и исключение водных доменов;
- proxy provenance;
- provided temp/precip provenance;
- детерминизм классификации и экспорта;
- базовый экспорт (features, свойства, валидный GeoJSON);
- исключение водных доменов из подсчёта domains;
- antimeridian-safe (нет скачков > 180°);
- полосатый экспорт осадков;
- интеграция relief_builder small grid (height+water -> domains -> classify -> export);
- schema metadata;
- валидность JSON.

Регрессии (через `W:\Python\Python311\python.exe`, `PYTHONIOENCODING=utf-8`):

- `test_vector_climate_export.py` — rc=0
- `test_vector_foundation.py` — rc=0
- `test_vector_relief_builder.py` — rc=0
- `test_vector_domain_aggregation.py` — rc=0
- `test_vector_water_transport.py` — rc=0
- `test_vector_transport_bridge.py` — rc=0

## 6. Что отложено

- **V3b-5**: перенос энергии/ветра/океана на домены (FVM energy/wind/ocean),
  thin adapter `DomainGraph -> solver`, CFL-диагностика на доменах.
- **V4**: паритет mesh-vs-vector, переключение ownership/default, физическое
  удаление legacy mesh/grid/export.
- Exact spherical overlay raster↔polygon (сейчас sampling-аппроксимация).
- Лёгкая очистка неиспользуемых импортов vector_regions (V1b lint, не блокер).
- Не коммитилось (коммитит лид).
