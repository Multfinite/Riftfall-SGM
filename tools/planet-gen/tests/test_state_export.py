#!/usr/bin/env python3
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import PlanetParams
from planetgen.state_export import build_t0_state, build_budget_report, write_t0_state


def check(name, ok, detail=""):
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    return 0 if ok else 1


def check_budget_report_maps_real_climate_keys():
    """build_budget_report must read real climate_full keys, not legacy snake_case."""
    failures = 0
    ny, nx = 3, 5
    climate = {
        "version": 1,
        "grid": [nx, ny],
        "temperature_c": np.full((ny, nx), 12.0, dtype=np.float32),
        "is_water": np.zeros((ny, nx), dtype=np.uint8),
        "moisture": {
            "cloudiness": np.full((ny, nx), 0.3, dtype=np.float32),
            "precip_mm_year": np.full((ny, nx), 500.0, dtype=np.float32),
            "evap_mm_year": np.full((ny, nx), 480.0, dtype=np.float32),
        },
        "diagnostics": {"waterBalance": {"balanceRatio": 0.0}},
    }
    budget = build_budget_report(climate=climate)
    failures += check("real-key budget status ok", budget.get("status") == "ok", budget.get("status"))
    finite = [c for c in budget.get("checks", []) if c["id"].startswith("numeric.finite.")]
    failures += check("finite checks present", len(finite) == 3, len(finite))
    failures += check("finite checks non-vacuous", all(c.get("limit", 0) == ny * nx for c in finite), finite)
    failures += check("no failed check", all(c["status"] != "fail" for c in budget.get("checks", [])), budget.get("checks"))
    bal = next((c for c in budget.get("checks", []) if c["id"] == "water.global.balance_ratio"), None)
    failures += check("balance ratio uses real key", bal is not None and bal.get("target") == 0.0 and bal.get("status") == "ok", bal)
    return failures


def main() -> int:
    failures = 0
    params = PlanetParams()
    ny, nx = 4, 8
    field = [[0.0 for _ in range(nx + 1)] for _ in range(ny + 1)]
    climate = {
        "version": 1,
        "grid": [nx, ny],
        "is_water": np.zeros((ny, nx), dtype=np.uint8),
        "t_annual": np.full((ny, nx), 10.0, dtype=np.float32),
        "albedo": np.full((ny, nx), 0.2, dtype=np.float32),
        "moisture": {
            "cloudiness": np.full((ny, nx), 0.4, dtype=np.float32),
            "p_annual": np.full((ny, nx), 500.0, dtype=np.float32),
            "e_annual": np.full((ny, nx), 450.0, dtype=np.float32),
            "w": np.full((ny, nx), 12.0, dtype=np.float32),
        },
        "ocean": {
            "t_ocean": np.full((ny, nx), 9.0, dtype=np.float32),
            "salinity": np.full((ny, nx), 35.0, dtype=np.float32),
        },
        "diagnostics": {"moisture": {"balanceRatio": 1.0}},
    }
    report = {"pluginSummaries": []}
    state = build_t0_state(seed=0x5EED, epoch="0x5eed@c1", params=params, field=field, climate=climate, report=report)
    failures += check("state schema", state.get("schema") == "planet.state/1", state.get("schema"))
    failures += check("state t=0", state.get("meta", {}).get("t") == 0)
    failures += check("static elevation present", "elevation_m" in state["layers"]["static"])
    failures += check("initial temp present", "atmosphere.surface_temp_c" in state["layers"]["initial"])
    failures += check("initial wind u present", "atmosphere.wind_u_ms" in state["layers"]["initial"])
    failures += check("initial wind v present", "atmosphere.wind_v_ms" in state["layers"]["initial"])
    failures += check("proxy flags present", state["layers"]["initial"]["cryosphere.sea_ice_fraction"].get("proxy") is True)

    budget = build_budget_report(climate=climate)
    failures += check("budget schema", budget.get("schema") == "planet.budget-report/1")
    failures += check("budget ok/warn/fail", budget.get("status") in {"ok", "warn", "fail"}, budget.get("status"))

    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "state.t000000.json"
        write_t0_state(p, state)
        loaded = json.loads(p.read_text(encoding="utf-8"))
        failures += check("json roundtrip", loaded["meta"]["epoch"] == "0x5eed@c1")

    failures += check_budget_report_maps_real_climate_keys()

    print(f"\nИтог: {'все прошло' if failures == 0 else f'провалов {failures}'}")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
