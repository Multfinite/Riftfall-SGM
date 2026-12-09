from __future__ import annotations

from typing import Any
import math


def _walk_numbers(v: Any, path: str, out: list[tuple[str, float]]) -> None:
    if isinstance(v, bool):
        return
    if isinstance(v, (int, float)):
        out.append((path, float(v)))
        return
    if isinstance(v, list):
        for i, x in enumerate(v):
            _walk_numbers(x, f"{path}[{i}]", out)
    elif isinstance(v, dict):
        # skip metadata keys
        for k, x in v.items():
            if k in {"schema", "meta", "provenance", "units", "kind", "grid", "note", "proxy"}:
                continue
            _walk_numbers(x, f"{path}.{k}" if path else str(k), out)


def budget_report(state: dict[str, Any], *, t: int, dt_seconds: int) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    nums: list[tuple[str, float]] = []
    _walk_numbers(state.get("layers", {}), "layers", nums)
    bad = [(p, v) for p, v in nums if not math.isfinite(v)]
    checks.append({"id": "numeric.finite", "status": "ok" if not bad else "fail", "bad": len(bad), "total": len(nums)})
    # range checks for known fields
    def get_vals(field_id: str) -> list[float]:
        for cls in ("initial", "diagnostic", "static"):
            obj = state.get("layers", {}).get(cls, {}).get(field_id)
            if isinstance(obj, dict) and "data" in obj:
                vals: list[tuple[str, float]] = []
                _walk_numbers(obj["data"], field_id, vals)
                return [v for _, v in vals]
        return []
    for fid, lo, hi in [
        ("atmosphere.cloud_fraction", 0.0, 1.0),
        ("cryosphere.sea_ice_fraction", 0.0, 1.0),
        ("surface.albedo", 0.0, 1.0),
        ("ocean.salinity_psu", 0.0, 60.0),
    ]:
        vals = get_vals(fid)
        if vals:
            vmin, vmax = min(vals), max(vals)
            ok = (vmin >= lo - 1e-6 and vmax <= hi + 1e-6)
            checks.append({"id": f"range.{fid}", "status": "ok" if ok else "warn", "min": vmin, "max": vmax, "limit": [lo, hi]})
    status = "ok"
    if any(c["status"] == "fail" for c in checks):
        status = "fail"
    elif any(c["status"] == "warn" for c in checks):
        status = "warn"
    return {"schema": "planet.budget-report/1", "t": t, "dtSeconds": dt_seconds, "status": status, "checks": checks}
