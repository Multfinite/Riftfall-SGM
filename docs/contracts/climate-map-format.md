---
id: contracts.climate-map
title: "Контракт: полигональные карты климата (planet.climate-map/1)"
type: contract
status: draft
visibility: internal
version: "0.2.0"
updated: "2026-12-16"
question: "В каком формате генератор отдаёт карты климата просмотрщику: полигоны Кёппена, биомов, осадков и температуры, их свойства, таблица точек и запись в overlays — на растровой сетке и на полигональном меше?"
reader: "Разработчики planet-gen и просмотрщика карт; владелец; исполнители T12, ревьюер V03, аудитор A1"
source: "tools/planet-gen/planetgen/climate/polygons.py; tools/planet-gen/planetgen/climate/regions.py; tools/planet-gen/planetgen/climate/mesh_pipeline.py (mesh_map_report); tools/planet-gen/planetgen/climate/point.py; tools/planet-gen/planetgen/climate/artifacts.py; tools/planet-gen/planetgen/cli.py; tools/planet-gen/planetgen/state_export.py; tools/planet-gen/planetgen/field_export.py; tools/planet-gen/planetgen/overlays.py; docs/contracts/climate-mesh-contract.md; живой прогон polygon generate --grid 24 12 --mesh-freq 4 и замер частоты 64 (N=40962) 2026-12-16"
---

# Контракт `planet.climate-map/1`

## 0. Назначение и правило

Набор карт климата для просмотрщика — GeoJSON-слои (`FeatureCollection` из
`MultiPolygon` в координатах (lon, lat)) и таблица точек для запросов по
координатам. Логический идентификатор набора — `planet.climate-map/1`;
дополнительные сведения лежат в `properties` фич и в записи слоя
`maps/overlays.json`.

Два носителя полей (T11/T12):

- **`grid`** (`--climate-mesh grid`) — прежняя регулярная сетка центров ячеек
  `nx×ny`, источники модели — растровые поля конвейера; геометрия слоёв —
  изополосы (`isobands.build_bands`). Путь сохранён без изменений для сверки;
- **`polygon`** (`--climate-mesh polygon`, по умолчанию в CLI) — поля по
  ячейкам `Mesh` (`planet.climate-mesh/1`, `docs/contracts/climate-mesh-contract.md`).
  Нативные слои классов и осадков строятся из **регионов** меша
  (`regions.build_regions`, связные компоненты ячеек одного класса по графу
  соседей), без изополос. Совместимые срезы для канона SW-0034,
  `planet.state/1` и `planet.field/1` компилируются
  `mesh_pipeline.mesh_map_report` проекцией nearest-center на сетку
  источника `nx×ny` (см. §7).

Статус — `draft`; `approved` ставит только владелец.

## 1. Файлы слоёв

Каталог — `<out>/maps/climate/`, ссылка из overlay-слоя — относительно `maps/`:

| Файл слоя | overlay `id` | Что это | Тип свойств |
| --- | --- | --- | --- |
| `koppen.geojson` | `climate.koppen` | Климат Кёппена (стадия CLASSIFY) | категориальный |
| `biomes.geojson` | `climate.biomes` | Биомы CLASSIFY | категориальный |
| `precipitation-annual.geojson` | `climate.precipitation` | Годовые осадки, мм/год | полосатый |
| `temperature-annual.geojson` | `temperature.annual` | Годовая температура, °C (канон SW-0034) | полосатый (канон) |
| `climate-points.json` | — (таблица, не слой) | Климат по координатам, включая океан/моря | таблица `planet.climate-points/1` |
| `layers.json` | — (сводка, polygon) | Список id/order/файл слоёв набора (polygon) | `planet.climate-layers/1` |

Порядок слоёв в overlays (оба носителя): `temperature.annual` — 310,
`climate.koppen` — 311, `climate.biomes` — 312, `climate.precipitation` — 313;
ветер — 370/371 (§4). Включён по умолчанию только `temperature.annual`
(`button.default: true`); климатические слои — `button.default: false`.
Других новых id не добавляется.

## 2. Геометрия

Общие правила: `Feature.geometry.type == "MultiPolygon"`; координаты — пары
`[lon, lat]` в градусах, `lon ∈ [-180, 180]`, `lat ∈ [-90, 90]` (зажим,
округление до 4 знаков); пустой слой недопустим (`features` непуст, у фичи
непустые `coordinates`); скачок долготы между соседними вершинами кольца > 180°
запрещён (валидатор оверлеев проверяет антимеридиан).

### 2.1 `grid`: изополосы

