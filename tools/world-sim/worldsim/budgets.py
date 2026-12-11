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
            if k in {"schema", "meta", "provenance", "units", "kind", "grid", "note", "proxy", "legend"}:
                continue
            _walk_numbers(x, f"{path}.{k}" if path else str(k), out)


def _get_vals(state: dict[str, Any], field_id: str) -> list[float]:
    for cls in ("initial", "diagnostic", "static"):
        obj = state.get("layers", {}).get(cls, {}).get(field_id)
        if isinstance(obj, dict) and "data" in obj:
            vals: list[tuple[str, float]] = []
            _walk_numbers(obj["data"], field_id, vals)
            return [v for _, v in vals]
    return []


def _mean(vals: list[float]) -> float | None:
    if not vals:
        return None
    return sum(vals) / len(vals)


def budget_report(state: dict[str, Any], *, t: int, dt_seconds: int, prev_state: dict[str, Any] | None = None) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    nums: list[tuple[str, float]] = []
    _walk_numbers(state.get("layers", {}), "layers", nums)
    bad = [(p, v) for p, v in nums if not math.isfinite(v)]
    checks.append({"id": "numeric.finite", "status": "ok" if not bad else "fail", "bad": len(bad), "total": len(nums)})

    # range checks for known fields
    for fid, lo, hi in [
        ("atmosphere.cloud_fraction", 0.0, 1.0),
        ("cryosphere.sea_ice_fraction", 0.0, 1.0),
        ("surface.albedo", 0.0, 1.0),
        ("ocean.salinity_psu", 0.0, 60.0),
        ("hydrology.soil_moisture_m", 0.0, 10.0),
        ("atmosphere.precipitable_water_mm", 0.0, 350.0),  # warn-only; planetgen proxy can exceed Earth-like 90mm
        ("cryosphere.snow_swe_m", 0.0, 100.0),
    ]:
        vals = _get_vals(state, fid)
        if vals:
            vmin, vmax = min(vals), max(vals)
            ok = (vmin >= lo - 1e-6 and vmax <= hi + 1e-6)
            checks.append({"id": f"range.{fid}", "status": "ok" if ok else "warn", "min": vmin, "max": vmax, "limit": [lo, hi]})

    # sanity ranges (warnings only)
    temp = _get_vals(state, "atmosphere.surface_temp_c")
    if temp:
        checks.append({
            "id": "range.atmosphere.surface_temp_c",
            "status": "ok" if (min(temp) >= -120.0 and max(temp) <= 120.0) else "warn",
            "min": min(temp), "max": max(temp), "limit": [-120.0, 120.0],
        })

    # simple conservation/trend diagnostics (proxy; not strict closed budget yet)
    for fid, label in [
        ("hydrology.soil_moisture_m", "water.soil_moisture_mean"),
        ("atmosphere.precipitable_water_mm", "water.precipitable_water_mean"),
        ("cryosphere.snow_swe_m", "water.snow_swe_mean"),
        ("ocean.sst_c", "energy.sst_mean"),
        ("atmosphere.surface_temp_c", "energy.surface_temp_mean"),
    ]:
        vals = _get_vals(state, fid)
        m = _mean(vals)
        if m is None:
            continue
        rec: dict[str, Any] = {"id": f"trend.{label}", "status": "ok", "mean": m}
        if prev_state is not None:
            pm = _mean(_get_vals(prev_state, fid))
            if pm is not None:
                rec["deltaMean"] = m - pm
                rec["deltaPerDay"] = (m - pm) / max(1e-9, dt_seconds / 86400.0)
                # warn on absurd jumps (proxy guardrails)
                lim = 50.0 if "temp" in fid or "sst" in fid else 500.0
                if abs(rec["deltaMean"]) > lim:
                    rec["status"] = "warn"
        checks.append(rec)

    status = "ok"
    if any(c["status"] == "fail" for c in checks):
        status = "fail"
    elif any(c["status"] == "warn" for c in checks):
        status = "warn"
    return {"schema": "planet.budget-report/1", "t": t, "dtSeconds": dt_seconds, "status": status, "checks": checks}
