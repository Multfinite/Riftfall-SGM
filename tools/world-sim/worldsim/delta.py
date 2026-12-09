from __future__ import annotations

from copy import deepcopy
from typing import Any

SCHEMA_DELTA = "planet.state-delta/1"


def _is_number(x: Any) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def diff_data(old: Any, new: Any) -> dict[str, Any] | None:
    """Compact delta for JSON-like numeric/tree data.

    Lists use sparse index changes; dicts recurse; scalars replace.
    """
    if old == new:
        return None
    if _is_number(old) and _is_number(new):
        if float(old) == float(new):
            return None
        return {"op": "set", "value": new}
    if isinstance(old, list) and isinstance(new, list):
        if len(old) != len(new):
            return {"op": "set", "value": new}
        changes: list[dict[str, Any]] = []
        for i, (ov, nv) in enumerate(zip(old, new)):
            d = diff_data(ov, nv)
            if d is not None:
                changes.append({"i": i, "d": d})
                if len(changes) > max(32, len(old) // 2):
                    return {"op": "set", "value": new}
        if not changes:
            return None
        return {"op": "sparse", "len": len(new), "changes": changes}
    if isinstance(old, dict) and isinstance(new, dict):
        changes_d: dict[str, Any] = {}
        for k in sorted(set(old.keys()) | set(new.keys())):
            if k not in old:
                changes_d[k] = {"op": "add", "value": new[k]}
            elif k not in new:
                changes_d[k] = {"op": "remove"}
            else:
                d = diff_data(old[k], new[k])
                if d is not None:
                    changes_d[k] = d
        if not changes_d:
            return None
        return {"op": "obj", "changes": changes_d}
    return {"op": "set", "value": new}


def apply_delta(old: Any, delta: dict[str, Any]) -> Any:
    op = delta.get("op")
    if op == "set":
        return deepcopy(delta.get("value"))
    if op == "add":
        return deepcopy(delta.get("value"))
    if op == "remove":
        return None
    if op == "sparse":
        if not isinstance(old, list):
            raise ValueError("sparse delta requires list")
        out = list(old)
        for ch in delta.get("changes", []):
            i = int(ch["i"])
            out[i] = apply_delta(out[i], ch["d"])
        return out
    if op == "obj":
        if not isinstance(old, dict):
            raise ValueError("obj delta requires dict")
        out = dict(old)
        for k, ch in delta.get("changes", {}).items():
            op2 = ch.get("op")
            if op2 == "remove":
                out.pop(k, None)
            elif op2 == "add":
                out[k] = deepcopy(ch.get("value"))
            else:
                out[k] = apply_delta(out[k], ch)
        return out
    raise ValueError(f"unknown delta op: {op!r}")


def make_state_delta(base_state: dict[str, Any], new_state: dict[str, Any], *, base_ref: str) -> dict[str, Any]:
    base_layers = base_state.get("layers", {})
    new_layers = new_state.get("layers", {})
    layer_delta: dict[str, Any] = {}
    for lname in ("initial", "diagnostic", "static"):
        d = diff_data(base_layers.get(lname, {}), new_layers.get(lname, {}))
        if d is not None:
            layer_delta[lname] = d
    meta_d = diff_data(base_state.get("meta", {}), new_state.get("meta", {}))
    prov_d = diff_data(base_state.get("provenance", {}), new_state.get("provenance", {}))
    out: dict[str, Any] = {
        "schema": SCHEMA_DELTA,
        "baseRef": base_ref,
        "t": (new_state.get("meta") or {}).get("t"),
        "dtSeconds": (new_state.get("meta") or {}).get("dtSeconds"),
        "layers": layer_delta,
    }
    if meta_d is not None:
        out["meta"] = meta_d
    if prov_d is not None:
        out["provenance"] = prov_d
    return out


def apply_state_delta(base_state: dict[str, Any], delta_obj: dict[str, Any]) -> dict[str, Any]:
    if delta_obj.get("schema") != SCHEMA_DELTA:
        raise ValueError(f"unsupported delta schema: {delta_obj.get('schema')!r}")
    out = deepcopy(base_state)
    layers = out.setdefault("layers", {})
    for lname, d in (delta_obj.get("layers") or {}).items():
        layers[lname] = apply_delta(layers.get(lname, {}), d)
    if "meta" in delta_obj:
        out["meta"] = apply_delta(out.get("meta", {}), delta_obj["meta"])
    if "provenance" in delta_obj:
        out["provenance"] = apply_delta(out.get("provenance", {}), delta_obj["provenance"])
    return out
