#!/usr/bin/env python3
"""Тесты экспорта полей морского льда (ice.*) в planet.field/1.

Запуск: python tests/test_field_export_ice.py (cwd tools/planet-gen)
"""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import field_export
from planetgen.params import PlanetParams

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def make_climate(nx: int = 2, ny: int = 4, with_ice: bool = True) -> dict:
    frac_monthly = np.array(
        [np.full((ny, nx), (m + 1) * 0.05, dtype=float) for m in range(12)]
    )
    thick_monthly = np.array(
        [np.full((ny, nx), float(m + 1), dtype=float) for m in range(12)]
    )
    bridge_monthly = np.array(
        [np.full((ny, nx), 1 if (m % 2 == 0) else 0, dtype=np.uint8) for m in range(12)]
    )
    climate = {
        "nx": nx,
        "ny": ny,
        "height_m": np.zeros((ny, nx), dtype=float),
        "is_water": np.ones((ny, nx), dtype=bool),
        "lat": np.zeros(ny, dtype=float),
        "insolation": {"annual": np.zeros((ny, nx)), "monthly": np.zeros((12, ny, nx))},
        "temperature_c": np.zeros((ny, nx)),
        "surface": {"t_sfc": np.zeros((ny, nx)), "t_month": np.zeros((12, ny, nx)),
                    "a_season": np.zeros((ny, nx)), "f_c": np.zeros((ny, nx)),
                    "d_coast_km": np.zeros((ny, nx))},
        "wind": {"u": np.zeros((ny, nx)), "v": np.zeros((ny, nx)), "psi": np.zeros((ny, nx)),
                 "geopotential_m": np.zeros((ny, nx)), "t_anomaly": np.zeros((ny, nx)),
                 "wind_kind": np.zeros((ny, nx))},
        "wind_month": (np.zeros((12, ny, nx)), np.zeros((12, ny, nx))),
        "moisture": {"precip_mm_year": np.zeros((ny, nx)), "p_ls_mm_year": np.zeros((ny, nx)),
                     "p_conv_mm_year": np.zeros((ny, nx)), "p_oro_mm_year": np.zeros((ny, nx)),
                     "evap_mm_year": np.zeros((ny, nx)), "w": np.zeros((ny, nx)),
                     "rh": np.zeros((ny, nx)), "q_sat": np.zeros((ny, nx)),
                     "w_sat": np.zeros((ny, nx)), "e_s": np.zeros((ny, nx)),
                     "cloudiness": np.zeros((ny, nx))},
        "precip_month": np.zeros((12, ny, nx)),
        "ocean": {"u": np.zeros((ny, nx)), "v": np.zeros((ny, nx)),
                  "u_wind": np.zeros((ny, nx)), "v_wind": np.zeros((ny, nx)),
                  "u_th": np.zeros((ny, nx)), "v_th": np.zeros((ny, nx)),
                  "psi": np.zeros((ny, nx)), "zeta_tau": np.zeros((ny, nx)),
                  "t_ocean": np.zeros((ny, nx)), "t_anomaly": np.zeros((ny, nx)),
                  "salinity_ppt": np.zeros((ny, nx)), "current_kind": np.zeros((ny, nx))},
        "classify": {"biome_id": np.zeros((ny, nx)), "koppen": np.zeros((ny, nx)),
                     "aridity": np.zeros((ny, nx)), "p_th": np.zeros((ny, nx)),
                     "mat": np.zeros((ny, nx)), "t_max": np.zeros((ny, nx)),
                     "t_min": np.zeros((ny, nx)), "p_ann": np.zeros((ny, nx))},
    }
    if with_ice:
        climate["ice"] = {
            "ice_fraction": frac_monthly,
            "ice_thickness_m": thick_monthly,
            "ice_bridge_mask": bridge_monthly,
            "ice_fraction_annual": np.full((ny, nx), 0.25, dtype=float),
            "ice_thickness_annual": np.full((ny, nx), 0.5, dtype=float),
            "ice_bridge_mask_annual": np.ones((ny, nx), dtype=np.uint8),
        }
    return climate


