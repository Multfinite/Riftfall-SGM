"""Parser/validator for the world-schema DSL (migrations/world_schema.dsl).

The DSL is the human-readable description of the per-world PostgreSQL schema;
executable DDL stays in the migration SQL / world_store.SCHEMA_DDL. This module
parses the DSL strictly enough to catch drift: unknown lines, duplicate
tables/columns, tables without a primary key, references to unknown tables.
"""
from __future__ import annotations

import re


class DslError(ValueError):
    pass


def parse_dsl(text: str) -> dict:
    database = None
    tables: dict[str, dict] = {}
    triggers: list[dict] = []
    current: dict | None = None
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if current is not None:
            if line == "}":
                if not any(c.get("pk") for c in current["columns"]):
                    raise DslError(f"line {lineno}: table {current['name']} has no pk column")
                tables[current["name"]] = current
                current = None
                continue
            m_idx = re.match(r"index\s+(\S+)\s+\(([^)]*)\)\s*$", line)
            if m_idx:
                cols = [c.strip() for c in m_idx.group(2).split(",") if c.strip()]
                current["indexes"].append({"name": m_idx.group(1), "columns": cols})
                continue
            parts = line.split()
            if len(parts) < 2:
                raise DslError(f"line {lineno}: bad column line {line!r}")
            col = {"name": parts[0], "type": parts[1], "pk": "pk" in parts,
                   "notnull": "notnull" in parts}
            rest = " ".join(parts[2:])
            m_def = re.search(r"default\s+('[^']*'|\{\}|\S+)", rest)
            col["default"] = m_def.group(1) if m_def else None
            m_ref = re.search(r"references\s+(\w+)\((\w+)\)", rest)
            col["references"] = {"table": m_ref.group(1), "column": m_ref.group(2)} if m_ref else None
            if any(c["name"] == col["name"] for c in current["columns"]):
                raise DslError(f"line {lineno}: duplicate column {col['name']}")
            current["columns"].append(col)
            continue
        m_db = re.match(r"database\s+(\S+)\s+schema=\S+\s+version=(\d+)\s*$", line)
        if m_db:
            database = {"engine": m_db.group(1), "version": int(m_db.group(2))}
            continue
        m_tab = re.match(r"table\s+(\w+)(\s+append_only)?\s*\{\s*$", line)
        if m_tab:
            name = m_tab.group(1)
            if name in tables:
                raise DslError(f"line {lineno}: duplicate table {name}")
            current = {"name": name, "append_only": bool(m_tab.group(2)), "columns": [], "indexes": []}
            continue
        m_trg = re.match(r"trigger\s+(\S+)\s+before\s+([\w,]+)\s+on\s+(\w+)\s+reject\s*$", line)
        if m_trg:
            triggers.append({"name": m_trg.group(1), "events": m_trg.group(2).split(","),
                             "table": m_trg.group(3), "action": "reject"})
            continue
        raise DslError(f"line {lineno}: cannot parse {line!r}")
    if current is not None:
        raise DslError(f"unterminated table {current['name']}")
    if database is None:
        raise DslError("missing database line")
    for t in tables.values():
        colnames = {c["name"] for c in t["columns"]}
        for c in t["columns"]:
            ref = c.get("references")
            if ref and ref["table"] not in tables:
                raise DslError(f"{t['name']}.{c['name']} references unknown table {ref['table']}")
    return {"database": database, "tables": tables, "triggers": triggers}
