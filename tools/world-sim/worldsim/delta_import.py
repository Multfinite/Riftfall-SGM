"""Import the mod's delta journal (JSONL) into the world PostgreSQL schema.

Flow (plan P6.3 → P4): the mod appends player deltas to
`config/riftfall_topology/deltas/<world>.jsonl`; this tool validates every record
against the same causality rules as `world_store` and appends it to the world
schema. Import is idempotent: records already present (same deltaId) are skipped,
and a watermark file remembers how many lines were imported.
"""
from __future__ import annotations

import json
from pathlib import Path

from .world_store import append_delta, schema_name

WATERMARK_NAME = ".imported"


def _map_record(raw: dict, world_id: str) -> dict:
    """Mod journal record -> world_store delta record (same fields, explicit world)."""
    target = dict(raw.get("target") or {})
    # Журнал мода хранит before/after; контракт дельты — blockId/removedBlockId.
    after = target.get("blockAfter") or target.get("blockId")
    before = target.get("blockBefore") or target.get("removedBlockId")
    if raw.get("category") == "BLOCK_PLACED":
        target["blockId"] = after
        if before is not None:
            target["replacedBlockId"] = before
    elif raw.get("category") == "BLOCK_REMOVED":
        target["blockId"] = before
        if after is not None:
            target["replacedBlockId"] = after
    return {
        "deltaId": raw.get("deltaId"),
        "worldId": world_id,
        "t": int(raw.get("t") or 0),
        "category": raw.get("category"),
        "target": target,
        "actor": raw.get("actor") or {},
        "cause": raw.get("cause") or {},
    }


def import_journal(conn, journal_path, world_id: str, *, state_path=None) -> dict:
    """Import new lines of a journal; returns counts and the new watermark."""
    path = Path(journal_path)
    if not path.is_file():
        return {"status": "skipped", "reason": "journal_not_found", "imported": 0,
                "skippedExisting": 0, "failed": 0, "watermark": 0}
    state_file = Path(state_path) if state_path else path.with_name(path.name + WATERMARK_NAME)
    try:
        watermark = int(state_file.read_text(encoding="utf-8").strip() or "0")
    except (OSError, ValueError):
        watermark = 0

    lines = path.read_text(encoding="utf-8").splitlines()
    imported = skipped_existing = failed = 0
    errors: list[str] = []
    sch = schema_name(world_id)
    for line_no, line in enumerate(lines, start=1):
        if line_no <= watermark or not line.strip():
            continue
        try:
            raw = json.loads(line)
            rec = _map_record(raw, world_id)
            with conn.cursor() as cur:
                cur.execute(f'SELECT 1 FROM "{sch}".deltas WHERE delta_id=%s', (rec["deltaId"],))
                if cur.fetchone() is not None:
                    skipped_existing += 1
                    continue
            append_delta(conn, world_id, rec, epoch=int(raw.get("epoch") or 0))
            imported += 1
        except Exception as exc:  # noqa: BLE001 - report, do not lose the rest
            failed += 1
            if len(errors) < 10:
                errors.append(f"line {line_no}: {exc}")
    conn.commit()
    state_file.write_text(str(len(lines)) + "\n", encoding="utf-8", newline="\n")
    return {
        "status": "ok" if failed == 0 else "partial",
        "imported": imported,
        "skippedExisting": skipped_existing,
        "failed": failed,
        "errors": errors,
        "watermark": len(lines),
        "schema": sch,
    }


def main(argv=None) -> int:
    import argparse
    ap = argparse.ArgumentParser(description="Import mod delta journal JSONL into PostgreSQL")
    ap.add_argument("--dsn", required=True)
    ap.add_argument("--journal", required=True)
    ap.add_argument("--world", required=True)
    ap.add_argument("--state", default=None, help="watermark file (default: <journal>.imported)")
    args = ap.parse_args(argv)
    import psycopg
    from .world_store import ensure_schema
    with psycopg.connect(args.dsn) as conn:
        ensure_schema(conn, args.world)
        conn.commit()
        report = import_journal(conn, args.journal, args.world, state_path=args.state)
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report["status"] in ("ok", "skipped") else 1


if __name__ == "__main__":
    raise SystemExit(main())
