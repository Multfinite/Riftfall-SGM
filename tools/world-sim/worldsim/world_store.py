"""World delta/object storage on PostgreSQL (plan stage P4, contract section 5.3).

One PostgreSQL cluster; one schema per world (`world_<id>`). Deltas are
append-only (DB trigger rejects UPDATE/DELETE). Every delta must carry
causality: cause kind + refId + reasonCode (owner decision, contract 5.1).
Live object state is sampled into `objects_current`.
"""
from __future__ import annotations

import json
import re
from typing import Any

CATEGORIES = {"ITEM_ADDED_TO_SLOT", "BLOCK_REMOVED", "BLOCK_PLACED"}
ACTOR_KINDS = {"PLAYER", "MOB", "PLUGIN", "WORLDGEN", "SIM_EVENT", "PIN", "SYSTEM", "OTHER"}
OBJECT_KINDS = {"PLAYER", "MOB", "ITEM_ENTITY", "VEHICLE", "BLOCK_ENTITY", "OTHER"}
SLOT_OWNER_KINDS = {"BLOCK", "PLAYER", "OTHER"}

SCHEMA_DDL = [
    """
    CREATE TABLE IF NOT EXISTS meta (
      world_id text PRIMARY KEY,
      planet_id text NOT NULL DEFAULT '',
      epoch bigint NOT NULL DEFAULT 0,
      source_data_version bigint NOT NULL DEFAULT 0,
      projection_version bigint NOT NULL DEFAULT 0,
      schema_version int NOT NULL DEFAULT 1
    )
    """,
    """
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
    )
    """,
    "CREATE INDEX IF NOT EXISTS deltas_tick_idx ON deltas (tick)",
    "CREATE INDEX IF NOT EXISTS deltas_cause_idx ON deltas (cause_kind, cause_ref)",
    "CREATE INDEX IF NOT EXISTS deltas_actor_idx ON deltas (actor_kind, actor_id)",
    "CREATE INDEX IF NOT EXISTS deltas_target_idx ON deltas (target_kind, x, y, z)",
    """
    CREATE OR REPLACE FUNCTION reject_deltas_mutation() RETURNS trigger AS $$
    BEGIN
      RAISE EXCEPTION 'deltas are append-only';
    END;
    $$ LANGUAGE plpgsql
    """,
    """
    DROP TRIGGER IF EXISTS deltas_append_only_update ON deltas;
    CREATE TRIGGER deltas_append_only_update BEFORE UPDATE OR DELETE ON deltas
      FOR EACH ROW EXECUTE FUNCTION reject_deltas_mutation()
    """,
    """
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
    )
    """,
    """
    CREATE TABLE IF NOT EXISTS pins (
      pin_id text PRIMARY KEY,
      kind text NOT NULL,
      target_json jsonb NOT NULL,
      value_json jsonb NOT NULL DEFAULT '{}'::jsonb,
      since_version bigint NOT NULL DEFAULT 0,
      author text NOT NULL DEFAULT '',
      note text,
      epoch bigint NOT NULL DEFAULT 0
    )
    """,
]


def schema_name(world_id: str) -> str:
    slug = re.sub(r"[^a-z0-9]+", "_", str(world_id).lower()).strip("_")
    if not slug:
        raise ValueError("world_id is empty after sanitization")
    return f"world_{slug}"


