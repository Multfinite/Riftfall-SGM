---
id: plans.vector-first-transition
title: "Проектирование: переход геологического конвейера на vector-first архитектуру"
type: plan
status: draft
visibility: internal
version: "0.2.0"
updated: "2026-12-20"
question: "Как перейти от grid-first хранения и рендеринга к vector-first: произвольные полигоны как основной тип данных, сохранение векторной геометрии в state, рендеринг без маршевых квадратов?"
reader: "Владелец, ПВУ/ПУО, КУО отдела, исполнители planet-gen/world-sim, ревьюер/аудитор"
source: "docs/contracts/planet-map-l1-l2-l3.md (L1 полигоны, §2.2); docs/contracts/geology-data-contract.md (planet.geology/1); docs/contracts/climate-mesh-contract.md (Mesh API); docs/plans/polygonal-climate-transition-plan.md (полигональный климат); tools/planet-gen/planetgen/plates.py (Plate.outline, trace_outlines); tools/planet-gen/planetgen/vector.py (marching squares, chain, simplify); tools/planet-gen/planetgen/litoform_view.py (текущий рендеринг); tools/planet-gen/planetgen/climate/mesh.py (реализованный меш)"
---

# Проектирование: vector-first переход геологического конвейера

## 0. Проблема и цель

### 0.1 Что не так сейчас

Данные генерируются на сетке `ny×nx`, векторные контуры строятся маршевыми
квадратами на этапе генерации (`plates.trace_outlines`), но **в state не
сохраняются** — сохраняются только растровые поля (`plate_id`, `boundary_type`,
`crust_type`, маски особенностей). Просмотрщик (`litoform_view.py`) заново
контурирует сетку, теряя качество: угловатые полигоны, ступенчатость,
микроскопические контуры для точечных особенностей.

Потеря данных:

```
GEN: плиты → outline (вектор) → trace_outlines (сглаживание, упрощение)
     ↓
     outline живёт только в памяти Plate, в state НЕ попадает
     ↓
STATE: только сетки [ny][nx] + таблицы records без геометрии
     ↓
VIEWER: сетка → marching squares → грубые полигоны → SVG
```

Векторная геометрия уже вычисляется, но выбрасывается. Просмотрщик
восстанавливает худшую копию из растрового представления.

### 0.2 Цель

**Vector-first:** основной тип геологических данных — векторные объекты
(полигоны, линии, точки) в географических координатах. Сетка — внутренний
артефакт вычислений, а не источник правды. Движок оперирует произвольными
полигонами, включая импортированные из внешних GeoJSON-карт.

Критерии приёмки:

1. Векторная геометрия (контуры плит, границы, разломы, особенности)
   сохраняется в `planet.state/1` как векторные поля, а не только сетки.
2. Просмотрщик рендерит вектор напрямую из state, без повторного
   контурирования маршевыми квадратами.
3. Произвольные полигоны (внешние GeoJSON, импортированные карты,
   сгенерированные контуры) — полноправные граждане модели данных.
4. Растровые поля сохраняются как вычисляемые/кэшированные для обратной
   совместимости и быстрых численных операций; вектор — источник правды
   для геометрии.
5. Детерминизм: один сид + параметры → идентичные векторные объекты.
6. Тесты: сохранение/загрузка вектора, рендеринг, обратная совместимость
   со старыми state без векторных полей.

### 0.3 Вне объёма

- Переписывание климатического конвейера — он уже на полигональном меше
  (`climate/mesh.py`); геология должна с ним согласоваться, а не дублировать.
- Изменение контрактов L1/L2/L3 SGM-сервиса — L1 уже поддерживает полигоны
  (`vertices:[[x,z],…]`), наша задача — наполнить их из state.
- PostgreSQL-хранение вектора — отдельная стадия; сейчас state JSON.

---

## 1. Текущее состояние (факты из кода)

### 1.1 Что уже векторное

| Компонент | Векторные данные | Где живут | Сохраняются в state? |
|---|---|---|---|
| Плиты | `Plate.outline: list[list[(lon,lat)]]` | `plates.py:44`, `trace_outlines` | **Нет** |
| Границы плит | сегменты маршевых квадратов | `vector.py:segments_for_levels` | **Нет** (есть `boundary_type` grid) |
| Разломы | таблица records, геометрия не хранится | `state_export.py` faults table | **Нет** (есть `fault_id` grid) |
| Речная сеть | `river_network` table с путями | `state_export.py` | Частично (table records) |
| Внешние карты | GeoJSON полигоны/линии/точки | `litoform_maps.py`, `external_maps.py` | Как растровые маски |
| Климат | полигональный меш, регионы | `climate/mesh.py`, `regions.py` | Отдельный формат `planet.climate-mesh/1` |
| L1 топология | `polygons[].vertices` | контракт `planet.topology-l1/1` | N/A (целевой формат SGM) |