Контуры строятся из узловой сетки поля (центры ячеек → билинейно, долгота
замкнута) движком `isobands.build_bands`; упрощение — Дуглас—Пекер
(`band_tolerance_deg`), обрезка по широте — `vector_lat_clamp_deg`.

### 2.2 `polygon`: регионы `Mesh`

- **Полигоны классов** (`koppen`, `biomes`): одна фича на код класса;
  геометрия — конкатенация `Cell.polygon` ячеек всех регионов
  `regions.build_regions(mesh, codes)` этого кода в порядке возрастания
  `min_cell_id` региона и `cell_id` внутри региона. Внутренние границы ячеек
  **не растворяются** (конвенция T05 `regions.py`): кольца берутся из меша
  как есть, с точной разрезкой шва ±180° и полярными замыканиями T02, сумма
  площадей кусков равна площади региона. Полярная ячейка (кольцо через
  полюс с вершинами на `lon = ±180` при `lat = ±90`) режется на две половины
  по меридиану 0° (`polygons._antimeridian_safe_pieces`): объединение половин
  равно ячейке на сфере, каждая половина лежит в своей полусфере и не даёт
  скачка долготы > 180° (требование валидатора оверлеев).
  Растворение внутренних рёбер (булев union колец) требует планарного
  слияния на сфере без новых зависимостей и не выбрано; при необходимости —
  отдельное решение (Q-T12-3).
- **Полосатый слой осадков** (`precipitation-annual`): значение ячейки —
  `moisture.precip_mm_year` (мм/год); полоса ячейки определяется по
  границам `levels = round(lo + i·step, 6)`:
  `step = max(50, round(span/8/50)·50)` по суше (span = max−min по суше),
  `lo = floor(vmin/step)·step`, `hi = ceil(vmax/step)·step`; если
  `0 < span < step`, шаг сжимается до `span/4` (как у растрового слоя).
  Геометрия полосы — MultiPolygon регионов ячеек этой полосы (та же функция
  регионов, что у классов). Цвет полосы — общий градиент `_band_color` от
  `lo` до `hi`.
- **Обрезка по суше:** океан и моря полигонами не покрываются. В polygon-режиме
  ячейки с `is_water == True` (`sampling.sample_inputs`, как в конвейере)
  исключаются из регионов до слияния (`code = −1`, отбрасываются); это
  покачечная обрезка, без эрозии контура изополос. Полигоны не выходят за
  пределы ячеек суши. Океанические точки отвечает таблица `climate-points`
  (§5).
- **`temperature-annual.geojson`** остаётся глобальным каноном SW-0034:
  fill-изогипсы по узловой сетке 72×37, источник — `surface.t_sfc`,
  спроецированный nearest-center на сетку источника `nx×ny`
  (`mesh_map_report`), а затем билинейно в узлы канона (как в grid-режиме).
  Свойства канона не меняются (`color`, `level`, `tempC`, `unit`, `label`,
  `polar`).

## 3. Свойства фич

### 3.1 Категориальный слой (`koppen`, `biomes`)

| Поле | Тип | Смысл |
| --- | --- | --- |
| `code` | int | Код класса: Кёппен — байт `(group << 5) | subgroup`; биомы — `biome_id` CLASSIFY |
| `label` | string | Читаемое имя: `Af`, `Cfb`, `ET`… / `TropicalRainForest` |
| `color` | string `#rrggbb` | Цвет заливки, уникальный оттенок на класс (HLS→hex) |
| `level` | int | = `code` (ключ сортировки слоя) |
| `regions` | int | (polygon) число связных регионов класса в фиче |
| `cells` | int | (polygon) число ячеек суши в фиче |
| `areaKm2` | number | (polygon) суммарная площадь ячеек, км² |

### 3.2 Полосатый слой (`precipitation-annual`)

| Поле | Тип | Смысл |
| --- | --- | --- |
| `level` | number | Нижняя граница полосы (мм/год) |
| `high` | number | Верхняя граница полосы (мм/год) |
| `label` | string | `"<low>...<high> <unit>"` |
| `color` | string `#rrggbb` | Цвет полосы (градиент по значению) |
| `unit` | string | `mm/year` (в polygon-режиме; в grid — как было: `мм/год` в `label`) |
| `band` | int | (polygon) индекс полосы 0…K−1 |
| `regions`, `cells`, `areaKm2` | int/number | (polygon) состав полосы из ячеек суши |

## 4. Запись в `maps/overlays.json`

Слой добавляется в список `layers` (канон `planet.overlays/1`):

