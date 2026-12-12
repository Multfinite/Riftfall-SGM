---
id: contracts.planet-map-l1-l2-l3
title: "Контракт: карта планеты L1–L3 (топология, план чанка, проекция)"
type: contract
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-12"
question: "Какие машинно-читаемые данные описывают карту планеты на уровнях L1 (регионы), L2 (план чанка) и L3 (проекция), чтобы генератор мира (мод) строил мир детерминированно из исходных данных, закреплений и дельт игрока?"
reader: "Разработчики сервиса SGM (C++), planet-gen/world-sim, мода Topology: Planet"
source: "Riftfall-Topology-Planet/docs/world-pipeline.md §1–§6 [И]; Riftfall-SGM README (5-уровневый граф, SaveEpoch, эндпоинты) [И]; include/riftfall/sgm/topology.hpp, projection.hpp [И]; include/riftfall/sgm/json_codecs.hpp [И]; src/topology.cpp (имена enum, create_default_planet_world, validate_world) [И]; Спека А §3.2/§5.3 протокольного репозитория Riftfall-The-Lazarus-Protocol/contracts (внешняя зависимость ABI v1) [И]"
---

# Контракт: карта планеты L1–L3

## 0. Порядок работ и границы

Порядок этапов (решение владельца): **контракты данных → реализация L1–L3 в сервисе SGM → мод последним**.
Мод — потребитель плана чанка, а не источник правды: блоки воспроизводятся из
`(seed, исходные данные планеты, версия проекции, закрепления, дельты)` [И] `world-pipeline.md` §1, §5.

Шкала: `1 блок = 1 м`; чанк = `16×16` блоков; мир = `widthChunks × heightChunks` чанков [И] `WorldPassport`.

Схемы этого контракта:

| Схема | Уровень | Содержит |
|---|---|---|
| `planet.topology-l1/1` | L1 | граф регионов сферы: узлы, связи, полигоны, коридоры |
| `planet.projection-l3/1` | L3 | таблицы проекции миров, привязки чанков к регионам, швы, крышки, порталы |
| `planet.map-plan-l2/1` | L2 | план одного чанка: что строить в точке `(world, cx, cz)` |
| `planet.source-data/1` | вход | исходные данные планеты (условие воспроизводимости; §1) |
| `planet.pin/1`, `planet.player-delta/1` | надстройка | закрепления и дельты игрока поверх L2 (§5) |

`EntityRef` (`Domain/Id`, каноническая строка) и enum `TopologyLevel`, `DomainId`,
`MediumType` приходят из внешнего ABI v1 (`contracts.hpp`) и этим контрактом **не меняются** [И].

## 1. Исходные данные планеты (`planet.source-data/1`) — вход L1–L3

Один мир = один документ; поля обязательны, список расширяется аддитивно
[И] `world-pipeline.md` §2:

| Поле | Тип | Смысл |
|---|---|---|
| `planetId`, `sourceDataVersion` (uint) | строка, число | идентичность и версия исходных данных; версия растёт при замене карт, смена версии проекции — миграция, а не тихая перегенерация [И] §5 |
| `radiusBlocks` | число | радиус планеты, блоков |
| `star.distanceAu`, `star.class`, `star.luminosity` | числа, строка | удалённость, спектральный класс, светимость звезды |
| `spin.map`, `tectonics.map`, `elevation.land`, `elevation.water`, `currents.map`, `winds.map` | поле | карты (см. ниже) |
| `setting.*` | объект | прочее из сеттинга; первый этап — пусто |

Поле (`*.map`) — либо равномерная сетка, либо процедурный источник с параметрами
[И] `world-pipeline.md` §2:

```json
{"kind": "grid", "resolutionDeg": 0.5}
{"kind": "procedural", "source": "procedural/ferrel-3", "params": {}}
```

Предлагаемое соответствие с `planet.state/1` (импортёр — стадия реализации, не существующий код) [Г]:

| Поле источника | Предлагаемый источник в state |
|---|---|
| `elevation.land` / `elevation.water` | `static.elevation_m` + `static.ocean_mask` (суша выше уровня моря, вода ниже) |
| `tectonics.map` | `static.lithosphere.plate_id`, `lithosphere.crust_type/crust_age_s`, diagnostic `lithosphere.boundary_type` |
| `spin.map` | полюс/скорость вращения из GEN (`spin`) |
| `winds.map` | `initial.atmosphere.wind_u_ms/wind_v_ms` |
| `currents.map` | океанские течения proxy (если есть поле) |

## 2. L1 — граф регионов (`planet.topology-l1/1`)

Документ собирает формы существующих ответов сервиса
(`GET /worlds/{id}/topology` и `GET /worlds/{id}/polygons`) [И] `json_codecs.hpp`:
`{world, nodes[], edges[], polygons[], corridors[], excessMarkers[]}`.
Непрерывный граф: клеток-сущностей нет, есть регионы; поиск — «какой регион содержит точку» [И] `world-pipeline.md` §4.

