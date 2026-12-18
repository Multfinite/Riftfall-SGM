#!/usr/bin/env python3
"""T-LF-01..04,08: landform system (registry/adapter/context/schema) + legacy compat."""

from __future__ import annotations

import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.landforms import (
    LandformContext,
    apply_landforms,
    default_manifest,
    from_legacy_relief_plugin,
    load_landforms,
    parse_overrides,
)
from planetgen.landforms.forms import plateau as plateau_form
from planetgen.landforms.forms import volcano as volcano_form

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def _flat(nx, ny, v):
    return [[v] * (nx + 1) for _ in range(ny + 1)]


def main() -> int:
    # T-LF-01: builtins load with manifest id + reads/writes relief.height
    landforms = load_landforms(None, include_builtin=True)
    names = [lf.name for lf in landforms]
    expected_builtin = {
        "abyssal_hills", "canyon", "depression_basin", "dune_field", "hills",
        "impact_crater", "mid_ocean_ridge", "mountain_range", "plateau", "ridge",
        "rift", "shelf", "trench", "volcano",
    }
    check("T-LF-01 builtins present", expected_builtin <= set(names), str(names))
    by_name = {lf.name: lf for lf in landforms}
    for name in sorted(expected_builtin):
        lf = by_name[name]
        check(f"T-LF-01 {name} manifest id", lf.manifest.id == f"lithosphere.relief.{name}", lf.manifest.id)
        check(f"T-LF-01 {name} reads", tuple(lf.reads) == ("relief.height",), str(lf.reads))
        check(f"T-LF-01 {name} writes", tuple(lf.writes) == ("relief.height",), str(lf.writes))

    # T-LF-02: adapter wraps legacy module/object, preserves apply; provenance
    legacy_obj = type("Legacy", (), {})()
    legacy_obj.NAME = "dummy"
    legacy_obj.PARAMETERS = {"delta": 5.0}
    legacy_obj.activate = lambda ctx: True
    def _apply(ctx):
        ctx.field[0][0] += ctx.params.get("delta", 0)
    legacy_obj.apply = _apply
    adapted = from_legacy_relief_plugin(legacy_obj, source="test:dummy")
    check("T-LF-02 adapter manifest", adapted.id == "lithosphere.relief.dummy", adapted.id)
    ctx = LandformContext(field=_flat(2, 2, 0.0), nx=2, ny=2, width=360.0, height=180.0, params={"delta": 5.0})
    prov = apply_landforms([adapted], ctx)
    check("T-LF-02 applied", prov and prov[0]["status"] == "applied" and ctx.field[0][0] == 5.0,
          str(prov) + f" v={ctx.field[0][0]}")
    check("T-LF-02 provenance fields", prov[0]["id"] == "lithosphere.relief.dummy" and prov[0]["writes"] == ["relief.height"],
          str(prov[0]))

    # T-LF-03: context lat/lon + apply_landforms returns provenance
    ctx2 = LandformContext(field=_flat(4, 2, 100.0), nx=4, ny=2, width=360.0, height=180.0)
    lats = ctx2.latitudes()
    lons = ctx2.longitudes()
    check("T-LF-03 context lats", len(lats) == 3 and lats[0] == 90.0 and lats[-1] == -90.0, str(lats))
    check("T-LF-03 context lons", len(lons) == 5 and lons[0] == -180.0 and lons[-1] == 180.0, str(lons))
    prov2 = apply_landforms(load_landforms(None, include_builtin=True), ctx2)
    check("T-LF-03 provenance records", len(prov2) >= 2 and all("status" in r for r in prov2), str(len(prov2)))

    # T-LF-04: legacy plugins/*.py delegate to canonical forms
    root = Path(__file__).resolve().parents[1]
    plugins_dir = root / "plugins"
    # import legacy modules
    import importlib.util
    for name in ("plateau", "volcano"):
        spec = importlib.util.spec_from_file_location(f"legacy_{name}", plugins_dir / f"{name}.py")
        mod = importlib.util.module_from_spec(spec)
        assert spec and spec.loader
        spec.loader.exec_module(mod)
        canon = plateau_form if name == "plateau" else volcano_form
        check(f"T-LF-04 {name} NAME", getattr(mod, "NAME") == canon.NAME, str(getattr(mod, "NAME", None)))
        check(f"T-LF-04 {name} PARAMETERS", getattr(mod, "PARAMETERS") == canon.PARAMETERS, "params differ")
        check(f"T-LF-04 {name} apply callable", callable(getattr(mod, "apply", None)))
        # delegation: functions should be same object or behave same; allow same object
        same = getattr(mod, "apply") is canon.apply
        check(f"T-LF-04 {name} delegates apply", same, f"same={same}")

    # T-LF-08: schema/default manifest + overrides plumbing
    m = default_manifest("x", {"a": 1})
    check("T-LF-08 manifest id", m.id == "lithosphere.relief.x", m.id)
    check("T-LF-08 manifest reads/writes", m.reads == ("relief.height",) and m.writes == ("relief.height",), str((m.reads, m.writes)))
    overrides = parse_overrides(["plugin.volcano.count=3", "plugin.volcano.height_m=1000"])
    tuned = load_landforms(None, overrides=overrides, include_builtin=True)
    volcano = next(lf for lf in tuned if lf.name == "volcano")
    check("T-LF-08 override applied", volcano.parameters["count"] == 3 and volcano.parameters["height_m"] == 1000,
          str(volcano.parameters))

    # LF-F1W1: falsy `plugin_dir` (None/"") must not load external plugins
    # ("" is not Path("")/CWD); a real directory still loads them.
    with tempfile.TemporaryDirectory() as tmp:
        rogue = Path(tmp) / "rogue.py"
        rogue.write_text(
            "NAME = 'rogue'\n"
            "PARAMETERS = {}\n"
            "def activate(ctx):\n"
            "    return True\n"
            "def apply(ctx):\n"
            "    pass\n"
        )
        cwd = os.getcwd()
        os.chdir(tmp)
        try:
            expected_builtin = {
                "abyssal_hills", "canyon", "depression_basin", "dune_field", "hills",
                "impact_crater", "mid_ocean_ridge", "mountain_range", "plateau", "ridge",
                "rift", "shelf", "trench", "volcano",
            }
            for falsy in (None, ""):
                names = [lf.name for lf in load_landforms(falsy)]
                check(f"LF-F1W1 falsy dir {falsy!r} -> builtins only",
                      set(names) == expected_builtin, str(names))
            names = [lf.name for lf in load_landforms(None, include_builtin=False)]
            check("LF-F1W1 include_builtin=False -> no builtins",
                  names == [], str(names))
            names = [lf.name for lf in load_landforms(str(tmp))]
            check("LF-F1W1 real dir loads external plugin",
                  set(names) == expected_builtin | {"rogue"}, str(names))

            # regression: field._run_plugins with plugin_dir="" (falsy).
            from planetgen import field as planetgen_field

            class _Params:
                plugin_dir = ""
                plugin_overrides = []

            grid = [[0.0, 5.0], [5.0, 0.0]]
            applied = planetgen_field._run_plugins(grid, 1, 1, 360.0,
                                                   180.0, _Params(), {})
            check("LF-F1W1 field._run_plugins falsy plugin_dir -> builtins only",
                  set(applied) <= expected_builtin and "rogue" not in set(applied) and {"plateau", "volcano"} <= set(applied), str(applied))
        finally:
            os.chdir(cwd)

    print(f"\nИтого: {'все хорошо' if FAILURES == 0 else f'провалено {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
