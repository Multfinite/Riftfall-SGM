"""Единая SVG-галерея всех векторных карт прогона planet-gen.

Собирает один автономный SVG из каталога результата `planetgen.cli`:

* основные карты: плиты (crust), рельеф, вода и берег, шейдинг;
* климат/океан/ветер: Кёппен, биомы, осадки, температура, течения,
  ветер (стрелки), поле скоростей (стрелки);
* литосферные особенности: панели из `litoforms.svg` (если файл передан),
  перекомпонованные в компактную сетку.

Только вектор: все панели строятся из GeoJSON-слоёв прогона и `litoforms.svg`.
Растровых изображений (PNG, `<image>`, `data:image`) в галерее нет — это
проверяется при сборке. Цвета легенд берутся из палитры Википедии
(`planetgen.wiki_palette`).

CLI:
    python -m planetgen.all_maps_view --run <out_dir> --out <file.svg> \
        [--litoforms <litoforms.svg>] [--title "..."]
"""
from __future__ import annotations

import argparse
import json
import math
import re
from pathlib import Path

from . import wiki_palette

PAGE_W = 1888
MARGIN = 24
GAP = 24
TITLE_H = 22
LEGEND_H = 44
CONTENT_W = PAGE_W - 2 * MARGIN  # 1840

MAIN_COLS = 2
MAIN_W = (CONTENT_W - GAP) // MAIN_COLS  # 908
MAIN_H = MAIN_W // 2  # 454

LITO_COLS = 4
LITO_GAP = 16
LITO_SCALE = 0.70
LITO_W = int(600 * LITO_SCALE)  # 420
LITO_H = int(300 * LITO_SCALE)  # 210
# Исходная раскладка litoforms.svg: заголовок 22, карта 300, легенда 20.
LITO_BLOCK_H = (TITLE_H + 300 + 20) * LITO_SCALE

SECTION_H = 46
HEADER_H = 86

_RASTER_RE = re.compile(r"<image\b|data:image|\.png\b", re.IGNORECASE)


def _esc(text) -> str:
    return str(text).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def _num(value: float) -> str:
    if abs(value) < 0.005:
        return "0"
    text = f"{value:.2f}".rstrip("0").rstrip(".")
    return text or "0"


def _font(size=12, weight="normal", fill="#20262e", anchor="start") -> str:
    return (f'font-size="{size}" font-weight="{weight}" fill="{fill}" '
            f'text-anchor="{anchor}"')


def _text(x, y, content, **kw) -> str:
    return f'<text x="{_num(x)}" y="{_num(y)}" {_font(**kw)}>{_esc(content)}</text>'


def _load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


# ---------------------------------------------------------------------------
# Геометрия GeoJSON -> SVG (equirectangular, координаты панели)


def _proj(lon, lat, w, h):
    return (float(lon) + 180.0) / 360.0 * w, (90.0 - float(lat)) / 180.0 * h


def _simplify(points, step_deg: float):
    """Прореживание вершин для панели галереи (шаг в градусах, < 1 px)."""
    if not step_deg or len(points) <= 2:
        return points
    out = [points[0]]
    last = points[0]
    for pt in points[1:-1]:
        if math.hypot(pt[0] - last[0], pt[1] - last[1]) >= step_deg:
            out.append(pt)
            last = pt
    out.append(points[-1])
    return out


def _ring_path(ring, w, h, simplify_deg: float = 0.0) -> str:
    clean = [pt for pt in (ring or []) if pt and len(pt) >= 2]
    if simplify_deg > 0 and len(clean) > 4:
        clean = _simplify(clean, simplify_deg)
    pts = []
    for pt in clean:
        x, y = _proj(pt[0], pt[1], w, h)
        pts.append(f"{_num(x)},{_num(y)}")
    if len(pts) < 3:
        return ""
    return "M " + " L ".join(pts) + " Z"


def _polygon_path(poly, w, h, simplify_deg: float = 0.0) -> str:
    parts = []
    for ring in poly or []:
        d = _ring_path(ring, w, h, simplify_deg)
        if d:
            parts.append(d)
    return " ".join(parts)


