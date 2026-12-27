#!/usr/bin/env python3
"""Compare planet generator run metrics against a baseline snapshot.

Usage:
  python tools/compare_gen_report.py <out_dir> [--baseline FILE] [--update]

<out_dir> contains report.json and run-manifest.json written by riftfall_sgm_gen.
Default baseline: tests/data/planetgen/stress-large.baseline.json
With --update the baseline is (re)written from <out_dir>.
Exit code 0: metrics equal to baseline; 1: differences found.
Stdlib only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

DEFAULT_BASELINE = pathlib.Path(__file__).resolve().parent.parent / "tests" / "data" / "planetgen" / "stress-large.baseline.json"

PARAM_KEYS = (
    "grid",
    "plates",
    "platePoints",
    "plateAreaSpread",
    "plateRadius",
    "landFraction",
    "bandStepM",
)


def _load(path: pathlib.Path):
    with path.open("r", encoding="utf-8") as fh:
        return json.load(fh)


def _subset(d, keys):
    if not isinstance(d, dict):
        return d
    return {k: d.get(k) for k in keys if k in d}


def extract_metrics(out_dir: pathlib.Path) -> dict:
    report = _load(out_dir / "report.json")
    manifest = _load(out_dir / "run-manifest.json")

    fields = sorted(
        (f.get("fieldId"), f.get("file"), f.get("sha256"))
        for f in report.get("fields", []) or []
    )
    fields_text = "\n".join(f"{a}:{b}:{c}" for a, b, c in fields)
    fields_digest = "sha256:" + hashlib.sha256(fields_text.encode("utf-8")).hexdigest()

    params = report.get("params", {}) or {}
    test_params = {
        "grid": params.get("grid"),
        "plates": params.get("plates"),
        "platePoints": params.get("platePoints"),
        "plateAreaSpread": params.get("plateAreaSpread"),
        "platesShape": _subset(
            params.get("platesShape", {}),
            ("radiusDeg", "radiusWeight", "grid"),
        ),
        "landFraction": params.get("landFraction"),
        "bandStepM": params.get("bandStepM"),
    }

    relief = report.get("relief", {}) or {}
    water = report.get("water", {}) or {}
    hill = report.get("hillshadeVector", {}) or {}
    vel = report.get("velocityField", {}) or {}
    clim = report.get("climateVector", {}) or {}
    overlays = report.get("overlays", {}) or {}
    polygons = [
        {k: p.get(k) for k in ("variable", "features", "bytes", "engine")}
        for p in (report.get("climatePolygons", []) or [])
    ]

    return {
        "schema": "planet.baseline/1",
        "seed": report.get("seed"),
        "rng": report.get("rng"),
        "inputsDigest": manifest.get("inputsDigest"),
        "testParams": test_params,
        "plateCount": report.get("plateCount"),
        "plateAreaSpread": report.get("plateAreaSpread"),
        "platePoints": report.get("platePoints"),
        "areaFraction": report.get("areaFraction"),
        "landFraction": report.get("landFraction"),
        "plateGeometry": report.get("plateGeometry"),
        "tracedPlates": report.get("tracedPlates"),
        "relief": _subset(
            relief,
            ("bands", "rects", "polygons", "bandGeometry", "fieldMinM", "fieldMaxM"),
        ),
        "water": _subset(
            water, ("lakes", "lakesTotal", "rivers", "largestLakeCells")
        ),
        "hillshadeVector": _subset(hill, ("levels", "bytes")),
        "velocityField": {
            "points": vel.get("points"),
            "maxSpeedMS": vel.get("maxSpeedMS"),
        },
        "climateVector": _subset(
            clim, ("pipeline", "version", "nDomains", "nEdges", "projection")
        ),
        "climatePolygons": polygons,
        "overlays": {"layers": overlays.get("layers")},
        "fieldsCount": len(fields),
        "fieldsDigest": fields_digest,
        "budget": _subset(report.get("budgets", {}) or {}, ("schema", "status")),
        "state": _subset(report.get("state", {}) or {}, ("schema", "t")),
    }


def diff(a, b, path=""):
    out = []
    if type(a) is not type(b):
        out.append((path or "$", a, b))
        return out
    if isinstance(a, dict):
        for k in sorted(set(a) | set(b)):
            p = f"{path}.{k}" if path else k
            if k not in a:
                out.append((p, "<missing>", b[k]))
            elif k not in b:
                out.append((p, a[k], "<missing>"))
            else:
                out.extend(diff(a[k], b[k], p))
        return out
    if isinstance(a, list):
        if len(a) != len(b):
            out.append((path + ".length", len(a), len(b)))
        for i, (x, y) in enumerate(zip(a, b)):
            out.extend(diff(x, y, f"{path}[{i}]"))
        return out
    if a != b:
        out.append((path or "$", a, b))
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out_dir", type=pathlib.Path)
    ap.add_argument("--baseline", type=pathlib.Path, default=DEFAULT_BASELINE)
    ap.add_argument("--update", action="store_true")
    args = ap.parse_args(argv)

    metrics = extract_metrics(args.out_dir)
    if args.update:
        args.baseline.parent.mkdir(parents=True, exist_ok=True)
        with args.baseline.open("w", encoding="utf-8", newline="\n") as fh:
            json.dump(metrics, fh, ensure_ascii=False, indent=2, sort_keys=True)
            fh.write("\n")
        print(f"baseline updated: {args.baseline}")
        return 0

    if not args.baseline.exists():
        print(f"baseline missing: {args.baseline} (use --update to create)", file=sys.stderr)
        return 2
    baseline = _load(args.baseline)
    changes = diff(baseline, metrics)
    if not changes:
        print(f"OK: {args.out_dir} matches {args.baseline}")
        return 0
    print(f"DIFF: {len(changes)} metric(s) changed vs {args.baseline}")
    for path, old, new in changes:
        print(f"  {path}: {old!r} -> {new!r}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
