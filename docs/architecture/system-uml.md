---
id: docs.architecture.system-uml
title: "UML: система Riftfall-SGM целиком (как есть сейчас)"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-14"
question: "Из каких частей состоит система генерации мира и симуляции, как они связаны и что уже работает по коду?"
reader: "Владелец (обзор), разработчики SGM / planet-gen / world-sim / мода"
source: "Код: tools/planet-gen, tools/world-sim, src/*.cpp, include/riftfall/sgm/*, Riftfall-Topology-Planet/src; контракты docs/contracts/*; проверки — см. раздел «Проверки» [И]"
---

# UML системы: как есть сейчас

Ниже — состояние по коду на `2026-12-14` (SGM `16ed7d3`, мод `2af1e11`). Диаграммы
показывают только то, что реализовано; отсутствующее отмечено явно.

## 1. Компонентная диаграмма

```mermaid
flowchart TB
  subgraph GEN["Генерация мира (t=0) — tools/planet-gen"]
    PGEN["planetgen.cli<br/>плиты, рельеф, гидрология, климат"]
    PFIELDS["field_export<br/>planet.field/1 срезы"]
    PSTATE["state_export<br/>planet.state/1 (static/initial/diagnostic)"]
    PGEN --> PFIELDS
    PGEN --> PSTATE
  end

  subgraph SIM["Симуляция (t→t+dt) — tools/world-sim"]
    WRUNTIME["runtime.py<br/>тик, плагины, события, бюджеты"]
    WPLUGINS["plugins/*<br/>атмосфера, океан, криосфера, гидрология, литосфера, ресурсы"]
    WDELTA["delta.py<br/>planet.state-delta/1"]
    WMAP["map_import.py<br/>импорт L1/L3 + план чанка L2"]
    WPLAN["plan_export.py<br/>планы для мода"]
    WSTORE["world_store.py<br/>PostgreSQL: дельты, объекты, закрепления"]
    WPLATE["plate_history.py + gplates_convert.py<br/>planet.plate-history/1"]
    WRUNTIME --> WPLUGINS
    WRUNTIME --> WDELTA
    WRUNTIME --> WMAP
    WMAP --> WPLAN
    WSTORE -.->|"gated по DSN"| WRUNTIME
    WPLATE --> WRUNTIME
  end

  subgraph SGM["Сервис SGM (C++20, порт 19120)"]
    UNI["SgmUniverse<br/>5-уровневый граф L1 (flecs)"]
    PROJ["ProjectionStore<br/>L3: таблицы, привязки, швы, порталы"]
    HTTP["SgmHttpServer<br/>REST + SSE + обсерватория"]
    SAVE["SaveEpochStore<br/>2-фазное сохранение эпох"]
    SHM["SGM_Vector_Arena<br/>mmap для игры"]
    IMP["import_topology_document<br/>POST /worlds/import-l1"]
    UNI --> HTTP
    PROJ --> HTTP
    SAVE --> UNI
    SHM --> UNI
    IMP --> UNI
  end

  subgraph MC["Minecraft 1.21.1 / NeoForge — мод Topology: Planet"]
    MCMD["/topology tp|locate|info|service|plan"]
    MB["SgmBridge<br/>HTTP-клиент к SGM"]
    MGEN["SgmChunkGenerator<br/>riftfall_topology:sgm_planet"]
    MJ["DeltaJournal + DeltaEvents<br/>дельты игрока с причиной"]
    MSELF["TopologySelftest<br/>проверка в живом сервере"]
    MCMD --> MB
    MB --> MGEN
    MGEN --> MJ
    MSELF --> MGEN
  end

  DB[("PostgreSQL<br/>схема на мир: deltas, objects_current, pins, meta")]

  PSTATE -->|"planet.state/1"| WRUNTIME
  PSTATE --> WMAP
  WPLAN -->|"c<cx>_<cz>.json"| MGEN
  PROJ -->|"GET /projection/.../locate"| MB
  UNI -->|"GET /worlds/{id}/build-plan"| MB
  IMP -.->|"L1 JSON"| WMAP
  WSTORE --> DB
  MJ -.->|"JSONL журнал (импорт в БД — следующий шаг)"| DB
  WDELTA --> PFIELDS
```

Что важно понимать по этой схеме:

- **Сервис SGM** — единственный держатель графа регионов L1 и проекции L3 в рантайме; у него REST-доступ, эпохи сохранения и mmap-арена для игры.
- **world-sim** — единственное место, где считается время (тики), поля, дельты полей (`planet.state-delta/1`) и планы чанков L2; он же экспортирует планы для мода.
- **Мод** — потребитель: берёт L3 и L2 у сервиса/из файлов, строит блоки, пишет дельты игрока. Генератор и журнал дельт уже работают; импорт журнала в PostgreSQL — следующий слой.
- **PostgreSQL** — хранилище дельт мира, текущего состояния объектов и закреплений; в коде есть слой записи и живой тест.

