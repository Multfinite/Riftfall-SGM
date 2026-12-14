import json, os, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.delta_watch import scan_once


def _line(delta_id: str, category="BLOCK_PLACED"):
    return json.dumps({
        "schema": "planet.delta/1", "deltaId": delta_id, "category": category,
        "target": {"x": 1, "y": 64, "z": 2, "blockBefore": "minecraft:air",
                   "blockAfter": "minecraft:stone"},
        "cause": {"kind": "PLAYER", "refId": "p-1", "reasonCode": "PLAYER_PLACE"},
        "actor": {"kind": "PLAYER", "id": "p-1"}, "t": 10,
    })


def test_scan_dispatches_each_world_and_isolates_errors():
    calls = []

    def ingest(world, path, state_path):
        calls.append(world)
        if world == "broken":
            raise RuntimeError("journal unreadable")
        return {"imported": 1, "skippedExisting": 0, "failed": 0, "errors": []}

    with tempfile.TemporaryDirectory() as td:
        root = Path(td) / "deltas"
        root.mkdir(parents=True)
        (root / "earth-0.jsonl").write_text(_line("d-1") + "\n", encoding="utf-8")
        (root / "mars-1.jsonl").write_text(_line("d-2") + "\n", encoding="utf-8")
        (root / "broken.jsonl").write_text("{}\n", encoding="utf-8")
        summary = scan_once(td, ingest)

    assert set(calls) == {"earth-0", "mars-1", "broken"}, calls
    assert summary["worlds"] == 2 and summary["failed"] == 1, summary
    assert summary["imported"] == 2
    assert any("broken" in e for e in summary["errors"])
    print("scan ok")


def test_scan_missing_dir_is_empty():
    with tempfile.TemporaryDirectory() as td:
        summary = scan_once(td, lambda *a: None)
    assert summary["worlds"] == 0 and summary["failed"] == 0
    print("empty ok")


def test_live_watch_once_imports_into_postgres():
    dsn = os.environ.get("RIFTFALL_TEST_PG_DSN")
    if not dsn:
        print("skip live watch (no DSN)")
        return
    import psycopg
    from worldsim.delta_import import import_journal
    from worldsim.world_store import ensure_schema

    with tempfile.TemporaryDirectory() as td:
        root = Path(td) / "deltas"
        root.mkdir(parents=True)
        (root / "watch-world.jsonl").write_text(_line("w-1") + "\n" + _line("w-2") + "\n", encoding="utf-8")
        with psycopg.connect(dsn) as conn:
            with conn.cursor() as cur:
                cur.execute('DROP SCHEMA IF EXISTS "world_watch_world" CASCADE')
            conn.commit()

        def ingest(world, path, state_path):
            with psycopg.connect(dsn) as conn:
                ensure_schema(conn, world)
                conn.commit()
                return import_journal(conn, path, world, state_path=state_path)

        first = scan_once(td, ingest)
        assert first["imported"] == 2, first
        second = scan_once(td, ingest)
        assert second["imported"] == 0, second
        with psycopg.connect(dsn) as conn, conn.cursor() as cur:
            cur.execute('SELECT count(*) FROM "world_watch_world".deltas')
            assert cur.fetchone()[0] == 2
    print("live watch ok")


if __name__ == "__main__":
    test_scan_dispatches_each_world_and_isolates_errors()
    test_scan_missing_dir_is_empty()
    test_live_watch_once_imports_into_postgres()