def validate_delta(rec: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    if not rec.get("deltaId"):
        errors.append("deltaId is required")
    if not rec.get("worldId"):
        errors.append("worldId is required")
    tick = rec.get("t")
    if not isinstance(tick, int) or isinstance(tick, bool) or tick < 0:
        errors.append("t must be a non-negative int tick")
    cat = str(rec.get("category") or "")
    if not cat:
        errors.append("category is required")
    target = rec.get("target") or {}
    if cat in ("BLOCK_REMOVED", "BLOCK_PLACED"):
        for axis in ("x", "y", "z"):
            if not isinstance(target.get(axis), int) or isinstance(target.get(axis), bool):
                errors.append(f"{cat} requires int target.{axis}")
        if cat == "BLOCK_PLACED" and not target.get("blockId"):
            errors.append("BLOCK_PLACED requires target.blockId")
        if cat == "BLOCK_REMOVED" and not (target.get("blockId") or target.get("removedBlockId")):
            errors.append("BLOCK_REMOVED requires target.blockId/removedBlockId")
    elif cat == "ITEM_ADDED_TO_SLOT":
        owner = target.get("slotOwner") or {}
        if owner.get("kind") not in SLOT_OWNER_KINDS:
            errors.append("ITEM_ADDED_TO_SLOT requires slotOwner.kind BLOCK/PLAYER/OTHER")
        if not owner.get("ref"):
            errors.append("ITEM_ADDED_TO_SLOT requires slotOwner.ref")
        if not isinstance(target.get("slotIndex"), int):
            errors.append("ITEM_ADDED_TO_SLOT requires int target.slotIndex")
        if not target.get("itemId"):
            errors.append("ITEM_ADDED_TO_SLOT requires target.itemId")
    actor = rec.get("actor") or {}
    if actor.get("kind") not in ACTOR_KINDS:
        errors.append(f"actor.kind must be one of {sorted(ACTOR_KINDS)}")
    if not actor.get("id"):
        errors.append("actor.id is required")
    cause = rec.get("cause") or {}
    if cause.get("kind") not in ACTOR_KINDS:
        errors.append(f"cause.kind must be one of {sorted(ACTOR_KINDS)}")
    if not cause.get("refId"):
        errors.append("cause.refId is required (what exactly caused this)")
    if not cause.get("reasonCode"):
        errors.append("cause.reasonCode is required (why this happened)")
    return errors


def validate_object_current(obj: dict[str, Any]) -> list[str]:
    errors = []
    if obj.get("objectKind") not in OBJECT_KINDS:
        errors.append(f"objectKind must be one of {sorted(OBJECT_KINDS)}")
    if not obj.get("objectId"):
        errors.append("objectId is required")
    for axis in ("x", "y", "z"):
        v = obj.get(axis)
        if not isinstance(v, (int, float)) or isinstance(v, bool):
            errors.append(f"{axis} must be a number")
    if not isinstance(obj.get("tick"), int) or isinstance(obj.get("tick"), bool):
        errors.append("tick must be int")
    return errors


def ensure_schema(conn, world_id: str, planet_id: str = "") -> str:
    sch = schema_name(world_id)
    with conn.cursor() as cur:
        cur.execute(f'CREATE SCHEMA IF NOT EXISTS "{sch}"')
        # search_path scoped DDL keeps statements identical to migration file
        cur.execute(f'SET LOCAL search_path TO "{sch}"')
        for stmt in SCHEMA_DDL:
            cur.execute(stmt)
        cur.execute(
            "INSERT INTO meta (world_id, planet_id) VALUES (%s, %s) "
            "ON CONFLICT (world_id) DO NOTHING",
            (world_id, planet_id),
        )
    return sch


def append_delta(conn, world_id: str, rec: dict[str, Any], epoch: int = 0) -> str:
    errors = validate_delta(rec)
    if errors:
        raise ValueError("; ".join(errors))
    sch = schema_name(world_id)
    target = rec.get("target") or {}
    cause = rec.get("cause") or {}
    actor = rec.get("actor") or {}
    target_kind = "slot" if rec["category"] == "ITEM_ADDED_TO_SLOT" else "block"
    payload = dict(target)
    payload["_extra"] = {k: v for k, v in rec.items() if k not in ("target", "cause", "actor")}
    with conn.cursor() as cur:
        cur.execute(
            f'INSERT INTO "{sch}".deltas '
            "(delta_id, tick, category, actor_kind, actor_id, cause_kind, cause_ref, "
            "reason_code, reason_text, target_kind, x, y, z, payload_json, supersedes, epoch) "
            "VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s::jsonb,%s,%s)",
            (
                rec["deltaId"], rec["t"], rec["category"], actor["kind"], actor["id"],
                cause["kind"], cause["refId"], cause["reasonCode"], cause.get("reasonText"),
                target_kind, target.get("x"), target.get("y"), target.get("z"),
                json.dumps(payload), rec.get("supersedes"), int(epoch),
            ),
        )
    return rec["deltaId"]


def upsert_object_current(conn, world_id: str, obj: dict[str, Any]) -> None:
    errors = validate_object_current(obj)
    if errors:
        raise ValueError("; ".join(errors))
    sch = schema_name(world_id)
    with conn.cursor() as cur:
        cur.execute(
            f'INSERT INTO "{sch}".objects_current '
            "(object_kind, object_id, tick, x, y, z, yaw, pitch, state_json, version) "
            "VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s::jsonb,1) "
            "ON CONFLICT (object_kind, object_id) DO UPDATE SET "
            "tick=EXCLUDED.tick, x=EXCLUDED.x, y=EXCLUDED.y, z=EXCLUDED.z, "
            "yaw=EXCLUDED.yaw, pitch=EXCLUDED.pitch, state_json=EXCLUDED.state_json, "
            "version=objects_current.version+1",
            (
                obj["objectKind"], obj["objectId"], obj["tick"], obj["x"], obj["y"], obj["z"],
                float(obj.get("yaw") or 0.0), float(obj.get("pitch") or 0.0),
                json.dumps(obj.get("state") or {}),
            ),
        )


class PinConflictError(ValueError):
    pass


def add_pin(conn, world_id: str, pin: dict[str, Any], epoch: int = 0) -> str:
    for key in ("pinId", "kind", "target"):
        if not pin.get(key):
            raise ValueError(f"pin.{key} is required")
    sch = schema_name(world_id)
    with conn.cursor() as cur:
        cur.execute(
            f'SELECT pin_id FROM "{sch}".pins WHERE kind=%s AND target_json=%s',
            (pin["kind"], json.dumps(pin["target"], sort_keys=True)),
        )
        row = cur.fetchone()
        if row is not None:
            existing = row[0] if not isinstance(row, dict) else row.get("pin_id")
            raise PinConflictError(f"pin conflict: {existing} vs {pin['pinId']}")
        cur.execute(
            f'INSERT INTO "{sch}".pins (pin_id, kind, target_json, value_json, since_version, author, note, epoch) '
            "VALUES (%s,%s,%s::jsonb,%s::jsonb,%s,%s,%s,%s)",
            (
                pin["pinId"], pin["kind"], json.dumps(pin["target"], sort_keys=True),
                json.dumps(pin.get("value") or {}), int(pin.get("sinceVersion") or 0),
                pin.get("author") or "", pin.get("note"), int(epoch),
            ),
        )
    return pin["pinId"]

def snapshot_world_schema(dsn: str, world_id: str, out_path, *, runner=None, pg_dump: str = "pg_dump") -> str:
    """Epoch snapshot of one world schema via pg_dump (contract 5.3/P4.5).

    `runner` is injectable for tests: callable(list[str]) -> object with
    attribute `returncode`. Raises RuntimeError on non-zero exit.
    """
    import subprocess
    from pathlib import Path as _Path
    sch = schema_name(world_id)
    out = _Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    args = [pg_dump, dsn, "--schema", sch, "--format=custom", "--file", str(out)]
    run = runner if runner is not None else (lambda a: subprocess.run(a, capture_output=True, text=True))
    res = run(args)
    if getattr(res, "returncode", 1) != 0:
        raise RuntimeError(f"pg_dump failed for schema {sch}: {getattr(res, 'stderr', '')}")
    return str(out)
