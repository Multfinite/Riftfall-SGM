"""Ответ на вопрос «какой климат в этой точке?» по таблице climate-points.

Полигональная карта климата обрезана по суше (рельефу), поэтому в океане и
морях полигонов нет. Сам климат модели определён в каждой ячейке — компактная
таблица `maps/climate/climate-points.json` (схема `planet.climate-points/1`)
хранит коды Кёппена, биомы и признак воды, и этот модуль отвечает по широте и
долготе для любой точки, включая океан/море.

CLI:
    python -m planetgen.climate.point --export Q:\\Temp\\Multfinite\\riftfall_export_1440 --lat 0 --lon -150
    python -m planetgen.climate.point --file <maps/climate/climate-points.json> --lat 55.7 --lon 37.6 --json
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

from .classify import biome_name


def load_points(path_or_dir) -> dict:
    """Читает climate-points.json (файл или каталог экспорта)."""
    p = Path(path_or_dir)
    if p.is_dir():
        candidate = p / "maps" / "climate" / "climate-points.json"
        if not candidate.is_file():
            candidate = p / "climate" / "climate-points.json"
        p = candidate
    data = json.loads(p.read_text(encoding="utf-8"))
    if data.get("schema") != "planet.climate-points/1":
        raise ValueError(f"unsupported schema: {data.get('schema')!r}")
    return data


def climate_at(points: dict, lat: float, lon: float) -> dict:
    """Климат ближайшей ячейки для точки (lat, lon); широта клампится, долгота заворачивается."""
    grid = points["grid"]
    nx = int(grid["nx"])
    ny = int(grid["ny"])
    lon = ((float(lon) + 180.0) % 360.0) - 180.0
    lat = max(-90.0, min(90.0, float(lat)))
    col = int(math.floor((lon - grid["lonMin"]) / grid["lonStep"])) % nx
    row = int(math.floor((grid["latMax"] - lat) / grid["latStep"]))
    row = max(0, min(ny - 1, row))
    code = int(points["koppen"][row][col])
    legend = points.get("legend") or {}
    biome_id = None
    if points.get("biome_id"):
        biome_id = int(points["biome_id"][row][col])
    water = bool(points["is_water"][row][col]) if points.get("is_water") else False
    out = {
        "lat": round(lat, 3),
        "lon": round(lon, 3),
        "row": row,
        "col": col,
        "ocean": water,
        "surface": "ocean" if water else "land",
        "koppenCode": code,
        "koppen": legend.get(str(code)) or _koppen_name(code),
        "biomeId": biome_id,
        "biome": biome_name(biome_id) if biome_id is not None else None,
    }
    return out


def _koppen_name(code: int) -> str:
    try:
        from .classify import koppen_str
        return koppen_str(code)
    except Exception:  # noqa: BLE001
        return str(code)


def format_answer(answer: dict) -> str:
    where = "океан/море" if answer["ocean"] else "суша"
    biome = answer.get("biome") or "?"
    return (f"Точка lat={answer['lat']}, lon={answer['lon']}: {where}; "
            f"климат Кёппена {answer['koppen']} (код {answer['koppenCode']}), "
            f"биом {biome} (id {answer.get('biomeId')})")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Climate at a point (land or ocean)")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--file", help="путь к climate-points.json")
    src.add_argument("--export", help="каталог экспорта (ищет maps/climate/climate-points.json)")
    ap.add_argument("--lat", type=float, required=True)
    ap.add_argument("--lon", type=float, required=True)
    ap.add_argument("--json", action="store_true", help="печатать JSON")
    args = ap.parse_args(argv)
    points = load_points(args.file or args.export)
    answer = climate_at(points, args.lat, args.lon)
    if args.json:
        print(json.dumps(answer, ensure_ascii=False))
    else:
        print(format_answer(answer))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