### 1.2 Что только растровое

Все геологические поля в `static` слое state — `[ny][nx]` массивы:

- `lithosphere.plate_id`, `crust_type`, `crust_age_s`, `province_type`
- `lithosphere.boundary_type` (diagnostic), `fault_id`, `basin_id`
- 12+ масок особенностей (`volcano_id`, `hot_spot_id`, `ophiolite_id`, …)
- `elevation_m`, `ocean_mask`, `land_mask`

### 1.3 Потеря качества

`trace_outlines` уже делает:
- маршевые квадраты по сетке меток;
- сшивку сегментов в замкнутые цепочки (`vector.chain`);
- сглаживание (`_smooth`, 2 прохода);
- упрощение Дугласа–Пекера с подгонкой под `points_min/max`.

Затем просмотрщик делает это **заново из грубой сетки**, без сглаживания
генерации и без сохранённых контуров. Отсюда угловатость.

---

## 2. Целевая архитектура

### 2.1 Принципы

1. **Вектор — источник правды для геометрии.** Контуры плит, границы,
   разломы, особенности хранятся как векторные объекты в state. Сетки —
   производное представление для численных операций и кэша.

2. **Произвольные полигоны.** Модель векторного объекта не привязана к
   сетке: это GeoJSON-совместимые `Polygon`, `MultiPolygon`, `LineString`,
   `MultiLineString`, `Point`, `MultiPoint`. Внешние карты и генератор
   используют один формат.

3. **Аддитивность.** Новые векторные поля добавляются в state как
   дополнительные; старые ридеры их игнорируют. Растровые поля не
   удаляются — они остаются для симуляции, климата, быстрых запросов.

4. **Согласованность с климатическим мешем.** Геологические полигоны
   могут быть привязаны к ячейкам `climate/mesh.py` (икосаэдрическая
   геосетка), но не обязаны: границы плит произвольны и не совпадают
   с меш-ячейками.

5. **L1-совместимость.** Векторные объекты state преобразуются в
   полигоны `planet.topology-l1/1` (`vertices:[[x,z],…]`) для SGM.

### 2.2 Модель векторного поля

Новый `kind` поля state не вводится (контракт `planet.geology/1` §1
ограничивает `scalar|vector|mask|table`). Вместо этого векторные объекты
хранятся как `table` с GeoJSON-геометрией в record:

```json
{
  "kind": "table",
  "units": "1",
  "data": [
    {
      "recordId": "plate-outline:7",
      "recordSchema": "planet.geology/vector-feature/1",
      "type": "plate_outline",
      "featureType": "Polygon",
      "geometry": {
        "type": "Polygon",
        "coordinates": [[[lon, lat], [lon, lat], ...]]
      },
      "properties": {
        "plateId": 7,
        "crust": "continental",
        "poleLat": 12.3,
        "poleLon": -45.6,
        "omegaDegMy": 0.42
      },
      "source": "generated",
      "producer": "lithosphere.plates@0.2.0"
    }
  ]
}
```

Идентификатор схемы record: `planet.geology/vector-feature/1`
(расширение `planet.geology/record/1` с обязательным `geometry`).

Типы векторных объектов (`featureType` + `type`):

| `type` | Геометрия | Источник |
|---|---|---|
| `plate_outline` | Polygon/MultiPolygon | `plates.trace_outlines` |
| `plate_boundary` | LineString/MultiLineString | границы плит (классификация по движению) |
| `fault_trace` | LineString | разломы |
| `rift_axis` | LineString | дивергентные границы на континентальной коре |
| `subduction_zone` | LineString | субдукция |
| `suture` | LineString | коллизия |
| `transform_boundary` | LineString | трансформ |
| `coastline` | LineString | береговая линия |
| `shelf_polygon` | Polygon | шельф (континентальная кора под водой) |
| `volcanic_center` | Point/MultiPoint | вулканы |
| `hotspot` | Point | хот-спот |
| `hotspot_trail` | LineString | трек хот-спота |
| `seamount_chain` | LineString/MultiPoint | симаунты |
| `island_arc` | Polygon/LineString | островная дуга |
| `ophiolite_belt` | Polygon/MultiPoint | офиолиты |
| `terrane` | Polygon | террейн/фрагмент |
| `orogenic_belt` | Polygon | орогенный пояс |
| `basin` | Polygon | бассейн |
| `craton` | Polygon | кратон |
| `litoform_external` | любой | импортированные GeoJSON-карты |

