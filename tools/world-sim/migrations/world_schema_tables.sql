-- Генератор-friendly DDL: только таблицы для sqlpp11 ddl2cpp.
-- Источник соответствует tools/world-sim/migrations/001_world_schema.sql;
-- триггеры/индексы/функции в статическую C++ структуру не транслируются.
-- jsonb -> text: в C++ это строка, на сервере БД остаётся jsonb.

CREATE TABLE meta (
  world_id text PRIMARY KEY,
  planet_id text NOT NULL DEFAULT '',
  epoch bigint NOT NULL DEFAULT 0,
  source_data_version bigint NOT NULL DEFAULT 0,
  projection_version bigint NOT NULL DEFAULT 0,
  schema_version integer NOT NULL DEFAULT 1
);

CREATE TABLE deltas (
  delta_id text PRIMARY KEY,
  tick bigint NOT NULL,
  category text NOT NULL,
  actor_kind text NOT NULL,
  actor_id text NOT NULL,
  cause_kind text NOT NULL,
  cause_ref text NOT NULL,
  reason_code text NOT NULL,
  reason_text text,
  target_kind text NOT NULL,
  x integer,
  y integer,
  z integer,
  payload_json text NOT NULL DEFAULT '{}',
  supersedes text,
  epoch bigint NOT NULL DEFAULT 0
);

CREATE TABLE objects_current (
  object_kind text NOT NULL,
  object_id text NOT NULL,
  tick bigint NOT NULL,
  x double precision NOT NULL,
  y double precision NOT NULL,
  z double precision NOT NULL,
  yaw double precision NOT NULL DEFAULT 0,
  pitch double precision NOT NULL DEFAULT 0,
  state_json text NOT NULL DEFAULT '{}',
  version bigint NOT NULL DEFAULT 0,
  PRIMARY KEY (object_kind, object_id)
);

CREATE TABLE pins (
  pin_id text PRIMARY KEY,
  kind text NOT NULL,
  target_json text NOT NULL,
  value_json text NOT NULL DEFAULT '{}',
  since_version bigint NOT NULL DEFAULT 0,
  author text NOT NULL DEFAULT '',
  note text,
  epoch bigint NOT NULL DEFAULT 0
);
