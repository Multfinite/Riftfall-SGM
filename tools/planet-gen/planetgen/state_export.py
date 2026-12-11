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


def _nonempty(v: Any) -> Any:
    if v is None:
        return None
    if isinstance(v, np.ndarray):
        return v if v.size > 0 else None
    if isinstance(v, list):
        return v if len(v) > 0 else None
    return v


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

    # climate arrays are (ny,nx). Support both snake_case and pipeline camelCase.
    water = _nonempty(climate.get("is_water"))
    if water is None:
        water = _nonempty(climate.get("isWater"))
    t_annual = _nonempty(climate.get("t_annual"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("temperature_c"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("t_surf"))
    if t_annual is None:
        surf = climate.get("surface") or {}
        t_annual = _nonempty(surf.get("t_sfc"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("temperature_annual"))
    if t_annual is None:
        t_month = _nonempty(climate.get("tMonth"))
        if t_month is not None:
            t_annual = np.asarray(t_month, dtype=np.float32).mean(axis=0)
    albedo = _nonempty(climate.get("albedo"))
    albedo_proxy = False
    if albedo is None:
        albedo = _nonempty(climate.get("albedo_annual"))
    if albedo is None:
        # derive simple albedo proxy from water/ice when pipeline doesn't export it directly
        if water is not None and t_annual is not None:
            w = np.asarray(water)
            t = np.asarray(t_annual, dtype=np.float32)
            albedo = np.where(w > 0, np.where(t <= -2.0, 0.6, 0.06), 0.2).astype(np.float32)
            albedo_proxy = True
    moist = climate.get("moisture") or {}
    cloud = _nonempty(moist.get("cloudiness"))
    if cloud is None:
        cloud = _nonempty(climate.get("cloudiness"))
    p_ann = _nonempty(moist.get("p_annual"))
    if p_ann is None:
        p_ann = _nonempty(moist.get("precip_mm_year"))
    if p_ann is None:
        p_month = _nonempty(climate.get("pMonthMm"))
        if p_month is not None:
            p_ann = np.asarray(p_month, dtype=np.float32).sum(axis=0)
    e_ann = _nonempty(moist.get("e_annual"))
    if e_ann is None:
        e_ann = _nonempty(moist.get("evap_mm_year"))
    w_mm = _nonempty(moist.get("w"))
    if w_mm is None:
        w_mm = _nonempty(climate.get("wMm"))
    ocean = climate.get("ocean") or {}
    sst = _nonempty(ocean.get("t_ocean"))
    if sst is None:
        sst = _nonempty(climate.get("sst"))
    sal = _nonempty(ocean.get("salinity"))
    if sal is None:
        sal = _nonempty(ocean.get("salinity_ppt"))
    if sal is None:
        sal = _nonempty(ocean.get("S"))
    if sal is None:
        sal = _nonempty(climate.get("salinity"))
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
                "atmosphere.wind_u_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_u) if wind_u is not None else [], "proxy": False},
                "atmosphere.wind_v_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_v) if wind_v is not None else [], "proxy": False},
                "ocean.sst_c": {"kind": "scalar", "units": "C", "data": _f32_grid(sst) if sst is not None else []},
                "ocean.salinity_psu": {"kind": "scalar", "units": "psu", "data": _f32_grid(sal) if sal is not None else []},
                "cryosphere.sea_ice_fraction": {"kind": "scalar", "units": "1", "data": _f32_grid(sea_ice) if sea_ice is not None else [], "proxy": True},
                "cryosphere.snow_swe_m": {"kind": "scalar", "units": "m", "data": _f32_grid(snow_swe) if snow_swe is not None else [], "proxy": True},
                "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": _f32_grid(soil) if soil is not None else [], "proxy": True},
            },
            "diagnostic": {
                "surface.albedo": {"kind": "scalar", "units": "1", "data": _f32_grid(albedo) if albedo is not None else [], "proxy": bool(albedo_proxy)},
                "atmosphere.precipitation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(p_ann) if p_ann is not None else []},
                "atmosphere.evaporation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(e_ann) if e_ann is not None else []},
            },
        },
        "provenance": {
            "generator": "planetgen",
            "epoch": epoch,
            "paramsSchema": "planet.params/3",
            "source": "t0-state-export",
            "plugins": report.get("pluginSummaries", []),
            "budgets": report.get("budgets", {}),
            "proxy": {
                "soilMoisture": "initialized-from-precip-minus-evap-proxy",
                "seaIce": "initialized-from-sst-threshold",
                "oceanMixedLayer": "fixed-depth-proxy",
                "wind": "geostrophic-from-pressure-proxy",
                "albedo": "derived-water-ice-temp-proxy" if albedo_proxy else "from-climate",
            },
            "units": {
                "temperature": "C",
                "precipitation": "mm/year",
                "evaporation": "mm/year",
                "wind": "m/s",
                "salinity": "psu",
                "elevation": "m",
            },
        },
    }
    if mask is not None:
        state["layers"]["static"]["lake_mask"] = {"kind": "mask", "units": "1", "data": _u8_grid(mask)}
    return state