### 2.3 Слои state

Векторные поля живут в слое `static` (геология не меняется в тиках
симуляции; изменения — дельтами `planet.delta/1`):

```
layers.static.lithosphere.plate_outlines    — table vector-feature
layers.static.lithosphere.boundary_lines    — table vector-feature
layers.static.lithosphere.fault_traces      — table vector-feature
layers.static.lithosphere.feature_polygons  — table vector-feature (общий)
layers.static.lithosphere.feature_points    — table vector-feature (точки)
```

Существующие растровые поля сохраняются:

```
layers.static.lithosphere.plate_id          — grid (кэш/вычисления)
layers.static.lithosphere.boundary_type     — grid (diagnostic)
layers.static.lithosphere.volcano_id        — grid (кэш)
...
```

Между вектором и растром — отношение: **вектор первичен, растр —
растеризация вектора** для численных операций. При генерации сначала
строятся векторные объекты, затем они растеризуются в сетку (как уже
делает `litoform_maps.rasterize_type` для внешних карт).

---

## 3. Поток данных после перехода

### 3.1 Генерация (GEN)

```
плиты (seed, тектоника)
  ↓
Plate.outline (вектор, trace_outlines + сглаживание)
  ↓
классификация границ по относительному движению (векторные линии)
  ↓
особенности: полигоны/линии/точки (вектор)
  ↓
растеризация вектора в сетку (для симуляции/климата/кэша)
  ↓
state: векторные table + растровые grid (оба представления)
```

Ключевое изменение: векторные контуры, которые уже вычисляются в
`plates.py`, больше не выбрасываются. Они сериализуются в state.

### 3.2 Просмотрщик (VIEWER)

```
state
  ↓
векторные поля (table vector-feature) → прямые SVG path/circle
  ↓ (fallback для старых state без вектора)
растровые поля → marching squares → SVG (текущий путь)
```

Просмотрщик больше не контурирует точечные особенности маршевыми
квадратами: точки рендерятся как `<circle>`, линии — как `<path>` без
замыкания, полигоны — как `<path>` с заливкой. Сглаживание Чайкина
применяется только к грубым импортированным контурам; собственные
контуры уже сглажены при генерации.

### 3.3 L1 топология (SGM)

```
state vector-feature
  ↓
преобразование координат (lon/lat → блоки мира)
  ↓
planet.topology-l1/1 polygons[].vertices
  ↓
SGM сервис → мод
```

---

## 4. Фазы реализации

### Фаза V1: Сохранение контуров плит

**Цель:** перестать терять уже вычисленные векторные контуры.

- В `state_export.py` добавить сериализацию `Plate.outline` в
  `lithosphere.plate_outlines` (table vector-feature).
- В `plates.py` гарантировать, что `outline` заполнен для всех плит
  после тектонических шагов (сейчас `trace_outlines` вызывается в CLI;
  проверить путь resume).
- Контракт: `planet.geology/vector-feature/1` record schema.
- Тесты: round-trip state → JSON → state, геометрия не теряется.

**Риски:** размер state JSON вырастет (контуры 114 плит × до 160 точек).
Оценка: ~1–3 МБ на текущей сетке 64×32; приемлемо, позже — npz/сжатие.

### Фаза V2: Векторные границы и разломы

**Цель:** границы плит и разломы как линии, а не только сетка кодов.

- Классификация границ (`_relative_motion_cells`, `boundary_type`)
  дополняется векторными линиями: трассировка по границам плит
  (использовать сегменты `trace_outlines` или отдельный trace).
- Разломы (`fault_id` grid) трассируются в линии через
  marching squares по маске `fault_id > 0`.
- Сохранение в `lithosphere.boundary_lines`, `lithosphere.fault_traces`.
- Типы: `plate_boundary`, `fault_trace`, `rift_axis`, `subduction_zone`,
  `suture`, `transform_boundary`.

### Фаза V3: Векторные особенности

**Цель:** все litoform-особенности как векторные объекты.

- Полигональные особенности (шельф, террейны, орогены, бассейны,
  кратоны, LIP, офиолиты, островные дуги) — контуры из масок через
  существующий `vector.py` (один раз при генерации, с сохранением).
