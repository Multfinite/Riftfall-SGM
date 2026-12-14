"""Наблюдатель за журналами дельт сервиса SGM и импорт их в PostgreSQL.

Сервис принимает дельты от мода (`POST /worlds/{id}/deltas`) и дописывает их в
`<dataDir>/deltas/<world>.jsonl`. Этот инструмент периодически забирает новые
строки и пишет их в схему мира (world_store.append_delta): та же проверка
причинности, дедупликация по deltaId, водяной знак на файл.

Режимы:
    python -m worldsim.delta_watch --dsn <DSN> --data-dir <dir> --once
    python -m worldsim.delta_watch --dsn <DSN> --data-dir <dir> --interval 30
"""
from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

from .delta_import import import_journal


def scan_once(data_dir, ingest, *, state_dir=None) -> dict:
    """Один проход по `deltas/*.jsonl`: вызвать ingest(world_id, path, state_path).

    Возвращает сводку: сколько миров обработано и суммарные счётчики.
    Ошибка одного журнала не останавливает остальные.
    """
    root = Path(data_dir) / "deltas"
    summary = {"worlds": 0, "imported": 0, "skippedExisting": 0, "failed": 0, "errors": []}
    if not root.is_dir():
        return summary
    for path in sorted(root.glob("*.jsonl")):
        world = path.stem
        state_path = None
        if state_dir is not None:
            state_path = Path(state_dir) / f"{world}.imported"
        try:
            report = ingest(world, path, state_path)
        except Exception as exc:  # noqa: BLE001 - один мир не должен ломать проход
            summary["failed"] += 1
            summary["errors"].append(f"{world}: {exc}")
            continue
        summary["worlds"] += 1
        summary["imported"] += int(report.get("imported", 0))
        summary["skippedExisting"] += int(report.get("skippedExisting", 0))
        summary["failed"] += int(report.get("failed", 0))
        for err in report.get("errors", []):
            if len(summary["errors"]) < 20:
                summary["errors"].append(f"{world}: {err}")
    return summary


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Watch SGM delta journals and import them into PostgreSQL")
    ap.add_argument("--dsn", required=True)
    ap.add_argument("--data-dir", required=True, help="каталог данных сервиса SGM (содержит deltas/)")
    ap.add_argument("--state-dir", default=None, help="каталог водяных знаков (по умолчанию рядом с журналами)")
    ap.add_argument("--interval", type=float, default=30.0, help="период опроса, секунд")
    ap.add_argument("--once", action="store_true", help="один проход и выход")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args(argv)

    import psycopg
    from .world_store import ensure_schema

    def ingest(world: str, path: Path, state_path):
        with psycopg.connect(args.dsn) as conn:
            ensure_schema(conn, world)
            conn.commit()
            return import_journal(conn, path, world, state_path=state_path)

    while True:
        summary = scan_once(args.data_dir, ingest, state_dir=args.state_dir)
        if summary["imported"] or summary["failed"] or args.verbose:
            print(json.dumps(summary, ensure_ascii=False))
        if args.once:
            return 0 if summary["failed"] == 0 else 1
        time.sleep(max(1.0, args.interval))


if __name__ == "__main__":
    raise SystemExit(main())