def _line_path(line, w, h, simplify_deg: float = 0.0) -> str:
    clean = [pt for pt in (line or []) if pt and len(pt) >= 2]
    if simplify_deg > 0 and len(clean) > 2:
        clean = _simplify(clean, simplify_deg)
    pts = []
    for pt in clean:
        x, y = _proj(pt[0], pt[1], w, h)
        pts.append(f"{_num(x)},{_num(y)}")
    if len(pts) < 2:
        return ""
    return "M " + " L ".join(pts)


def _iter_geojson_elements(data: dict, w: int, h: int, *,
                           color_of, fill: bool = True,
                           line_width: float = 1.1,
                           fill_opacity: float = 1.0,
                           line_opacity: float = 0.92,
                           point_r: float = 2.0,
                           poly_stroke: str | None = None,
                           poly_stroke_width: float = 0.25,
                           simplify_deg: float = 0.15) -> str:
    """Рендер GeoJSON-документа в SVG-элементы панели w×h."""
    polys: dict[str, list[str]] = {}
    lines: dict[str, list[str]] = {}
    points: dict[str, list[tuple[float, float]]] = {}

    def emit(geom, color, props):
        if not isinstance(geom, dict):
            return
        gtype = geom.get("type")
        coords = geom.get("coordinates")
        if gtype == "GeometryCollection":
            for child in geom.get("geometries") or []:
                emit(child, color, props)
        elif gtype == "Polygon" and coords:
            d = _polygon_path(coords, w, h, simplify_deg)
            if d:
                polys.setdefault(color, []).append(d)
        elif gtype == "MultiPolygon" and coords:
            for poly in coords:
                d = _polygon_path(poly, w, h, simplify_deg)
                if d:
                    polys.setdefault(color, []).append(d)
        elif gtype == "LineString" and coords:
            d = _line_path(coords, w, h, simplify_deg)
            if d:
                lines.setdefault(color, []).append(d)
        elif gtype == "MultiLineString" and coords:
            for line in coords:
                d = _line_path(line, w, h, simplify_deg)
                if d:
                    lines.setdefault(color, []).append(d)
        elif gtype == "Point" and coords:
            x, y = _proj(coords[0], coords[1], w, h)
            points.setdefault(color, []).append((x, y))
        elif gtype == "MultiPoint" and coords:
            for pt in coords:
                x, y = _proj(pt[0], pt[1], w, h)
                points.setdefault(color, []).append((x, y))

    for feat in data.get("features", []) or []:
        props = feat.get("properties") or {}
        color = color_of(props)
        emit(feat.get("geometry"), color, props)

    out = []
    if fill:
        opacity = "" if fill_opacity >= 1.0 else f' fill-opacity="{fill_opacity:g}"'
        for color, parts in polys.items():
            stroke = poly_stroke if poly_stroke is not None else color
            out.append(f'<path d="{" ".join(parts)}" fill="{color}"{opacity} '
                       f'fill-rule="evenodd" stroke="{stroke}" '
                       f'stroke-width="{poly_stroke_width:g}"/>')
    for color, parts in lines.items():
        out.append(f'<path d="{" ".join(parts)}" fill="none" stroke="{color}" '
                   f'stroke-width="{line_width:g}" stroke-linecap="round" '
                   f'stroke-linejoin="round" opacity="{line_opacity:g}"/>')
    for color, pts in points.items():
        circles = "".join(
            f'<circle cx="{_num(x)}" cy="{_num(y)}" r="{point_r:g}" fill="{color}" '
            f'stroke="#20262e" stroke-width="0.25"/>'
            for x, y in pts[:4000]
        )
        out.append(circles)
    return "".join(out)


def _geojson_elements(path: Path, w: int, h: int, *,
                      default_color="#6b7c8f", color_prop="color",
                      color_fn=None, line_width=1.1, point_r=2.0,
                      fill=True, fill_opacity: float = 1.0,
                      line_opacity: float = 0.92,
                      poly_stroke: str | None = None,
                      poly_stroke_width: float = 0.25,
                      simplify_deg: float = 0.15) -> str:
    data = _load_json(path)

    def color_of(props):
        if isinstance(props, dict):
            if color_fn is not None:
                color = color_fn(props)
                if isinstance(color, str) and color.startswith("#"):
                    return color
            color = props.get(color_prop)
            if isinstance(color, str) and color.startswith("#"):
                return color
        return default_color

    return _iter_geojson_elements(
        data, w, h, color_of=color_of, fill=fill, line_width=line_width,
        fill_opacity=fill_opacity, line_opacity=line_opacity,
        point_r=point_r, poly_stroke=poly_stroke,
        poly_stroke_width=poly_stroke_width,
        simplify_deg=simplify_deg,
    )


