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
        if len(old) == len(new):
            changes: list[dict[str, Any]] = []
            for i, (ov, nv) in enumerate(zip(old, new)):
                d = diff_data(ov, nv)
                if d is not None:
                    changes.append({"i": i, "d": d})
                    if len(changes) > max(32, len(old) // 2):
                        return {"op": "set", "value": new}
            if not changes:
                return None
            # [А] Q12: `changes` is an ordered list; no `len` is emitted.
            return {"op": "sparse", "changes": changes}
        # Append-only growth (event/history record tables). Express new records
        # as ordered append changes at their end positions; `len` is not needed
        # and applying the changes in order is enough to restore the list [А] Q12.
        if new[:len(old)] == old:
            changes = [
                {"i": len(old) + k, "d": {"op": "append", "value": nv}}
                for k, nv in enumerate(new[len(old):])
            ]
            return {"op": "sparse", "changes": changes}
        return {"op": "set", "value": new}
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


def _value_for_new_element(delta: Any) -> Any:
    """Resolve a delta that targets a list index not present in the base list.

    Used by ordered `sparse` changes whose index is exactly the current end of
    the list (append-only event/history records). `append`/`set`/`add` carry
    the value directly; anything else is applied to an empty base object.
    """
    if not isinstance(delta, dict):
        return deepcopy(delta)
    op = delta.get("op")
    if op in ("append", "set", "add"):
        return deepcopy(delta.get("value"))
    return apply_delta({} if op == "obj" else None, delta)


def apply_delta(old: Any, delta: dict[str, Any]) -> Any:
    op = delta.get("op")
    if op == "set":
        return deepcopy(delta.get("value"))
    if op == "add":
        return deepcopy(delta.get("value"))
    if op == "remove":
        return None
    if op == "append":
        # [А] Q12: append is an ordinary ordered change on a list.
        if not isinstance(old, list):
            raise ValueError("append delta requires list")
        out = list(old)
        out.append(deepcopy(delta.get("value")))
        return out
    if op == "sparse":
        if not isinstance(old, list):
            raise ValueError("sparse delta requires list")
        out = list(old)
        # [А] Q12: changes is an ordered list, applied strictly in order; later
        # changes override earlier ones. `len` is optional and ignored (kept
        # only so old deltas with `len` still apply).
        for ch in delta.get("changes", []):
            i = int(ch["i"])
            d = ch["d"]
            if i < len(out):
                out[i] = apply_delta(out[i], d)
            elif i == len(out):
                out.append(_value_for_new_element(d))
            else:
                raise ValueError(f"sparse index {i} out of range for list length {len(out)}")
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


def _strip_derived_cache(layer_obj: dict[str, Any]) -> dict[str, Any]:
    """Выкинуть поля с cache='derived-regenerable' (производный кэш не хранится).

    Такие поля (например, диагностические сетки из векторных дуг,
    worldsim.vector_bridge) регенерируются из канонических векторных таблиц
    при каждом тике и не являются ни источником, ни объектом хранения.
    """
    if not isinstance(layer_obj, dict):
        return layer_obj
    return {k: v for k, v in layer_obj.items()
            if not (isinstance(v, dict) and v.get("cache") == "derived-regenerable")}


def make_state_delta(base_state: dict[str, Any], new_state: dict[str, Any], *, base_ref: str) -> dict[str, Any]:
    base_layers = base_state.get("layers", {})
    new_layers = new_state.get("layers", {})
    layer_delta: dict[str, Any] = {}
    # [А] Q1/Q2/Q12: event/history are additive layer classes; record growth is
    # expressed as ordered append changes. Old deltas without these keys stay valid.
    for lname in ("initial", "diagnostic", "static", "event", "history"):
        base_obj = _strip_derived_cache(base_layers.get(lname, {}))
        new_obj = _strip_derived_cache(new_layers.get(lname, {}))
        d = diff_data(base_obj, new_obj)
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
    # Dict order is insertion order: layer patches are applied in the order
    # written by the producer. New classes (event/history) need no special case.
    for lname, d in (delta_obj.get("layers") or {}).items():
        layers[lname] = apply_delta(layers.get(lname, {}), d)
    if "meta" in delta_obj:
        out["meta"] = apply_delta(out.get("meta", {}), delta_obj["meta"])
    if "provenance" in delta_obj:
        out["provenance"] = apply_delta(out.get("provenance", {}), delta_obj["provenance"])
    return out