def main() -> int:
    nx, ny = 2, 4
    climate = make_climate(nx, ny, with_ice=True)
    params = PlanetParams(grid=(nx, ny))
    ctx = field_export.FieldContext(climate, params, None, 0x5EED, rng_algorithm="pcg32")

    # --- реестр ---
    annual_ids = field_export.select_field_ids("annual")
    all_ids = field_export.select_field_ids("all")
    for fid in ("ice.sea_ice_fraction", "ice.thickness_m", "ice.bridge_mask"):
        check(f"registry: {fid} in annual selection", fid in annual_ids)
        check(f"registry: {fid} in all selection", fid in all_ids)

    for fid, units in (("ice.sea_ice_fraction", "1"), ("ice.thickness_m", "m"), ("ice.bridge_mask", "code")):
        e = field_export.registry_entry(fid)
        check(f"registry_entry {fid}: kind scalar", e.get("kind") == "scalar", str(e))
        check(f"registry_entry {fid}: source ICE", e.get("source") == "ICE", str(e))
        check(f"registry_entry {fid}: scope always", e.get("scope") == "always", str(e))
        check(f"registry_entry {fid}: units {units}", e.get("units") == units, str(e))

    # monthly entries
    for prefix, units in (("ice.sea_ice_fraction.month", "1"),
                          ("ice.thickness_m.month", "m"),
                          ("ice.bridge_mask.month", "code")):
        monthly = [f"{prefix}.{m}" for m in range(1, 13)]
        for fid in monthly:
            check(f"registry: {fid} in all selection", fid in all_ids)
            e = field_export.registry_entry(fid)
            check(f"registry_entry {fid}: scope months", e.get("scope") == "months", str(e))
            check(f"registry_entry {fid}: units {units}", e.get("units") == units, str(e))
            check(f"registry_entry {fid}: month in 1..12", "month" in e and 1 <= e["month"] <= 12, str(e))

    # --- annual doc ---
    doc_frac = field_export.build_field_document(ctx, "ice.sea_ice_fraction")
    check("annual sea_ice_fraction: schema", doc_frac["schema"] == "planet.field/1")
    check("annual sea_ice_fraction: kind scalar", doc_frac["kind"] == "scalar")
    check("annual sea_ice_fraction: units 1", doc_frac["units"] == "1")
    check("annual sea_ice_fraction: dtype float32", doc_frac["dtype"] == "float32")
    rows = doc_frac["data"]["v"]
    check("annual sea_ice_fraction: shape [ny][nx]", len(rows) == ny and all(len(r) == nx for r in rows))
    flat = [float(v) for r in rows for v in r]
    check("annual sea_ice_fraction: value 0.25", all(abs(v - 0.25) < 1e-6 for v in flat))

    doc_thick = field_export.build_field_document(ctx, "ice.thickness_m")
    rows = doc_thick["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("annual thickness_m: value 0.5", all(abs(v - 0.5) < 1e-6 for v in flat))
    check("annual thickness_m: units m", doc_thick["units"] == "m")

    doc_bridge = field_export.build_field_document(ctx, "ice.bridge_mask")
    rows = doc_bridge["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("annual bridge_mask: value 1", all(abs(v - 1.0) < 1e-6 for v in flat))
    check("annual bridge_mask: units code", doc_bridge["units"] == "code")

    # --- monthly doc (month 1 -> index 0, month 2 -> index 1) ---
    doc_m1 = field_export.build_field_document(ctx, "ice.sea_ice_fraction.month.1")
    rows = doc_m1["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.1 sea_ice_fraction: value 0.05", all(abs(v - 0.05) < 1e-6 for v in flat))

    doc_m2 = field_export.build_field_document(ctx, "ice.sea_ice_fraction.month.2")
    rows = doc_m2["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.2 sea_ice_fraction: value 0.10", all(abs(v - 0.10) < 1e-6 for v in flat))

    doc_mt3 = field_export.build_field_document(ctx, "ice.thickness_m.month.3")
    rows = doc_mt3["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.3 thickness_m: value 3", all(abs(v - 3.0) < 1e-6 for v in flat))

    doc_mb2 = field_export.build_field_document(ctx, "ice.bridge_mask.month.2")
    rows = doc_mb2["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.2 bridge_mask: value 0", all(abs(v - 0.0) < 1e-6 for v in flat))

    doc_mb1 = field_export.build_field_document(ctx, "ice.bridge_mask.month.1")
    rows = doc_mb1["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.1 bridge_mask: value 1", all(abs(v - 1.0) < 1e-6 for v in flat))

    # --- dtype/units/schema for monthly ---
    check("monthly doc: schema", doc_m1["schema"] == "planet.field/1")
    check("monthly doc: dtype float32", doc_m1["dtype"] == "float32")
    check("monthly doc: units 1", doc_m1["units"] == "1")

    # --- missing ice: unavailable/skip ---
    climate_no = make_climate(nx, ny, with_ice=False)
    ctx_no = field_export.FieldContext(climate_no, params, None, 0x5EED, rng_algorithm="pcg32")
    for fid in ("ice.sea_ice_fraction", "ice.thickness_m", "ice.bridge_mask",
                "ice.sea_ice_fraction.month.1", "ice.thickness_m.month.1", "ice.bridge_mask.month.1"):
        check(f"ready False without ice: {fid}", not field_export._field_is_ready(ctx_no, fid))
        check(f"unavailable without ice: {fid}", field_export._is_unavailable(ctx_no, fid))

    # export_field_documents skips without raising
    try:
        docs = field_export.export_field_documents(ctx_no, "all")
        ice_exported = [d[0] for d in docs if d[0].startswith("ice.")]
        check("export_field_documents: no ice docs without ice", len(ice_exported) == 0, str(ice_exported))
    except Exception as e:
        check("export_field_documents: no crash without ice", False, repr(e))

    # unavailable_fields lists ice fields
    uf = field_export.unavailable_fields(ctx_no, "all")
    check("unavailable_fields contains ice.sea_ice_fraction", "ice.sea_ice_fraction" in uf, str(uf))

    # ice None case
    climate_none = make_climate(nx, ny, with_ice=True)
    climate_none["ice"] = None
    ctx_none = field_export.FieldContext(climate_none, params, None, 0x5EED, rng_algorithm="pcg32")
    check("ice=None: unavailable", field_export._is_unavailable(ctx_none, "ice.sea_ice_fraction"))
    check("ice=None: ready False", not field_export._field_is_ready(ctx_none, "ice.sea_ice_fraction"))

    # None field value case
    climate_nf = make_climate(nx, ny, with_ice=True)
    climate_nf["ice"]["ice_fraction_annual"] = None
    ctx_nf = field_export.FieldContext(climate_nf, params, None, 0x5EED, rng_algorithm="pcg32")
    check("annual None: unavailable", field_export._is_unavailable(ctx_nf, "ice.sea_ice_fraction"))
    check("annual None: ready False", not field_export._field_is_ready(ctx_nf, "ice.sea_ice_fraction"))

    # --- flow_mask annual/monthly ---
    check("registry: ice.flow_mask in annual selection", "ice.flow_mask" in annual_ids)
    check("registry: ice.flow_mask in all selection", "ice.flow_mask" in all_ids)
    e_flow = field_export.registry_entry("ice.flow_mask")
    check("registry_entry ice.flow_mask: kind scalar", e_flow.get("kind") == "scalar", str(e_flow))
    check("registry_entry ice.flow_mask: source ICE", e_flow.get("source") == "ICE", str(e_flow))
    check("registry_entry ice.flow_mask: scope always", e_flow.get("scope") == "always", str(e_flow))
    check("registry_entry ice.flow_mask: units code/1", e_flow.get("units") in ("code", "1"), str(e_flow))

    flow_monthly_ids = [f"ice.flow_mask.month.{m}" for m in range(1, 13)]
    for fid in flow_monthly_ids:
        check(f"registry: {fid} in all selection", fid in all_ids)
        e = field_export.registry_entry(fid)
        check(f"registry_entry {fid}: scope months", e.get("scope") == "months", str(e))
        check(f"registry_entry {fid}: units code/1", e.get("units") in ("code", "1"), str(e))

    climate_flow = make_climate(nx, ny, with_ice=True)
    climate_flow["ice"]["flow_mask_annual"] = np.ones((ny, nx), dtype=np.uint8)
    climate_flow["ice"]["flow_mask_month"] = np.array(
        [np.full((ny, nx), 1 if (m % 2 == 0) else 0, dtype=np.uint8) for m in range(12)]
    )
    ctx_flow = field_export.FieldContext(climate_flow, params, None, 0x5EED, rng_algorithm="pcg32")
    doc_flow = field_export.build_field_document(ctx_flow, "ice.flow_mask")
    rows = doc_flow["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("annual flow_mask: value 1", all(abs(v - 1.0) < 1e-6 for v in flat))
    doc_f1 = field_export.build_field_document(ctx_flow, "ice.flow_mask.month.1")
    rows = doc_f1["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.1 flow_mask: value 1", all(abs(v - 1.0) < 1e-6 for v in flat))
    doc_f2 = field_export.build_field_document(ctx_flow, "ice.flow_mask.month.2")
    rows = doc_f2["data"]["v"]
    flat = [float(v) for r in rows for v in r]
    check("month.2 flow_mask: value 0", all(abs(v - 0.0) < 1e-6 for v in flat))

    # fallback without ice includes flow_mask
    for fid in ("ice.flow_mask", "ice.flow_mask.month.1"):
        check(f"ready False without ice: {fid}", not field_export._field_is_ready(ctx_no, fid))
        check(f"unavailable without ice: {fid}", field_export._is_unavailable(ctx_no, fid))

    # --- old fields smoke (registry unchanged includes known ids) ---
    check("smoke: temperature.annual in annual", "temperature.annual" in annual_ids)
    check("smoke: wind.annual in annual", "wind.annual" in annual_ids)
    check("smoke: wind.month.1 in all", "wind.month.1" in all_ids)
    check("smoke: currents.annual in annual", "currents.annual" in annual_ids)

    global FAILURES
    if FAILURES:
        print(f"\n{FAILURES} FAILURES")
        return 1
    print("\nAll ice field_export checks passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
