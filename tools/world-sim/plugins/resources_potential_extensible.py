"""Builtin SIM plugin: extensible resource potential scaffold (Q5)."""
from __future__ import annotations

ID = "resources.potential_extensible"
NAME = "ResourcePotentialExtensible"
VERSION = "0.1.0"
SPHERE = "resources"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("resources.potential", "resources.resource_kind")
READS = ("static.lithosphere.province_type", "static.lithosphere.crust_type", "static.lithosphere.crust_age_s", "diagnostic.lithosphere.boundary_type", "initial.energy.heat_flow_wm2")
WRITES = ("diagnostic.resources.resource_potential", "diagnostic.resources.resource_kind", "diagnostic.resources.deposit_class", "diagnostic.resources.confidence")
PARAMETERS = {"enabled": True, "resource_kinds": ["metal_ore", "hydrothermal", "fuel", "nonmetal", "rare_earth", "aetherium"], "allow_non_real": True}


def activate(ctx):
    return True


def _layer(state, cls, field):
    v = (state.get("layers", {}).get(cls, {}) or {}).get(field)
    return v.get("data") if isinstance(v, dict) else None


def _mean(grid, default=0.0):
    if not isinstance(grid, list) or not grid:
        return default
    vals=[]
    for row in grid:
        if isinstance(row, list):
            for v in row:
                try: vals.append(float(v))
                except Exception: pass
    return (sum(vals)/len(vals)) if vals else default


def _emit(ctx):
    st = ctx.state
    province = _layer(st, "static", "lithosphere.province_type")
    crust = _layer(st, "static", "lithosphere.crust_type")
    age_s = _layer(st, "static", "lithosphere.crust_age_s")
    boundary = _layer(st, "diagnostic", "lithosphere.boundary_type")
    heat = _layer(st, "initial", "energy.heat_flow_wm2")

    heat_m = _mean(heat, 0.09)
    age_m = _mean(age_s, 0.0)
    bkind = "unknown"
    if isinstance(boundary, list) and boundary and isinstance(boundary[0], list):
        for row in boundary:
            for v in row:
                if str(v) not in ("0","none","unknown","undefined"):
                    bkind = str(v); break
            if bkind != "unknown": break

    potential = 0.15
    if bkind in ("convergent","subduction","collision","rift","divergent"): potential += 0.20
    if heat_m > 0.1: potential += 0.10
    if age_m > 0: potential += 0.05
    potential = max(0.0, min(1.0, potential))
    confidence = 0.2 if province is None and crust is None else 0.45

    kinds = ctx.params.get("resource_kinds") or ["metal_ore", "hydrothermal", "fuel", "nonmetal", "rare_earth", "aetherium"]
    if not isinstance(kinds, list) or not kinds:
        kinds = ["other"]
    kind = str(kinds[0])
    deposit = "magmatic_hydrothermal" if bkind in ("convergent","subduction","collision","rift","divergent") else "sedimentary"

    per_kind = {}
    for k in kinds:
        kk = str(k)
        bias = 0.10 if kk == "aetherium" else 0.0  # non-real allowed (Q5)
        per_kind[kk] = round(max(0.0, min(1.0, potential + bias - 0.03 * (sum(ord(c) for c in kk) % 3))), 6)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["resources.resource_potential"] = {"kind":"scalar","units":"1","data":potential,"proxy":True,"resource_kinds":[str(k) for k in kinds],"per_kind":per_kind}
    diag["resources.resource_kind"] = {"kind":"label","units":"enum","data":kind,"proxy":True,"enum":[str(k) for k in kinds]+["other"]}
    diag["resources.deposit_class"] = {"kind":"label","units":"enum","data":deposit,"proxy":True}
    diag["resources.confidence"] = {"kind":"scalar","units":"1","data":confidence,"proxy":True}
    for kk,v in per_kind.items():
        diag[f"resources.potential.{kk}"] = {"kind":"scalar","units":"1","data":v,"proxy":True}


def init_state(ctx):
    _emit(ctx)

def step(ctx):
    _emit(ctx)