### 2.1 Узлы

Поля узла [И] `topology_graph_to_json`, `TopoNode`:

| Поле | Тип | Смысл |
|---|---|---|
| `ref`, `shortRef` | строка | `EntityRef` в канонической/короткой форме |
| `parentRef` | строка (`""` у корня) | родитель по связи CONTAINS |
| `level` | целое `1..5` | уровень графа (таблица ниже) |
| `kind`, `name` | строка | вид (`WORLD`, `CONTINENT`, `RIVER_CHAIN`, …) и имя |
| `medium` | enum | `LAND`, `WATER_SURFACE`, `ROAD`, `SUBTERRANEAN`, `PORTAL` |
| `yMin`, `yMax` | целые | вертикальный диапазон 3D-объёма, блоков |
| `priority` | целое | приоритет при перекрытии регионов |
| `cityStyle` | строка | стиль застройки (`wilderness`, …) |
| `centerX`, `centerZ` | целые | центр в блоках мира |

Уровни (имена — из использования в `create_default_planet_world` [И]; числовые значения живут во внешнем ABI, подтверждение — открытый вопрос Q-M1):

| # | Уровень | Примеры узлов |
|---|---|---|
| 1 | `World` | мир целиком |
| 2 | `MacroLandOcean` | океанский бассейн, континент |
| 3 | `LargeFeature` | горный хребет, поселение, цепочка реки, шоссе, пещерная система |
| 4 | `SmallFeature` | район города, зал пещеры |
| 5 | `LeafSegment` | комната здания, отрезок реки, тоннель |

### 2.2 Связи, полигоны, коридоры

- **CONTAINS**: родитель → потомок; строгое возрастание уровня, без циклов [И] README, `validate_world`.
- **CONNECTS** (`edges[]`): `{fromRef, toRef, medium, travelCost, bidirectional, antipodalPole, label}` [И].
- **Полигоны** (`polygons[]`): `{ref, name, kind, medium, priority, yMin, yMax, blendThickness, cityStyle, crossesSeam, vertices:[[x,z],…]}` + необязательный `subterranean {tempDeltaDeciC, geothermalFlux, humidityPct, gasType, ventilationLinks[]}`. Виды `kind`: `CONTINENT`, `OCEAN_BASIN`, `MOUNTAIN_RANGE`, `CLIMATE_BELT`, `SETTLEMENT`, `DISTRICT`, `ANOMALY_ZONE`, `SUBTERRANEAN_BIOME` [И].
- **Коридоры** (`corridors[]`): `{ref, name, kind, medium, halfWidth, deckY, points:[[x,z],…]}`; виды коридора: `ROAD`, `HIGHWAY`, `RIVER`, `SUBWAY`, `TUNNEL`, `BRIDGE` [И].
- **Эксцессы** (`excessMarkers[]`, §57): `{excessId, pattern, reasonCode, summary, x, y, z, relatedRefs[]}` — особые маркеры (например, `TWIN_RIVAL_SHOPS`) [И].

Инварианты L1: родительский уровень всегда меньше дочернего; цепочка CONTAINS ациклична;
`EntityRef` живых узлов уникальна (generation защищает от висячих ссылок);
`yMin ≤ yMax`; `crossesSeam=true` допустим только при наличии отвечающего шва в L3.
Проверка в коде: `validate_world` (плотные слоты, циклы, порядок уровней, валидность полигонов) [И].

## 3. L3 — проекция (`planet.projection-l3/1`)

Поля таблиц и привязок — по `projection.hpp` [И]:

- **Таблица мира** (`ProjectionTable`): `{abiVersion, world, projectionVersion, planetRadiusBlocks, widthChunks, heightChunks, profile, seams[], caps[]}`; `profile` — `FlatTorus` | `BoundedBox` | `EndlessPlane` (wire-строка — `projection_profile_name`, см. Q-M2).
- **Привязка** (`ProjectionBinding`): прямоугольник чанков `[cx0,cx1)×[cz0,cz1)` ↔ `regionRef` (узел L1), плюс `band`, необязательный `seamId`, `yaw`, целочисленные сдвиги `du`, `dv`.
- **Шов** (`SeamSpec`): `{seamId, kind: Meridian|Pole|CapContour, axis: U|V, at, shiftU, shiftV, yaw, targetWorld}`; `targetWorld` равен своему миру, если шов замыкается внутри (полюсной) [И].
- **Полярная крышка** (`CapSpec`): квадрат чанков у внутреннего края кольца — `{capId, pole: NORTH|SOUTH, capHalfSideChunks, ringsPerHemisphere, guardBlocks, anchorCx, anchorCz}` [И].
- **Портал** (`ProjectionPortal`): переход между мирами `{portalId, fromWorld, toWorld, fromRect, toRect, yaw, bidirectional}`. Шов и портал не смешиваются: шов — граница внутри тора, портал — между измерениями [И].

