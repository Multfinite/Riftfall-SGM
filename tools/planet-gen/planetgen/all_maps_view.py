"""Единая SVG-галерея всех карт прогона planet-gen.

Собирает один автономный SVG из каталога результата `planetgen.cli`:

* основные карты: плиты (crust), рельеф, вода, возраст коры, шейдинг;
* климат/океан/ветер: Кёппен, биомы, осадки, температура, течения,
  ветер (стрелки), поле скоростей (стрелки), морской лёд;
* литосферные особенности: панели из `litoforms.svg` (если файл передан),
  перекомпонованные в компактную сетку;
* атлас полей: все не-месячные поля из `maps/fields/*.json` (скалярные —
  цветовая карта, векторные — стрелки).

Карты читаются из данных прогона (field/GeoJSON), а не из тяжёлых
полноразмерных SVG, поэтому итоговый файл остаётся компактным и открывается
браузером. Полноразмерные карты остаются отдельными артефактами прогона.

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

try:
    import numpy as _np
except Exception:  # pragma: no cover - окружение без numpy
    _np = None

PAGE_W = 1888
MARGIN = 24
GAP = 24
TITLE_H = 22
LEGEND_H = 20
CONTENT_W = PAGE_W - 2 * MARGIN  # 1840

MAIN_COLS = 2
MAIN_W = (CONTENT_W - GAP) // MAIN_COLS  # 908
MAIN_H = MAIN_W // 2  # 454

ATLAS_COLS = 6
ATLAS_GAP = 12
ATLAS_W = (CONTENT_W - (ATLAS_COLS - 1) * ATLAS_GAP) // ATLAS_COLS  # 296
ATLAS_H = ATLAS_W // 2  # 148

LITO_COLS = 4
LITO_GAP = 16
LITO_SCALE = 0.70
LITO_W = int(600 * LITO_SCALE)  # 420
LITO_H = int(300 * LITO_SCALE)  # 210

SECTION_H = 46
HEADER_H = 86

# Палитры (интерполяция по опорным точкам).
VIRIDIS = ("#440154", "#3b528b", "#21918c", "#5ec962", "#fde725")
TEMP = ("#313695", "#4575b4", "#74add1", "#abd9e9", "#fee090", "#fdae61", "#f46d43", "#a50026")
PRECIP = ("#f7fbff", "#deebf7", "#c6dbef", "#9ecae1", "#6baed6", "#4292c6", "#2171b5", "#08519c", "#08306b")
ICE = ("#08306b", "#2171b5", "#6baed6", "#c6dbef", "#f7fbff")
AGE = ("#2c7bb6", "#abd9e9", "#ffffbf", "#fdae61", "#d7191c")
BATHY = ("#04101f", "#071d36", "#0b2743", "#123a5e", "#1a527c", "#256b95", "#3a8aad", "#63b0c6")
LAND = ("#6fae55", "#8cbb4e", "#b9c247", "#dfdf3f", "#f5c63a", "#f7a233", "#f2792c", "#e2331f", "#cf1a14")


def _esc(text) -> str:
    return str(text).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def _hex_to_rgb(color: str) -> tuple[int, int, int]:
    color = color.lstrip("#")
    return int(color[0:2], 16), int(color[2:4], 16), int(color[4:6], 16)


def _rgb_to_hex(rgb) -> str:
    return "#%02x%02x%02x" % tuple(max(0, min(255, int(round(v)))) for v in rgb)


def _ramp(color: str, stops) -> str:
    """Цвет из градиента stops по t ∈ [0, 1]."""
    t = max(0.0, min(1.0, float(color)))
    if len(stops) == 1:
        return stops[0]
    pos = t * (len(stops) - 1)
    idx = min(int(pos), len(stops) - 2)
    frac = pos - idx
    a = _hex_to_rgb(stops[idx])
    b = _hex_to_rgb(stops[idx + 1])
    return _rgb_to_hex(tuple(a[k] + (b[k] - a[k]) * frac for k in range(3)))


def _hsl_hex(value) -> str:
    """Детерминированный цвет категории из значения."""
    try:
        v = int(round(float(value) * 1000))
    except Exception:
        v = sum(ord(ch) for ch in str(value))
    h = ((v * 2654435761) & 0xFFFFFFFF) % 360
    s, l = 0.66, 0.56
    c = (1 - abs(2 * l - 1)) * s
    x = c * (1 - abs((h / 60.0) % 2 - 1))
    m = l - c / 2
    if h < 60:
        r, g, b = c, x, 0
    elif h < 120:
        r, g, b = x, c, 0
    elif h < 180:
        r, g, b = 0, c, x
    elif h < 240:
        r, g, b = 0, x, c
    elif h < 300:
        r, g, b = x, 0, c
    else:
        r, g, b = c, 0, x
    return _rgb_to_hex(((r + m) * 255, (g + m) * 255, (b + m) * 255))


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


def _ring_path(ring, w, h) -> str:
    pts = []
    for pt in ring:
        if not pt or len(pt) < 2:
            continue
        x, y = _proj(pt[0], pt[1], w, h)
        pts.append(f"{_num(x)},{_num(y)}")
    if len(pts) < 3:
        return ""
    return "M " + " L ".join(pts) + " Z"


def _polygon_path(poly, w, h) -> str:
    parts = []
    for ring in poly or []:
        d = _ring_path(ring, w, h)
        if d:
            parts.append(d)
    return " ".join(parts)


def _line_path(line, w, h) -> str:
    pts = []
    for pt in line:
        if not pt or len(pt) < 2:
            continue
        x, y = _proj(pt[0], pt[1], w, h)
        pts.append(f"{_num(x)},{_num(y)}")
    if len(pts) < 2:
        return ""
    return "M " + " L ".join(pts)


def _geojson_elements(path: Path, w: int, h: int, *,
                      default_color="#6b7c8f", color_prop="color",
                      line_width=1.1, point_r=2.0, fill=True) -> str:
    """Рендер GeoJSON-слоя в SVG-элементы панели w×h."""
    data = _load_json(path)
    polys: dict[str, list[str]] = {}
    lines: dict[str, list[str]] = {}
    points: dict[str, list[tuple[float, float]]] = {}

    def color_of(props):
        if isinstance(props, dict):
            c = props.get(color_prop)
            if isinstance(c, str) and c.startswith("#"):
                return c
        return default_color

    def emit(geom, color):
        if not isinstance(geom, dict):
            return
        gtype = geom.get("type")
        coords = geom.get("coordinates")
        if gtype == "GeometryCollection":
            for child in geom.get("geometries") or []:
                emit(child, color)
        elif gtype == "Polygon" and coords:
            d = _polygon_path(coords, w, h)
            if d:
                polys.setdefault(color, []).append(d)
        elif gtype == "MultiPolygon" and coords:
            for poly in coords:
                d = _polygon_path(poly, w, h)
                if d:
                    polys.setdefault(color, []).append(d)
        elif gtype == "LineString" and coords:
            d = _line_path(coords, w, h)
            if d:
                lines.setdefault(color, []).append(d)
        elif gtype == "MultiLineString" and coords:
            for line in coords:
                d = _line_path(line, w, h)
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
        emit(feat.get("geometry"), color_of(feat.get("properties")))

    out = []
    if fill:
        for color, parts in polys.items():
            out.append(f'<path d="{" ".join(parts)}" fill="{color}" '
                       f'fill-rule="evenodd" stroke="{color}" stroke-width="0.25"/>')
    for color, parts in lines.items():
        out.append(f'<path d="{" ".join(parts)}" fill="none" stroke="{color}" '
                   f'stroke-width="{line_width:g}" stroke-linecap="round" '
                   f'stroke-linejoin="round" opacity="0.92"/>')
    for color, pts in points.items():
        circles = "".join(
            f'<circle cx="{_num(x)}" cy="{_num(y)}" r="{point_r:g}" fill="{color}" '
            f'stroke="#20262e" stroke-width="0.25"/>'
            for x, y in pts[:4000]
        )
        out.append(circles)
    return "".join(out)


# ---------------------------------------------------------------------------
# Поля planet.field/1 -> компактные SVG-панели


def _field_index(run: Path) -> dict[str, Path]:
    index = {}
    fdir = run / "maps" / "fields"
    if not fdir.is_dir():
        return index
    for path in fdir.glob("*.json"):
        field_id = path.stem.split("@", 1)[0]
        index[field_id] = path
    return index


def _load_field(path: Path) -> dict:
    doc = _load_json(path)
    return doc


def _downsample_scalar(rows, gw: int, gh: int, categorical: bool = False):
    ny = len(rows)
    nx = len(rows[0]) if ny else 0
    if not ny or not nx:
        return []
    if _np is not None and gh <= ny and gw <= nx:
        try:
            arr = _np.asarray(rows, dtype=float)
            ys = (_np.arange(gh) * ny) // gh
            xs = (_np.arange(gw) * nx) // gw
            cy = _np.diff(_np.append(ys, ny))
            cx = _np.diff(_np.append(xs, nx))
            if categorical:
                sample = arr[ys + cy // 2][:, xs + cx // 2]
                return sample.tolist()
            sums = _np.add.reduceat(_np.add.reduceat(arr, ys, axis=0), xs, axis=1)
            counts = _np.outer(cy, cx)
            mean = sums / counts
            mean = _np.where(_np.isfinite(mean), mean, 0.0)
            return mean.tolist()
        except Exception:
            pass
    out = []
    for j in range(gh):
        j0 = j * ny // gh
        j1 = max(j0 + 1, (j + 1) * ny // gh)
        src_rows = rows[j0:j1]
        row = []
        for i in range(gw):
            i0 = i * nx // gw
            i1 = max(i0 + 1, (i + 1) * nx // gw)
            if categorical:
                counts = {}
                for r in src_rows:
                    for v in r[i0:i1]:
                        counts[v] = counts.get(v, 0) + 1
                row.append(max(counts, key=counts.get) if counts else 0.0)
            else:
                total = 0.0
                cnt = 0
                for r in src_rows:
                    for v in r[i0:i1]:
                        if v is not None and isinstance(v, (int, float)) and math.isfinite(v):
                            total += v
                            cnt += 1
                row.append(total / cnt if cnt else 0.0)
        out.append(row)
    return out


def _downsample_vector(u_rows, v_rows, gw: int, gh: int):
    ny = len(u_rows)
    nx = len(u_rows[0]) if ny else 0
    if not ny or not nx:
        return [], []
    if _np is not None and gh <= ny and gw <= nx:
        try:
            u = _np.asarray(u_rows, dtype=float)
            v = _np.asarray(v_rows, dtype=float)
            ys = (_np.arange(gh) * ny) // gh
            xs = (_np.arange(gw) * nx) // gw
            cy = _np.diff(_np.append(ys, ny))
            cx = _np.diff(_np.append(xs, nx))
            counts = _np.outer(cy, cx)
            su = _np.add.reduceat(_np.add.reduceat(u, ys, axis=0), xs, axis=1) / counts
            sv = _np.add.reduceat(_np.add.reduceat(v, ys, axis=0), xs, axis=1) / counts
            su = _np.where(_np.isfinite(su), su, 0.0)
            sv = _np.where(_np.isfinite(sv), sv, 0.0)
            return su.tolist(), sv.tolist()
        except Exception:
            pass
    out_u, out_v = [], []
    for j in range(gh):
        j0 = j * ny // gh
        j1 = max(j0 + 1, (j + 1) * ny // gh)
        ru, rv = [], []
        for i in range(gw):
            i0 = i * nx // gw
            i1 = max(i0 + 1, (i + 1) * nx // gw)
            su = sv = 0.0
            cnt = 0
            for jj in range(j0, j1):
                for ii in range(i0, i1):
                    uu = u_rows[jj][ii]
                    vv = v_rows[jj][ii]
                    if isinstance(uu, (int, float)) and isinstance(vv, (int, float)):
                        su += uu
                        sv += vv
                        cnt += 1
            ru.append(su / cnt if cnt else 0.0)
            rv.append(sv / cnt if cnt else 0.0)
        out_u.append(ru)
        out_v.append(rv)
    return out_u, out_v


def _field_varies(rows) -> bool:
    if not rows:
        return False
    if _np is not None:
        try:
            arr = _np.asarray(rows, dtype=float)
            finite = arr[_np.isfinite(arr)]
            if finite.size == 0:
                return False
            return bool(finite.max() != finite.min())
        except Exception:
            pass
    seen = None
    for row in rows:
        for v in row:
            if isinstance(v, (int, float)) and math.isfinite(v):
                if seen is None:
                    seen = v
                elif v != seen:
                    return True
    return False


def _is_categorical(field_id: str, grid_rows) -> bool:
    fid = field_id.lower()
    if any(key in fid for key in ("_id", ".kind", "koppen", "biome_id",
                                  "crust_type", "boundary_type", "basin_type",
                                  "province_type", "lithology_class", "ore_class",
                                  "flow_direction", "mask")):
        return True
    sample = []
    ny = len(grid_rows)
    step_j = max(1, ny // 12)
    for j in range(0, ny, step_j):
        row = grid_rows[j]
        step_i = max(1, len(row) // 16)
        sample.extend(row[::step_i])
    vals = [v for v in sample if isinstance(v, (int, float)) and math.isfinite(v)]
    if not vals:
        return False
    if not (all(abs(v - round(v)) < 1e-6 for v in vals) and len(set(vals)) <= 24):
        return False
    # Непрерывное целочисленное поле с широким диапазоном (например, секунды
    # возраста коры) — не категория; категория — код/маска/небольшой набор.
    if max(vals) - min(vals) > 64:
        return False
    return True


def _palette_for(field_id: str, units: str):
    fid = field_id.lower()
    if "relief" in fid or "elev" in fid:
        return "relief"
    if "temperature" in fid or "tmax" in fid or "tmin" in fid or units == "degC":
        return "temperature"
    if "precip" in fid or "pann" in fid or "pth" in fid or "moisture" in fid or units == "mm/year":
        return "precip"
    if "sea_ice" in fid or "ice" in fid:
        return "ice"
    if "crust_age" in fid:
        return "age"
    return "viridis"


def _color_for_value(field_id: str, units: str, value: float, vmin: float, vmax: float) -> str:
    t = 0.0 if vmax <= vmin else (float(value) - vmin) / (vmax - vmin)
    kind = _palette_for(field_id, units)
    if kind == "relief":
        # Гипсометрическая шкала: океан/суша через svgout, если доступен.
        try:
            from .svgout import band_color_exact
            return band_color_exact(value)
        except Exception:
            if value < 0:
                return _ramp(max(0.0, min(1.0, (value + 8000.0) / 8000.0)), BATHY)
            return _ramp(max(0.0, min(1.0, value / 4000.0)), LAND)
    stops = {"temperature": TEMP, "precip": PRECIP, "ice": ICE,
             "age": AGE}.get(kind, VIRIDIS)
    return _ramp(t, stops)


def _runs_path(rows, pw: int, ph: int) -> dict[str, list[str]]:
    """Строки пикселей -> {цвет: [path-фрагменты]} (слияние по горизонтали)."""
    gh = len(rows)
    gw = len(rows[0]) if gh else 0
    out: dict[str, list[str]] = {}
    if not gw or not gh:
        return out
    cw = pw / gw
    ch = ph / gh
    for j, row in enumerate(rows):
        y = j * ch
        i = 0
        while i < gw:
            color = row[i]
            k = i + 1
            while k < gw and row[k] == color:
                k += 1
            out.setdefault(color, []).append(
                f"M {_num(i * cw)},{_num(y)} h {_num((k - i) * cw)} v {_num(ch)} "
                f"h -{_num((k - i) * cw)} Z"
            )
            i = k
    return out


def _categorical_colors(rows) -> tuple[dict, int]:
    values = {v for row in rows for v in row}
    ordered = sorted(values, key=lambda v: (isinstance(v, str), str(v) if isinstance(v, str) else float(v)))
    if len(ordered) <= 1:
        return {v: "#e3e7ec" for v in ordered}, len(ordered)
    palette = ["#2c7fb8", "#f28e2b", "#59a14f", "#e15759", "#b07aa1", "#edc948",
               "#76b7b2", "#ff9da7", "#9c755f", "#4e79a7", "#8c6d31", "#ad494a"]
    mapping = {}
    idx = 0
    for v in ordered:
        if isinstance(v, (int, float)) and abs(float(v)) < 1e-9:
            mapping[v] = "#e9edf1"
        else:
            mapping[v] = palette[idx % len(palette)]
            idx += 1
    return mapping, len(ordered)


def _scalar_panel(field_doc: dict, field_id: str, pw: int, ph: int,
                  gw: int, gh: int, *, quantize: int = 24,
                  palette_override: str | None = None) -> tuple[str, str]:
    """Вернуть (svg-элементы панели, подпись-легенда)."""
    grid = field_doc.get("grid") or {}
    rows = (field_doc.get("data") or {}).get("v")
    units = str(field_doc.get("units") or "")
    if not rows:
        return "", "нет данных"
    categorical = _is_categorical(field_id, rows)
    small = _downsample_scalar(rows, gw, gh, categorical=categorical)
    if categorical:
        colors, distinct = _categorical_colors(small)
        colored = [[colors[v] for v in row] for row in small]
        if distinct <= 1:
            legend = f"{field_id} · константа {next(iter(colors), '—')} · {units or '—'}"
        else:
            legend = f"{field_id} · категорий: {distinct} · {units or '—'}"
        runs = _runs_path(colored, pw, ph)
        elems = "".join(
            f'<path d="{" ".join(parts)}" fill="{color}" shape-rendering="crispEdges"/>'
            for color, parts in runs.items()
        )
        return elems, legend

    vals = [v for row in small for v in row if isinstance(v, (int, float)) and math.isfinite(v)]
    if not vals:
        return "", "нет конечных значений"
    vals_sorted = sorted(vals)
    lo = vals_sorted[int(0.02 * (len(vals_sorted) - 1))]
    hi = vals_sorted[int(0.98 * (len(vals_sorted) - 1))]
    if hi <= lo:
        lo, hi = min(vals), max(vals)
    use_relief = palette_override == "relief" or _palette_for(field_id, units) == "relief"
    colored = []
    for row in small:
        out_row = []
        for v in row:
            if not isinstance(v, (int, float)) or not math.isfinite(v):
                out_row.append("#eef1f4")
                continue
            t = 0.0 if hi <= lo else max(0.0, min(1.0, (v - lo) / (hi - lo)))
            if quantize > 1:
                t = round(t * (quantize - 1)) / (quantize - 1)
            if use_relief:
                try:
                    from .svgout import band_color_exact
                    color = band_color_exact(v)
                except Exception:
                    color = _ramp(t, LAND)
            else:
                stops = {"temperature": TEMP, "precip": PRECIP, "ice": ICE,
                         "age": AGE}.get(palette_override or _palette_for(field_id, units), VIRIDIS)
                color = _ramp(t, stops)
            out_row.append(color)
        colored.append(out_row)
    runs = _runs_path(colored, pw, ph)
    elems = "".join(
        f'<path d="{" ".join(parts)}" fill="{color}" shape-rendering="crispEdges"/>'
        for color, parts in runs.items()
    )
    if field_id == "geo.crust_age_s":
        legend = (f"{field_id} · {_fmt_val(lo / 3.15576e16)} … "
                  f"{_fmt_val(hi / 3.15576e16)} Ga")
    elif units == "1":
        legend = f"{field_id} · {_fmt_val(lo)} … {_fmt_val(hi)} (доля)"
    else:
        legend = f"{field_id} · {_fmt_val(lo)} … {_fmt_val(hi)} {units}".strip()
    return elems, legend


def _fmt_val(v: float) -> str:
    av = abs(v)
    if av >= 1000:
        return f"{v:,.0f}".replace(",", " ")
    if av >= 10:
        return f"{v:.1f}".rstrip("0").rstrip(".")
    if av >= 0.01:
        return f"{v:.2f}".rstrip("0").rstrip(".")
    return f"{v:.3g}"


def _vector_panel(field_doc: dict, field_id: str, pw: int, ph: int,
                  arrows_x: int = 44, arrows_y: int = 22) -> tuple[str, str]:
    data = field_doc.get("data") or {}
    u_rows, v_rows = data.get("u"), data.get("v")
    units = str(field_doc.get("units") or "")
    if not u_rows or not v_rows:
        return "", "нет данных"
    u, v = _downsample_vector(u_rows, v_rows, arrows_x, arrows_y)
    speeds = [math.hypot(u[j][i], v[j][i]) for j in range(arrows_y) for i in range(arrows_x)]
    finite = sorted(s for s in speeds if math.isfinite(s))
    if not finite:
        return "", "нет конечных значений"
    smax = finite[int(0.97 * (len(finite) - 1))] or max(finite) or 1.0
    bins = 5
    ramp = VIRIDIS if "current" not in field_id.lower() else ("#2b83ba", "#abdda4", "#ffffbf", "#fdae61", "#d7191c")
    colors = [_ramp(k / (bins - 1), ramp) for k in range(bins)]
    paths = {c: [] for c in colors}
    cw, ch = pw / arrows_x, ph / arrows_y
    for j in range(arrows_y):
        for i in range(arrows_x):
            uu, vv = u[j][i], v[j][i]
            if not (math.isfinite(uu) and math.isfinite(vv)):
                continue
            sp = math.hypot(uu, vv)
            if sp < 1e-9:
                continue
            x0 = (i + 0.5) * cw
            y0 = (j + 0.5) * ch
            scale = min(1.0, sp / smax) * 0.42
            dx = (uu / sp) * cw * scale
            dy = -(vv / sp) * ch * scale
            x1, y1 = x0 + dx, y0 + dy
            if math.hypot(dx, dy) < 1.0:
                continue
            # наконечник
            ang = math.atan2(dy, dx)
            hl = max(2.0, math.hypot(dx, dy) * 0.32)
            hx1 = x1 - hl * math.cos(ang - 0.5)
            hy1 = y1 - hl * math.sin(ang - 0.5)
            hx2 = x1 - hl * math.cos(ang + 0.5)
            hy2 = y1 - hl * math.sin(ang + 0.5)
            bin_idx = min(bins - 1, int(sp / smax * bins)) if smax > 0 else 0
            color = colors[bin_idx]
            paths[color].append(
                f"M {_num(x0)},{_num(y0)} L {_num(x1)},{_num(y1)} "
                f"M {_num(x1)},{_num(y1)} L {_num(hx1)},{_num(hy1)} "
                f"M {_num(x1)},{_num(y1)} L {_num(hx2)},{_num(hy2)}"
            )
    elems = "".join(
        f'<path d="{" ".join(parts)}" fill="none" stroke="{color}" '
        f'stroke-width="1.0" stroke-linecap="round" opacity="0.9"/>'
        for color, parts in paths.items() if parts
    )
    legend = f"{field_id} · стрелки, макс. ~{_fmt_val(smax)} {units}".strip()
    return elems, legend


def _hillshade_panel(relief_doc: dict, pw: int, ph: int, gw: int = 300, gh: int = 150) -> tuple[str, str]:
    rows = (relief_doc.get("data") or {}).get("v")
    if not rows:
        return "", "нет relief.height"
    small = _downsample_scalar(rows, gw, gh)
    ny = len(small)
    nx = len(small[0]) if ny else 0
    if not nx or not ny:
        return "", "нет данных"
    vals = [small[j][i] for j in range(ny) for i in range(nx)]
    vmin, vmax = min(vals), max(vals)
    zscale = 6.0 / max(1.0, (vmax - vmin) or 1.0)
    colored = []
    for j in range(ny):
        row = []
        jm = (j - 1) % ny
        jp = (j + 1) % ny
        for i in range(nx):
            im = (i - 1) % nx
            ip = (i + 1) % nx
            dzdx = (small[j][ip] - small[j][im]) * zscale
            dzdy = (small[jp][i] - small[jm][i]) * zscale
            # свет с северо-запада
            nxv, nyv, nzv = -dzdx, -dzdy, 1.0
            norm = math.sqrt(nxv * nxv + nyv * nyv + nzv * nzv) or 1.0
            lx, ly, lz = -0.5, 0.5, 0.7071
            shade = max(0.0, (nxv * lx + nyv * ly + nzv * lz) / norm)
            t = round(shade * 15) / 15.0
            row.append(_ramp(t, ("#0b1220", "#5b6570", "#ffffff")))
        colored.append(row)
    runs = _runs_path(colored, pw, ph)
    elems = "".join(
        f'<path d="{" ".join(parts)}" fill="{color}" shape-rendering="crispEdges"/>'
        for color, parts in runs.items()
    )
    return elems, "relief-hillshade (расчёт из relief.height, свет СЗ)"


def _water_panel(index: dict[str, Path], pw: int, ph: int, gw: int = 360, gh: int = 180) -> tuple[str, str]:
    """Вода из полей: water.mask + river_mask/lake_id (без тяжёлых GeoJSON)."""
    def rows_of(fid):
        p = index.get(fid)
        if not p:
            return None
        doc = _load_field(p)
        return (doc.get("data") or {}).get("v")

    mask = rows_of("water.mask")
    if not mask:
        return "", "нет water.mask"
    small_mask = _downsample_scalar(mask, gw, gh)
    river = rows_of("water.river_mask")
    lake = rows_of("water.lake_id")
    small_river = _downsample_scalar(river, gw, gh) if river else None
    small_lake = _downsample_scalar(lake, gw, gh) if lake else None
    colored = []
    for j in range(gh):
        row = []
        for i in range(gw):
            water = small_mask[j][i] >= 0.5
            color = "#1f5f8b" if water else "#e6e1d3"
            if not water and small_lake and small_lake[j][i] > 0:
                color = "#2f9bd6"
            if not water and small_river and small_river[j][i] > 0:
                color = "#2f9bd6"
            row.append(color)
        colored.append(row)
    runs = _runs_path(colored, pw, ph)
    elems = "".join(
        f'<path d="{" ".join(parts)}" fill="{color}" shape-rendering="crispEdges"/>'
        for color, parts in runs.items()
    )
    return elems, "вода: океан (синий), суша (бежевый), реки/озёра (голубой)"


def _plates_panel(run: Path, pw: int, ph: int) -> tuple[str, str]:
    path = run / "maps" / "plates.geojson"
    if not path.exists():
        return "", "нет plates.geojson"
    data = _load_json(path)
    colors = {"continental": "#6f9e5a", "oceanic": "#2f6f9f", "mixed": "#8a8f7a"}
    groups: dict[str, list[str]] = {}
    for feat in data.get("features", []) or []:
        props = feat.get("properties") or {}
        crust = props.get("crust", "mixed")
        color = colors.get(crust, "#8a8f7a")
        geom = feat.get("geometry") or {}
        if geom.get("type") == "MultiPolygon":
            for poly in geom.get("coordinates") or []:
                d = _polygon_path(poly, pw, ph)
                if d:
                    groups.setdefault(color, []).append(d)
        elif geom.get("type") == "Polygon":
            d = _polygon_path(geom.get("coordinates") or [], pw, ph)
            if d:
                groups.setdefault(color, []).append(d)
    elems = "".join(
        f'<path d="{" ".join(parts)}" fill="{color}" fill-rule="evenodd" '
        f'stroke="#101820" stroke-width="0.35"/>'
        for color, parts in groups.items()
    )
    count = len(data.get("features", []) or [])
    return elems, f"плиты (crust): континент/океан/смешанная · {count} шт."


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
    block_h = (TITLE_H + 300 + LEGEND_H) * LITO_SCALE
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
        new_y = section_top + SECTION_H + row * (block_h + 10)
        parts.append(
            f'<g transform="translate({_num(new_x)},{_num(new_y)}) '
            f'scale({LITO_SCALE}) translate({-old_x},{-old_y})">{chunk}</g>'
        )
    return "\n".join(parts)


# ---------------------------------------------------------------------------
# Сборка страницы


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
    field_index = _field_index(run)

    panels_main: list[tuple[str, str, str]] = []  # (title, elems, legend)

    # 1. Плиты
    elems, legend = _plates_panel(run, MAIN_W, MAIN_H)
    if elems:
        panels_main.append(("Плиты (тектоника, crust)", elems, legend))
    # 2. Рельеф
    relief_doc = None
    if "relief.height" in field_index:
        relief_doc = _load_field(field_index["relief.height"])
        elems, legend = _scalar_panel(relief_doc, "relief.height", MAIN_W, MAIN_H,
                                      360, 180, quantize=36, palette_override="relief")
        panels_main.append(("Рельеф (высоты, гипсометрия)", elems, legend))
    # 3. Вода
    elems, legend = _water_panel(field_index, MAIN_W, MAIN_H)
    if elems:
        panels_main.append(("Вода (океан, реки, озёра)", elems, legend))
    # 4. Возраст коры (только если поле не константа; в field-export бывает 0)
    if "geo.crust_age_s" in field_index:
        doc = _load_field(field_index["geo.crust_age_s"])
        vrows = (doc.get("data") or {}).get("v") or []
        if _field_varies(vrows):
            elems, legend = _scalar_panel(doc, "geo.crust_age_s", MAIN_W, MAIN_H,
                                          300, 150, quantize=24, palette_override="age")
            panels_main.append(("Возраст коры", elems, legend))
    # 5. Шейдинг
    if relief_doc is not None:
        elems, legend = _hillshade_panel(relief_doc, MAIN_W, MAIN_H)
        if elems:
            panels_main.append(("Шейдинг рельефа", elems, legend))
    # 6. Морской лёд
    if "ice.sea_ice_fraction" in field_index:
        doc = _load_field(field_index["ice.sea_ice_fraction"])
        elems, legend = _scalar_panel(doc, "ice.sea_ice_fraction", MAIN_W, MAIN_H,
                                      300, 150, quantize=20, palette_override="ice")
        panels_main.append(("Морской лёд (доля, annual)", elems, legend))

    # Климат / океан / ветер
    panels_climate: list[tuple[str, str, str]] = []
    climate_specs = [
        ("Климат Кёппена", "maps/climate/koppen.geojson", "color", 1.0),
        ("Биомы", "maps/climate/biomes.geojson", "color", 1.0),
        ("Осадки (годовые)", "maps/climate/precipitation-annual.geojson", "color", 1.0),
        ("Температура (годовая)", "maps/climate/temperature-annual.geojson", "color", 1.0),
    ]
    for label, rel, prop, lw in climate_specs:
        path = run / rel
        if path.exists():
            elems = _geojson_elements(path, MAIN_W, MAIN_H, color_prop=prop, line_width=lw)
            panels_climate.append((label, elems, Path(rel).name))
    currents_path = run / "maps" / "currents-lines.geojson"
    if currents_path.exists():
        elems = _geojson_elements(currents_path, MAIN_W, MAIN_H, color_prop="color",
                                  line_width=1.4, fill=False)
        panels_climate.append(("Течения (тёплые/холодные/нейтральные)", elems, "currents-lines.geojson"))
    if "wind.annual" in field_index:
        doc = _load_field(field_index["wind.annual"])
        elems, legend = _vector_panel(doc, "wind.annual", MAIN_W, MAIN_H)
        if elems:
            panels_climate.append(("Ветер (годовое поле, стрелки)", elems, legend))
    if "spin.velocity" in field_index:
        doc = _load_field(field_index["spin.velocity"])
        elems, legend = _vector_panel(doc, "spin.velocity", MAIN_W, MAIN_H)
        if elems:
            panels_climate.append(("Поле скоростей (стрелки)", elems, legend))
    if "ice.thickness_m" in field_index:
        doc = _load_field(field_index["ice.thickness_m"])
        elems, legend = _scalar_panel(doc, "ice.thickness_m", MAIN_W, MAIN_H,
                                      300, 150, quantize=20, palette_override="ice")
        panels_climate.append(("Толщина морского льда (annual)", elems, legend))

    # Атлас полей: все не-месячные поля, кроме уже показанных в основных
    shown = {"relief.height", "water.mask", "geo.crust_age_s", "ice.sea_ice_fraction",
             "wind.annual", "spin.velocity"}
    atlas_fields = sorted(fid for fid in field_index
                          if ".month." not in fid and fid not in shown)
    # гео-идентификаторы (geo.*_id и т.п.) тоже полезны, но исключаем
    # технические маски без карты? оставляем все — это атлас.
    panels_atlas: list[tuple[str, str, str]] = []
    for fid in atlas_fields:
        try:
            doc = _load_field(field_index[fid])
        except Exception as exc:  # noqa: BLE001
            panels_atlas.append((fid, "", f"ошибка чтения: {exc}"))
            continue
        if doc.get("kind") == "vector":
            elems, legend = _vector_panel(doc, fid, ATLAS_W, ATLAS_H,
                                          arrows_x=26, arrows_y=13)
        else:
            elems, legend = _scalar_panel(doc, fid, ATLAS_W, ATLAS_H,
                                          120, 60, quantize=16)
        panels_atlas.append((fid, elems, legend))

    # Разметка страницы: сначала считаем высоты секций.
    def grid_height(panels, cols, pw, ph, gap_x=GAP, gap_y=GAP):
        if not panels:
            return 0
        rows = (len(panels) + cols - 1) // cols
        block_h = TITLE_H + ph + LEGEND_H
        return SECTION_H + rows * block_h + (rows - 1) * gap_y + 8

    h_main = grid_height(panels_main, MAIN_COLS, MAIN_W, MAIN_H)
    h_climate = grid_height(panels_climate, MAIN_COLS, MAIN_W, MAIN_H)
    h_atlas = grid_height(panels_atlas, ATLAS_COLS, ATLAS_W, ATLAS_H,
                          gap_x=ATLAS_GAP, gap_y=10)

    lito_panels = []
    if litoforms is not None and Path(litoforms).exists():
        lito_path = Path(litoforms)
        lito_panels = [(idx, chunk) for idx, chunk in sorted(_parse_lito_panels(lito_path).items())
                       if idx >= 2]
    lito_block_h = (TITLE_H + 300 + LEGEND_H) * LITO_SCALE
    h_lito = (SECTION_H + ((len(lito_panels) + LITO_COLS - 1) // LITO_COLS)
              * (lito_block_h + 10) + 6) if lito_panels else 0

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
    atlas_top = y
    y += h_atlas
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
        f"литоформы {len(lito_panels)} · поля {len(panels_atlas)}",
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
            if legend:
                out.append(_text(x, py + TITLE_H + ph + 14, legend, size=10, fill="#5a6570"))
        return "\n".join(out)

    if panels_main:
        body.append(add_section(main_top, f"Основные карты ({len(panels_main)})",
                                panels_main, MAIN_COLS, MAIN_W, MAIN_H))
    if panels_climate:
        body.append(add_section(climate_top, f"Климат, океан и ветер ({len(panels_climate)})",
                                panels_climate, MAIN_COLS, MAIN_W, MAIN_H))
    if lito_panels:
        body.append(_lito_section(lito_panels, lito_top))
    if panels_atlas:
        body.append(add_section(atlas_top, f"Атлас полей ({len(panels_atlas)})",
                                panels_atlas, ATLAS_COLS, ATLAS_W, ATLAS_H,
                                gap_x=ATLAS_GAP, gap_y=10))

    svg_parts = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{PAGE_W}" height="{total_h}" '
        f'viewBox="0 0 {PAGE_W} {total_h}" font-family="Segoe UI, Arial, sans-serif" '
        f'data-seed="{_esc(seed)}" data-rng="{_esc(rng)}">',
        f'<title>{_esc(title)}</title>',
        '<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" '
        'markerWidth="5" markerHeight="5" orient="auto-start-reverse">'
        '<path d="M 0 0 L 10 5 L 0 10 z" fill="#c0392b"/></marker></defs>',
        '<rect width="100%" height="100%" fill="#f7f8fa"/>',
        '<script><![CDATA[function togglePanel(id){var el=document.getElementById("panel-"+id);'
        'if(el){el.style.display=(el.style.display==="none")?"":"none";}}]]></script>',
        "\n".join(header_parts),
        "\n".join(body),
        '</svg>',
    ]
    svg = "\n".join(svg_parts) + "\n"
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
            "fields": len(panels_atlas),
        },
        "width": PAGE_W,
        "height": total_h,
        "field_count": len(field_index),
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
