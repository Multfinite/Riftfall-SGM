#!/usr/bin/env python3
"""Проверки итоговой SVG-галереи: только вектор, легенды с Википедии."""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import wiki_palette  # noqa: E402
from planetgen.all_maps_view import build_gallery  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def _square(lon0, lat0, lon1, lat1):
    return [[lon0, lat0], [lon1, lat0], [lon1, lat1], [lon0, lat1], [lon0, lat0]]


def _feature(geom, **props):
    return {"type": "Feature", "properties": props, "geometry": geom}


def main() -> int:
    run = Path(tempfile.mkdtemp(prefix="t-allmaps-"))
    (run / "maps" / "climate").mkdir(parents=True)
    (run / "maps" / "fields").mkdir(parents=True)
    (run / "report.json").write_text(json.dumps({
        "seed": "0xdb9d7a95", "rng": "pcg32",
        "params": {"grid": [64, 32]},
        "plateCount": 2, "landFraction": 0.3,
    }), encoding="utf-8")
    plate_geo = {"type": "FeatureCollection", "features": [
        _feature({"type": "Polygon", "coordinates": [_square(-180, -90, 0, 90)]},
                 plateId=1, crust="continental"),
        _feature({"type": "Polygon", "coordinates": [_square(0, -90, 180, 90)]},
                 plateId=2, crust="oceanic"),
    ]}
    (run / "maps" / "plates.geojson").write_text(json.dumps(plate_geo), encoding="utf-8")
    water = {"type": "FeatureCollection", "features": [
        _feature({"type": "Polygon", "coordinates": [_square(-180, -90, 180, 90)]},
                 kind="ocean"),
        _feature({"type": "LineString", "coordinates": [[0, 0], [10, 5]]}, kind="river"),
    ]}
    (run / "maps" / "water.geojson").write_text(json.dumps(water), encoding="utf-8")
    coast = {"type": "FeatureCollection", "features": [
        _feature({"type": "LineString", "coordinates": [[-10, 0], [10, 0]]}, kind="coast"),
    ]}
    (run / "maps" / "coast.geojson").write_text(json.dumps(coast), encoding="utf-8")
    koppen = {"type": "FeatureCollection", "features": [
        _feature({"type": "Polygon", "coordinates": [_square(-180, -90, 180, 90)]},
                 code=33, label="Af", color=wiki_palette.KOPPEN_COLORS["Af"], level=33),
    ]}
    (run / "maps" / "climate" / "koppen.geojson").write_text(
        json.dumps(koppen), encoding="utf-8")

    out = run / "all-maps.svg"
    info = build_gallery(run, out)
    svg = out.read_text(encoding="utf-8")
    check("галерея собрана", info.get("raster_free") is True and out.exists())
    check("нет <image>, data:image и .png",
          "<image" not in svg and "data:image" not in svg and ".png" not in svg)
    check("цвета плит — из палитры Википедии",
          wiki_palette.CRUST_COLORS["continental"] in svg
          and wiki_palette.CRUST_COLORS["oceanic"] in svg)
    check("легенда Кёппена — цвет из Википедии",
          wiki_palette.KOPPEN_COLORS["Af"] in svg)
    check("вода/берег — цвет из Википедии",
          wiki_palette.TOPO_WATER in svg)
    check("нет панелей атласа растровых полей",
          "fields" not in info.get("panel_counts", {}))
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