# ---------------------------------------------------------------------------
# Векторные панели


def _plates_panel(run: Path, pw: int, ph: int):
    path = run / "maps" / "plates.geojson"
    if not path.exists():
        return "", None
    data = _load_json(path)
    colors = wiki_palette.CRUST_COLORS

    def color_of(props):
        return colors.get(props.get("crust", "mixed"), colors["mixed"])

    elems = _iter_geojson_elements(
        data, pw, ph, color_of=color_of,
        poly_stroke="#101820", poly_stroke_width=0.35,
    )
    count = len(data.get("features", []) or [])
    legend = {
        "items": [
            (colors["continental"], "континентальная"),
            (colors["oceanic"], "океаническая"),
            (colors["mixed"], "смешанная"),
        ],
        "note": f"плиты (crust) · {count} шт.",
    }
    return elems, legend


def _water_panel(run: Path, pw: int, ph: int):
    water_path = run / "maps" / "water.geojson"
    coast_path = run / "maps" / "coast.geojson"
    if not water_path.exists() and not coast_path.exists():
        return "", None
    ocean_fill = wiki_palette.MAP_OCEAN_FILL
    water = wiki_palette.TOPO_WATER
    parts = [f'<rect width="{pw}" height="{ph}" fill="{wiki_palette.MAP_LAND_FILL}"/>']
    if water_path.exists():
        data = _load_json(water_path)
        for feat in data.get("features") or []:
            props = feat.get("properties") or {}
            kind = props.get("kind")
            geom = feat.get("geometry") or {}
            if kind == "ocean":
                parts.append(_iter_geojson_elements(
                    {"features": [feat]}, pw, ph,
                    color_of=lambda _p: ocean_fill, poly_stroke=water,
                    poly_stroke_width=0.25,
                ))
        lakes_rivers = {"type": "FeatureCollection", "features": [
            feat for feat in (data.get("features") or [])
            if (feat.get("properties") or {}).get("kind") != "ocean"
        ]}
        parts.append(_iter_geojson_elements(
            lakes_rivers, pw, ph, color_of=lambda _p: water,
            fill=True, line_width=0.8, point_r=1.6,
            poly_stroke=water,
        ))
    if coast_path.exists():
        coast = _load_json(coast_path)
        parts.append(_iter_geojson_elements(
            coast, pw, ph, color_of=lambda _p: water,
            fill=False, line_width=0.7, line_opacity=0.9,
        ))
    legend = {
        "items": [
            (ocean_fill, "океан"),
            (water, "озёра, реки, берег"),
            (wiki_palette.MAP_LAND_FILL, "суша"),
        ],
    }
    return "".join(parts), legend


