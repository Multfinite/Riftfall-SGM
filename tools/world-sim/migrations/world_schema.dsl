# Мировая схема базы данных — DSL (источник описания, не исполнения).
# Контракт: docs/contracts/planet-map-l1-l2-l3.md §5.3; диаграмма: docs/uml/world-db-er.md
# Применение: PostgreSQL, одна схема на мир (world_<id>); миграции — 001_world_schema.sql.
# Синтаксис строк таблицы: <имя> <тип> [pk] [notnull] [default <значение>] [references <таблица>(<колонка>)]

database postgresql schema=world_<id> version=1

table meta {
  world_id text pk
  planet_id text notnull default ''
  epoch bigint notnull default 0
  source_data_version bigint notnull default 0
  projection_version bigint notnull default 0
  schema_version int notnull default 1
}

table deltas append_only {
  delta_id text pk
  tick bigint notnull
  category text notnull
  actor_kind text notnull
  actor_id text notnull
  cause_kind text notnull
  cause_ref text notnull
  reason_code text notnull
  reason_text text
  target_kind text notnull
  x int
  y int
  z int
  payload_json jsonb notnull default '{}'
  supersedes text references deltas(delta_id)
  epoch bigint notnull default 0
  index deltas_tick_idx (tick)
  index deltas_cause_idx (cause_kind, cause_ref)
  index deltas_actor_idx (actor_kind, actor_id)
  index deltas_target_idx (target_kind, x, y, z)
}

table objects_current {
  object_kind text pk
  object_id text pk
  tick bigint notnull
  x double notnull
  y double notnull
  z double notnull
  yaw double notnull default 0
  pitch double notnull default 0
  state_json jsonb notnull default '{}'
  version bigint notnull default 0
}

table pins {
  pin_id text pk
  kind text notnull
  target_json jsonb notnull
  value_json jsonb notnull default '{}'
  since_version bigint notnull default 0
  author text notnull default ''
  note text
  epoch bigint notnull default 0
}

# append_only: UPDATE/DELETE запрещены триггером; исправление — новая дельта через supersedes.
trigger deltas_append_only before update,delete on deltas reject
