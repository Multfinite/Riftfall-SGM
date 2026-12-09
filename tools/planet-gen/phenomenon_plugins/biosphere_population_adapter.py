from __future__ import annotations

ID = "biosphere.population_service_adapter"
NAME = "PopulationServiceAdapter"
VERSION = "0.1.0"
SPHERE = "biosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("diagnostic.biosphere.population_impacts",)
READS = ("initial.atmosphere.surface_temp_c", "initial.hydrology.soil_moisture_m")
WRITES = ("diagnostic.biosphere.population_impacts",)
PARAMETERS = {"enabled": True, "mode": "external_stub", "endpoint": ""}


def activate(ctx):
    return True


def init_state(ctx):
    ctx.state.setdefault("layers", {}).setdefault("diagnostic", {})["biosphere.population_impacts"] = {
        "kind":"table","units":"","data":{"mode":"external_stub","status":"not_connected","grazing_pressure":0.0},"note":"external population service boundary"
    }