def _hillshade_panel(run: Path, pw: int, ph: int):
    path = run / "maps" / "relief-hillshade.geojson"
    if not path.exists():
        return "", None
    data = _load_json(path)
    elems = _geojson_elements(path, pw, ph, color_prop="color",
                              default_color="#b0b0b0",
                              poly_stroke="#7f7f7f",
                              poly_stroke_width=0.15)
    levels = sorted(
        (float(f["properties"].get("shade", 0.0)),
         str(f["properties"].get("color", "#808080")))
        for f in data.get("features") or []
    )
    items = []
    if levels:
        step = max(1, len(levels) // 6)
        for shade, color in levels[::step][:6]:
            items.append((color, f"{shade:.2f}"))
    legend = {
        "items": items,
        "note": "шейдинг рельефа: уровни склона (тёмный — тень, светлый — свет)",
    }
    return elems, legend


def _relief_legend():
    anchors = [-10000, -6000, -3000, -1000, -200, 0, 500, 1500, 3000, 5000, 6000]
    items = []
    for height in anchors:
        label = ("0 м" if height == 0 else
                 f"−{abs(height)} м" if height < 0 else f"+{height} м")
        items.append((wiki_palette.height_color(height), label))
    return {"items": items, "note": "гипсометрия/батиметрия (WikiProject Maps/Topographic maps)"}


def _item_legend_from_features(data: dict, *, note: str | None = None):
    items = []
    seen = set()
    for feat in data.get("features") or []:
        props = feat.get("properties") or {}
        color = str(props.get("color") or "")
        label = str(props.get("label", props.get("code", "")))
        if color.startswith("#") and color.lower() not in seen:
            seen.add(color.lower())
            items.append((color, label))
    return {"items": items[:31], "note": note} if note else items[:31]


def _currents_legend():
    names = {"warm": "тёплое", "cold": "холодное", "neutral": "нейтральное"}
    return [(wiki_palette.CURRENT_COLORS[kind], names[kind])
            for kind in ("warm", "cold", "neutral")]


def _arrows_legend(path: Path):
    """Легенда стрелок: реальные цвета фич по шкале скорости."""
    data = _load_json(path)
    points = []
    field_name = ""
    for feat in data.get("features") or []:
        props = feat.get("properties") or {}
        speed = props.get("speed")
        color = props.get("color")
        if not field_name and isinstance(props.get("field"), str):
            field_name = props["field"]
        if (isinstance(speed, (int, float)) and math.isfinite(speed)
                and isinstance(color, str) and color.startswith("#")):
            points.append((float(speed), color))
    items = []
    if points:
        points.sort(key=lambda item: item[0])
        last_color = None
        for index in range(5):
            pos = int(round(index / 4.0 * (len(points) - 1)))
            speed, color = points[pos]
            if color == last_color:
                continue
            last_color = color
            items.append((color, f"{speed:.2f}"))
    else:
        items = [(wiki_palette.ramp(wiki_palette.WIND_SPEED_STOPS, index / 4.0),
                  f"{index / 4.0:.2f}") for index in range(5)]
    units = str(data.get("properties", {}).get("units", "")) if isinstance(
        data.get("properties"), dict) else ""
    name = f"{field_name}: " if field_name else ""
    note = f"{name}скорость низкая → высокая" + (f", {units}" if units else "")
    return {"items": items, "note": note}


# ---------------------------------------------------------------------------
# Панели из litoforms.svg


def _parse_lito_panels(path: Path):
    text = path.read_text(encoding="utf-8")
    pattern = re.compile(r'<g id="panel-(\d+)" class="panel">.*?(?=<g id="panel-\d+" class="panel">|</svg>)',
                         re.S)
    panels = {}
    for match in pattern.finditer(text):
        idx = int(match.group(1))
        chunk = match.group(0).rstrip()
        if chunk.endswith("</g>"):
            panels[idx] = chunk
    return panels


def _lito_section(lito_items, section_top: int):
    if not lito_items:
        return ""
    parts = []
    parts.append(_text(MARGIN, section_top + 28,
                       f"Литосферные особенности — {len(lito_items)} карт (из litoforms.svg)",
                       size=20, weight="bold"))
    for n, (idx, chunk) in enumerate(lito_items):
        col = n % LITO_COLS
        row = n // LITO_COLS
        old_col = idx % 2
        old_row = idx // 2
        old_x = 16 + old_col * 616
        old_y = 64 + old_row * 344
        new_x = MARGIN + col * (LITO_W + LITO_GAP)
        new_y = section_top + SECTION_H + row * (LITO_BLOCK_H + 10)
        parts.append(
            f'<g transform="translate({_num(new_x)},{_num(new_y)}) '
            f'scale({LITO_SCALE}) translate({-old_x},{-old_y})">{chunk}</g>'
        )
    return "\n".join(parts)


# ---------------------------------------------------------------------------
# Легенды и сборка страницы


def _legend_parts(legend, x: float, y: float, width: float) -> list[str]:
    """Отрисовать легенду панели в полосе высотой LEGEND_H."""
    out: list[str] = []
    if not legend:
        return out
    if isinstance(legend, str):
        out.append(_text(x, y + 15, legend, size=10, fill="#5a6570"))
        return out
    if isinstance(legend, list):
        legend = {"items": legend}
    items = legend.get("items") or []
    note = legend.get("note")
    max_rows = 2
    row = 0
    cursor = x
    row_y = y + 12
    for color, label in items:
        label = str(label)
        swatch_w = 9
        item_w = swatch_w + 3 + max(16, len(label) * 5.4) + 10
        if cursor + item_w > x + width and cursor > x:
            row += 1
            if row >= max_rows:
                break
            cursor = x
            row_y += 13
        out.append(f'<rect x="{_num(cursor)}" y="{_num(row_y - 8)}" width="{swatch_w}" '
                   f'height="{swatch_w}" fill="{_esc(color)}" stroke="#5a6570" '
                   f'stroke-width="0.3"/>')
        out.append(_text(cursor + swatch_w + 3, row_y, label, size=10, fill="#5a6570"))
        cursor += item_w
    if note:
        note_y = y + 12 + 13 * (row + 1) + 2
        out.append(_text(x, note_y, note, size=10, fill="#6b7682"))
    return out


def build_gallery(run: Path, out_path: Path, *,
                  litoforms: Path | None = None, title: str | None = None) -> dict:
    run = Path(run)
    report = {}
    rpath = run / "report.json"
    if rpath.exists():
        report = _load_json(rpath)
    seed = report.get("seed", "?")
    rng = report.get("rng", "?")
    grid = (report.get("params") or {}).get("grid") or []

    panels_main: list[tuple[str, str, object]] = []  # (title, elems, legend)
    panels_climate: list[tuple[str, str, object]] = []

    # 1. Плиты
    elems, legend = _plates_panel(run, MAIN_W, MAIN_H)
    if elems:
        panels_main.append(("Плиты (тектоника, crust)", elems, legend))
    # 2. Рельеф (векторные пояса высот)
    relief_path = run / "maps" / "relief.geojson"
    if relief_path.exists():
        elems = _geojson_elements(relief_path, MAIN_W, MAIN_H, color_prop="color",
                                  default_color=wiki_palette.MAP_LAND_FILL,
                                  poly_stroke="none",
                                  poly_stroke_width=0.0,
                                  simplify_deg=0.3)
        panels_main.append(("Рельеф (высоты, гипсометрия)", elems, _relief_legend()))
    # 3. Вода и берег
    elems, legend = _water_panel(run, MAIN_W, MAIN_H)
    if elems:
        panels_main.append(("Вода и берег (океан, озёра, реки)", elems, legend))
    # 4. Шейдинг
    elems, legend = _hillshade_panel(run, MAIN_W, MAIN_H)
    if elems:
        panels_main.append(("Шейдинг рельефа", elems, legend))

    # Климат / океан / ветер (векторные GeoJSON)
    koppen_path = run / "maps" / "climate" / "koppen.geojson"
    if koppen_path.exists():
        elems = _geojson_elements(koppen_path, MAIN_W, MAIN_H, color_prop="color",
                                  default_color="#cccccc", poly_stroke="none",
                                  poly_stroke_width=0.0)
        data = _load_json(koppen_path)
        panels_climate.append((
            "Климат Кёппена", elems,
            _item_legend_from_features(
                data, note="классы Кёппена (Wikipedia: Köppen climate classification)"),
        ))
    biomes_path = run / "maps" / "climate" / "biomes.geojson"
    if biomes_path.exists():
        elems = _geojson_elements(biomes_path, MAIN_W, MAIN_H, color_prop="color",
                                  default_color="#cccccc", poly_stroke="none",
                                  poly_stroke_width=0.0)
        data = _load_json(biomes_path)
        panels_climate.append((
            "Биомы", elems,
            _item_legend_from_features(
                data, note="биомы (File:Biomes of the world.svg)"),
        ))
    climate_specs = [
        ("Осадки (годовые)", "maps/climate/precipitation-annual.geojson"),
        ("Температура (годовая)", "maps/climate/temperature-annual.geojson"),
    ]
    for label, rel in climate_specs:
        path = run / rel
        if path.exists():
            elems = _geojson_elements(path, MAIN_W, MAIN_H, color_prop="color",
                                      default_color="#cccccc", poly_stroke="none",
                                      poly_stroke_width=0.0)
            data = _load_json(path)
            panels_climate.append((label, elems, _item_legend_from_features(data)))
    # Прочие климатические GeoJSON (например, месячные), если есть
    known_climate = {
        "koppen.geojson", "biomes.geojson",
        "precipitation-annual.geojson", "temperature-annual.geojson",
    }
    climate_dir = run / "maps" / "climate"
    if climate_dir.is_dir():
        for path in sorted(climate_dir.glob("*.geojson")):
            if path.name in known_climate:
                continue
            elems = _geojson_elements(path, MAIN_W, MAIN_H, color_prop="color",
                                      default_color="#cccccc", poly_stroke="none",
                                      poly_stroke_width=0.0)
            if elems:
                data = _load_json(path)
                panels_climate.append((path.stem, elems,
                                       _item_legend_from_features(data)))

    currents_path = run / "maps" / "currents-lines.geojson"
    if currents_path.exists():
        elems = _geojson_elements(currents_path, MAIN_W, MAIN_H, color_prop="color",
                                  line_width=1.4, fill=False)
        panels_climate.append(("Течения (тёплые/холодные/нейтральные)", elems,
                               _currents_legend()))
    wind_path = run / "maps" / "wind-arrows.geojson"
    if wind_path.exists():
        elems = _geojson_elements(wind_path, MAIN_W, MAIN_H, color_prop="color",
                                  line_width=1.0, fill=False)
        panels_climate.append(("Ветер (стрелки)", elems, _arrows_legend(wind_path)))
    velocity_path = run / "maps" / "velocity-arrows.geojson"
    if velocity_path.exists():
        elems = _geojson_elements(velocity_path, MAIN_W, MAIN_H, color_prop="color",
                                  line_width=1.0, fill=False)
        panels_climate.append(("Поле скоростей (стрелки)", elems,
                               _arrows_legend(velocity_path)))

    # Разметка страницы: сначала считаем высоты секций.
    def grid_height(panels, cols, pw, ph, gap_x=GAP, gap_y=GAP):
        if not panels:
            return 0
        rows = (len(panels) + cols - 1) // cols
        block_h = TITLE_H + ph + LEGEND_H
        return SECTION_H + rows * block_h + (rows - 1) * gap_y + 8

    h_main = grid_height(panels_main, MAIN_COLS, MAIN_W, MAIN_H)
    h_climate = grid_height(panels_climate, MAIN_COLS, MAIN_W, MAIN_H)

    lito_panels = []
    if litoforms is not None and Path(litoforms).exists():
        lito_path = Path(litoforms)
        lito_panels = [(idx, chunk) for idx, chunk in sorted(_parse_lito_panels(lito_path).items())
                       if idx >= 2]
    h_lito = (SECTION_H + ((len(lito_panels) + LITO_COLS - 1) // LITO_COLS)
              * (LITO_BLOCK_H + 10) + 6) if lito_panels else 0

    # Высота заголовка + секции
    y = MARGIN
    header_parts = []
    header_top = y
    y += HEADER_H
    main_top = y
    y += h_main
    climate_top = y
    y += h_climate
    lito_top = y
    y += h_lito
    total_h = int(math.ceil(y + MARGIN))

    # Заголовок
    if title is None:
        title = f"Riftfall-SGM — все карты · сид {seed}"
    header_parts.append(_text(MARGIN, header_top + 30, title, size=24, weight="bold"))
    meta_bits = [f"сид {seed}", f"rng {rng}"]
    if grid:
        meta_bits.append(f"сетка {grid[0]}×{grid[1]}")
    if report.get("plateCount"):
        meta_bits.append(f"плит {report['plateCount']}")
    if report.get("landFraction") is not None:
        meta_bits.append(f"суша {report['landFraction']:.3f}")
    perf = (report.get("climatePipeline") or {}).get("perf") or {}
    if perf.get("totalSeconds") is not None:
        meta_bits.append(f"климат {perf['totalSeconds']:.0f} с")
    header_parts.append(_text(MARGIN, header_top + 54, " · ".join(meta_bits),
                              size=13, fill="#4a5560"))
    header_parts.append(_text(
        MARGIN, header_top + 74,
        f"секции: основные {len(panels_main)} · климат {len(panels_climate)} · "
        f"литоформы {len(lito_panels)} · только вектор (SVG+GeoJSON)",
        size=12, fill="#6b7682"))

    body = []

    def add_section(top, section_title, panels, cols, pw, ph, gap_x=GAP, gap_y=GAP):
        out = []
        out.append(_text(MARGIN, top + 28, section_title, size=20, weight="bold"))
        block_h = TITLE_H + ph + LEGEND_H
        for n, (ptitle, elems, legend) in enumerate(panels):
            col = n % cols
            row = n // cols
            x = MARGIN + col * (pw + gap_x)
            py = top + SECTION_H + row * (block_h + gap_y)
            out.append(_text(x, py + 15, ptitle, size=12, weight="bold"))
            out.append(f'<rect x="{x}" y="{py + TITLE_H}" width="{pw}" height="{ph}" '
                       f'fill="#eef1f4" stroke="#c8d0d8"/>')
            if elems:
                out.append(f'<g transform="translate({x},{py + TITLE_H})">{elems}</g>')
            else:
                out.append(_text(x + pw / 2, py + TITLE_H + ph / 2, "нет данных",
                                 size=12, anchor="middle", fill="#8a94a0"))
            out.extend(_legend_parts(legend, x, py + TITLE_H + ph + 4, pw))
        return "\n".join(out)

    if panels_main:
        body.append(add_section(main_top, f"Основные карты ({len(panels_main)})",
                                panels_main, MAIN_COLS, MAIN_W, MAIN_H))
    if panels_climate:
        body.append(add_section(climate_top, f"Климат, океан и ветер ({len(panels_climate)})",
                                panels_climate, MAIN_COLS, MAIN_W, MAIN_H))
    if lito_panels:
        body.append(_lito_section(lito_panels, lito_top))

    svg_parts = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{PAGE_W}" height="{total_h}" '
        f'viewBox="0 0 {PAGE_W} {total_h}" font-family="Segoe UI, Arial, sans-serif" '
        f'data-seed="{_esc(seed)}" data-rng="{_esc(rng)}">',
        f'<title>{_esc(title)}</title>',
        '<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" '
        'markerWidth="5" markerHeight="5" orient="auto-start-reverse">'
        f'<path d="M 0 0 L 10 5 L 0 10 z" fill="{wiki_palette.OPPOSITE_ARROW_COLOR}"/>'
        '</marker></defs>',
        '<rect width="100%" height="100%" fill="#f7f8fa"/>',
        '<script><![CDATA[function togglePanel(id){var el=document.getElementById("panel-"+id);'
        'if(el){el.style.display=(el.style.display==="none")?"":"none";}}]]></script>',
        "\n".join(header_parts),
        "\n".join(body),
        '</svg>',
    ]
    svg = "\n".join(svg_parts) + "\n"
    if _RASTER_RE.search(svg):
        raise ValueError("итоговый SVG содержит растровые ссылки (<image>/data:image/.png)")
    out_path = Path(out_path)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(svg, encoding="utf-8", newline="\n")
    return {
        "out": str(out_path),
        "bytes": out_path.stat().st_size,
        "panel_counts": {
            "main": len(panels_main),
            "climate": len(panels_climate),
            "litoforms": len(lito_panels),
        },
        "raster_free": True,
        "width": PAGE_W,
        "height": total_h,
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Собрать один SVG со всеми картами прогона planet-gen")
    ap.add_argument("--run", required=True, help="каталог результата planetgen.cli (с report.json)")
    ap.add_argument("--out", required=True, help="куда записать итоговый SVG")
    ap.add_argument("--litoforms", default=None, help="litoforms.svg (для панелей литоформ)")
    ap.add_argument("--title", default=None)
    args = ap.parse_args(argv)
    report = build_gallery(Path(args.run), Path(args.out),
                           litoforms=Path(args.litoforms) if args.litoforms else None,
                           title=args.title)
    print(json.dumps(report, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
