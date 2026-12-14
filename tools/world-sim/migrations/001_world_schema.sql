-- Per-world schema for PostgreSQL (contract section 5.3).
-- Apply inside target schema: \set search_path to world_<id>  (world_store.ensure_schema does this).
-- Tables: meta, deltas (append-only), objects_current, pins.

CREATE TABLE IF NOT EXISTS meta (
  world_id text PRIMARY KEY,
  planet_id text NOT NULL DEFAULT '',
  epoch bigint NOT NULL DEFAULT 0,
  source_data_version bigint NOT NULL DEFAULT 0,
  projection_version bigint NOT NULL DEFAULT 0,
  schema_version int NOT NULL DEFAULT 1
);

CREATE TABLE IF NOT EXISTS deltas (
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
  x int, y int, z int,
  payload_json jsonb NOT NULL DEFAULT '{}'::jsonb,
  supersedes text REFERENCES deltas(delta_id),
  epoch bigint NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS deltas_tick_idx ON deltas (tick);
CREATE INDEX IF NOT EXISTS deltas_cause_idx ON deltas (cause_kind, cause_ref);
CREATE INDEX IF NOT EXISTS deltas_actor_idx ON deltas (actor_kind, actor_id);
CREATE INDEX IF NOT EXISTS deltas_target_idx ON deltas (target_kind, x, y, z);

CREATE OR REPLACE FUNCTION reject_deltas_mutation() RETURNS trigger AS $$
BEGIN
  RAISE EXCEPTION 'deltas are append-only';
END;
$$ LANGUAGE plpgsql;

DROP TRIGGER IF EXISTS deltas_append_only_update ON deltas;
CREATE TRIGGER deltas_append_only_update BEFORE UPDATE OR DELETE ON deltas
  FOR EACH ROW EXECUTE FUNCTION reject_deltas_mutation();

CREATE TABLE IF NOT EXISTS objects_current (
  object_kind text NOT NULL,
  object_id text NOT NULL,
  tick bigint NOT NULL,
  x double precision NOT NULL,
  y double precision NOT NULL,
  z double precision NOT NULL,
  yaw double precision NOT NULL DEFAULT 0,
  pitch double precision NOT NULL DEFAULT 0,
  state_json jsonb NOT NULL DEFAULT '{}'::jsonb,
  version bigint NOT NULL DEFAULT 0,
  PRIMARY KEY (object_kind, object_id)
);

CREATE TABLE IF NOT EXISTS pins (
  pin_id text PRIMARY KEY,
  kind text NOT NULL,
  target_json jsonb NOT NULL,
  value_json jsonb NOT NULL DEFAULT '{}'::jsonb,
  since_version bigint NOT NULL DEFAULT 0,
  author text NOT NULL DEFAULT '',
  note text,
  epoch bigint NOT NULL DEFAULT 0
);
