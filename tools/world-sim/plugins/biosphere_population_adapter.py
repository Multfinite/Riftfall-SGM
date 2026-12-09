"""Builtin SIM plugin: external population service adapter boundary (biosphere).

This plugin does NOT simulate populations. It only defines an adapter boundary.
"""
from __future__ import annotations

ID = "biosphere.population_service_adapter"
NAME = "PopulationServiceAdapter"
VERSION = "0.1.0"
SPHERE = "biosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("biosphere.population_impacts",)
READS = ("atmosphere.surface_temp_c", "hydrology.soil_moisture_m")
WRITES = ("diagnostic.biosphere.population_impacts",)
PARAMETERS = {"enabled": True, "mode": "external_stub", "endpoint": "", "timeout_ms": 500}


def activate(ctx):
    return True


def _stub_impacts(ctx):
    # No ownership of populations: return neutral impacts.
    return {"mode": "external_stub", "status": "not_connected", "grazing_pressure": 0.0, "biomass_pressure": 0.0}


def init_state(ctx):
    st = ctx.state
    st.setdefault("layers", {}).setdefault("diagnostic", {})["biosphere.population_impacts"] = {
        "kind": "table", "units": "", "data": _stub_impacts(ctx), "note": "external service boundary; populations owned by separate service"
    }


def step(ctx):
    init_state(ctx)
