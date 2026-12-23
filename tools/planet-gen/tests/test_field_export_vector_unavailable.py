#!/usr/bin/env python3
"""Regression: vector projection may omit legacy fields; export must skip them (no placeholder files)."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import field_export
from planetgen.params import PlanetParams

FAILURES = 0

EXPECTED_UNAVAILABLE = {
    "precipitation.ls_annual",
    "precipitation.conv_annual",
    "precipitation.oro_annual",
    "moisture.rh_annual",
    "moisture.qsat_annual",
    "moisture.wsat_annual",
    "moisture.es_annual",
    "wind.psi_annual",
    "wind.geopotential_annual",
    "wind.tAnomaly_annual",
    "currents.psi_annual",
    "currents.zetaTau_annual",
}


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def make_vector_like_climate(nx: int = 2, ny: int = 4) -> dict:
    return {
        "nx": nx,
        "ny": ny,
        "height_m": np.zeros((ny, nx), dtype=float),
        "is_water": np.ones((ny, nx), dtype=bool),
        "lat": np.linspace(-45, 45, ny),
        "insolation": {"annual": np.zeros((ny, nx)), "monthly": np.zeros((12, ny, nx))},
        "temperature_c": np.zeros((ny, nx)),
        "surface": {
            "t_sfc": np.zeros((ny, nx)),
            "t_month": np.zeros((12, ny, nx)),
            "a_season": np.zeros((ny, nx)),
            "f_c": np.zeros((ny, nx)),
            "d_coast_km": np.zeros((ny, nx)),
        },
        "wind": {
            "u": np.zeros((ny, nx)),
            "v": np.zeros((ny, nx)),
            "wind_kind": np.zeros((ny, nx)),
        },
        "wind_month": (np.zeros((12, ny, nx)), np.zeros((12, ny, nx))),
        "moisture": {
            "precip_mm_year": np.zeros((ny, nx)),
            "evap_mm_year": np.zeros((ny, nx)),
            "w": np.zeros((ny, nx)),
            "cloudiness": np.zeros((ny, nx)),
        },
        "precip_month": np.zeros((12, ny, nx)),
        "ocean": {
            "u": np.zeros((ny, nx)),
            "v": np.zeros((ny, nx)),
            "u_wind": np.zeros((ny, nx)),
            "v_wind": np.zeros((ny, nx)),
            "u_th": np.zeros((ny, nx)),
            "v_th": np.zeros((ny, nx)),
            "t_ocean": np.zeros((ny, nx)),
            "t_anomaly": np.zeros((ny, nx)),
            "salinity_ppt": np.zeros((ny, nx)),
            "current_kind": np.zeros((ny, nx)),
        },
        "classify": {
            "biome_id": np.zeros((ny, nx)),
            "koppen": np.zeros((ny, nx)),
            "aridity": np.zeros((ny, nx)),
            "p_th": np.zeros((ny, nx)),
            "mat": np.zeros((ny, nx)),
            "t_max": np.zeros((ny, nx)),
            "t_min": np.zeros((ny, nx)),
            "p_ann": np.zeros((ny, nx)),
        },
    }


def main() -> int:
    climate = make_vector_like_climate()
    params = PlanetParams(grid=(2, 4))
    ctx = field_export.FieldContext(climate, params, None, 0x5EED, rng_algorithm="pcg32")

    unavailable = set(field_export.unavailable_fields(ctx, "annual"))
    check("unavailable contains 12 vector-missing fields", EXPECTED_UNAVAILABLE.issubset(unavailable),
          f"missing={sorted(EXPECTED_UNAVAILABLE - unavailable)}")

    docs = field_export.export_field_documents(ctx, "annual")
    exported_ids = {fid for fid, _ in docs}
    check("export skips unavailable fields (no docs)", exported_ids.isdisjoint(EXPECTED_UNAVAILABLE),
          f"exported_unavailable={sorted(exported_ids & EXPECTED_UNAVAILABLE)}")
    check("export still emits available annual fields", "temperature.annual" in exported_ids and "wind.annual" in exported_ids,
          f"count={len(exported_ids)}")

    doc = field_export.build_field_document(ctx, "precipitation.ls_annual")
    check("build_field_document marks unavailable doc", doc["provenance"].get("unavailable") is True,
          str(doc.get("provenance")))

    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        written = []
        for field_id, doc in field_export.export_field_documents(ctx, "annual"):
            fname = field_export.field_filename(field_id, ctx.epoch, "json")
            entry = field_export.write_field_document(maps / fname, doc, "json")
            written.append(entry)
        written_ids = {e["fieldId"] for e in written}
        check("no unavailable files written", written_ids.isdisjoint(EXPECTED_UNAVAILABLE),
              str(sorted(written_ids & EXPECTED_UNAVAILABLE)))
        leftovers = [p.name for p in maps.glob("*.json") if any(p.name.startswith(fid + "@") for fid in EXPECTED_UNAVAILABLE)]
        check("filesystem has no unavailable field files", leftovers == [], str(leftovers))

    bad = make_vector_like_climate()
    bad["wind"]["u"] = np.zeros((3, 3))  # wrong shape
    ctx_bad = field_export.FieldContext(bad, params, None, 0x5EED, rng_algorithm="pcg32")
    shape_err = False
    try:
        field_export.build_field_document(ctx_bad, "wind.annual")
    except Exception as e:
        shape_err = "не совпадает с сеткой" in str(e) or "shape" in str(e).lower()
    check("shape mismatch raises (not unavailable)", shape_err)

    if FAILURES:
        print(f"\n{FAILURES} FAILURES")
        return 1
    print("\nAll vector-unavailable field_export checks passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