- Линейные особенности (треки хот-спотов, асейсмические хребты,
  границы террейнов) — линии.
- Точечные особенности (вулканы, хот-споты, симаунты) — точки
  (координаты центров клеток, без маршевых квадратов).
- Сохранение в `lithosphere.feature_polygons`,
  `lithosphere.feature_points`.

### Фаза V4: Vector-first просмотрщик

**Цель:** рендер вектора напрямую, без повторного контурирования.

- `litoform_view.py`: читать vector-feature table; рендерить
  Polygon → `<path>`, LineString → `<path>` без замыкания,
  Point → `<circle>`.
- Fallback: если векторных полей нет (старый state), текущий
  растровый путь с marching squares.
- Убрать зависимость от `_chaikin_smooth` для собственных контуров
  (они уже сглажены); оставить только для импортированных GeoJSON.
- Проверить все 29 панелей на векторных данных.

### Фаза V5: Импорт произвольных полигонов

**Цель:** внешние GeoJSON-карты как вектор, а не только растровые маски.

- `external_maps.py` / `litoform_maps.py`: сохранять исходные
  GeoJSON-фичи в state как `litoform_external` vector-feature,
  в дополнение к растеризованным маскам.
- Режимы `strict/soft/seed` сохраняются для растрового наложения;
  векторные фичи доступны для L1 и просмотрщика.
- Произвольные полигоны (не из каталога litoform) — сохраняются
  с `featureType` и `properties`, не теряются.

### Фаза V6: L1-топология и SGM

**Цель:** векторные объекты state → полигоны L1.

- Маппинг vector-feature → `planet.topology-l1/1` polygons:
  `plate_outline` → CONTINENT/OCEAN_BASIN, `orogenic_belt` →
  MOUNTAIN_RANGE, `basin` → SETTLEMENT? (нет, бассейн = регион),
  `fault_trace`/`rift_axis` → коридоры или границы.
- Преобразование lon/lat → блоки мира через проекцию L3.
- Импортёр в SGM (C++ или Python bridge) — отдельная задача по
  контракту `planet-map-l1-l2-l3.md` §6, стадия C2.

---

## 5. Формат vector-feature record

Полная схема (предложение `planet.geology/vector-feature/1`):

```json
{
  "recordId": "string (уникальный в пределах state)",
  "recordSchema": "planet.geology/vector-feature/1",
  "type": "plate_outline | plate_boundary | fault_trace | ...",
  "featureType": "Polygon | MultiPolygon | LineString | MultiLineString | Point | MultiPoint",
  "geometry": { "type": "...", "coordinates": [...] },
  "properties": {
    "plateId": 7,
    "crust": "continental",
    "boundaryType": "subduction",
    "source": "generated | imported | derived",
    "producer": "lithosphere.plates@0.2.0",
    "epoch": "0x5eed@c1",
    "name": "опционально"
  },
  "source": "generated",
  "producer": "lithosphere.plates@0.2.0"
}
```

Требования к геометрии:

- Координаты в WGS84-подобных градусах: `[lon, lat]`, lon ∈ [-180, 180],
  lat ∈ [-90, 90].
- Полигоны замкнуты (первая точка == последняя), кольца не самопересекаются.
- Шов карты (lon = ±180): полигоны, пересекающие шов, либо разбиваются
  на `MultiPolygon`, либо несут флаг `crossesSeam` (как в L1 контракте).
- Точки — центры клеток или произвольные координаты импорта.

---

## 6. Обратная совместимость

| Сценарий | Поведение |
|---|---|
| Новый state, старый просмотрщик | Векторные table игнорируются (неизвестный recordSchema); растровые поля на месте — работает как раньше |
| Старый state, новый просмотрщик | Векторных полей нет — fallback на растровый marching squares |
| Новый state, новый просмотрщик | Векторный рендер напрямую, без контурирования |
| Внешний GeoJSON импорт | Растровые маски + векторные фичи; оба представления |
| Симуляция (world-sim) | Читает растровые поля как раньше; вектор — для геометрии/событий |

Удаление растровых полей не планируется в обозримой перспективе:
они нужны для климатического меша, гидрологии, быстрых численных
операций и кэша чанков L2. Вектор и растр — два представления одной
геологии, а не замена одного другим.

---

## 7. Решения владельца (2026-12-20)