```json
{
  "id": "climate.koppen",
  "label": "Климат Кёппена",
  "group": "climate",
  "order": 311,
  "file": "climate/koppen.geojson",
  "style": {"type": "fill", "colorProperty": "color", "sortBy": "level",
            "opacity": 0.45, "outlineColor": "#0d141c"},
  "properties": {"color": "color", "level": "level", "label": "label",
                 "unit": "unit", "code": "code"},
  "button": {"kind": "toggle", "default": false},
  "legend": {"kind": "bands", "items": [
    {"label": "Af", "color": "#cc3333"}, {"label": "ET", "color": "#ad33cc"}
  ]},
  "producer": {"stage": "CLASSIFY",
               "inputsDigest": "sha256:…", "epoch": 0}
}
```

Обязательные поля записи: `id`, `label`, `group: "climate"`, `order`, `file`,
`style` (заливка по свойству `color`, сортировка по `level`), `properties`
(маппинг `color`/`level`/`label`; `code` для категориальных), `button`,
`legend` с парами `label`/`color` первых фич (до 40), `producer` с
`inputsDigest` (sha256 файла слоя). Валидатор оверлеев требует: цвет в
`#rrggbb`, координаты в диапазоне lon/lat, отсутствие скачка через
антимеридиан, непустую легенду, ненулевой `legend`-цвет среди цветов фич.
`write_overlays` вызывает `validate_manifest` до записи: битый набор не
пишется.

`maps/climate/layers.json` (polygon-режим; схема `planet.climate-layers/1`,
дополнительный артефакт, не слой) дублирует перечень слоёв:
`{"schema": "planet.climate-layers/1", "mode": "mesh",
"layers": [{"id", "label", "group", "order", "file"}, …]}`.

## 5. Таблица точек `climate-points.json` и запрос по координатам

`maps/climate/climate-points.json`, схема `planet.climate-points/1`. Общее:
`legend` (`{str(code): "Af"}`), `koppen` (коды), `biome_id`, `is_water`
(1 — океан/море/озеро). **Обязательная форма артефакта — grid** (схема без
изменений, F01/R-1).

### 5.1 `grid`-форма (обязательная, grid-режим и polygon-режим)

```json
{
  "schema": "planet.climate-points/1",
  "grid": {"nx": 1440, "ny": 720, "lonMin": -180.0, "latMax": 90.0,
           "lonStep": 0.25, "latStep": 0.25},
  "legend": {"33": "Af", "105": "Cfb", "181": "EF"},
  "koppen": [[33, 33, ...], ...],
  "biome_id": [[1, 1, ...], ...],
  "is_water": [[1, 1, ...], ...]
}
```

Сетка центров ячеек, строка 0 — север (`latMax`), долгота заворачивается в
`[−180, 180)`. Ответ — ближайшая ячейка сетки (`row`/`col`).
В polygon-режиме значения заполняются из Mesh nearest-center проекцией на
контрактную сетку (по умолчанию сетка источника `nx×ny` конвейера); схема
артефакта не меняется.

### 5.2 Опциональная `mesh`-форма (отдельный файл, не подменяет контрактный)

Для отладки/точного запроса по ячейке меша polygon-режим может дополнительно
сохранить `maps/climate/climate-points-mesh.json` (тот же schema-id
`planet.climate-points/1`, `grid.mode="mesh"`). Этот файл **не заменяет**
обязательный `climate-points.json`.

```json
{
  "schema": "planet.climate-points/1",
  "grid": {"mode": "mesh", "nCells": 40962, "nEdges": 122880,
           "meshSchema": "planet.climate-mesh/1"},
  "centers": [[lon, lat], ...],
  "cells": [{"center": {"lon": 0.0, "lat": 0.0}, "areaM2": 0.0,
             "polygon": [[[[lon, lat], ...]]], "neighbors": [1, 2, 3]}],
  "legend": {"33": "Af", "105": "Cfb", "181": "EF"},
  "legendBiomes": {"1": "TropicalRainForest"},
  "koppen": [33, ...],
  "biome_id": [1, ...],
  "is_water": [1, ...]
}
```

- Массивы `koppen`, `biome_id`, `is_water` — длины `N = grid.nCells`,
  индекс = `cell_id`; `centers` — `[lon, lat]` центров ячеек (`Cell`).
- `cells` — опциональный ключ: центры, площади, точные полигоны и соседи
  ячеек. Если он есть, ячейка точки определяется **`Mesh.cell_index(lat, lon)`**
  (шов ±180° и полюса ±90° учтены; граница/ничья → минимальный `id`,
  контракт `planet.climate-mesh/1` §3.1). Если ключа `cells` нет — точный
  ближайший центр по `centers` (`nearest-center`, ничья → меньший `id`).
