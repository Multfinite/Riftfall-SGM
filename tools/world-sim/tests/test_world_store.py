import os, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.world_store import (
    SCHEMA_DDL, PinConflictError, add_pin, append_delta, ensure_schema, schema_name,
    snapshot_world_schema, upsert_object_current,
    validate_delta, validate_object_current,
)


def _delta(**over):
    d = {
        "deltaId": "d-1", "worldId": "earth-0", "t": 100,
        "category": "BLOCK_PLACED",
        "target": {"x": 1, "y": 64, "z": -2, "blockId": "minecraft:stone"},
        "actor": {"kind": "PLAYER", "id": "player-1"},
        "cause": {"kind": "PLAYER", "refId": "player-1", "reasonCode": "BUILD"},
    }
    d.update(over)
    return d


def test_validate_delta_requires_causality():
    assert validate_delta(_delta()) == []
    bad = _delta(cause={"kind": "PLAYER"})
    errs = validate_delta(bad)
    assert any("cause.refId" in e for e in errs), errs
    assert any("cause.reasonCode" in e for e in errs), errs
    no_actor = _delta(actor={})
    assert validate_delta(no_actor), "actor required"
    print("causality ok")


def test_validate_delta_categories():
    item = _delta(category="ITEM_ADDED_TO_SLOT",
                  target={"slotOwner": {"kind": "PLAYER", "ref": "player-1"},
                          "slotIndex": 3, "itemId": "minecraft:apple", "count": 2})
    assert validate_delta(item) == [], validate_delta(item)
    bad_item = _delta(category="ITEM_ADDED_TO_SLOT", target={"itemId": "x"})
    assert validate_delta(bad_item)
    removed = _delta(category="BLOCK_REMOVED", target={"x": 0, "y": 64, "z": 0, "blockId": "minecraft:dirt"})
    assert validate_delta(removed) == []
    mob = _delta(actor={"kind": "MOB", "id": "m1"},
                 cause={"kind": "SIM_EVENT", "refId": "seismic:t1:1", "reasonCode": "QUAKE_COLLAPSE"})
    assert validate_delta(mob) == []
    print("categories ok")


def test_schema_name_and_ddl():
    assert schema_name("Earth-0") == "world_earth_0"
    joined = " ".join(SCHEMA_DDL)
    assert "append-only" in joined and "reject_deltas_mutation" in joined
    for table in ("meta", "deltas", "objects_current", "pins"):
        assert table in joined
    sql = (Path(__file__).resolve().parents[1] / "migrations" / "001_world_schema.sql").read_text(encoding="utf-8")
    for table in ("meta", "deltas", "objects_current", "pins"):
        assert table in sql
    print("ddl ok")


def test_validate_object_current():
    assert validate_object_current({"objectKind": "MOB", "objectId": "m1", "tick": 1, "x": 1.5, "y": 64, "z": -2}) == []
    assert validate_object_current({"objectKind": "WRONG", "objectId": "m1", "tick": 1, "x": 0, "y": 0, "z": 0})
    print("objects ok")


def test_postgres_integration_if_dsn():
    dsn = os.environ.get("RIFTFALL_TEST_PG_DSN")
    if not dsn:
        print("skip pg integration (no RIFTFALL_TEST_PG_DSN)")
        return
    import psycopg
    with psycopg.connect(dsn) as conn:
        # clean slate: the test must be re-runnable against a shared server
        with conn.cursor() as cur:
            cur.execute('DROP SCHEMA IF EXISTS "world_test_world" CASCADE')
        conn.commit()
        sch = ensure_schema(conn, "test-world", planet_id="test-planet")
        conn.commit()
        append_delta(conn, "test-world", _delta(deltaId="d-pg-1", worldId="test-world"), epoch=1)
        conn.commit()
        with conn.cursor() as cur:
            cur.execute(f'SELECT count(*) FROM "{sch}".deltas')
            assert cur.fetchone()[0] == 1
        conn.commit()
        # append-only trigger must reject UPDATE
        try:
            with conn.cursor() as cur:
                cur.execute(f'UPDATE "{sch}".deltas SET tick=999 WHERE delta_id=%s', ("d-pg-1",))
            raise AssertionError("append-only trigger did not reject UPDATE")
        except Exception as exc:
            conn.rollback()
            assert "append-only" in str(exc), exc
        # object current upsert (twice -> version bumps, single row)
        upsert_object_current(conn, "test-world", {"objectKind": "MOB", "objectId": "m-1", "tick": 1, "x": 1.0, "y": 64.0, "z": 2.0})
        upsert_object_current(conn, "test-world", {"objectKind": "MOB", "objectId": "m-1", "tick": 2, "x": 1.5, "y": 64.0, "z": 2.0})
        conn.commit()
        with conn.cursor() as cur:
            cur.execute(f'SELECT tick, x, version FROM "{sch}".objects_current WHERE object_kind=%s AND object_id=%s', ("MOB", "m-1"))
            row = cur.fetchone()
            assert row[0] == 2 and abs(row[1] - 1.5) < 1e-9 and row[2] == 2, row
        # pins conflict must be an explicit error naming both ids
        add_pin(conn, "test-world", {"pinId": "p-1", "kind": "BIOME", "target": {"region": "R1"}})
        conn.commit()
        try:
            add_pin(conn, "test-world", {"pinId": "p-2", "kind": "BIOME", "target": {"region": "R1"}})
            raise AssertionError("pin conflict was not rejected")
        except PinConflictError as exc:
            conn.rollback()
            assert "p-1" in str(exc) and "p-2" in str(exc), exc
    print("pg ok")


def test_dsl_matches_schema():
    from worldsim.world_dsl import parse_dsl, DslError
    text = (Path(__file__).resolve().parents[1] / "migrations" / "world_schema.dsl").read_text(encoding="utf-8")
    parsed = parse_dsl(text)
    assert parsed["database"]["engine"] == "postgresql"
    assert set(parsed["tables"]) == {"meta", "deltas", "objects_current", "pins"}, parsed["tables"].keys()
    d = parsed["tables"]["deltas"]
    assert d["append_only"] is True
    sup = next(c for c in d["columns"] if c["name"] == "supersedes")
    assert sup["references"] == {"table": "deltas", "column": "delta_id"}
    oc = parsed["tables"]["objects_current"]
    assert {c["name"] for c in oc["columns"] if c["pk"]} == {"object_kind", "object_id"}
    assert any(tr["table"] == "deltas" and tr["action"] == "reject" for tr in parsed["triggers"])
    # broken DSL must be rejected
    try:
        parse_dsl("table broken {\n  x int\n}\n")
        raise AssertionError("no-pk table accepted")
    except DslError:
        pass
    print("dsl ok")



def test_snapshot_world_schema_args():
    import tempfile
    captured = {}
    class R: returncode = 0; stderr = ""
    def runner(args):
        captured["args"] = args
        return R()
    with tempfile.TemporaryDirectory() as td:
        target = str(Path(td) / "world.dump")
        out = snapshot_world_schema("postgresql://db/test", "Earth-0", target, runner=runner)
    assert out.endswith("world.dump")
    assert captured["args"][0] == "pg_dump"
    assert "world_earth_0" in captured["args"]
    print("snapshot ok")


if __name__ == "__main__":
    test_validate_delta_requires_causality()
    test_validate_delta_categories()
    test_schema_name_and_ddl()
    test_validate_object_current()
    test_dsl_matches_schema()
    test_snapshot_world_schema_args()
    test_postgres_integration_if_dsn()