| ID | Решение |
|---|---|
| VF-Q1 | **Хранить как уже сделано с векторами:** `table` records в state (паттерн `hydrosphere.river_network`, `lithosphere.plates`): `recordId`, `recordSchema`, `type`, `geometry` + domain-свойства. Геометрия — GeoJSON в координатах lon/lat. **GeoJSON-экспорт обязателен:** дополнительно выгружать векторные слои в `<out>/maps/vector/*.geojson` (FeatureCollection) и/или отдавать по эндпоинту; table в state — источник, GeoJSON — экспортная проекция. |
| VF-Q2 | **Разбивать.** Полигоны и линии, пересекающие шов `lon = ±180`, разбиваются при генерации на части и хранятся как `MultiPolygon` / `MultiLineString` (или несколько records). Флаг `crossesSeam` в state не хранится; на уровне L1 он выводится из факта разбиения и шва L3 (см. V6). |
| VF-Q3 | **Нет, два уровня детализации не нужны.** Хранится одна детальная геометрия. Упрощение (Дуглас–Пекер / Чайкин) — операция на экспорте/рендере, а не отдельные хранимые LOD-копии. L1/L2 в контракте SGM — это граф регионов и план чанка, а не два разрешения геометрии. Если для L1-графа нужны грубые полигоны, они получаются упрощением на этапе маппинга V6, без дублирования в state. |
| VF-Q4 | **Не привязывать.** Геологические полигоны независимы от климатического меша (`climate/mesh.py`); общих границ и синхронизации ячеек нет. Растровые поля остаются мостом между геологией и климатом. |
| VF-Q5 | **Да, пространственный индекс нужен.** Без новой зависимости (только numpy + stdlib): прагматичный путь — сеточный пространственный хэш (uniform grid / bucket index): ключ ячейки lon/lat → список featureId, затем точный `point-in-polygon` тест только по кандидатам из корзины. Для грубых полигонов — bbox-фильтр. API: `index.build(features)`, `index.query(lon, lat) -> featureIds`, `index.point_in_feature(lon, lat, feature)`. R-tree как опция на будущее, если сеточный хэш перестанет успевать. |

### 7.1 Следствия решений для фаз

- **V1:** сериализация `Plate.outline` в `lithosphere.plate_outlines` (table
  vector-feature, GeoJSON Polygon/MultiPolygon); шов разбивать сразу (VF-Q2);
  параллельный GeoJSON-экспорт в `<out>/maps/vector/plate_outlines.geojson` (VF-Q1).
- **V2/V3:** те же правила: линии через шов — `MultiLineString`; точки — без шва.
- **V4:** рендер из table; упрощение на лету для SVG не требуется (контуры уже
  сглажены в генерации); Chaikin остаётся только для импортированных GeoJSON.
- **V5:** внешние GeoJSON-фичи сохраняются как vector-feature records
  (`type=litoform_external`) с исходной геометрией и свойствами; растровые
  маски — производное представление.
- **V6:** маппинг в L1 с упрощением под граф регионов (VF-Q3); `crossesSeam`
  и швы L3 восстанавливаются проекцией, а не хранением.
- **Индекс (VF-Q5):** реализуется в V4/V5 как общий модуль
  `planetgen/vector_index.py` (сеточный хэш + point-in-polygon), используется
  просмотрщиком, экспортом и будущими запросами симуляции.

---

## 8. Проверено

- Факты о текущем state: 35 static-полей, все сетки/table без геометрии;
  `lithosphere.plates` table[114] без outline; `lithosphere.faults` table[4].
- `Plate.outline` вычисляется в `plates.trace_outlines` (строка 458),
  содержит сглаженные и упрощённые контуры, но в state не сериализуется.
- Просмотрщик `litoform_view.py` повторно контурирует сетки через
  `isobands.build_bands` + marching squares; точечные особенности
  рендерятся кружками как fallback.
- Климатический меш `climate/mesh.py` реализован (91 КБ, икосаэдрическая
  геосетка, `Mesh` API, lookup, to_dict/from_dict) — векторная
  инфраструктура уже есть для климата.
- L1 контракт `planet-map-l1-l2-l3.md` §2.2 уже определяет полигоны
  `vertices:[[x,z],…]`, `crossesSeam`, виды `kind` — целевой формат
  для SGM.
- Документ — проект (`status: draft`), решения владельца по VF-Q1..Q5
  зафиксированы в §7 (2026-12-20). Реализация фаз V1–V6 — после подтверждения
  старта; первая и самая малая фаза — V1 (сохранение уже вычисленных контуров плит).
