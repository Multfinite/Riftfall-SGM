# Gap-анализ: vector-first C++ спецификация v2 vs существующий код

Дата: 2026-12-24
Сверка: `docs/architecture/vector-first-cpp-spec-v2.md` (целевой C++20/flecs/SHM) против `src/`, `include/riftfall/sgm/`, `tests/`, а также Python-прототипа `tools/planet-gen` (ветка `agent/l1-l3-work`).

## Что уже есть в C++ (`src/`, `include/riftfall/sgm/`)

Это **сервисная/топологическая** часть, а не генератор рельефа:

- `SgmUniverse` (`topology.cpp/.hpp`): миры, `TopoNode`, `ConnectsEdge`, `add_topo_node`, `add_connects_edge`, `query_point`, `query_antipode`, `build_chunk_plan`, `advance_clock`.
- `ConnectsEdge`: `fromRef/toRef`, `MediumType {Land, WaterSurface, Road, Subterranean, Portal}`, `travelCost`, `bidirectional`, `antipodalPole`, `label`. **Нет** `flow_direction`, `length`, `slope`, `connectEdgeId` в терминах FlowGraph.
- `TopoNode`: `kind`, `medium`, `yMin/yMax`, `centerX/Z`, `cityStyle` — городская/топологическая модель, не гидрологическая.
- `shm_vector_writer.cpp` + `main.cpp`: запись в `SGM_Vector_Arena` (SHM), но это writer сервисных данных, не bake TIN/Flow/River/Erosion.
- `projection.cpp`, `projection_router.cpp`, `http_server.cpp`, `save_store.cpp`, `json_codecs.hpp`, `observatory_ui.hpp`: проекция чанков, HTTP, сохранение, JSON, веб-обсерватория.
- Цилиндрическая/антиподная логика (`CYLINDER_ANTIPODAL_1B`, wrap, antipode) присутствует в топологии и проекции.
- flecs используется как ECS-хранилище топо-сущностей (`EcsTopoMeta`, `EcsContainsRel`, `WorldRecord`).

## Чего в C++ НЕТ (по поиску по src/include)

Полный ноль совпадений по ключевым генеративным понятиям:

| Область | Статус в C++ |
|---|---|
| TIN (`TinVertex/TinFace`, `steepestDescent`, `locateFace`, адаптивная триангуляция) | **нет** |
| `FlowGraph`/`FlowNode`/`FlowEdge`, аккумуляция, topoSort, единый граф surface+subterranean | **нет** (есть только абстрактные `ConnectsEdge`/`TopoNode`, без гидрологии) |
| Ponor/Spring как гидро-узлы, подземный сток по `SUBTERRANEAN/PORTAL` | **нет** (medium есть, flow-семантики нет) |
| Breaching по седлу (без заполнения депрессий) | **нет** |
| Stream Power (surface + sub), thermal erosion, particle hydraulic erosion | **нет** |
| Streamlines + меандры, sedimentation | **нет** |
| Декларативный шум: `NoisePlugin`, YAML `noise_stack`, `noise_types`, seed-маски, `NoiseStackHash`, bake/runtime split | **нет** (noise/fbm/perlin/simplex/gabor/ridged/curl — 0 совпадений) |
| `PLATE`/`PLATE_BOUNDARY` как тектонический bake, движение плит, конвергенция/дивергенция | **нет** (plate/tectonic/motion — единичные упоминания, не модель) |
| SoA SHM-секции `TIN_VERTEX/FLOW_NODE/FLOW_EDGE/RIVER_REACH/EROSION_POINT/NOISE_STACK_HASH` | **нет** (SHM writer пишет сервисную топологию) |
| Детерминизм: seed из генератора, XOR-маски, sentinel, hash SHM | **нет** |

Тесты (`test_sgm_projection`, `test_sgm_stage1`, `test_smoke`) покрывают проекцию/топологию/SHM-writer, не генерацию.

