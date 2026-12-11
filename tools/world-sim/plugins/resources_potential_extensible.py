"""Builtin SIM plugin: extensible resource potential scaffold (Q5)."""
from __future__ import annotations

ID = "resources.potential_extensible"
NAME = "ResourcePotentialExtensible"
VERSION = "0.1.0"
SPHERE = "resources"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("resources.potential", "resources.resource_kind")
READS = ("static.lithosphere.province_type", "static.lithosphere.crust_type", "static.lithosphere.crust_age_s", "diagnostic.lithosphere.boundary_type", "initial.energy.heat_flow_wm2", "diagnostic.lithosphere.strain_rate", "diagnostic.lithosphere.fault_density")
WRITES = ("diagnostic.resources.resource_potential", "diagnostic.resources.resource_potential_grid", "diagnostic.resources.resource_kind", "diagnostic.resources.deposit_class", "diagnostic.resources.confidence")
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


def _as_grid(v):
    return v if isinstance(v, list) and v and isinstance(v[0], list) else None


def _emit(ctx):
    st = ctx.state
    province = _layer(st, "static", "lithosphere.province_type")
    crust = _layer(st, "static", "lithosphere.crust_type")
    age_s = _layer(st, "static", "lithosphere.crust_age_s")
    boundary = _layer(st, "diagnostic", "lithosphere.boundary_type")
    heat = _layer(st, "initial", "energy.heat_flow_wm2")
    strain = _layer(st, "diagnostic", "lithosphere.strain_rate")
    fault = _layer(st, "diagnostic", "lithosphere.fault_density")

    heat_m = _mean(heat, 0.09)
    age_m = _mean(age_s, 0.0)
    bkind = "unknown"
    bg = _as_grid(boundary)
    if bg:
        for row in bg:
            for v in row:
                if str(v) not in ("0","none","unknown","undefined"):
                    bkind = str(v); break
            if bkind != "unknown": break

    # scalar proxy summary (compat)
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

    # grid potential from real geo fields [Г]
    pg = _as_grid(province); cg = _as_grid(crust); ag = _as_grid(age_s); hg = _as_grid(heat); sg = _as_grid(strain); fg = _as_grid(fault)
    ref = pg or cg or ag or hg or bg or sg or fg
    pot_grid = None
    if ref is not None:
        ny=len(ref); nx=len(ref[0]) if ny else 0
        pot_grid=[]
        for j in range(ny):
            row=[]
            for i in range(nx):
                p=0.12
                b = str(bg[j][i]) if bg and j < len(bg) and i < len(bg[j]) else "unknown"
                ct = str(cg[j][i]) if cg and j < len(cg) and i < len(cg[j]) else ""
                prov = str(pg[j][i]) if pg and j < len(pg) and i < len(pg[j]) else ""
                h = float(hg[j][i]) if hg and j < len(hg) and i < len(hg[j]) and isinstance(hg[j][i],(int,float)) else heat_m
                a = float(ag[j][i]) if ag and j < len(ag) and i < len(ag[j]) and isinstance(ag[j][i],(int,float)) else age_m
                s = abs(float(sg[j][i])) if sg and j < len(sg) and i < len(sg[j]) and isinstance(sg[j][i],(int,float)) else 0.0
                f = float(fg[j][i]) if fg and j < len(fg) and i < len(fg[j]) and isinstance(fg[j][i],(int,float)) else 0.0
                if b in ("convergent","subduction","collision","rift","divergent"): p += 0.20
                if h > 0.1: p += min(0.15, (h-0.1)*0.8)
                if a > 0: p += 0.05
                if prov in ("craton","shield","platform"): p += 0.08
                if ct == "continental": p += 0.03
                p += min(0.08, s*0.15 + max(0.0,f)*0.10)
                row.append(round(max(0.0, min(1.0, p)), 6))
            pot_grid.append(row)
        # keep scalar as mean for compat
        vals=[v for row in pot_grid for v in row]
        if vals: potential = round(sum(vals)/len(vals), 6)

    per_kind = {}
    for k in kinds:
        kk = str(k)
        bias = 0.10 if kk == "aetherium" else 0.0  # non-real allowed (Q5)
        per_kind[kk] = round(max(0.0, min(1.0, potential + bias - 0.03 * (sum(ord(c) for c in kk) % 3))), 6)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["resources.resource_potential"] = {"kind":"scalar","units":"1","data":potential,"proxy":True,"resource_kinds":[str(k) for k in kinds],"per_kind":per_kind}
    if pot_grid is not None:
        diag["resources.resource_potential_grid"] = {"kind":"scalar","units":"1","data":pot_grid,"proxy":True}
    diag["resources.resource_kind"] = {"kind":"label","units":"enum","data":kind,"proxy":True,"enum":[str(k) for k in kinds]+["other"]}
    diag["resources.deposit_class"] = {"kind":"label","units":"enum","data":deposit,"proxy":True}
    diag["resources.confidence"] = {"kind":"scalar","units":"1","data":confidence,"proxy":True}
    for kk,v in per_kind.items():
        diag[f"resources.potential.{kk}"] = {"kind":"scalar","units":"1","data":v,"proxy":True}


def init_state(ctx):
    _emit(ctx)

def step(ctx):
    _emit(ctx)
