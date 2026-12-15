---
id: contracts.climate-map
title: "Контракт: полигональные карты климата (planet.climate-map/1)"
type: contract
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-15"
question: "В каком формате генератор отдаёт карты климата просмотрщику: полигоны Кёппена, биомов и осадков, их свойства и запись в overlays?"
reader: "Разработчики planet-gen и просмотрщика карт; владелец"
source: "tools/planet-gen/planetgen/climate/polygons.py; tools/planet-gen/planetgen/climate/artifacts.py (temperature canon); tools/planet-gen/planetgen/cli.py; tools/planet-gen/planetgen/overlays.py (валидатор); живой прогон --grid 16 8 и карты в Q:\\Temp\\Multfinite\\riftfall_poly_check2 [И]"
---

# Контракт `planet.climate-map/1`

## 0. Назначение и правило

Модель климата считает поля **на сетке** (центры ячеек). На карту для просмотрщика
климат кладётся **полигонами**: каждый климатический слой — GeoJSON
`FeatureCollection` из `MultiPolygon` в географических координатах (lon, lat),
как уже было у температуры (`maps/climate/temperature-annual.geojson` [И]).
Сетка остаётся источником модели и отдельными срезами `planet.field/1`
(`classify.koppen`, `biome.id`, …) — это не карта-слой, а данные.

Логический идентификатор формата набора слоёв — `planet.climate-map/1`; сами
файлы — обычный GeoJSON (RFC 7946), дополнительные сведения лежат в
`properties` и в записи слоя `maps/overlays.json`.

## 1. Файлы слоёв

Каталог — `<out>/maps/climate/`, ссылка из overlay-слоя — относительно `maps/`:

| Файл слоя | overlay `id` | Что это | Тип свойств |
| --- | --- | --- | --- |
| `koppen.geojson` | `climate.koppen` | Климат Кёппена (стадия CLASSIFY) | категориальный |
| `biomes.geojson` | `climate.biomes` | Биомы CLASSIFY | категориальный |
| `precipitation-annual.geojson` | `climate.precipitation` | Годовые осадки, мм/год | полосатый (изополя) |
| `temperature-annual.geojson` | `temperature.annual` | Годовая температура, °C (существующий канон) | полосатый (канон SW-0034) |

Порядок в overlays: `temperature.annual` — 310, `climate.koppen` — 311,
`climate.biomes` — 312, `climate.precipitation` — 313. Включён по умолчанию
только `temperature.annual` (`button.default: true`); новые слои —
`button.default: false`.

## 2. Геометрия

- `Feature.geometry.type == "MultiPolygon"`; координаты — пары `[lon, lat]` в
  градусах, `lon ∈ [-180, 180]`, `lat ∈ [-90, 90]` (контур слегка за пределами
  диапазона зажимается и округляется до 4 знаков).
- Контуры строятся из узловой сетки поля (центры ячеек → билинейно, долгота
  замкнута) движком «изополос» (`isobands.build_bands`); упрощение — Дуглас—Пекер
  (`band_tolerance_deg`), обрезка по широте — `vector_lat_clamp_deg`.
- Пустой слой недопустим: `features` непуст, у каждой фичи непустые
  `coordinates`.

## 3. Свойства фич

### 3.1 Категориальный слой (`koppen`, `biomes`)

Один `MultiPolygon` на каждый встреченный код; полигон — область кода.

| Поле | Тип | Смысл |
| --- | --- | --- |
| `code` | int | Код класса: для `koppen` — байт `(group << 5) | subgroup`, для `biomes` — `biome_id` CLASSIFY |
| `label` | string | Читаемое имя: `Af`, `Cfb`, `ET`… или имя биома (`TropicalRainForest`) |
| `color` | string `#rrggbb` | Цвет заливки (уникальный оттенок на класс, HLS→hex) |
| `level` | int | = `code` (ключ сортировки слоя) |

Коды — источник: `koppen_str()` / `biome_name()` в `planetgen/climate/classify.py`.

### 3.2 Полосатый слой (`precipitation-annual`)

| Поле | Тип | Смысл |
| --- | --- | --- |
| `level` | number | Нижняя граница полосы (в единицах поля) |
| `high` | number | Верхняя граница полосы |
| `label` | string | `"<low>...<high> <unit>"` |
| `color` | string `#rrggbb` | Цвет полосы (градиент по значению) |
| `unit` | string | `mm/year` |

Полоса `precipitation-annual`: шаг `max(50, round(span/8/50)*50)` мм/год, не
более ~8–9 полос. У канонического `temperature-annual` свойства прежние по
SW-0034 (`color`, `level`, `tempC`, `unit: "°C"`, `label`, при полярном
продолжении `polar: true`) — контракт его не меняет.

## 4. Запись в `maps/overlays.json`

Слой добавляется в список `layers` (канон `planet.overlays/1` [И]):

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
`legend` с парами `label`/`color` первых фич, `producer` с `inputsDigest`
(sha256 файла слоя). Валидатор оверлеев требует: цвет в `#rrggbb`,
координаты в диапазоне lon/lat, непустую легенду [И].

## 5. Отчёт и проверяемость

- `report.json` → `climatePolygons`: словарь `{ "<файл>.geojson": {"file", "features", "bytes"} }`
  для `koppen.geojson`, `biomes.geojson`, `precipitation-annual.geojson`.
- `temperatureField` в отчёте — прежний канон.
- Тест `tools/planet-gen/tests/test_climate_polygons.py`: категориальные
  полигоны по коду, полосатые изополя, запись файлов и слоёв
  (`climate.koppen`, `climate.biomes`, `climate.precipitation`).
- Живой прогон 16×8: `koppen.geojson` — 2 фичи (`Af`), `biomes.geojson` — 3
  (`TropicalRainForest`, …), `precipitation-annual.geojson` — 8 полос,
  `overlays.json` содержит все три слоя [И].

## 6. Границы

- Месячные климатические карты (12 температур/осадков) полигонами пока не
  выводятся — только годовые (`temperature-annual`, `precipitation-annual`).
- Источник — поля годового климата конвейера; прокси-флаг в свойства фич не
  пишется (это карта-производная, а не поле состояния).
- Изменение набора слоёв — запись в эту таблицу §1 и проверка валидатором
  оверлеев; молчаливые новые слои не допускаются.

## Проверено

Сверено с кодом: `planetgen/climate/polygons.py` (формат свойств, цвета,
зажим координат), `planetgen/climate/artifacts.py` (канон температуры),
`planetgen/cli.py` (вызов, запись `report.climatePolygons`), выводом реального
прогона 16×8 и тестом `test_climate_polygons.py`. `approved` не выставлен.
