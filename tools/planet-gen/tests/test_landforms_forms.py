"""P1 landform forms smoke/regression tests (W-LF5).

Covers each new form: hills, mountain_range, depression_basin, abyssal_hills,
mid_ocean_ridge, trench, rift, shelf.
Checks: manifest id/reads/writes, apply mutates height field, determinism,
no-NaN, activation guard, and no tectonic inputs.
"""
from __future__ import annotations

import copy
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.landforms import LandformContext, apply_landforms, load_landforms
from planetgen.landforms.forms import (
    abyssal_hills,
    depression_basin,
    hills,
    mid_ocean_ridge,
    mountain_range,
    rift,
    shelf,
    trench,
)

FAILURES = 0

NEW_FORMS = [
    hills,
    mountain_range,
    depression_basin,
    abyssal_hills,
    mid_ocean_ridge,
    trench,
    rift,
    shelf,
]


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def _flat(ny: int, nx: int, v: float) -> list[list[float]]:
    return [[float(v) for _ in range(nx + 1)] for _ in range(ny + 1)]


def _stats(field):
    vals = [v for row in field for v in row]
    return min(vals), max(vals), sum(vals) / len(vals)


def _run_form(module, field, *, nx=36, ny=18, params=None):
    ctx = LandformContext(
        field=copy.deepcopy(field), nx=nx, ny=ny, width=360.0, height=180.0,
        params=dict(params or module.PARAMETERS),
    )
    module.apply(ctx)
    return ctx.field