## Что проверено Python-прототипом (переносимые решения)

`tools/planet-gen` (71/71 planet-gen, 35/35 world-sim) уже реализует и верифицирует векторный контур, но на сетке и в Python:

- Взвешенная степенная диаграмма Вороного плит на цилиндре, общие рёбра, Эйлерово движение, типизированные дуги границ.
- Векторные таблицы как канон + производные кэши (`derived-regenerable`), ETL масок в полигоны/линии/точки.
- Гидро: priority-flood, D8/flat-BFS сток, озёра/реки, аналоговые streamlines по градиенту, ленты-русла, векторные hydro-таблицы; подземной гидрографии (`SUBTERRANEAN/PORTAL`, Ponor/Spring) **нет**.
- Value-noise FBM на сфере, но жёстко зашитый в `field.py` — не YAML/плагины.
- `SGM_Vector_Arena`-совместимый bake не делался; SHM writer — отдельный C++ сервис.

## Разрыв между спецификацией v2 и кодом

Спецификация описывает **новый генеративный движок**, которого в C++ ещё нет. Существующий C++ — это платформа хранения/проекции/топологии/наблюдения. Переиспользовать можно:

1. `SgmUniverse` + flecs + `ConnectsEdge/TopoNode` + `MediumType` (включая `Subterranean/Portal`) — как ECS-каркас для FlowGraph и подземных рёбер. Не хватает гидро-полей (`flow_direction`, `length`, `slope`, `connectEdgeId`, Ponor/Spring-классификации узлов).
2. Цилиндрическая/антиподная математика и wrap — для `CylCoord`, TIN-соседей через шов, непрерывных полилиний.
3. `shm_vector_writer` + SHM-arena + `json_codecs` + observatory — как транспорт/наблюдение; секции генерации (TIN/FLOW/RIVER/EROSION/HASH) нужно добавить.
4. `projection`/`projection_router`/chunk-plan — как рантайм-чанк слой; формула `h = bake + RBF + runtime` и `NoiseStackHash`-гейт не реализованы.

## Рекомендуемая последовательность (вехи спецификации)

- **M1 (шумовой стек)** — полностью зелёный с нуля: YAML-парсер, plugin registry, compiler, валидатор, seed/seed_mask, hash. В C++ нет ничего; Python FBM — только референс математики, не архитектуры.
- **M2 (тектонический базис + h₁)** — частичный референс в Python (Вороной, дуги, FBM), C++ с нуля.
- **M3 (TIN + flow + breaching + аккумуляция)** — новый; Python grid-hydro (`priority_flood`/D8) спецификацией запрещён, аналоговые streamlines — временный мост, не целевая архитектура.
- **M4 (CONNECTS/Ponor/Spring/Subterranean)** — опора на существующий `ConnectsEdge`/`MediumType`, добавить flow-семантику.
- **M5–M8 (эрозии/меандры/седиментация)** — новые, офлайн.
- **M9 (bake SHM)** — расширить существующий writer/arena новыми секциями и инвариантами.
- **M10 (runtime chunk)** — опора на projection/chunk-plan, добавить evaluator + sparse RBF + hash-гейт.

## Открытые вопросы перед стартом M1

1. Где канонический C++ YAML-парсер/библиотека (внешняя зависимость или свой минимальный)? В репозитории нет следов yaml-cpp.
2. Граница flecs: FlowGraph/TIN — нативные C++ структуры с bake в SHM, а `CONNECTS` — flecs; нужен точный мост `connectEdgeId ↔ flecs::entity`.
3. `flow_direction` для `SUBTERRANEAN/PORTAL` рёбер: в данных `ConnectsEdge` его нет — выводить из высот и фиксировать (открытый вопрос №1 спецификации).
4. TIN в SHM не хранить (только спарс-дельты) — подтвердить объём арены и протокол восстановления TIN рантаймом.