def _first_present(*values: Any) -> Any:
    """First non-empty candidate, so real CLIMATE-07 keys win over legacy ones."""
    for value in values:
        found = _nonempty(value)
        if found is not None:
            return found
    return None


def build_budget_report(*, climate: dict[str, Any], t: int = 0, dt_seconds: int = 86400) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    # numeric sanity — read the real `climate_full` keys produced by
    # `planetgen.climate.pipeline.run_pipeline`; keep legacy snake_case keys as
    # fallbacks for hand-built / archived states. Without this the finite checks
    # silently validate empty arrays (limit=0) and the budget is vacuously "ok".
    def finite(name: str, arr: Any) -> None:
        a = np.asarray(arr, dtype=float) if arr is not None else np.asarray([], dtype=float)
        ok = bool(np.isfinite(a).all())
        checks.append({"id": f"numeric.finite.{name}", "status": "ok" if ok else "fail", "value": int(np.isfinite(a).sum()), "limit": int(a.size)})

    moisture = climate.get("moisture") if isinstance(climate.get("moisture"), dict) else {}
    surface = climate.get("surface") if isinstance(climate.get("surface"), dict) else {}
    t_annual = _first_present(
        climate.get("temperature_c"), climate.get("temperature_annual"),
        climate.get("t_annual"), climate.get("t_surf"), surface.get("t_sfc"),
    )
    p_ann = _first_present(moisture.get("precip_mm_year"), moisture.get("p_annual"))
    e_ann = _first_present(moisture.get("evap_mm_year"), moisture.get("e_annual"))
    finite("t_annual", t_annual)
    finite("precip", p_ann)
    finite("evap", e_ann)

    albedo = _first_present(climate.get("albedo"), climate.get("albedo_annual"), surface.get("albedo"))
    if albedo is not None:
        a = np.asarray(albedo, dtype=float)
        checks.append({"id": "range.albedo", "status": "ok" if bool(((a >= 0) & (a <= 1)).all()) else "fail", "min": float(np.min(a)), "max": float(np.max(a))})

    # Water balance: real pipeline stores the *relative imbalance* (0 = perfect)
    # under diagnostics.waterBalance.balanceRatio; the legacy/mock convention was
    # a ratio to 1.0 under diagnostics.moisture.balanceRatio. Support both so the
    # real climate_full budget stays "ok" and older states keep their meaning.
    diagnostics = climate.get("diagnostics") if isinstance(climate.get("diagnostics"), dict) else {}
    water_balance = diagnostics.get("waterBalance") if isinstance(diagnostics.get("waterBalance"), dict) else {}
    legacy_moist = diagnostics.get("moisture") if isinstance(diagnostics.get("moisture"), dict) else {}
    if water_balance.get("balanceRatio") is not None:
        bal, target = water_balance.get("balanceRatio"), 0.0
    else:
        bal, target = legacy_moist.get("balanceRatio"), 1.0
    if bal is not None:
        b = float(bal)
        checks.append({"id": "water.global.balance_ratio", "status": "ok" if abs(b - target) <= 0.05 else "warn", "value": b, "target": target, "limitAbs": 0.05})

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
