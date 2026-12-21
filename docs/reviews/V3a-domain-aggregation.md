---
id: reviews.v3a-domain-aggregation
title: "VEC-V3a — агрегация растровых входов на векторные домены"
type: review
status: draft
authority: none
visibility: internal
---

# VEC-V3a — агрегация растровых входов на произвольные векторные домены

## 1. Что сделано

Добавлен новый аддитивный модуль
`tools/planet-gen/planetgen/vector_regions/domain_aggregation.py` и тест
`tools/planet-gen/tests/test_vector_domain_aggregation.py`. Климатическая физика
(wind/moisture/ocean), solver, mesh, экспорт не изменялись.

## 2. API

Основная функция:

```python
sample_inputs_to_domains(graph, *rasters, method="area_weighted", ...)

# алиасы:
aggregate_rasters_to_domains = aggregate_to_domains = sample_inputs_to_domain_graph
aggregate_domain_inputs = build_domain_attributes
centroid_sample_to_domains(...)   # method="centroid"
area_weighted_sample_to_domains(...)  # method="area_weighted"
```

Гибкий ввод: позиционно `sample_inputs_to_domains(graph, height, water)`,
через kwargs (`height_m=`, `water_mask=`, `slope=`, `landform_class=`,
`temperature=`, `precipitation=`), через контейнеры (`inputs=`, `fields=`,
`rasters=`). Поля нормализуются через `FIELD_ALIASES`.

Возврат: `dict[int, dict]`, ключ — `domain.id`. Каждая запись содержит:

- `height_mean`, `height_min`, `height_max`
- `water_fraction`, `is_water` (majority по площади)
- `landform_class` (взвешенная мода)
- `slope_mean`, `temperature_mean`, `precipitation_mean`/`precip_mean` (если переданы)
- `cell_count`, `area_weight_sum`, `area_m2`, `centroid_lon/lat`, `method`,
  `diagnostics`, `unassigned_raster_cells`

Консервация: `domain_conservation_report(result, raster, ...)` →
`domain_mean`, `raster_mean`, `abs_diff`, `rel_diff`, `n_domains`.

## 3. Методы

1. **`centroid` (быстрый путь)** — точечная выборка
   `climate.sampling.raster_values_at` в центроиде домена:
   - continuous поля (`height_m`, `slope`, `temperature`, `precipitation`) —
     `bilinear`;
   - категориальные (`water_mask`, `landform_class`) — `nearest`.
   `water_fraction` в этом пути равна 0/1 (сэмпл в точке), `cell_count=0`.

2. **`area_weighted` (по умолчанию)** — детерминированная аппроксимация:
   - raster-ячейки назначаются домену, полигон которого содержит центр ячейки
     (сферический `spherely.contains`; при отсутствии совпадения ячейка остаётся
     неназначенной, `unassigned_raster_cells` > 0; опциональный fallback='nearest'
     помечается диагностикой `fallback=nearest`);
   - статистики взвешиваются весами `climate.sampling._raster_area_weights`
     (широтные/долготные площади ячеек).
   Это **sampling-аппроксимация**, а не exact spherical overlay. Комментарий
   в модуле явный.

## 4. Точность и допуски

- Константное поле воспроизводится точно (rel_diff ~1e-16 на тесте).
- Global area-weighted mean по доменам совпадает с raster global mean в пределах
  ~1e-6 на синтетических сетках (тест `test_area_weighted_conservation_constant`).
- На 4-доменной сетке varied grid rel_diff ~1e-16.
- Категориальные majority: взвешенная мода по площадям ячеек; при равных весах
  выбирается меньший код.
- NaN/inf во входном растре → `ValueError` (через `sampling._assert_finite`).
- Пустой граф доменов → `ValueError`.
- Домен без raster-ячеек → не молчит: статистики `None`, диагностика
  `no_raster_cells` (и `strict=True` поднимает `ValueError`).

## 5. Находки по spherely 0.1.1

- `spherely.contains(geography, point)` работает на полигонах билдера
  (проверено на прямоугольных кусках lon/lat) — использовано для назначения
  ячеек.
- `spherely.intersection` / `area` доступны и работают на builder-полигонах
  (находка V1a). В V3a exact cell/polygon intersection **не** используется:
  sampling-путь достаточен для bridge и консервации; exact overlay отложен.
- Тачающиеся полигоны по-прежнему требуют sequential union (V1a finding) —
  здесь не строим новые геометрии, только читаем `domain.polygon`.
- `create_point(lon, lat)` порядок аргументов lon,lat — соблюдён.

## 6. Что отложено на V3b / V3c

- **V3b**: FVM-transport (wind/moisture/ocean/classify) по edge graph доменов;
  thin adapter `DomainGraph -> solver` входов; CFL/диагностика; не в V3a.
- **V3c**: прямой векторный экспорт dissolved polygons (categorical/numeric),
  antimeridian-safe; не в V3a.
- Exact spherical overlay raster↔polygon (если потребуется для строгой точности)
  также отложен; текущий путь — sampling-аппроксимация.

## 7. Тесты и регрессии

Новый тест `tests/test_vector_domain_aggregation.py`:
- консервация area-weighted mean на простом grid;
- water_fraction 0/1/смесь;
- categorical majority (landform_class);
- centroid sampling path;
- детерминизм;
- NaN вход → `ValueError`;
- пустой граф → `ValueError`;
- интеграция с `relief_builder` на small grid (ocean/land/shelf, internal water).

Регрессии (через `W:\Python\Python311\python.exe`, `PYTHONIOENCODING=utf-8`):
- `test_vector_domain_aggregation.py` — rc=0
- `test_vector_relief_builder.py` — rc=0
- `test_vector_foundation.py` — rc=0
- `test_climate_mesh.py` — rc=0 (прогнано локально после V3a-F1)
- `test_relief.py` — rc=0 (прогнано локально после V3a-F1)

Коммит не выполнялся (по правилам лида).
