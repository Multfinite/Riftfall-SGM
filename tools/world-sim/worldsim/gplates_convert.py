"""Offline converter to ``planet.plate-history/1`` (GPlates/GPML TODO adapter).

This is a thin, dependency-free adapter (no GPlates/pyGPlates/XSD/GML runtime).
It converts a minimal exported JSON representation into the repo's
``planet.plate-history/1`` resource (manifest + frame files).

Accepted input (--in):
  1) JSON file: {"frames":[{"t_s":0,"plates":[{"id","lon","lat",...}]}, ...]}
     (or {"snapshots": ...} / top-level list of frames)
  2) Directory containing frame JSON files (*.json) with the same frame shape;
     t_s is taken from frame.t_s else from filename digits.

Output (--out): resource directory with manifest.json and frames/*.json.
"""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Any

from .plate_history import SCHEMA_ID, UINT64_MAX, validate_frame, validate_manifest


def _read_json(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8"))


def _write_json(path: Path, data: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")


def _coerce_uint64(v: Any, where: str) -> int:
    if isinstance(v, bool) or not isinstance(v, int) or v < 0 or v > UINT64_MAX:
        raise ValueError(f"{where} must be uint64 seconds")
    return int(v)


def _normalize_plate(p: Any, where: str) -> dict[str, Any]:
    if not isinstance(p, dict):
        raise ValueError(f"{where} must be object")
    out = {
        "id": str(p.get("id") or p.get("plate_id") or p.get("name") or ""),
        "lon": float(p.get("lon", p.get("longitude", p.get("x", 0.0)))) ,
        "lat": float(p.get("lat", p.get("latitude", p.get("y", 0.0)))) ,
    }
    if not out["id"]:
        raise ValueError(f"{where}.id is required")
    if "boundary_type" in p and p["boundary_type"] is not None:
        out["boundary_type"] = str(p["boundary_type"])
    if "crust_type" in p and p["crust_type"] is not None:
        out["crust_type"] = str(p["crust_type"])
    return out


def _normalize_frame(obj: Any, *, fallback_t_s: int | None = None, where: str = "frame") -> dict[str, Any]:
    if not isinstance(obj, dict):
        raise ValueError(f"{where} must be object")
    t_s = obj.get("t_s", obj.get("time_s", obj.get("age_s", fallback_t_s)))
    if t_s is None:
        raise ValueError(f"{where}.t_s is required")
    t_s = _coerce_uint64(t_s, f"{where}.t_s")
    plates_raw = obj.get("plates", obj.get("plate_centroids", obj.get("features", [])))
    if not isinstance(plates_raw, list):
        raise ValueError(f"{where}.plates must be list")
    plates = [_normalize_plate(p, f"{where}.plates[{i}]") for i, p in enumerate(plates_raw)]
    # stable order for deterministic manifest/frame output
    plates.sort(key=lambda p: str(p["id"]))
    return {"t_s": t_s, "plates": plates}



# --- Minimal GPML text extraction (offline, no pyGPlates/XSD/GML runtime) ---
_GPML_TOKEN_RE = re.compile(r"\{[^}]+\}|[<>]|\"[^\"]*\"|\S+")

def _local_tag(name: str) -> str:
    return name.split("}", 1)[-1].split(":")[-1].strip().lower()

def _lonlat_from_gpml_text(text: str, name_hint: str = ""):
    """Best-effort extract (name, lon, lat) triples from GPML text.

    Handles common export shapes: <gml:Point><gml:pos>22.0 -25.0</gml:pos> and
    <Lat>22.0</Lat><Lon>-25.0</Lon>, optionally nearby `plate`/`FeatureId`/`name`.
    This is intentionally tolerant/offline; invalid coordinates are filtered.
    """
    low = text.lower()
    hits = []

    # <pos>lat lon</pos> (GML axis order: lat lon)
    for m in re.finditer(r"<[^>]*pos[^>]*>\s*([\-0-9\.eE+]+)\s+([\-0-9\.eE+]+)\s*</[^>]*pos[^>]*>", text, flags=re.I):
        try:
            lat, lon = float(m.group(1)), float(m.group(2))
        except Exception:
            continue
        if -90 <= lat <= 90 and -180 <= lon <= 180:
            hits.append((name_hint or "gpml-plate", lon, lat))

    # <Lat>..</Lat> ... <Lon>..</Lon> (any order) pairs by nearest distance
    lats = []
    lons = []
    for m in re.finditer(r"<[^>]*lat[^>]*>\s*([\-0-9\.eE+]+)\s*</[^>]*lat[^>]*>", text, flags=re.I):
        try: lats.append((m.start(), float(m.group(1))))
        except Exception: pass
    for m in re.finditer(r"<[^>]*lon[^>]*>\s*([\-0-9\.eE+]+)\s*</[^>]*lon[^>]*>", text, flags=re.I):
        try: lons.append((m.start(), float(m.group(1))))
        except Exception: pass
    if lats and lons:
        for pos, lat in lats:
            lon = min(lons, key=lambda t: abs(t[0] - pos))[1]
            if -90 <= lat <= 90 and -180 <= lon <= 180:
                hits.append((name_hint or "gpml-plate", lon, lat))

    return hits


def _frames_from_gpml_file(path: Path, *, fallback_t_s: int | None = None, name_hint: str = "") -> list[dict[str, Any]]:
    text = path.read_text(encoding="utf-8", errors="ignore")
    plates_hits = _lonlat_from_gpml_text(text, name_hint=name_hint)
    if not plates_hits:
        # fall back to JSON-ish shape inside the same file
        try:
            obj = json.loads(text)
        except Exception as exc:
            raise ValueError(f"no GPML coordinates found in {path}") from exc
        return [_normalize_frame(obj, fallback_t_s=fallback_t_s, where=f"{path.name}")]
    uniq: dict[tuple[float, float], int] = {}
    plates: list[dict[str, Any]] = []
    for _name, lon, lat in plates_hits:
        key = (round(float(lon), 6), round(float(lat), 6))
        if key in uniq:
            continue
        uniq[key] = len(plates)
        plates.append({"id": name_hint or f"gpml-plate-{len(plates)+1}", "lon": float(lon), "lat": float(lat)})
    if fallback_t_s is None:
        m = re.search(r"(?:t_s|time|age)[^0-9]*([0-9]+)", text, flags=re.I)
        fallback_t_s = int(m.group(1)) if m else 0
    return [{"t_s": int(fallback_t_s), "plates": plates}]


def _frames_from_input(path: Path) -> list[dict[str, Any]]:
    if path.is_dir():
        files = sorted(path.glob("*.json")) + sorted(path.glob("*.gpml")) + sorted(path.glob("*.xml"))
        if not files:
            raise ValueError(f"no *.json/*.gpml/*.xml frame files in {path}")
        frames = []
        for fp in files:
            m = re.search(r"(\d+)", fp.stem)
            fallback = int(m.group(1)) if m else None
            if fp.suffix.lower() in (".gpml", ".xml"):
                frames.extend(_frames_from_gpml_file(fp, fallback_t_s=fallback))
                continue
            obj = _read_json(fp)
            # allow either frame object or manifest-like container
            if isinstance(obj, dict) and isinstance(obj.get("frames"), list):
                for i, fr in enumerate(obj["frames"]):
                    frames.append(_normalize_frame(fr, where=f"{fp.name}:frames[{i}]"))
            else:
                frames.append(_normalize_frame(obj, fallback_t_s=fallback, where=fp.name))
        frames.sort(key=lambda f: (int(f["t_s"]), json.dumps(f, sort_keys=True)))
        return frames

    if path.suffix.lower() in (".gpml", ".xml"):
        m = re.search(r"(\d+)", path.stem)
        fallback = int(m.group(1)) if m else None
        return _frames_from_gpml_file(path, fallback_t_s=fallback)

    obj = _read_json(path)
    if isinstance(obj, list):
        frames_raw = obj
    elif isinstance(obj, dict):
        frames_raw = obj.get("frames", obj.get("snapshots", obj.get("items")))
        if frames_raw is None and "plates" in obj:
            frames_raw = [obj]
    else:
        frames_raw = None
    if not isinstance(frames_raw, list) or not frames_raw:
        raise ValueError("input must contain a non-empty frames/snapshots list or a frame object")
    frames = [_normalize_frame(fr, where=f"frames[{i}]") for i, fr in enumerate(frames_raw)]
    frames.sort(key=lambda f: (int(f["t_s"]), json.dumps(f, sort_keys=True)))
    return frames


def convert_to_resource(input_path: str | Path, out_dir: str | Path, *, mode: str = "linear", resource_id: str | None = None) -> dict[str, Any]:
    inp = Path(input_path)
    out = Path(out_dir)
    frames = _frames_from_input(inp)
    # validate frames (contract)
    norm_frames = [validate_frame(_normalize_frame(fr, where=f"frames[{i}]"), expected_t_s=int(fr["t_s"])) for i, fr in enumerate(frames)]

    # single snapshot => static (Q7)
    effective_mode = "static" if len(norm_frames) == 1 else mode
    manifest = {
        "schema": SCHEMA_ID,
        "id": resource_id or inp.stem,
        "grid": "latlon",
        "time_unit": "s",
        "mode": effective_mode,
        "frames": [],
    }
    frames_dir = out / "frames"
    for i, fr in enumerate(norm_frames):
        name = f"frame_{int(fr['t_s']):020d}.json" if len(norm_frames) > 1 else f"frame_{int(fr['t_s']):020d}.json"
        rel = f"frames/{name}"
        _write_json(out / rel, {"t_s": int(fr["t_s"]), "plates": fr["plates"]})
        manifest["frames"].append({"t_s": int(fr["t_s"]), "file": rel})
    validate_manifest(manifest)
    _write_json(out / "manifest.json", manifest)
    return {
        "status": "ok",
        "schema": SCHEMA_ID,
        "input": str(inp),
        "out": str(out),
        "mode": effective_mode,
        "frameCount": len(norm_frames),
        "manifest": str(out / "manifest.json"),
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Convert minimal GPlates-export JSON to planet.plate-history/1 resource")
    ap.add_argument("--in", dest="inp", required=True, help="Input JSON file or directory of frame JSON files")
    ap.add_argument("--out", required=True, help="Output resource directory")
    ap.add_argument("--mode", choices=["linear", "static"], default="linear")
    ap.add_argument("--id", default=None, help="Resource id")
    args = ap.parse_args(argv)
    report = convert_to_resource(args.inp, args.out, mode=args.mode, resource_id=args.id)
    print(json.dumps(report, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