- Ответ на вопрос «какой климат в этой точке» — для **любой точки**, в том
  числе в океане и морях (коды воды хранятся в таблице, полигонов на море
  нет).
- Запрос:
  `python -m planetgen.climate.point --export <каталог экспорта> --lat 0 --lon -140`
  (или `--file <climate-points.json>`), `--json` даёт машинный ответ
  (`row`/`col` для grid-формы; `cell`/`lookup` для mesh-формы).
- Размер mesh-формы с `cells` зависит от N (замер: freq=64, N=40962 ≈ 28,6 МБ;
  загрузка 0,73 с, построение индекса 0,65 с, запрос ≈ 0,09 мс) — поэтому она
  не используется как обязательный `climate-points.json` (Q-T12-1).

## 6. Отчёт и проверяемость

- `report.json` → `climatePolygons`: словарь
  `{ "<файл>": {"file", "features", "bytes", ...} }` для `koppen.geojson`,
  `biomes.geojson`, `precipitation-annual.geojson`; в polygon-режиме у
  слоёв добавлено `source: "mesh-regions"`, у обязательного
  `climate-points.json` — `mode: "grid", nx, ny, source: "mesh-nearest-center"`
  (контрактная grid-форма), дополнительно может быть опциональный
  `climate-points-mesh.json` (`mode: "mesh", nCells`); добавлен блок `layers.json`.
- `report.json` → `climateMesh` (polygon): `mode: "polygon"`, `schema`
  (`planet.climate-mesh/1`), `nCells`, `nEdges`, `freq`, `refineLevels`,
  `artifactCompatProjection: "nearest-center"`, `sourceGrid: [nx, ny]`.
- `run-manifest.json` в polygon-режиме несёт `climateOutputs` = блок
  `climateMesh`.
- `report.json` → `windField` / `temperatureField` — прежний канон 72×37
  (`planet.wind/1`, `planet.temperature/1`), источник — срезы
  `mesh_map_report`.
- Тесты: `tools/planet-gen/tests/test_climate_polygons.py` (grid-путь,
  прежние проверки), `test_climate_outputs_mesh.py` (T12: регионы Mesh →
  GeoJSON, полосы осадков, таблица точек и `cell_index`, overlays, state/
  field-совместимость, CLI `generate` polygon и `--export-only`),
  `test_climate_pipeline_mesh.py` (T11 e2e).

## 7. Совместимость `state`/`planet.field/1` и канон (polygon-режим)

`mesh_map_report(mesh_out, params)` возвращает два вида; CLI использует оба:

- `mesh_view` — нативные поля по ячейкам `(N,)`: источник слоёв карт,
  таблицы точек и регионов;
- `report_view` — срезы на сетке источника `nx×ny` с явной проекцией
  **nearest-center** (`weather.project_mesh_field_to_grid`): `grid: [nx, ny]`,
  `mesh_map: true`, `mesh_mode: "polygon"`, `config`, `diagnostics`,
  `height_m`, `is_water`, `lat`, `lon`, `insolation`, `temperature_c`,
  `surface`, `wind`, `wind_month`, `moisture`, `ocean`, `classify`,
  `precip_month`, `weather_model`. На них строятся:
  - канон `planet.temperature/1` и `planet.wind/1` (72×37, шаг 5°) —
    без изменения формата и свойств (SW-0034);
  - `state.t000000.json` (`planet.state/1`): слои на сетке `nx×ny`, в
    `state.grid.mesh` — ссылка на источник `{"mode": "polygon", "schema":
    "planet.climate-mesh/1", "nCells", "nEdges", "freq", "refineLevels",
    "projection": "nearest-center"}`;
  - `planet.field/1` (`maps/fields/*.json`): те же grid, что в grid-режиме
    (`FieldContext` не меняет контракт).

§8-совместимость (без заглушек T11, F01/R-1):

- адаптер T11 `mesh_grid_compat` удалён; `diagnostics.compat` больше не
  содержит `placeholders`, вместо них —
  `compat: {"unsupported": ["wind.psi", "ocean.psi", "ocean.zetaTau"],
  "native": ["wind.phi", "ocean.phi"],
  "nativeProvenance": {"solver": "helmholtz-phi", "field": "phi"}, "note": "…"}`.
- R-1 (решение КВУ): на полигональном меше `psi`/`zetaTau` **не подменяются**
  `phi` и не фальсифицируются. Нативное поле меша — `phi` (потенциал
  Гельмгольца, `solver=helmholtz-phi`, provenance в `diagnostics.compat`).
  Ключи `wind.psi_annual`/`currents.psi_annual`/`currents.zetaTau_annual`
  в `planet.field/1` для mesh-источника **отсутствуют** (null+provenance):
  экспорт пропускает их (`field_export.unavailable_fields`),
  `build_field_document` бросает `ValueError`, CLI фиксирует в
  `report.fieldsSkipped`/`report.fieldsSkippedReasons`. На grid-источнике
  поведение не меняется.
