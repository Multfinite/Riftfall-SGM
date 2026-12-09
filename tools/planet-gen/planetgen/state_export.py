from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import numpy as np

SCHEMA = "planet.state/1"


def _arr2(a: Any) -> list:
    if isinstance(a, np.ndarray):
        return a.tolist()
    if isinstance(a, list):
        return a
    return list(a)


def _f32_grid(field2d: Any) -> list[list[float]]:
    arr = np.asarray(field2d, dtype=np.float32)
    return [[float(x) for x in row] for row in arr]


def _u8_grid(field2d: Any) -> list[list[int]]:
    arr = np.asarray(field2d)
    return [[int(x) for x in row] for row in arr]


def build_t0_state(*, seed: int, epoch: str, params: Any, field: list[list[float]], climate: dict[str, Any], report: dict[str, Any], mask: list[list[int]] | None = None) -> dict[str, Any]:
    """Build minimal planet.state/1 snapshot (t=0) from generation outputs.

    Stores compact but explicit initial/diagnostic layers needed by SIM-0 bootstrap.
    Heavy layers can also be exported as planet.field/1; this state focuses on
    simulation-relevant initial conditions.
    """
    ny1 = len(field)
    nx1 = len(field[0]) if ny1 else 0
    nx = max(0, nx1 - 1)
    ny = max(0, ny1 - 1)

    # climate arrays are (ny,nx)
    water = climate.get("is_water")
    t_annual = climate.get("t_annual")
    albedo = climate.get("albedo")
    cloud = climate.get("moisture", {}).get("cloudiness")
    p_ann = climate.get("moisture", {}).get("p_annual")
    e_ann = climate.get("moisture", {}).get("e_annual")
    w_mm = climate.get("moisture", {}).get("w")
    sst = climate.get("ocean", {}).get("t_ocean")
    sal = climate.get("ocean", {}).get("salinity")
    wind = climate.get("wind") if isinstance(climate.get("wind"), dict) else {}
    wind_u = wind.get("u")
    wind_v = wind.get("v")
    sea_ice = None
    snow_swe = None
    # MVP proxies (explicitly marked as proxy in metadata): derive from annual T.
    if t_annual is not None:
        t = np.asarray(t_annual, dtype=np.float32)
        sea_ice = np.where(np.asarray(water) > 0, np.clip((-2.0 - t) / 10.0, 0.0, 1.0), 0.0).astype(np.float32)
        snow_swe = np.where(np.asarray(water) > 0, 0.0, np.clip((-t) / 20.0, 0.0, 1.0) * 0.05).astype(np.float32)
    soil = None
    if p_ann is not None and e_ann is not None:
        p = np.asarray(p_ann, dtype=np.float32)
        e = np.asarray(e_ann, dtype=np.float32)
        soil = np.clip((p - e) / 2000.0 + 0.25, 0.0, 1.0).astype(np.float32) * 0.2

    state = {
        "schema": SCHEMA,
        "meta": {
            "seed": f"{int(seed):#x}",
            "epoch": epoch,
            "t": 0,
            "dtSeconds": 86400,
            "timeUnit": "day",
            "producer": "planetgen",
            "pipelineVersion": str(climate.get("version")),
        },
        "grid": {
            "nx": int(climate.get("grid", [nx, ny])[0]),
            "ny": int(climate.get("grid", [nx, ny])[1]),
            "originLon": -180.0,
            "originLat": 90.0,
            "cellLonDeg": 360.0 / max(1, int(climate.get("grid", [nx, ny])[0])),
            "cellLatDeg": 180.0 / max(1, int(climate.get("grid", [nx, ny])[1])),
        },
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "grid": [nx1, ny1], "nodeGrid": True, "data": _f32_grid(field)},
                "land_mask": {"kind": "mask", "units": "1", "data": _u8_grid((np.asarray(water) == 0).astype(np.uint8)) if water is not None else []},
                "ocean_mask": {"kind": "mask", "units": "1", "data": _u8_grid(np.asarray(water, dtype=np.uint8)) if water is not None else []},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": _f32_grid(t_annual) if t_annual is not None else []},
                "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": _f32_grid(cloud) if cloud is not None else []},
                "atmosphere.precipitable_water_mm": {"kind": "scalar", "units": "mm", "data": _f32_grid(w_mm) if w_mm is not None else []},
                **({
                    "atmosphere.wind_u_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_u), "proxy": False},
                    "atmosphere.wind_v_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_v), "proxy": False},
                } if wind_u is not None and wind_v is not None else {}),
                "ocean.sst_c": {"kind": "scalar", "units": "C", "data": _f32_grid(sst) if sst is not None else []},
                "ocean.salinity_psu": {"kind": "scalar", "units": "psu", "data": _f32_grid(sal) if sal is not None else []},
                "cryosphere.sea_ice_fraction": {"kind": "scalar", "units": "1", "data": _f32_grid(sea_ice) if sea_ice is not None else [], "proxy": True},
                "cryosphere.snow_swe_m": {"kind": "scalar", "units": "m", "data": _f32_grid(snow_swe) if snow_swe is not None else [], "proxy": True},
                "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": _f32_grid(soil) if soil is not None else [], "proxy": True},
            },
            "diagnostic": {
                "surface.albedo": {"kind": "scalar", "units": "1", "data": _f32_grid(albedo) if albedo is not None else []},
                "atmosphere.precipitation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(p_ann) if p_ann is not None else []},
                "atmosphere.evaporation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(e_ann) if e_ann is not None else []},
            },
        },
        "provenance": {
            "generator": "planetgen",
            "epoch": epoch,
            "paramsSchema": "planet.params/3",
            "plugins": report.get("pluginSummaries", []),
            "budgets": report.get("budgets", {}),
        },
    }
    if mask is not None:
        state["layers"]["static"]["lake_mask"] = {"kind": "mask", "units": "1", "data": _u8_grid(mask)}
    return state


def build_budget_report(*, climate: dict[str, Any], t: int = 0, dt_seconds: int = 86400) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    # numeric sanity
    def finite(name: str, arr: Any) -> None:
        a = np.asarray(arr, dtype=float)
        ok = bool(np.isfinite(a).all())
        checks.append({"id": f"numeric.finite.{name}", "status": "ok" if ok else "fail", "value": int(np.isfinite(a).sum()), "limit": int(a.size)})

    finite("t_annual", climate.get("t_annual", []))
    finite("precip", climate.get("moisture", {}).get("p_annual", []))
    finite("evap", climate.get("moisture", {}).get("e_annual", []))
    if "albedo" in climate:
        a = np.asarray(climate["albedo"], dtype=float)
        checks.append({"id": "range.albedo", "status": "ok" if bool(((a >= 0) & (a <= 1)).all()) else "fail", "min": float(np.min(a)), "max": float(np.max(a))})

    # water balance proxy from moisture diagnostics
    mdiag = climate.get("diagnostics", {}).get("moisture", {})
    bal = mdiag.get("balanceRatio")
    if bal is not None:
        b = float(bal)
        checks.append({"id": "water.global.balance_ratio", "status": "ok" if abs(b - 1.0) <= 0.05 else "warn", "value": b, "target": 1.0, "limitAbs": 0.05})

    status = "ok"
    if any(c["status"] == "fail" for c in checks):
        status = "fail"
    elif any(c["status"] == "warn" for c in checks):
        status = "warn"
    return {"schema": "planet.budget-report/1", "t": t, "dtSeconds": dt_seconds, "status": status, "checks": checks}


def write_t0_state(path: str | Path, state: dict[str, Any]) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(state, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