Перевод широты/долготы в чанк — Спека А §3.2 [И]:

```text
u = (lon + 180°) / 360° · W,   W = 2πR / 16
v = (90° − lat) / 180° · H,    H = W / 2
```

(v от северного полюса, т.к. в Minecraft `+Z` — юг; долгота заворачивается в `[−180°,180°)`, широта ограничивается полюсами.) Результат перевода: чанк, дробные `fx/fz ∈ [0,1)`, привязка, регион, флаг шва [И] `LatLonLookup`.

Инварианты L3 (по `validate`/`validate_graph` [И]): одна таблица на мир и совпадение `projectionVersion` у привязок; покрытие мира без пропусков и наложений; точка попадает ровно в одну привязку; трансформации целочисленны; швы взаимны и сосед существует; крышка стыкуется по всему контуру; портал не внутри одного мира.

## 4. L2 — план чанка (`planet.map-plan-l2/1`)

Форма ответа сервиса (`GET /worlds/{id}/build-plan?cx&cz`) [И] `chunk_build_plan_to_json`:

```json
{
  "abiVersion": 1, "worldId": "earth-0", "worldRef": "…",
  "cx": 20, "cz": 4, "foldedCx": 4,
  "topologyProfile": "CYLINDER_ANTIPODAL_1B", "baseSurfaceY": 68,
  "cityStyle": "wilderness",
  "districts": [{"ref": "…", "kind": "DISTRICT", "name": "…", "priority": 10, "yMin": 60, "yMax": 90}],
  "corridors": [{"ref": "…", "kind": "RIVER", "medium": "WATER_SURFACE", "halfWidth": 3, "deckY": 66}],
  "excessMarkers": [], "networkAnchors": []
}
```

Семантика: план — детерминированная функция `(world, cx, cz, версия L1, projectionVersion)` [Г]. Координаты внутри чанка у шва приводятся снятием сдвига шва (`foldedCx`) [И]. Каждый `ref` в `districts`/`corridors` обязан существовать в L1.

**Пробел:** текущий план не несёт полевых данных (высоты, биом) — их добавление предлагается аддитивным блоком `fields` со ссылками на срезы `planet.field/1` и `sourceDataVersion` [Г]; мод не должен выдумывать отсутствующие поля. Разрешение сэмплирования полей (поблочно из сетки / поклеточно) — вопрос Q-M4.

## 5. Закрепления и дельты игрока (над L2)

Воспроизведение чанка [И] `world-pipeline.md` §5:

```text
исходные данные планеты + seed + версия проекции + закрепления + дельты → план → блоки
```

Правила: детерминизм; офлайн (без соседей); смена версии проекции — миграция;
дельта накладывается **после** генерации. Приоритет: дельта игрока > закрепление > процедурный результат;
два закрепления на одну область — ошибка данных с обоими `pinId`, а не «последнее победило» [И] §6.

Формат закрепления [И] §6 (пример): `{pinId, kind, target:{regionRef, latRange, lonRange}, value, sinceVersion, author, note}`; виды: климат зоны, биом, город, объект, запрет.

### 5.1 Категории дельт игрока и причинность (решение владельца) [А]

Главные категории дельт — три; список расширяемый, новые категории добавляются записью в эту таблицу, а не молча в коде:

| Категория | Что значит | Обязательные поля именно этой категории |
|---|---|---|
| `ITEM_ADDED_TO_SLOT` | предмет добавлен в слот | владелец слота: тип `BLOCK`/`PLAYER`/`OTHER` + ссылка на владельца; индекс слота; `itemId`; количество; заполненность до/после |
| `BLOCK_REMOVED` | блок удалён | координаты `x,y,z`; удалённый блок; что было на его месте до |
| `BLOCK_PLACED` | блок поставлен | координаты `x,y,z`; поставленный блок; блок, заменённый при постановке (если был) |

Прочее (снятие предмета из слота, перемещение между слотами, изменение блока без удаления/постановки и т.п.) — дополнительные категории того же вида [Г]; они не отменяют трёх главных и не меняют обязательную оболочку записи.

**Каждая дельта обязана хранить причину и вызвавший объект.** Запись без причины недопустима: свободный текст причины сам по себе не считается причиной — нужна ссылка на того, кто/что вызвал изменение, плюс код причины:

```json
{
  "deltaId": "delta-000123",
  "schema": "planet.player-delta/1",
  "category": "BLOCK_PLACED",
  "worldId": "earth-0",
  "t": 172800,
  "target": {"x": 100, "y": 68, "z": -40, "blockId": "minecraft:stone", "replacedBlockId": "minecraft:air"},
  "cause": {
    "kind": "PLUGIN",
    "refId": "hydrosphere.drainage_routing",
    "reasonCode": "FLOOD_DEPOSIT",
    "reasonText": "нанос после наводнения в пойме"
  },
  "actor": {"kind": "PLUGIN", "id": "hydrosphere.drainage_routing"},
  "epoch": 4,
  "supersedes": null
}
```

Оболочка записи (обязательна для любой категории):

| Поле | Смысл |
|---|---|
| `deltaId`, `schema`, `worldId`, `t` | идентичность записи, мир и момент (тик/время) |
| `category` | одна из категорий таблицы выше |
| `target` | что именно изменено: блок по координатам либо слот (владелец + индекс) и предмет/блок со значениями до и после |
| `cause.kind` | кто вызвал: `PLAYER` / `PLUGIN` / `WORLDGEN` / `SIM_EVENT` / `PIN` / `SYSTEM` / `OTHER` |
| `cause.refId` | ссылка на вызвавший объект: плагин, событие (`layers.event.*` recordId), закрепление, сущность; для игрока — его идентификатор [А] |
| `cause.reasonCode` | машинный код причины (расширяемый перечень, ведётся этой таблицей) |
| `cause.reasonText` | необязательный человеческий текст причины |
| `actor` | кто выполнил действие физически (игрок, плагин, система) — может отличаться от причины |
| `epoch` | эпоха сохранения, в которой записана дельта |
| `supersedes` | ссылка на предыдущую дельту при отмене/замене, иначе `null` |

Дельта игрока не путать с `planet.state-delta/1` (дельты полей симуляции): первая меняет блоки/слоты и всегда несёт причинность, вторая меняет поля `planet.state/1` [И]. Формат хранения дельт игрока (список записей против бинарного патча) остаётся вопросом Q-M3; категории и обязательность причинности закрыты этим решением [А].
Сохранение: L1/L3-документы, закрепления и дельты лежат в эпохе `SaveEpoch` (`.staging/ → epochs/ + CURRENT_EPOCH`) [И].

## 6. Соответствие коду и стадии реализации

| Часть | В коде сейчас [И] | Осталось |
|---|---|---|
| L1 граф | `SgmUniverse.add_topo_node`, связи, полигоны/коридоры, `validate_world`, JSON-кодеки, эндпоинты topology/polygons — есть на тестовой планете | Импорт регионов из `planet.state/1` (плиты, бассейны, реки, поселения) |
| L3 проекция | `ProjectionStore`: таблицы, привязки, порталы, швы/крышки, `locate_lat_lon`, `plan_chunk` (кэш), `dump/load_json`, валидации — есть в сервисе; в моде локальный дубликат | Единый источник: мод берёт L3 у сервиса (мост) |
| L2 план | `build_chunk_plan` + эндпоинт `build-plan` в сервисе; потребитель в моде отсутствует [В] | Блок `fields`; генератор-потребитель — финальная стадия (мод) |
| Дельты/закрепления | Описаны в `world-pipeline.md` §5–§6; `SaveEpoch` в сервисе есть | Формат `player-delta/1`, хранилище, применение поверх плана |

Стадии: **C1** этот контракт → **C2** импорт исходных данных/L1 из `planet.state/1` → **C3** поля в L2 и мост L3 мод↔сервис → **C4** закрепления/дельты → **C5** мод-генератор (последним).

## 7. Открытые вопросы

| ID | Вопрос |
|---|---|
| Q-M1 | Численные значения `TopologyLevel` 1..5 во внешнем ABI подтвердить по `contracts.hpp` (имена выше — по употреблению в `topology.cpp`) [?] |
| Q-M2 | Wire-строки `ProjectionProfile` (`projection_profile_name`) зафиксировать здесь после чтения `projection.cpp` [?] |
| Q-M3 | Формат хранения `planet.player-delta/1`: список записей (категории и причинность §5.1 — решены [А]) против бинарного патча; хранение в эпохе; конфликт с закреплениями [?] |
| Q-M4 | Сэмплирование полей в L2: поблочная интерполяция сетки против значения клетки чанка; разрешение полей против `Q-SW-112` [?] |
| Q-M5 | Правила роста `sourceDataVersion` и миграции мира при смене исходных данных [?] |

## Проверено

По коду: `topology.hpp` (узлы, план чанка), `projection.hpp` (таблицы, привязки, швы, крышки, порталы, инварианты), `json_codecs.hpp` (JSON-формы L1/L2), `src/topology.cpp` строки 183–279 (enum-имена), `README.md` сервиса (SaveEpoch, эндпоинты), `Riftfall-Topology-Planet/docs/world-pipeline.md` (стек, L1–L3, дельты, закрепления). Код в этой задаче не изменялся; `approved` не выставлен.
