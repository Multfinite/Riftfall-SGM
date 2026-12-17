---
id: contracts.climate-map
title: "Контракт: полигональные карты климата (planet.climate-map/1)"
type: contract
status: draft
visibility: internal
version: "0.4.0"
updated: "2026-12-17"
question: "В каком формате генератор отдаёт карты климата просмотрщику: полигоны Кёппена, биомов, осадков и температуры, векторная карта течений (линии токов), их свойства, таблица точек и запись в overlays — на растровой сетке и на полигональном меше?"
reader: "Разработчики planet-gen и просмотрщика карт; владелец; исполнители T12/T13, ревьюер V04, аудитор A3"
source: "tools/planet-gen/planetgen/climate/polygons.py; tools/planet-gen/planetgen/climate/regions.py; tools/planet-gen/planetgen/climate/mesh_pipeline.py (mesh_map_report); tools/planet-gen/planetgen/climate/point.py; tools/planet-gen/planetgen/climate/artifacts.py; tools/planet-gen/planetgen/climate/currents_lines.py (T13); tools/planet-gen/planetgen/climate/ocean.py; tools/planet-gen/planetgen/cli.py; tools/planet-gen/planetgen/state_export.py; tools/planet-gen/planetgen/field_export.py; tools/planet-gen/planetgen/overlays.py; docs/contracts/climate-mesh-contract.md; tools/planet-gen/tests/test_currents_lines.py; живые прогоны polygon generate --grid 24 12 --mesh-freq 4 / 16 8 и синтетика 1440×720 2026-12-17"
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

Отдельный файл вне `maps/climate/` — `maps/currents-lines.geojson` (векторная
карта течений, overlay `currents.lines`, T13, §10).

Порядок слоёв в overlays (оба носителя): `temperature.annual` — 310,
`climate.koppen` — 311, `climate.biomes` — 312, `climate.precipitation` — 313;
ветер — 370/371 (§4); течения — `currents.lines` — 380 (§10). Включён по
умолчанию только `temperature.annual` (`button.default: true`); климатические
слои и течения — `button.default: false`. Новых id сверх перечисленных (включая
`currents.lines`, §10) не добавляется.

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
  `mesh_map_report`;
- `report.json` → `currentsLines` — блок векторной карты течений T13 (§10):
  `file`, `features`, `bytes`, `counts {warm, cold, neutral}`, `annual`,
  `overlay` (`currents.lines` или `null` при пустой карте), `params`;
  `report.overlays.currentsLines` дублирует id слоя (или `null`), а сам слой
  входит в `maps/overlays.json` (и в счётчик `report.overlays.layers`).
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
- Векторная карта течений (`currents-lines.geojson`) — только годовая
  (`ocean.u/v` + `ocean.current_kind`), без названий конкретных течений; см. §10.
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

## 10. Векторная карта течений `maps/currents-lines.geojson` (T13)

Отдельный векторный слой поверх климатической карты: линии токов (streamlines)
годовых поверхностных течений с цветом по классу `ocean.current_kind`.
Источник — `ocean.u`, `ocean.v` (м/с) и `ocean.current_kind` (uint8) стадии
OCEAN (`ocean.classify_current_kind`, §7.7.7): `grid` — нативные срезы
конвейера, `polygon` — `mesh_map_report.report_view` (nearest-center на сетке
источника `nx×ny`). Месячные срезы не используются (только годовой).

### 10.1 Файл, слой и свойства

- Файл: `maps/currents-lines.geojson` (`FeatureCollection`, фичи `LineString`,
  компактный JSON, UTF-8, `\n`); путь в overlay — `currents-lines.geojson`.
- Слой: `id: "currents.lines"`, `group: "climate"`, `order: 380`,
  `label: "Течения (тёплые/холодные/нейтральные)"`;
  `style: {"type": "line", "colorProperty": "color", "width": 1.6, "opacity": 0.9}`;
  `properties: {"color": "color", "level": "level", "kind": "kind"}`;
  `button: {"kind": "toggle", "default": false}`;
  `producer: {"stage": "OCEAN", "inputsDigest": "sha256:<файл>", "epoch": 0}`;
  `legend: {"kind": "categories", "items": [...]}` — только фактически
  присутствующие в файле цвета (валидатор оверлеев требует, чтобы цвет
  легенды встречался среди цветов фич).
- Свойства фичи:

| Поле | Тип | Смысл |
| --- | --- | --- |
| `kind` | string | `warm` (код 1) / `cold` (код 2) / `neutral` (код 3) |
| `code` | int | 1 тёплое, 2 холодное, 3 смешанное/нейтральное |
| `color` | string `#rrggbb` | 1 → `#d62728` (красный), 2 → `#1f4fd8` (синий), 3 → `#111111` (чёрный) |
| `level` | int | = `code` (ключ сортировки) |
| `speed_ms` | number | характерная скорость линии, м/с (среднее по длине сегментов, 3 знака) |
| `length_deg` | number | длина куска в градусах дуги (с учётом `cos(lat)`), 3 знака |

