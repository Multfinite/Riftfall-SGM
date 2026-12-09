from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

SCHEMA = "planet.state/1"


def _is_number(x: Any) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def get_field_data(state: dict[str, Any], layer: str, field_id: str, default: Any = None) -> Any:
    obj = state.get("layers", {}).get(layer, {}).get(field_id)
    if isinstance(obj, dict) and "data" in obj:
        return obj["data"]
    if obj is None:
        return default
    return obj


def set_field_data(state: dict[str, Any], layer: str, field_id: str, data: Any, *, kind: str = "scalar", units: str = "", **meta: Any) -> None:
    layer_obj = state.setdefault("layers", {}).setdefault(layer, {})
    cur = layer_obj.get(field_id)
    if isinstance(cur, dict):
        cur["data"] = data
        if units:
            cur["units"] = units
        if kind:
            cur["kind"] = kind
        cur.update(meta)
    else:
        entry = {"kind": kind, "units": units, "data": data}
        entry.update(meta)
        layer_obj[field_id] = entry


def load_state(path: str | Path) -> dict[str, Any]:
    path = Path(path)
    data = json.loads(path.read_text(encoding="utf-8"))
    validate_state(data)
    return data


def save_state(path: str | Path, state: dict[str, Any]) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    validate_state(state)
    path.write_text(json.dumps(state, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")


def validate_state(state: dict[str, Any]) -> None:
    if not isinstance(state, dict):
        raise ValueError("state must be an object")
    if state.get("schema") != SCHEMA:
        raise ValueError(f"unsupported schema: {state.get('schema')!r}")
    for key in ("meta", "grid", "layers"):
        if key not in state:
            raise ValueError(f"missing key: {key}")
    meta = state["meta"]
    grid = state["grid"]
    layers = state["layers"]
    for key in ("t", "dtSeconds"):
        if key not in meta:
            raise ValueError(f"meta.{key} is required")
    for key in ("nx", "ny"):
        if not isinstance(grid.get(key), int) or grid[key] <= 0:
            raise ValueError(f"grid.{key} must be positive int")
    for cls in ("static", "initial", "diagnostic"):
        if cls not in layers or not isinstance(layers[cls], dict):
            raise ValueError(f"layers.{cls} must be an object")
    # numeric sanity (shallow): reject NaN/Inf in scalar values
    def walk(v: Any, ctx: str) -> None:
        if isinstance(v, float):
            if v != v or v in (float("inf"), float("-inf")):
                raise ValueError(f"NaN/Inf at {ctx}")
        elif isinstance(v, list):
            for i, item in enumerate(v):
                walk(item, f"{ctx}[{i}]")
        elif isinstance(v, dict):
            for k, item in v.items():
                walk(item, f"{ctx}.{k}")
    walk(layers.get("static", {}), "layers.static")
    walk(layers.get("initial", {}), "layers.initial")


@dataclass
class BudgetReport:
    schema: str = "planet.budget-report/1"
    t: int = 0
    dt_seconds: int = 0
    status: str = "ok"
    checks: list[dict[str, Any]] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {"schema": self.schema, "t": self.t, "dtSeconds": self.dt_seconds, "status": self.status, "checks": self.checks}
