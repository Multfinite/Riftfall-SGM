---
id: docs.levels.l1-regions
title: "Уровень L1: граф регионов сферы"
type: spec
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-14"
question: "Что такое L1, какие данные он несёт, кто его создаёт и потребляет, что уже работает?"
reader: "Разработчики SGM, planet-gen/world-sim, мода"
source: "include/riftfall/sgm/topology.hpp, json_codecs.hpp, src/topology.cpp, tests/test_sgm_stage1.cpp; tools/world-sim/worldsim/map_import.py; контракт docs/contracts/planet-map-l1-l2-l3.md [И]"
---

# L1 — граф регионов сферы

**Одной фразой:** L1 отвечает на вопрос «что находится в этой точке мира» — континент,
океан, горы, озеро, река, (позже) город. Это дерево регионов плюс связи и полигоны.

## 1. Что содержит

| Часть | Смысл |
| --- | --- |
| Узлы (nodes) | Регионы пяти уровней: `WORLD` → континент/океан → крупный объект (горы, река, поселение) → мелкий (район, зал) → лист (комната, отрезок реки) |
| Связи CONTAINS | «Содержит»: родитель → потомок, уровень строго возрастает, циклов нет |
| Связи CONNECTS (edges) | «Связано»: `LAND`, `WATER_SURFACE`, `ROAD`, `SUBTERRANEAN`, `PORTAL` + стоимость пути |
| Полигоны | Площадные регионы в блоках мира: континенты, океаны, хребты, озёра |
| Коридоры | Линейные объекты: реки, дороги, тоннели (точки через равные промежутки) |
| Эксцессы | Особые маркеры (например, «двойные конкурирующие лавки») |

Уровни (числа и имена — внешний ABI `sgm_shm_v1.hpp`):

| № | Имя | Пример |
| --- | --- | --- |
| 1 | `World` | мир целиком |
| 2 | `MacroLandOcean` | континент, океанский бассейн |
| 3 | `LargeFeature` | горный хребет, цепочка реки, озеро, поселение |
| 4 | `SmallFeature` | район города, зал пещеры |
| 5 | `LeafSegment` | комната, отрезок реки, тоннель |

## 2. Формат документа `planet.topology-l1/1`

```json
{
  "schema": "planet.topology-l1/1",
  "abiVersion": 1,
  "worldId": "earth-0",
  "worldRef": "SGM/Topo/WORLD/1",
  "sourceDataVersion": 1,
  "seed": 0,
  "nodes": [
    {"ref": "SGM/Topo/WORLD/1", "parentRef": "", "level": 1, "kind": "WORLD",
     "name": "Terra", "medium": "LAND", "yMin": -64, "yMax": 320,
     "priority": 0, "cityStyle": "wilderness", "centerX": 0, "centerZ": 0}
  ],
  "edges": [
    {"fromRef": "SGM/Topo/WORLD/1", "toRef": "SGM/Topo/CONTINENT/1",
     "medium": "LAND", "travelCost": 1.0, "bidirectional": true,
     "antipodalPole": false, "label": "adjacent"}
  ],
  "polygons": [
    {"ref": "SGM/Topo/CONTINENT/1", "name": "Continent 1", "kind": "CONTINENT",
     "medium": "LAND", "priority": 2, "yMin": -64, "yMax": 320,
     "blendThickness": 4, "cityStyle": "wilderness", "crossesSeam": false,
     "vertices": [[32, 0], [96, 0], [96, 64], [32, 64]]}
  ],
  "corridors": [
    {"ref": "SGM/Topo/RIVER_CHAIN/1", "name": "seg-1", "kind": "RIVER",
     "medium": "WATER_SURFACE", "halfWidth": 2, "deckY": 64,
     "points": [[40, 56], [56, 56], [72, 56]]}
  ]
}
```

Виды полигонов: `CONTINENT`, `OCEAN_BASIN`, `MOUNTAIN_RANGE`, `CLIMATE_BELT`,
`SETTLEMENT`, `DISTRICT`, `ANOMALY_ZONE`, `SUBTERRANEAN_BIOME`. Виды коридоров:
`ROAD`, `HIGHWAY`, `RIVER`, `SUBWAY`, `TUNNEL`, `BRIDGE`.

## 3. Кто создаёт и кто потребляет

| Кто | Как |
| --- | --- |
| `world-sim` (Python) | `map_import.import_state_to_l1(state)` собирает L1 из `planet.state/1`: суша/океан по маске, хребты по классу рельефа, озёра по маске, реки по зарегистрированным reach-объектам (или маске) |
| Сервис SGM (C++) | `POST /worlds/import-l1` — принимает документ, выделяет свежие `EntityRef`, перемаппивает ссылки, валидирует граф |
| Сервис (своя планета) | `create_default_planet_world` строит тестовую планету с 5 уровнями |
| Мод | Читает L1 через `GET /worlds/{id}/topology` и `/polygons` (для плана чанка — через `build-plan`) |

Поселения в импортёре **намеренно не создаются**: сервиса субъектов ещё нет,
поселения отложены решением владельца.

## 4. Инварианты (проверяются кодом)

1. `ref` уникален; у узла уровень 1..5.
2. Родитель существует, и его уровень строго меньше уровня потомка.
3. Цепочка родителей ациклична.
4. Все ссылки в `edges`/`polygons`/`corridors` существуют.
5. `yMin ≤ yMax`; полигон не вырожден (ненулевая площадь).

В C++ — `validate_world`; в Python — `validate_l1`. Импортёр делает предвалидацию
до создания мира: при ошибке мир не появляется вовсе.

## 5. Где живёт и как посмотреть

- Сервис: `GET /worlds` → список; `GET /worlds/{worldId}/topology` → узлы и связи;
  `GET /worlds/{worldId}/polygons` → полигоны и коридоры.
- Обсерватория: веб-страница `/` у сервиса (2D-цилиндр, разрез A–B, инспектор точки).
- Файл: `L1` нигде не хранится отдельным файлом на диске; он живёт в сервисе
  и попадает в снимок эпохи (`SaveEpoch`).

## 6. Что уже работает и что нет

| Работает | Не сделано |
| --- | --- |
| Граф пяти уровней, связи, полигоны, коридоры, валидация | Импорт поселений (ждёт сервиса субъектов) |
| Импорт L1 из состояния планеты (Python) | Полный набор геологических типов (породы, провинции) на уровне 3 |
| HTTP-импорт L1 в сервис с перемаппингом ссылок | Синхронизация правок L1 из игры (сейчас только чтение) |
| Точечный запрос «какой регион содержит точку» | Пещеры/подземелья из данных планеты |

## 7. Проверки

- C++: `tests/test_sgm_stage1.cpp` — 8 тестов (инварианты, импорт документа, отказ
  дубля и инверсии уровней), `tests/test_sgm_projection.cpp` — 15.
- Python: `tools/world-sim/tests/test_map_l1_l3.py` — сборка L1 и валидация.