Названий конкретных течений в свойствах нет — планета произвольная.

### 10.2 Алгоритм (`planetgen/climate/currents_lines.py`)

Чистая детерминированная функция `currents_lines_collection(u, v, kind)`:
срезы `(ny, nx)` — центры ячеек, строка 0 — север (`lat = 90° − (j+0.5)·180°/ny`),
столбец 0 — запад (`lon = −180° + (i+0.5)·360°/nx`), долгота замкнута (тор).

1. **Затравки** — фиксированная решётка `SEED_LON_STEP × SEED_LAT_STEP`
   (нечётные ряды сдвинуты на полшага), `|lat| ≤ 75°`; затравка берётся, только
   если `kind ∈ {1,2,3}` и `|V| ≥ 0.02 м/с`. Дефолт (T14) —
   `SEED_LON_STEP = SEED_LAT_STEP = SEED_STEP_DEG = 25.0°` (прежний дефолт
   7.5° давал слишком густую паутину: 796 линий на 1440×720, polygon freq=64;
   25° — более чистый рисунок, 77 линий). Шаг задаётся опцией
   `--currents-seed-step DEG` (одно значение на обе оси; `seed_step_deg` в
   `write_currents_lines`) либо явными `seed_lon_step`/`seed_lat_step`
   (совместимость API); допустимо только конечное число > 0.
2. **Интегрирование** — RK4 по нормированному направлению потока с учётом
   `cos(lat)`: `dlon/ds = u/(|V|·cos lat)`, `dlat/ds = v/|V|`; шаг
   `stepDeg = 0.75°` дуги; выборка `u/v` билинейная (тор по долготе, зажим по
   широте), `kind` — ближайшая ячейка. Интегрирование вперёд и назад от
   затравки; если одно направление замкнулось в петлю, второе не строится
   (петля не дублируется).
3. **Остановка**: `kind == 0` (суша или слабый поток), `|V| < 0.02 м/с`,
   полюс `|lat| > 85°`, обнаруженная петля (повтор ячейки `1°` через ≥ 8 шагов
   и в пределах `1.5°`), либо лимит `maxStepsPerDirection = 60` шагов на
   направление (до 45° в каждую сторону).
4. **Шов ±180°**: линия режется на куски; точка пересечения шва доводится до
   `lon = ±180°` линейной интерполяцией по широте. Скачок долготы > 180° между
   соседними вершинами запрещён (проверка валидатора оверлеев); все координаты в
   `[−180,180] × [−90,90]`, округление до 3 знаков.
5. **Цвет линии**: доминирующий ненулевой `kind` вдоль сегментов куска,
   взвешенно по длине сегмента (середина сегмента → ближайшая ячейка); ничья —
   меньший код. Сегменты с `kind == 0` в веса и в длину не входят (суша/слабое
   не влияет на цвет и не засчитывается в порог); кусок без ненулевых сегментов
   или с суммарной длиной ненулевых сегментов меньше `minLengthDeg = 0.75°`
   отбрасывается. Коды 1/2/3 → цвета из §10.1; `kind == 0` не рисуется.
6. **Пустой результат** (вся планета — суша/слабое): файл пишется как валидный
   `FeatureCollection` с пустым `features`; слой `currents.lines` в
   `overlays.json` не добавляется (валидатор запрещает пустые `features`),
   `report.currentsLines.overlay = null`.

### 10.3 CLI, отчёт и `--export-only`

- `cli.generate` (grid и polygon): после полигонов климата вызывается
  `write_currents_lines(maps, params, climate_outputs)`; при непустой карте
  запись слоя добавляется в `extra` для `write_overlays`; в отчёт пишутся
  `currentsLines` и `report.overlays.currentsLines`.
- `--export-only` (grid и polygon, из `climate_full`/`report_view`):
  `write_currents_lines` + `write_currents_overlay`: в свежем каталоге
  манифест создаётся с одним слоем `currents.lines`; если `overlays.json` уже
  есть, запись `currents.lines` заменяется/добавляется без дублей и без
  потери остальных слоёв. `--export-fields none` не отменяет карту течений
  (экспортируются только карты, поля `planet.field/1` — нет).
- Детерминизм: те же входные срезы (generate или повторный export-only) дают
  побайтово одинаковые `currents-lines.geojson` и (в свежем каталоге)
  `overlays.json`.
