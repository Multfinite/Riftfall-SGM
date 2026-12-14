---
id: docs.uml.world-db-er
title: "ER-диаграмма базы мира (PostgreSQL, схема на мир)"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-14"
question: "Какие таблицы хранят дельты мира, текущее состояние живых объектов, закрепления и мету, и как они связаны?"
reader: "Разработчики сервиса/хранилища, владелец (ревью)"
source: "tools/world-sim/migrations/001_world_schema.sql; tools/world-sim/migrations/world_schema.dsl; tools/world-sim/worldsim/world_store.py; docs/contracts/planet-map-l1-l2-l3.md §5 [И]"
---

# ER-диаграмма базы мира

База — PostgreSQL, **одна схема на мир** (`world_<id>` в одном кластере) [А]. Схема
описывается тремя согласованными представлениями: эта ER-диаграмма (для чтения),
DSL-текст [tools/world-sim/migrations/world_schema.dsl](tools/world-sim/migrations/world_schema.dsl) (для проверки дрейфа парсером) и исполняемая миграция
[tools/world-sim/migrations/001_world_schema.sql](tools/world-sim/migrations/001_world_schema.sql).

```mermaid
erDiagram
    META {
        text world_id PK
        text planet_id
        bigint epoch
        bigint source_data_version
        bigint projection_version
        int schema_version
    }
    DELTAS {
        text delta_id PK
        bigint tick
        text category
        text actor_kind
        text actor_id
        text cause_kind
        text cause_ref
        text reason_code
        text reason_text
        text target_kind
        int x
        int y
        int z
        jsonb payload_json
        text supersedes FK
        bigint epoch
    }
    OBJECTS_CURRENT {
        text object_kind PK
        text object_id PK
        bigint tick
        double x
        double y
        double z
        double yaw
        double pitch
        jsonb state_json
        bigint version
    }
    PINS {
        text pin_id PK
        text kind
        jsonb target_json
        jsonb value_json
        bigint since_version
        text author
        text note
        bigint epoch
    }
    DELTAS ||--o{ DELTAS : "supersedes (FK, отмена/замена)"
    META ||--o{ DELTAS : "epoch (логически)"
    META ||--o{ OBJECTS_CURRENT : "checkpoint (логически)"
    META ||--o{ PINS : "содержит (логически)"
```

## Пояснения

- **Единственная настоящая внешняя связь внутри схемы** — `deltas.supersedes → deltas.delta_id`: исправление оформляется новой дельтой со ссылкой на отменённую, а не правкой старой. Сама таблица `deltas` — append-only: UPDATE и DELETE запрещены триггером [И].
- Остальные связи на диаграмме помечены «логически»: схема одна на мир, поэтому отдельный `world_id` в таблицах не нужен — принадлежность задаёт сама схема; `epoch` в дельтах/закреплениях — снимок эпохи `SaveEpoch`, а не внешний ключ.
- **`cause_ref` и цель закрепления — не внешние ключи.** «Вызвавший объект» может быть плагином, событием симуляции, закреплением или сущностью — он хранится ссылкой-строкой с видом (`cause_kind`), а не FK в одну таблицу. Аналогично цель закрепления (`target_json`) ссылается на регионы L1 строкой `EntityRef`. Это осознанно: полиморфные ссылки нельзя выразить FK.
- `objects_current` — единственная изменяемая таблица (upsert): текущие позиции и состояния живых объектов; история восстанавливается как «последний checkpoint + дельты после него» [А].
- Между мирами SQL-соединений нет: переходы через порталы обслуживает маршрутизация сервиса, а не запросы к базе [А].

## Соответствие представлений

| Представление | Где | Роль |
|---|---|---|
| ER-диаграмма (этот файл) | [docs/uml/world-db-er.md](docs/uml/world-db-er.md) | чтение и ревью человеком |
| DSL | [tools/world-sim/migrations/world_schema.dsl](tools/world-sim/migrations/world_schema.dsl) | машинно-проверяемое описание; парсер — [tools/world-sim/worldsim/world_dsl.py](tools/world-sim/worldsim/world_dsl.py) |
| Миграция SQL | [tools/world-sim/migrations/001_world_schema.sql](tools/world-sim/migrations/001_world_schema.sql) | исполнение |
| DDL в коде | [tools/world-sim/worldsim/world_store.py](tools/world-sim/worldsim/world_store.py) (`SCHEMA_DDL`, `ensure_schema`) | применение на новом мире |

Тест [tools/world-sim/tests/test_world_store.py](tools/world-sim/tests/test_world_store.py) сверяет DSL с миграцией и DDL (таблицы, append-only триггер, FK у `supersedes`), чтобы три представления не разошлись.

## Проверено

По коду хранилища и миграции; диаграмма не выдаёт полиморфные ссылки за внешние ключи (правило домена docs про ER против диаграммы классов учтено: здесь именно ER-сущности таблиц, а не классы предметной области).
