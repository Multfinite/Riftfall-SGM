import json, os, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.delta_import import import_journal


def _journal_line(delta_id, category="BLOCK_PLACED", cause_kind="PLAYER", reason="PLAYER_PLACE"):
    return json.dumps({
        "schema": "planet.delta/1", "deltaId": delta_id, "category": category,
        "target": {"x": 1, "y": 64, "z": -2, "blockBefore": "minecraft:air",
                   "blockAfter": "minecraft:stone"},
        "cause": {"kind": cause_kind, "refId": "player-1", "reasonCode": reason},
        "actor": {"kind": cause_kind, "id": "player-1"}, "t": 100,
    })


def test_bad_record_does_not_stop_import():
    con = FakeConn()
    with tempfile.TemporaryDirectory() as td:
        j = Path(td) / "earth-0.jsonl"
        j.write_text("\n".join([
            _journal_line("d-1"),
            json.dumps({"deltaId": "d-bad", "category": "BLOCK_PLACED", "target": {"x": 1}, "t": 1}),
            _journal_line("d-2", category="BLOCK_REMOVED"),
        ]) + "\n", encoding="utf-8")
        report = import_journal(con, j, "earth-0")
    assert report["imported"] == 2, report
    assert report["failed"] == 1, report
    assert report["status"] == "partial"
    assert "line 2" in report["errors"][0]
    print("partial ok")


def test_import_is_idempotent_with_watermark():
    con = FakeConn()
    with tempfile.TemporaryDirectory() as td:
        j = Path(td) / "w.jsonl"
        j.write_text(_journal_line("d-1") + "\n", encoding="utf-8")
        first = import_journal(con, j, "w")
        assert first["imported"] == 1 and first["watermark"] == 1
        second = import_journal(con, j, "w")
        assert second["imported"] == 0 and second["watermark"] == 1
        with j.open("a", encoding="utf-8") as fh:
            fh.write(_journal_line("d-2") + "\n")
        third = import_journal(con, j, "w")
        assert third["imported"] == 1 and third["watermark"] == 2
    print("watermark ok")


def test_live_postgres_import():
    dsn = os.environ.get("RIFTFALL_TEST_PG_DSN")
    if not dsn:
        print("skip live import (no DSN)")
        return
    import psycopg
    from worldsim.world_store import ensure_schema
    with tempfile.TemporaryDirectory() as td:
        j = Path(td) / "earth-0.jsonl"
        j.write_text(_journal_line("live-1") + "\n" + _journal_line("live-2", category="BLOCK_REMOVED") + "\n",
                     encoding="utf-8")
        with psycopg.connect(dsn) as conn:
            with conn.cursor() as cur:
                cur.execute('DROP SCHEMA IF EXISTS "world_live_world" CASCADE')
            conn.commit()
            ensure_schema(conn, "live-world")
            conn.commit()
            report = import_journal(conn, j, "live-world")
            assert report["imported"] == 2 and report["failed"] == 0, report
            with conn.cursor() as cur:
                cur.execute('SELECT count(*), min(cause_kind), min(reason_code) FROM "world_live_world".deltas')
                count, cause_kind, reason = cur.fetchone()
            assert count == 2 and cause_kind == "PLAYER" and reason in ("PLAYER_PLACE", "PLAYER_BREAK")
    print("live import ok")


class FakeConn:
    """Minimal stand-in: records inserts, answers SELECTs for the dedupe probe."""

    def __init__(self):
        self.ids = set()
        self.rows = []

    def cursor(self):
        return FakeCursor(self)

    def commit(self):
        pass


class FakeCursor:
    def __init__(self, conn):
        self.conn = conn
        self._result = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def execute(self, sql, params=()):
        if sql.strip().startswith("SELECT 1"):
            self._result = (1,) if params[0] in self.conn.ids else None
        elif "INSERT INTO" in sql:
            self.conn.ids.add(params[0])
            self.conn.rows.append(params)

    def fetchone(self):
        return self._result


if __name__ == "__main__":
    test_bad_record_does_not_stop_import()
    test_import_is_idempotent_with_watermark()
    test_live_postgres_import()