## 2. Диаграмма развёртывания

```mermaid
flowchart LR
  subgraph HOST["Хост владельца (Windows)"]
    OWNER["Игрок / владелец"]
    PRISM["Prism-инстанс Minecraft<br/>+ мод Topology: Planet"]
    DOK["Docker: PostgreSQL 18 (55432)<br/>riftfall-pg-test"]
    NGINX["nginx MCP-шлюз (12080)"]
  end
  subgraph WS["Рабочая станция (Windows, E:\\Sessions)"]
    SGMEXE["riftfall_sgm_service.exe (19120)"]
    BUILD["MSVC 14.51 + CMake/Ninja<br/>сборка сервиса"]
    GRADLE["Gradle + JDK 21<br/>сборка мода"]
    PGWS["PostgreSQL 18 (5433, сервис)"]
  end
  subgraph REPOS["Репозитории"]
    RSGM["Riftfall-SGM"]
    RMOD["Riftfall-Topology-Planet"]
    RCON["Riftfall-The-Lazarus-Protocol/contracts"]
  end
  OWNER --> PRISM
  PRISM -->|"HTTP: locate, build-plan"| SGMEXE
  SGMEXE --> PGWS
  GRADLE --> RMOD
  BUILD --> RSGM
  RSGM --> RCON
  RMOD --> RCON
  NGINX -.->|"MCP: инструменты памяти, сборки, терминала"| WS
  DOK -.->|"тестовая БД (55432)"| WS
```

## 3. Последовательность: генерация чанка у игрока

```mermaid
sequenceDiagram
  participant P as Игрок
  participant M as Мод (Minecraft)
  participant S as Сервис SGM
  participant F as Планы L2 (файлы)
  participant J as Журнал дельт

  P->>M: входит в измерение riftfall_topology:planet
  M->>F: читает c<cx>_<cz>.json (высоты, океан, реки)
  alt плана нет
    M->>M: детерминированный запасной рельеф по координатам
  end
  M->>M: строит блоки (камень/грунт/вода)
  M->>J: читает дельты этого чанка
  M->>M: накладывает правки поверх плана
  P->>M: ломает/ставит блок
  M->>J: пишет дельту (категория, до/после, причина=игрок, автор, тик)
  P->>M: /topology plan <cx> <cz>
  M->>S: GET /worlds/{id}/build-plan?cx&cz
  S-->>M: районы и коридоры чанка
```

## 4. Состояния дельты мира

```mermaid
stateDiagram-v2
  [*] --> Recorded: действие игрока/плагина/события
  Recorded --> Recorded: append-only (UPDATE/DELETE запрещены)
  Recorded --> Superseded: новая дельта со ссылкой supersedes
  Superseded --> [*]
```

## 5. Карта соответствия «документ ↔ код»

| Что | Документ | Код |
| --- | --- | --- |
| Контракты уровней L1/L2/L3 | [docs/contracts/planet-map-l1-l2-l3.md](../contracts/planet-map-l1-l2-l3.md) | — |
| L1 регионы (как есть) | [docs/levels/l1-regions.md](../levels/l1-regions.md) | `include/riftfall/sgm/topology.hpp`, `json_codecs.hpp` |
| L2 план чанка (как есть) | [docs/levels/l2-chunk-plan.md](../levels/l2-chunk-plan.md) | `tools/world-sim/worldsim/map_import.py`, `plan_export.py`, `src/topology.cpp` |
| L3 проекция (как есть) | [docs/levels/l3-projection.md](../levels/l3-projection.md) | `include/riftfall/sgm/projection.hpp`, `src/projection.cpp` |
| База мира | [docs/uml/world-db-er.md](../uml/world-db-er.md) | `world_store.py`, `migrations/001_world_schema.sql` |
| План работ | [docs/plans/planet-map-l1-l2-l3-plan.md](../plans/planet-map-l1-l2-l3-plan.md) | — |

## Проверено

Сверено с кодом на `2026-12-14`. Живые проверки: сервис — `projection 15/15`, `stage1 8/8`, `--self-check`; мод — `gradlew build` и серверная самопроверка `chunk(0,0) ocean / (2,0) h=12 sand / (4,0) h=320 stone`; PostgreSQL — интеграционный тест на контейнере `riftfall-pg-test`. Отсутствующее на схеме отсутствует и в коде: импорт журнала дельт в БД, мост L3 как единственный источник (сейчас есть локальный fallback).