def main() -> int:
    # Registry contains all new forms
    names = [lf.name for lf in load_landforms(None)]
    for mod in NEW_FORMS:
        check(f"W-LF5 registry has {mod.NAME}", mod.NAME in names, str(names))

    # Manifest/contract per form
    by_name = {lf.name: lf for lf in load_landforms(None)}
    for mod in NEW_FORMS:
        lf = by_name[mod.NAME]
        check(f"W-LF5 {mod.NAME} id", lf.id == f"lithosphere.relief.{mod.NAME}", lf.id)
        check(f"W-LF5 {mod.NAME} reads", tuple(lf.reads) == ("relief.height",), str(lf.reads))
        check(f"W-LF5 {mod.NAME} writes", tuple(lf.writes) == ("relief.height",), str(lf.writes))
        check(f"W-LF5 {mod.NAME} has apply", callable(getattr(mod, "apply", None)))
        check(f"W-LF5 {mod.NAME} has activate", callable(getattr(mod, "activate", None)))

    # hills: raises some land points
    base = _flat(18, 36, 200.0)
    out = _run_form(hills, base)
    lo0, hi0, _ = _stats(base)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 hills modifies field", out != base)
    check("W-LF5 hills raises some heights", hi1 > hi0, f"{hi0} -> {hi1}")
    check("W-LF5 hills no NaN", all(v == v for row in out for v in row))

    # mountain_range: creates high ridge on land
    out = _run_form(mountain_range, base)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 mountain_range modifies field", out != base)
    check("W-LF5 mountain_range raises heights", hi1 > 1000.0, str(hi1))
    check("W-LF5 mountain_range no NaN", all(v == v for row in out for v in row))

    # depression_basin: lowers some points
    base_land = _flat(18, 36, 500.0)
    out = _run_form(depression_basin, base_land)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 depression_basin modifies field", out != base_land)
    check("W-LF5 depression_basin lowers terrain", lo1 < 500.0, str(lo1))
    check("W-LF5 depression_basin no NaN", all(v == v for row in out for v in row))

    # abyssal_hills: modifies deep ocean floor
    ocean = _flat(18, 36, -4000.0)
    out = _run_form(abyssal_hills, ocean)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 abyssal_hills modifies ocean", out != ocean)
    check("W-LF5 abyssal_hills keeps deep ocean range", lo1 < -3000.0 and hi1 < -2000.0, f"{lo1}..{hi1}")
    check("W-LF5 abyssal_hills no NaN", all(v == v for row in out for v in row))

    # mid_ocean_ridge: raises ocean floor locally
    out = _run_form(mid_ocean_ridge, ocean)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 mid_ocean_ridge modifies ocean", out != ocean)
    check("W-LF5 mid_ocean_ridge raises some ocean", hi1 > -4000.0, str(hi1))
    check("W-LF5 mid_ocean_ridge no NaN", all(v == v for row in out for v in row))

    # trench: deepens ocean locally
    out = _run_form(trench, ocean)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 trench modifies ocean", out != ocean)
    check("W-LF5 trench deepens", lo1 < -4000.0, str(lo1))
    check("W-LF5 trench no NaN", all(v == v for row in out for v in row))

    # rift: creates depression (and optional shoulders)
    mixed = _flat(18, 36, 100.0)
    out = _run_form(rift, mixed)
    lo1, hi1, _ = _stats(out)
    check("W-LF5 rift modifies field", out != mixed)
    check("W-LF5 rift creates low values", lo1 < 100.0, str(lo1))
    check("W-LF5 rift no NaN", all(v == v for row in out for v in row))

    # shelf: pulls near-coast ocean toward shelf depth
    coast = _flat(18, 36, -800.0)
    # add land band
    for j in range(7, 12):
        for i in range(len(coast[j])):
            coast[j][i] = 300.0
    out = _run_form(shelf, coast)
    # near coast ocean cells should become shallower (closer to -120)
    changed = 0
    for j in range(19):
        for i in range(37):
            if coast[j][i] < 0 and out[j][i] != coast[j][i]:
                changed += 1
    check(f"W-LF5 shelf modifies near-coast ocean (changed={changed})", changed > 0, f"changed={changed}")
    # find a cell that was ocean near land and became shallower
    shallower = any(out[j][i] > coast[j][i] for j in range(19) for i in range(37) if -1500 <= coast[j][i] <= 0)
    check("W-LF5 shelf makes some ocean shallower", shallower)
    check("W-LF5 shelf no NaN", all(v == v for row in out for v in row))

    # Determinism per form (same input/params => same output)
    for mod in NEW_FORMS:
        base = ocean if mod.NAME in ("abyssal_hills", "mid_ocean_ridge", "trench") else _flat(18, 36, 300.0)
        a = _run_form(mod, base)
        b = _run_form(mod, base)
        check(f"W-LF5 {mod.NAME} deterministic", a == b)

    # No-tectonics smoke: signatures/source contain no plate/subduction/spreading engine hooks
    # (geometric only). We assert module has no forbidden imports/names.
    # Strip module docstring to avoid false positives on "no tectonic..." disclaimers.
    forbidden = ("plate_velocity", "subduction", "spreading_rate", "lithosphere",
                 "plate", "tecton", "subduct", "spread", "seism")
    for mod in NEW_FORMS:
        src = Path(mod.__file__).read_text(encoding="utf-8").lower()
        code = src
        if code.lstrip().startswith('"""'):
            rest = code.lstrip()[3:]
            end = rest.find('"""')
            if end != -1:
                code = rest[end + 3:]
        bad = [tok for tok in forbidden if tok in code]
        check(f"W-LF5 {mod.NAME} no tectonic engine tokens", not bad, str(bad))

    # Provenance via apply_landforms works for a selected form
    ctx = LandformContext(field=_flat(18, 36, -4000.0), nx=36, ny=18, width=360.0, height=180.0)
    lfs = [lf for lf in load_landforms(None, overrides={"trench": {"enabled": True}})
           if lf.name == "trench"]
    prov = apply_landforms(lfs, ctx)
    check("W-LF5 trench provenance applied", len(prov) == 1 and prov[0]["status"] == "applied", str(prov))

    # ------------------------------------------------------------------
    # W-LF6 / T-LF-07: ridge (watershed/ridge-line) + canyon (erosion proxy)
    # ------------------------------------------------------------------
    from planetgen.landforms.forms import canyon, ridge

    for mod in (ridge, canyon):
        check(f"W-LF6 registry has {mod.NAME}", mod.NAME in names, str(names))
        lf = by_name[mod.NAME]
        check(f"W-LF6 {mod.NAME} id", lf.id == f"lithosphere.relief.{mod.NAME}", lf.id)
        check(f"W-LF6 {mod.NAME} reads", tuple(lf.reads) == ("relief.height",), str(lf.reads))
        check(f"W-LF6 {mod.NAME} writes", tuple(lf.writes) == ("relief.height",), str(lf.writes))
        check(f"W-LF6 {mod.NAME} has apply", callable(getattr(mod, "apply", None)))
        check(f"W-LF6 {mod.NAME} has activate", callable(getattr(mod, "activate", None)))

    # ridge: raises some land points (local watershed/ridge-line)
    base = _flat(18, 36, 300.0)
    out = _run_form(ridge, base)
    lo0, hi0, _ = _stats(base)
    lo1, hi1, _ = _stats(out)
    check("T-LF-07 ridge modifies field", out != base)
    check("T-LF-07 ridge raises heights", hi1 > hi0, f"{hi0} -> {hi1}")
    check("T-LF-07 ridge no NaN", all(v == v for row in out for v in row))
    # ridge should not create deep depressions on flat upland
    check("T-LF-07 ridge does not excavate terrain", lo1 >= lo0 - 1e-6, f"{lo0} -> {lo1}")

    # canyon: lowers some land points along flow direction (erosion proxy)
    base = _flat(18, 36, 800.0)
    # add a gentle slope so downhill direction is meaningful
    for j in range(len(base)):
        for i in range(len(base[j])):
            base[j][i] = 800.0 - j * 10.0 + i * 2.0
    out = _run_form(canyon, base)
    lo0, hi0, _ = _stats(base)
    lo1, hi1, _ = _stats(out)
    check("T-LF-07 canyon modifies field", out != base)
    check("T-LF-07 canyon lowers terrain", lo1 < lo0, f"{lo0} -> {lo1}")
    check("T-LF-07 canyon no NaN", all(v == v for row in out for v in row))
    # canyon is an incision (erosion proxy) - should not raise terrain above original max
    check("T-LF-07 canyon does not raise above original max", hi1 <= hi0 + 1e-6, f"{hi0} -> {hi1}")

    # determinism
    for mod in (ridge, canyon):
        base = _flat(18, 36, 500.0)
        for j in range(len(base)):
            for i in range(len(base[j])):
                base[j][i] = 500.0 - j * 5.0 + i
        a = _run_form(mod, base)
        b = _run_form(mod, base)
        check(f"T-LF-07 {mod.NAME} deterministic", a == b)

    # no tectonics / no hydrological simulation tokens in code (geometric only)
    forbidden = ("plate_velocity", "subduction", "spreading_rate", "lithosphere",
                 "tecton", "subduct", "spread", "seism", "hydrology", "watershed_sim",
                 "river_sim", "flow_accum", "drainage_basin_sim")
    for mod in (ridge, canyon):
        src = Path(mod.__file__).read_text(encoding="utf-8").lower()
        code = src
        if code.lstrip().startswith(chr(34)*3):
            rest = code.lstrip()[3:]
            end = rest.find(chr(34)*3)
            if end != -1:
                code = rest[end + 3:]
        bad = [tok for tok in forbidden if tok in code]
        check(f"T-LF-07 {mod.NAME} no tectonic/hydro-sim tokens", not bad, str(bad))
        # must use common utils
        check(f"T-LF-07 {mod.NAME} uses base utils", "from .base import" in src and "collapse_poles" in src, "missing base utils import")

    # provenance via apply_landforms
    for name in ("ridge", "canyon"):
        ctx = LandformContext(field=_flat(18, 36, 600.0), nx=36, ny=18, width=360.0, height=180.0)
        # slope for canyon activation context
        for j in range(len(ctx.field)):
            for i in range(len(ctx.field[j])):
                ctx.field[j][i] = 600.0 - j * 5.0 + i
        lfs = [lf for lf in load_landforms(None, overrides={name: {"enabled": True}})
               if lf.name == name]
        prov = apply_landforms(lfs, ctx)
        check(f"T-LF-07 {name} provenance applied", len(prov) == 1 and prov[0]["status"] == "applied", str(prov))

    # activation guards
    flat_low = _flat(18, 36, -5000.0)
    ctx = LandformContext(field=copy.deepcopy(flat_low), nx=36, ny=18, width=360.0, height=180.0,
                          params=dict(ridge.PARAMETERS))
    check("T-LF-07 ridge activates false on deep ocean", not ridge.activate(ctx))
    ctx = LandformContext(field=_flat(18, 36, -100.0), nx=36, ny=18, width=360.0, height=180.0,
                          params=dict(canyon.PARAMETERS))
    check("T-LF-07 canyon activates false below min_height", not canyon.activate(ctx))

    # ------------------------------------------------------------------
    # W-LF7 / T-LF-09: impact_crater (bowl+rim proxy) + dune_field (aeolian micro-relief proxy)
    # ------------------------------------------------------------------
    from planetgen.landforms.forms import dune_field, impact_crater

    for mod in (impact_crater, dune_field):
        check(f"W-LF7 registry has {mod.NAME}", mod.NAME in names, str(names))
        lf = by_name[mod.NAME]
        check(f"W-LF7 {mod.NAME} id", lf.id == f"lithosphere.relief.{mod.NAME}", lf.id)
        check(f"W-LF7 {mod.NAME} reads", tuple(lf.reads) == ("relief.height",), str(lf.reads))
        check(f"W-LF7 {mod.NAME} writes", tuple(lf.writes) == ("relief.height",), str(lf.writes))
        check(f"W-LF7 {mod.NAME} has apply", callable(getattr(mod, "apply", None)))
        check(f"W-LF7 {mod.NAME} has activate", callable(getattr(mod, "activate", None)))

    # impact_crater: lowers center and raises rim (bowl+rim proxy)
    base = _flat(18, 36, 200.0)
    crater_params = dict(impact_crater.PARAMETERS)
    crater_params.update({"count": 1, "radius_deg": 8.0, "depth_m": 900.0, "rim_height_m": 250.0})
    out = _run_form(impact_crater, base, params=crater_params)
    lo0, hi0, _ = _stats(base)
    lo1, hi1, _ = _stats(out)
    check("T-LF-09 impact_crater modifies field", out != base)
    check("T-LF-09 impact_crater creates depression", lo1 < lo0, f"{lo0} -> {lo1}")
    check("T-LF-09 impact_crater creates rim uplift", hi1 > hi0, f"{hi0} -> {hi1}")
    check("T-LF-09 impact_crater no NaN", all(v == v for row in out for v in row))

    # dune_field: creates micro-relief (both ridges and troughs) on eligible terrain
    base = _flat(18, 36, 100.0)
    out = _run_form(dune_field, base)
    lo0, hi0, _ = _stats(base)
    lo1, hi1, mean1 = _stats(out)
    changed = sum(1 for j in range(len(base)) for i in range(len(base[j])) if out[j][i] != base[j][i])
    check("T-LF-09 dune_field modifies field", out != base)
    check(f"T-LF-09 dune_field changes many cells (changed={changed})", changed > 20, f"changed={changed}")
    check("T-LF-09 dune_field creates ridges", hi1 > hi0, f"{hi0} -> {hi1}")
    check("T-LF-09 dune_field creates troughs", lo1 < lo0, f"{lo0} -> {lo1}")
    check("T-LF-09 dune_field mean stays near base (micro-relief)", abs(mean1 - 100.0) < 30.0, f"mean={mean1}")
    check("T-LF-09 dune_field no NaN", all(v == v for row in out for v in row))

    # determinism
    for mod in (impact_crater, dune_field):
        base = _flat(18, 36, 300.0)
        a = _run_form(mod, base)
        b = _run_form(mod, base)
        check(f"T-LF-09 {mod.NAME} deterministic", a == b)

    # no tectonics / no impact-sim / no wind-sim tokens in code (geometric only)
    forbidden = ("plate_velocity", "subduction", "spreading_rate", "lithosphere",
                 "tecton", "subduct", "spread", "seism", "impact_physics",
                 "bolide", "ejecta_sim", "wind_sim", "atmos_sim", "fluid_sim")
    for mod in (impact_crater, dune_field):
        src = Path(mod.__file__).read_text(encoding="utf-8").lower()
        code = src
        if code.lstrip().startswith(chr(34)*3):
            rest = code.lstrip()[3:]
            end = rest.find(chr(34)*3)
            if end != -1:
                code = rest[end + 3:]
        bad = [tok for tok in forbidden if tok in code]
        check(f"T-LF-09 {mod.NAME} no tectonic/impact-sim/wind-sim tokens", not bad, str(bad))
        # must use common utils
        check(f"T-LF-09 {mod.NAME} uses base utils", "from .base import" in src and "collapse_poles" in src, "missing base utils import")

    # provenance via apply_landforms
    for name in ("impact_crater", "dune_field"):
        ctx = LandformContext(field=_flat(18, 36, 200.0), nx=36, ny=18, width=360.0, height=180.0)
        lfs = [lf for lf in load_landforms(None, overrides={name: {"enabled": True}})
               if lf.name == name]
        prov = apply_landforms(lfs, ctx)
        check(f"T-LF-09 {name} provenance applied", len(prov) == 1 and prov[0]["status"] == "applied", str(prov))

    # activation guards
    ctx = LandformContext(field=_flat(18, 36, 200.0), nx=36, ny=18, width=360.0, height=180.0,
                          params={**impact_crater.PARAMETERS, "count": 0})
    check("T-LF-09 impact_crater activates false on count=0", not impact_crater.activate(ctx))
    ctx = LandformContext(field=_flat(18, 36, 200.0), nx=36, ny=18, width=360.0, height=180.0,
                          params={**dune_field.PARAMETERS, "count": 0})
    check("T-LF-09 dune_field activates false on count=0", not dune_field.activate(ctx))

    # ------------------------------------------------------------------
    # LF-TD/D: mountain_range is land-only (no ocean fallback).
    # ------------------------------------------------------------------
    ocean_field = _flat(18, 36, -4000.0)
    ctx_ocean = LandformContext(field=copy.deepcopy(ocean_field), nx=36, ny=18,
                                 width=360.0, height=180.0,
                                 params=dict(mountain_range.PARAMETERS))
    check("LF-TD/D mountain_range activates False on all-ocean field",
          not mountain_range.activate(ctx_ocean))
    mountain_range.apply(ctx_ocean)
    check("LF-TD/D mountain_range does not change all-ocean field",
          ctx_ocean.field == ocean_field)

    # ------------------------------------------------------------------
    # LF-TD/B: pole-row invariant after apply (collapse_poles).
    # ------------------------------------------------------------------
    def _nonconst_poles_field(ny=18, nx=36, base=500.0):
        field = [[float(base) for _ in range(nx + 1)] for _ in range(ny + 1)]
        for i in range(nx + 1):
            field[0][i] = base + (i % 5) * 10.0
            field[ny][i] = base - (i % 7) * 8.0
        # gentle slope for canyon/ridge activation
        for j in range(ny + 1):
            for i in range(nx + 1):
                field[j][i] += -j * 3.0 + i * 0.5
        return field

    for mod, params in (
        (ridge, None),
        (canyon, None),
        (impact_crater, {"count": 1, "radius_deg": 8.0}),
        (dune_field, None),
    ):
        base_field = _nonconst_poles_field()
        ctx = LandformContext(
            field=copy.deepcopy(base_field), nx=36, ny=18, width=360.0, height=180.0,
            params=dict(params or mod.PARAMETERS),
        )
        mod.apply(ctx)
        pole0 = ctx.field[0]
        polen = ctx.field[18]
        check(f"LF-TD/B {mod.NAME} pole row 0 constant", len(set(round(v, 6) for v in pole0)) == 1,
              str(pole0[:5]))
        check(f"LF-TD/B {mod.NAME} pole row N constant", len(set(round(v, 6) for v in polen)) == 1,
              str(polen[:5]))

    print(f"\nW-LF5 result: {'ALL OK' if FAILURES == 0 else f'{FAILURES} FAILURE(S)'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
