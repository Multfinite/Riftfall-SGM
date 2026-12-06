#!/usr/bin/env python3
"""`.svg` → GeoJSON: конвертер карт, которые пишет генератор.

Зачем отдельная утилита, если генератор и так отдаёт GeoJSON напрямую: старые
файлы, чужие карты и проверка «круглого обхода» (SVG → GeoJSON → площадь).

Понимает ровно то, что нужно нашим картам и большинству простых SVG:

* `M x,y`, `L x,y`, `H x`, `V y`, `Z` — абсолютные команды;
* строчные варианты (`m`, `l`, `h`, `v`, `z`) — относительные;
* `data-*` атрибуты элемента и его групп-предков наследуются в свойства фичи;
* замкнутый путь (`Z`) становится `Polygon`, открытый — `LineString`.

Не поддерживаются кривые (`C`, `S`, `Q`, `T`, `A`), трансформации и стили:
для них нужен полноценный рендерер, а не конвертер геометрии. Встретив такую
команду, утилита честно говорит об этом и продолжает со следующего пути.

Запуск:
    python svg2geojson.py maps/tectonics.svg maps/tectonics.geojson
    python svg2geojson.py maps/relief.svg --viewbox-to-degrees
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from xml.etree import ElementTree

UNSUPPORTED = set("CcSsQqTtAa")

TOKEN_RE = re.compile(r"([MmLlHhVvZzCcSsQqTtAa])|(-?\d*\.?\d+(?:[eE][-+]?\d+)?)")


def parse_path(d: str):
    """Путь → список подпутей: `[(точки, замкнут)]`."""
    tokens = TOKEN_RE.findall(d)
    command = None
    x = y = 0.0
    start_x = start_y = 0.0
    subpaths = []
    current: list[tuple[float, float]] = []
    numbers: list[str] = []

    def flush():
        nonlocal current
        if len(current) >= 2:
            subpaths.append((current, False))
        current = []

    index = 0
    while index < len(tokens):
        letter, number = tokens[index]
        if letter:
            if letter in UNSUPPORTED:
                raise ValueError(f"команда {letter!r} не поддерживается")
            if letter in "Zz":
                if current:
                    current.append((start_x, start_y))
                    subpaths.append((current, True))
                    current = []
                command = None
                index += 1
                continue
            command = letter
            index += 1
            continue
        if command is None:
            index += 1
            continue

        numbers.append(number)
        index += 1
        needed = 1 if command in "HhVv" else 2
        if len(numbers) >= needed:
            values = [float(value) for value in numbers[:needed]]
            del numbers[:needed]
            if command == "M":
                if current:
                    flush()
                x, y = values
                start_x, start_y = x, y
                current = [(x, y)]
                command = "L"
            elif command == "m":
                if current:
                    flush()
                x += values[0]
                y += values[1]
                start_x, start_y = x, y
                current = [(x, y)]
                command = "l"
            elif command == "L":
                x, y = values
                current.append((x, y))
            elif command == "l":
                x += values[0]
                y += values[1]
                current.append((x, y))
            elif command == "H":
                x = values[0]
                current.append((x, y))
            elif command == "h":
                x += values[0]
                current.append((x, y))
            elif command == "V":
                y = values[0]
                current.append((x, y))
            elif command == "v":
                y += values[0]
                current.append((x, y))
            continue
    flush()
    return subpaths


def _strip_namespace(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def collect_features(root, viewbox=None, to_degrees: bool = False):
    """Обходит дерево, собирая пути и унаследованные `data-`атрибуты."""
    features = []
    width, height = viewbox if viewbox else (None, None)

    def walk(element, inherited: dict):
        properties = dict(inherited)
        for key, value in element.attrib.items():
            name = _strip_namespace(key)
            if name.startswith("data-"):
                properties[name[5:]] = _coerce(value)
        tag = _strip_namespace(element.tag)
        if tag == "path":
            d = element.attrib.get("d")
            if d:
                try:
                    subpaths = parse_path(d)
                except ValueError as error:
                    properties_error = str(error)
                    print(f"пропущен путь: {properties_error}", file=sys.stderr)
                    subpaths = []
                for points, closed in subpaths:
                    if closed and len(points) >= 4:
                        coordinates = [_convert(points, width, height, to_degrees)]
                        geometry = {"type": "Polygon", "coordinates": coordinates}
                    elif len(points) >= 2:
                        coordinates = [_convert(points, width, height, to_degrees)]
                        geometry = {"type": "LineString", "coordinates": coordinates[0]}
                    else:
                        continue
                    features.append({"type": "Feature", "geometry": geometry,
                                     "properties": dict(properties)})
        elif tag in ("circle", "ellipse"):
            cx = float(element.attrib.get("cx", 0.0))
            cy = float(element.attrib.get("cy", 0.0))
            radius = float(element.attrib.get("r", element.attrib.get("rx", 0.0)))
            if radius > 0:
                ring = [(cx + radius, cy), (cx, cy + radius),
                        (cx - radius, cy), (cx, cy - radius), (cx + radius, cy)]
                features.append({
                    "type": "Feature",
                    "geometry": {"type": "Polygon",
                                 "coordinates": [_convert(ring, width, height, to_degrees)]},
                    "properties": dict(properties),
                })
        for child in element:
            walk(child, properties)

    walk(root, {})
    return features


def _coerce(value: str):
    try:
        return int(value)
    except ValueError:
        pass
    try:
        return float(value)
    except ValueError:
        return value


def _convert(points, width, height, to_degrees: bool):
    if not to_degrees or not width or not height:
        return [[round(x, 4), round(y, 4)] for x, y in points]
    return [[round(x / width * 360.0 - 180.0, 4),
             round(90.0 - y / height * 180.0, 4)] for x, y in points]


def svg_to_geojson(source: Path, to_degrees: bool = False) -> dict:
    """Читает SVG и возвращает `FeatureCollection`."""
    tree = ElementTree.parse(source)
    root = tree.getroot()
    viewbox = None
    if root.attrib.get("viewBox"):
        parts = [float(value) for value in root.attrib["viewBox"].replace(",", " ").split()]
        if len(parts) == 4:
            viewbox = (parts[2], parts[3])
    elif root.attrib.get("width") and root.attrib.get("height"):
        viewbox = (float(root.attrib["width"]), float(root.attrib["height"]))
    return {"type": "FeatureCollection",
            "features": collect_features(root, viewbox, to_degrees)}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="SVG → GeoJSON")
    parser.add_argument("source", type=Path, help="входной .svg")
    parser.add_argument("target", type=Path, nargs="?", help="выходной .geojson")
    parser.add_argument("--viewbox-to-degrees", action="store_true",
                        help="перевести координаты карты в долготу и широту")
    args = parser.parse_args(argv)

    if not args.source.exists():
        print(f"нет файла: {args.source}", file=sys.stderr)
        return 2
    collection = svg_to_geojson(args.source, args.viewbox_to_degrees)
    text = json.dumps(collection, ensure_ascii=False, separators=(",", ":"))
    target = args.target or args.source.with_suffix(".geojson")
    target.write_text(text, encoding="utf-8", newline="\n")
    print(f"{args.source.name} → {target.name}: {len(collection['features'])} фич, "
          f"{len(text) / 1024:.0f} КБ")
    return 0


if __name__ == "__main__":
    sys.exit(main())