- Растровый grid-путь, `state_export` и `field_export` не меняются.
- **Опция шага затравок `--currents-seed-step DEG` (T14):** шаг сетки затравок
  линий течений в градусах одновременно по долготе и широте (`float`,
  default `25.0°`). Работает в `generate` и в `--export-only` для обоих
  носителей (`grid` и `polygon`); при `--export-only` из того же кэша смена
  шага меняет только карту течений (и слой `currents.lines`), поля/state/физика
  не затрагиваются. Валидация: только конечное число > 0 (`NaN`, `inf`,
  `0`, отрицательные и нечисловые отклоняются — `argparse` rc 2 в CLI,
  `ValueError` в программных `generate`/`export_only`/`write_currents_lines` до
  расчёта/чтения кэша). В `report.currentsLines.params` пишутся фактические
  `seedSpacingDeg: [step, step]` и `seedStepDeg: step` (при разных
  lon/lat-шагах — `null`). Повторный `--export-only` с тем же шагом
  детерминирован, с тем же шагом, что `generate`, — побайтово совпадает.

| `--currents-seed-step`, ° | Линий (1440×720, polygon freq=64) | warm / cold / neutral |
| --- | --- | --- |
| 7.5 (прежний дефолт) | 796 | 317 / 335 / 144 |
| 12 | 313 | — |
| 15 | 198 | 86 / 81 / 31 |
| 18 | 142 | — |
| 20 | 118 | 47 / 45 / 26 |
| **25 (дефолт)** | **77** | 32 / 32 / 13 |
| 30 | 55 | 22 / 24 / 9 |

Замеры — реальный кэш 1440×720 (polygon `Mesh` freq=64, N=40962, проекция
nearest-center на сетке 1440×720); число линий монотонно убывает с ростом шага.

### 10.4 Производительность и размер (замеры 2026-12-17)

- Синтетика 1440×720 (зональный поток + волны + два материка): **1204 линии
  при прежнем дефолте 7,5°** (T13); построение ≈ 1,1 с, ≈ 93 тыс. вершин,
  файл ≈ 1,8 МБ. При дефолте 25° (T14) число линий на 1440×720 существенно
  меньше (см. таблицу §10.3: 77 линий на polygon freq=64, 1440×720).
- Живой `generate` 16×8 (`mesh_freq=4`, шаги 2/2/2), **при прежнем дефолте
  7,5°** (T13): polygon — 821 линия, файл 1 188 167 Б (≈1,2 МБ); grid — 872
  линии, 1 265 223 Б (≈1,3 МБ). При дефолте 25° (T14, те же команды): polygon
  16×8 freq=4 — **104 линии** (замер V05/test_currents_lines.py), grid 16×8 —
  **106 линий** (замер F03, 2026-12-17). `validate_manifest` без ошибок;
  export-only даёт те же байты.
- Параметры по умолчанию зафиксированы константами модуля:
  `STEP_DEG=0.75`, `MAX_STEPS_PER_DIR=60`,
  `SEED_STEP_DEG=SEED_LON_STEP=SEED_LAT_STEP=25.0`, `SEED_LAT_MAX=75`,
  `LAT_LIMIT_DEG=85`, `MIN_LINE_LENGTH_DEG=0.75`, `SPEED_NONE_MS=0.02`.
- Тесты: `tools/planet-gen/tests/test_currents_lines.py` (чистая функция,
  цвета/коды, суша/слабое, шов, детерминизм, writer/overlay/`--export-only`,
  CLI grid+polygon, T14: дефолт 25°, override 15/20/30 в `generate` и
  `--export-only`, валидация `0`/отрицательных/`NaN`/`inf`).

## Проверено

- Сверено с кодом: `currents_lines.py` (T13: `currents_lines_collection`,
  `write_currents_lines`, `currents_layer_entry`, `write_currents_overlay`),
  `cli.py` (вызов в `generate` и `export_only`, `--export-fields none`),
  `ocean.py` (`classify_current_kind`), `overlays.py` (`validate_manifest`).
- Живые прогоны T13 2026-12-17: `test_currents_lines.py` — 25 проверок,
  все зелёные (`python tools/run_tests.py --include planet-gen --only
  currents_lines`: OK, 52,9 с), синтетика 1440×720 (1,1 с, ≈1,8 МБ),
  polygon/grid 16×8 generate + export-only (`validate_manifest` без ошибок).
- T14 2026-12-17: `--currents-seed-step` (дефолт 25°) в `generate` и
  `--export-only` (grid/polygon); замеры числа линий на реальном кэше 1440×720
  (polygon freq=64) — таблица в §10.3; точечный прогон
  `python tests/test_currents_lines.py` (cwd `tools/planet-gen`) — все `[ok]`,
  rc 0 (49 проверок, 49,3 с при базовом прогоне 75,1 с до T14 — см. отчёт T14).
- Регресс (rc=0): `test_climate_outputs_mesh.py` (48,3 с),
  `test_climate_integration.py` (90,7 с), `test_field_export.py` (195,5 с),
  `test_state_export.py`, `test_geojson.py`, `test_fullsphere.py`,
  `test_climate_polygons.py`, `test_climate_ocean.py`.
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