- `ocean.zeta_tau` на меше не вычисляется (ветровой поток уже спроецирован);
  нулевая заглушка запрещена.
- `cache.pkl` в polygon-режиме: `climate` — превью 1° (как раньше),
  `climate_full` — скомпилированный `report_view` (совместим с
  `field_export`/`state_export`/`cache_store` и `--export-only`),
  `climate_mesh` — сырой mesh-выход (поля по ячейкам). `--export-only`
  из polygon-кэша даёт те же поля и state с `grid.mesh`; старые кэши, где
  `climate_full` — сырой mesh-выход, компилируются при загрузке.

## 8. Границы

- Месячные климатические карты (12 температур/осадков) полигонами пока не
  выводятся — только годовые (`temperature-annual`, `precipitation-annual`).
- Источник — поля годового климата конвейера; прокси-флаг в свойства фич не
  пишется (это карта-производная, а не поле состояния).
- Изменение набора слоёв — запись в §1 и проверка валидатором оверлеев;
  молчаливые новые слои не допускаются.
- `outputs` не пересчитывает физику: `polygons.py`/`point.py` только
  сериализуют поля и регионы; `mesh_map_report` — единственная точка
  проекции nearest-center для совместимых срезов.

## 9. Открытые вопросы (для V03 / решения)

- [?] Q-T12-1 (уточнение после F01/R-1): объём **опционального** файла
  `climate-points-mesh.json` (mesh-форма, ≈28,6 МБ на freq=64 с точными
  полигонами для `cell_index`); обязательный `climate-points.json` — всегда
  grid-форма `planet.climate-points/1` (§5). Нужен ли компактный вариант mesh-формы
  без `cells` (nearest-center; ≈1 МБ) или отдельный бинарный индекс — решает
  владелец/ПУО; текущий контракт допускает оба синтаксиса для опционального файла.
- [x] Q-T12-2 (решено R-1, F01): `psi` на меше **не** равен `phi` и не алиасится.
  Нативный потенциал mesh-решателя — `phi` (provenance `solver=helmholtz-phi`,
  `field=phi` в `diagnostics.compat.nativeProvenance`). `wind.psi_annual` /
  `currents.psi_annual` / `currents.zetaTau_annual` для mesh-источника отсутствуют
  в `planet.field/1` (unavailable / null+provenance, skip+reason); прямое имя `psi`
  в mesh-выходах не пишется. Grid-путь сохраняет прежнюю семантику `psi`.
- [?] Q-T12-3: растворять ли внутренние границы ячеек в регионах (сейчас
  сохранены по решению T05; слои весят ~6,7 МБ на freq=64 на класс).
- [?] Q-T12-4: ключ `mesh` в кэше 1° (`cache.pkl["climate"]["mesh"]`) —
  оставлен как опциональный по T09, контракт не менялся.

## Проверено

- Сверено с кодом: `polygons.py` (`mesh_regions_collection`,
  `write_climate_polygons_mesh`, `write_climate_points_mesh`,
  `mesh_points_doc`), `point.py` (`_MeshIndex`, `_CentersIndex`,
  `climate_at`), `mesh_pipeline.py` (`mesh_map_report`, `diagnostics.compat`),
  `wind.py`/`ocean.py` (нативный потенциал Гельмгольца `phi`,
  solver=`helmholtz-phi`; `psi`/`zetaTau` на mesh отсутствуют), `field_export.py`
  (unavailable/skip+reason для `wind.psi_annual`/`currents.psi_annual`/
  `currents.zetaTau_annual` на mesh), `state_export.py`
  (`grid.mesh`), `cli.py` (generate/export_only), `cache_store.py`.
- Живые прогоны 2026-12-16: `test_climate_polygons.py`,
  `test_climate_pipeline_mesh.py`, `test_climate_outputs_mesh.py`,
  `test_climate_integration.py`, `test_state_export.py`,
  `test_field_export.py`; polygon `generate --grid 24 12 --mesh-freq 4`
  (report/climatePolygons/climateMesh/overlays/state/fields — зелёные,
  `validate_manifest` без ошибок); замер freq=64 (N=40962) для размеров и
  времени. Числа — в отчёте T12 (`task_mxprx949_000g_g6ljyf`).
- `approved` не выставлен, владельцем не подписано; статус — `draft`.
