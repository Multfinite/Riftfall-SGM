"""SVG-просмотрщик карт планеты: литосферные особенности и скорости плит.

Строит один автономный SVG-файл из `planet.state/1`:

* панель рельефа со стрелками скоростей плит (конец стрелки — положение через
  1 млн лет по модели Эйлера: поворот вокруг полюса на `omega·Δt`);
* панель возраста коры (изохроны);
* сводная карта litoform-особенностей;
* по панели на каждую особенность каталога (пустая честно помечена).

Все карты — векторные; файл читается любым SVG-просмотрщиком, заголовки
панелей кликабельны (скрыть/показать) при просмотре в браузере.

CLI:
    python -m planetgen.litoform_view --state state.latest.json --out litoforms.svg
"""
from __future__ import annotations

import argparse
import json
import math
import re
from pathlib import Path

from .isobands import build_bands
from .litoform_maps import LITOFORM_TYPES
from .state_export import CRUST_TYPE_NAMES, PROVINCE_TYPE_NAMES

PANEL_W = 600
PANEL_H = 300
MARGIN = 16
TITLE_H = 22
LEGEND_H = 22
HEADER_H = 64
ARROW_PX_PER_DEG = 30.0

# Код границы -> litoform, который эта граница означает.
BOUNDARY_TO_LITOFORM = {
    1: "MidOceanRidge", 2: "OrogenicBelt", 3: "SubductionZone", 4: "Suture",
    5: "Transform", 6: "PassiveContinentalBoundary", 7: "FractureZone",
    10: "IslandArc", 11: "IslandArc",
}

# Межплитные границы и фаулты, которые в vector-native ядре существуют только
# как векторные дуги относительного движения плит. Для них запрещён откат на
# растровый контур/точки: нет векторной дуги — панель пуста, а не пиксельная
# маска, выданная за границу. OrogenicBelt/PassiveContinentalBoundary — широкие
# зоны/внутриплитные окраины, а не одиночные Эйлеровы дуги, поэтому в этот набор
# не входят (для них нужны отдельные полигональные векторные источники).
MOTION_ARC_LITOFORMS = frozenset({
    "MidOceanRidge", "ContinentalRift", "SubductionZone",
    "Suture", "FractureZone", "Transform",
})


def _layer(state, layer, field):
    obj = (state.get("layers", {}).get(layer, {}) or {}).get(field)
    return obj.get("data") if isinstance(obj, dict) else None


def _grid(state, *candidates):
    for layer, field in candidates:
        data = _layer(state, layer, field)
        if isinstance(data, list) and data and isinstance(data[0], list):
            return data
    return None


def _shape(state):
    grid = state.get("grid") or {}
    nx, ny = int(grid.get("nx") or 0), int(grid.get("ny") or 0)
    if ny and nx:
        return ny, nx
    for layer in ("static", "initial", "diagnostic"):
        for obj in (state.get("layers", {}).get(layer, {}) or {}).values():
            data = obj.get("data") if isinstance(obj, dict) else None
            if isinstance(data, list) and data and isinstance(data[0], list):
                return len(data), len(data[0])
    return 0, 0


def _to_ny_nx(grid, ny, nx):
    if grid is None:
        return None
    out = []
    for j in range(ny):
        src = grid[min(j, len(grid) - 1)]
        row = []
        for i in range(nx):
            row.append(src[min(i, len(src) - 1)])
        out.append(row)
    return out


def derive_litoform_masks(state) -> tuple[dict[str, list[list[int]]], dict[str, str]]:
    """Маски особенностей из реальных полей state; причина отсутствия — честно."""
    ny, nx = _shape(state)
    masks: dict[str, list[list[int]]] = {name: [[0] * nx for _ in range(ny)] for name in LITOFORM_TYPES}
    notes: dict[str, str] = {}

    province = _to_ny_nx(_grid(state, ("static", "lithosphere.province_type")), ny, nx)
    crust = _to_ny_nx(_grid(state, ("static", "lithosphere.crust_type")), ny, nx)
    boundary = _to_ny_nx(_grid(state, ("diagnostic", "lithosphere.boundary_type")), ny, nx)
    fault_id = _to_ny_nx(_grid(state, ("static", "lithosphere.fault_id")), ny, nx)
    basin_id = _to_ny_nx(_grid(state, ("static", "lithosphere.basin_id")), ny, nx)
    ocean = _to_ny_nx(_grid(state, ("static", "ocean_mask")), ny, nx)

    def fill(name, predicate):
        if name not in masks:
            return
        row_grid = masks[name]
        for j in range(ny):
            for i in range(nx):
                row_grid[j][i] = 1 if predicate(j, i) else 0

    if province is not None:
        fill("Craton", lambda j, i: int(province[j][i]) == PROVINCE_TYPE_NAMES.index("craton"))
        fill("ContinentalFragment", lambda j, i: int(province[j][i]) == PROVINCE_TYPE_NAMES.index("terrane"))
    else:
        notes["Craton"] = notes["ContinentalFragment"] = "нет province_type в state"
    if crust is not None:
        fill("OceanicCrust", lambda j, i: int(crust[j][i]) == CRUST_TYPE_NAMES.index("oceanic"))
        fill("ContinentalCrust", lambda j, i: int(crust[j][i]) == CRUST_TYPE_NAMES.index("continental"))
        fill("TransitionalCrust", lambda j, i: int(crust[j][i]) == CRUST_TYPE_NAMES.index("mixed"))
    if boundary is not None:
        continental = ([[int(crust[j][i]) == CRUST_TYPE_NAMES.index("continental") for i in range(nx)]
                        for j in range(ny)] if crust is not None else [[False] * nx for _ in range(ny)])
        for code, name in BOUNDARY_TO_LITOFORM.items():
            if name == "MidOceanRidge":
                # дивергентная граница на континентальной коре — рифт, на океанической — хребет
                fill("MidOceanRidge", lambda j, i, code=code: int(boundary[j][i]) == code and not continental[j][i])
                fill("ContinentalRift", lambda j, i, code=code: int(boundary[j][i]) == code and continental[j][i])
            else:
                fill(name, lambda j, i, code=code: int(boundary[j][i]) == code)
    else:
        notes["SubductionZone"] = "нет boundary_type в state"
    if fault_id is not None:
        fill("Fault", lambda j, i: float(fault_id[j][i]) > 0)
    if basin_id is not None:
        fill("Basin", lambda j, i: float(basin_id[j][i]) > 0)
    if ocean is not None:
        fill("Coastline", lambda j, i: _coast(ocean, j, i, ny, nx))
    # Изохроны: линии смены возрастных полос коры (данные crust_age_s есть всегда).
    age = _to_ny_nx(_grid(state, ("static", "lithosphere.crust_age_s")), ny, nx)
    if age is not None:
        amax = max((float(v) for row in age for v in row), default=0.0)
        bands = 8
        band = [[min(bands - 1, int(bands * float(age[j][i]) / amax)) if amax > 0 else 0
                 for i in range(nx)] for j in range(ny)]
        fill("Isochron", lambda j, i: (band[j][i] != band[j][(i + 1) % nx]
                                      or band[j][i] != band[min(ny - 1, j + 1)][i]))

    # Особенности, у которых есть собственное поле в state (генератор §features).
    for name, field in {
        "ExtendedContinentalCrust": "lithosphere.extended_continental_crust",
        "IslandArc": "lithosphere.island_arc_id",
        "SlabEdge": "lithosphere.slab_edge",
        "Ophiolite": "lithosphere.ophiolite_id",
        "Volcano": "lithosphere.volcano_id",
        "Pluton": "lithosphere.pluton_id",
        "LargeIgneousProvince": "lithosphere.large_igneous_province_id",
        "AseismicRidge": "lithosphere.aseismic_ridge",
        "TerraneBoundary": "lithosphere.terrane_boundary",
        "HotSpot": "lithosphere.hot_spot_id",
        "HotSpotTrail": "lithosphere.hot_spot_trail_id",
        "Seamount": "lithosphere.seamount_id",
        "ContinentalFragment": "lithosphere.terrane_id",
        "TransitionalCrust": "lithosphere.transitional_crust",
        "Transform": "lithosphere.transform_boundary",
        "OrogenicBelt": "lithosphere.orogenic_belt",
        "PassiveContinentalBoundary": "lithosphere.passive_margin",
    }.items():
        grid = _to_ny_nx(_grid(state, ("static", field)), ny, nx)
        if grid is not None:
            fill(name, lambda j, i, g=grid: float(g[j][i]) > 0)
            notes.pop(name, None)

    for name in LITOFORM_TYPES:
        if name not in notes and not any(any(r) for r in masks[name]):
            notes[name] = "нет данных в state"
    return masks, notes


def _coast(ocean, j, i, ny, nx):
    here = float(ocean[j][i]) > 0.5
    for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        jj, ii = j + dj, (i + di) % nx
        if 0 <= jj < ny and (float(ocean[jj][ii]) > 0.5) != here:
            return True
    return False


def _unit(lat_deg, lon_deg):
    lat = math.radians(lat_deg)
    lon = math.radians(lon_deg)
    return (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))


def _lat_lon(v):
    x, y, z = v
    return math.degrees(math.asin(max(-1.0, min(1.0, z)))), math.degrees(math.atan2(y, x))


def _rotate(v, axis, angle):
    """Формула Родрига: поворот вектора вокруг оси на угол."""
    ax, ay, az = axis
    cross = (ay * v[2] - az * v[1], az * v[0] - ax * v[2], ax * v[1] - ay * v[0])
    dot = ax * v[0] + ay * v[1] + az * v[2]
    c, s = math.cos(angle), math.sin(angle)
    return (v[0] * c + cross[0] * s + ax * dot * (1 - c),
            v[1] * c + cross[1] * s + ay * dot * (1 - c),
            v[2] * c + cross[2] * s + az * dot * (1 - c))


def plate_motion(state, dt_my: float = 1.0) -> list[dict]:
    """Смещение каждой плиты за `dt_my` млн лет по полю Эйлера.

    Начало — центр масс плиты (по её клеткам), конец — повёрнутое положение.
    """
    ny, nx = _shape(state)
    plate_grid = _to_ny_nx(_grid(state, ("static", "lithosphere.plate_id")), ny, nx)
    table = _layer(state, "static", "lithosphere.plates")
    if plate_grid is None or not isinstance(table, list):
        return []
    by_id = {}
    for rec in table:
        if isinstance(rec, dict) and rec.get("type") == "plate":
            by_id[int(rec.get("plateId") or 0)] = rec
    sums: dict[int, list[float]] = {}
    for j in range(ny):
        lat = 90.0 - 180.0 * (j + 0.5) / ny
        for i in range(nx):
            pid = int(plate_grid[j][i])
            if pid <= 0:
                continue
            lon = -180.0 + 360.0 * (i + 0.5) / nx
            u = _unit(lat, lon)
            acc = sums.setdefault(pid, [0.0, 0.0, 0.0])
            for k in range(3):
                acc[k] += u[k]
    arrows = []
    for pid, acc in sorted(sums.items()):
        norm = math.sqrt(sum(v * v for v in acc))
        if norm < 1e-12:
            continue
        centre = tuple(v / norm for v in acc)
        rec = by_id.get(pid, {})
        pole_lat = float(rec.get("poleLat") or 0.0)
        pole_lon = float(rec.get("poleLon") or 0.0)
        omega = float(rec.get("omegaDegMy") or 0.0)
        axis = _unit(pole_lat, pole_lon)
        moved = _rotate(centre, axis, math.radians(omega * dt_my))
        lat0, lon0 = _lat_lon(centre)
        lat1, lon1 = _lat_lon(moved)
        arrows.append({
            "plateId": pid, "lat0": lat0, "lon0": lon0, "lat1": lat1, "lon1": lon1,
            "omegaDegMy": omega, "poleLat": pole_lat, "poleLon": pole_lon,
            "displacementDeg": math.degrees(math.acos(max(-1.0, min(1.0, sum(a * b for a, b in zip(centre, moved)))))),
            "dtMy": dt_my,
        })
    return arrows


def _project(lat, lon, w, h):
    return ((lon + 180.0) / 360.0 * w, (90.0 - lat) / 180.0 * h)


def _arrow_segments(x0, y0, x1, y1, w):
    """Отрезок стрелки с учётом шва карты: при переходе через край — две части."""
    while x1 - x0 > w / 2:
        x1 -= w
    while x0 - x1 > w / 2:
        x1 += w
    if 0 <= x0 <= w and 0 <= x1 <= w:
        return [((x0, y0), (x1, y1))]
    if x0 < 0 or x1 < 0:
        x0, x1 = x0 + w, x1 + w
    # теперь x0 в [0,w], x1 может быть > w
    return [((x0, y0), (w - 0.5, y0 + (y1 - y0) * (w - 0.5 - x0) / max(1e-9, x1 - x0))),
            ((0.5, y0 + (y1 - y0) * (w - 0.5 - x0) / max(1e-9, x1 - x0)), (x1 - w, y1))]


def _hsl(code):
    hue = (int(code) * 47) % 360
    return f"hsl({hue}, 70%, 55%)"


def _relief_color(h):
    if h < 0:
        t = max(-1.0, min(0.0, h / 6000.0))
        return f"rgb({int(20 + 30 * (1 + t))},{int(60 + 60 * (1 + t))},{int(120 + 80 * (1 + t))})"
    t = min(1.0, h / 3800.0)
    return f"rgb({int(60 + 130 * t)},{int(120 + 80 * t)},{int(70 + 40 * t)})"


def _node_grid(mask):
    """Клеточная маска -> узловая сетка (ny+1, nx+1): среднее соседних клеток."""
    ny = len(mask)
    nx = len(mask[0]) if ny else 0
    node = [[0.0] * (nx + 1) for _ in range(ny + 1)]
    for j in range(ny + 1):
        for i in range(nx + 1):
            vals = [float(mask[j + dj][i + di])
                    for dj, di in ((-1, -1), (-1, 0), (0, -1), (0, 0))
                    if 0 <= j + dj < ny and 0 <= i + di < nx]
            node[j][i] = sum(vals) / len(vals) if vals else 0.0
    return node


def _contour_bands(values, levels):
    """Полигоны области для каждого интервала уровней: [(low, high, polygons)]."""
    return build_bands(_node_grid(values), len(values[0]), len(values), levels,
                       step=1, tolerance_deg=0.02)


def _chaikin_smooth(ring, iterations=1):
    if len(ring) < 4:
        return list(ring)
    pts = list(ring)
    closed = (pts[0] == pts[-1]) if pts else False
    if closed:
        pts = pts[:-1]
    for _ in range(iterations):
        new_pts = []
        n = len(pts)
        for i in range(n):
            p0 = pts[i]
            p1 = pts[(i + 1) % n]
            q = (p0[0] + (p1[0] - p0[0]) * 0.25, p0[1] + (p1[1] - p0[1]) * 0.25)
            r = (p0[0] + (p1[0] - p0[0]) * 0.75, p0[1] + (p1[1] - p0[1]) * 0.75)
            new_pts.append(q)
            new_pts.append(r)
        pts = new_pts
    if closed:
        pts.append(pts[0])
    return pts

def _polygons_path(polygons, w, h, smooth=True):
    """Полигоны (градусы lon/lat) -> один SVG path с правилом evenodd (дырки).

    smooth=False — для уже сглаженных векторных контуров из state (vector-first,
    V4): повторное Чайкин-сглаживание им не нужно; raster fallback оставляет
    smooth=True для сырых маршевых квадратов.
    """
    def px(lon):
        return (lon + 180.0) / 360.0 * w

    def py(lat):
        return (90.0 - lat) / 180.0 * h

    parts = []
    for polygon in polygons:
        for ring in polygon:
            if len(ring) < 3:
                continue
            if smooth:
                ring = _chaikin_smooth(ring, iterations=1)
            pts = [f"{px(x):.2f},{py(y):.2f}" for x, y in ring]
            parts.append("M " + " L ".join(pts) + " Z")
    return " ".join(parts)


def _vector_geometry_paths(geoms, color):
    """Vector-first (V4): GeoJSON-геометрия из state -> SVG элементы панели.

    Polygon/MultiPolygon -> заливка path; Point/MultiPoint -> кружки.
    Координаты уже в lon/lat; проекция та же, что у растровых контуров.
    """
    out = []
    for geom in geoms or []:
        if not isinstance(geom, dict):
            continue
        gtype = geom.get("type")
        coords = geom.get("coordinates")
        if gtype in ("Polygon", "MultiPolygon") and coords:
            polys = coords if gtype == "MultiPolygon" else [coords]
            d = _polygons_path(polys, PANEL_W, PANEL_H, smooth=False)
            if d:
                out.append(f'<path d="{d}" fill="{color}" fill-rule="evenodd" '
                           f'stroke="{color}" stroke-width="0.4"/>')
        elif gtype in ("Point", "MultiPoint") and coords:
            pts = [coords] if gtype == "Point" else coords
            for pt in pts:
                if not pt or len(pt) < 2:
                    continue
                cx = (float(pt[0]) + 180.0) / 360.0 * PANEL_W
                cy = (90.0 - float(pt[1])) / 180.0 * PANEL_H
                out.append(f'<circle cx="{cx:.2f}" cy="{cy:.2f}" r="3.5" '
                           f'fill="{color}" stroke="#20262e" stroke-width="0.3" opacity="0.9"/>')
        elif gtype in ("LineString", "MultiLineString") and coords:
            lines = [coords] if gtype == "LineString" else coords
            subpaths = []
            for line in lines:
                if not line or len(line) < 2:
                    continue
                pts = [f"{(float(lon) + 180.0) / 360.0 * PANEL_W:.2f},"
                       f"{(90.0 - float(lat)) / 180.0 * PANEL_H:.2f}"
                       for lon, lat in line if lon is not None and lat is not None]
                if len(pts) >= 2:
                    subpaths.append("M " + " L ".join(pts))
            if subpaths:
                d = " ".join(subpaths)
                out.append(f'<path d="{d}" fill="none" stroke="{color}" '
                           f'stroke-width="1.6" stroke-linecap="round" '
                           f'stroke-linejoin="round" opacity="0.92"/>')
    return out


def _mask_paths(mask, color):
    """Полигоны маски >= 0.5 одним цветом."""
    bands = _contour_bands(mask, [0.0, 0.5, 1.0])
    out = []
    for low, _high, polygons in bands:
        if low < 0.5 or not polygons:
            continue
        path = _polygons_path(polygons, PANEL_W, PANEL_H)
        if path:
            out.append(f'<path d="{path}" fill="{color}" fill-rule="evenodd" stroke="{color}" stroke-width="0.4"/>')
    return out


def _dot_paths(mask, color, ny, nx):
    cells = [(j, i) for j in range(ny) for i in range(nx) if mask[j][i]]
    if not cells:
        return []
    if len(cells) > 1:
        min_dist = min(
            abs(c1[0] - c2[0]) + abs(c1[1] - c2[1])
            for idx, c1 in enumerate(cells) for c2 in cells[idx + 1:]
        )
    else:
        min_dist = 4
    r_px = max(2.0, min(6.0, 40.0 / max(1, min_dist)))
    out = []
    for j, i in cells:
        cx = (i + 0.5) / nx * PANEL_W
        cy = (j + 0.5) / ny * PANEL_H
        out.append(f'<circle cx="{cx:.2f}" cy="{cy:.2f}" r="{r_px:.2f}" '
                   f'fill="{color}" stroke="#20262e" stroke-width="0.3" opacity="0.85"/>')
    return out


def _band_paths(values, levels, color_fn):
    """Полигоны по полосам уровней с цветом от середины полосы."""
    out = []
    for low, high, polygons in _contour_bands(values, levels):
        if not polygons:
            continue
        path = _polygons_path(polygons, PANEL_W, PANEL_H)
        if not path:
            continue
        color = color_fn((low + high) / 2.0)
        out.append(f'<path d="{path}" fill="{color}" fill-rule="evenodd" stroke="{color}" stroke-width="0.3"/>')
    return out


def _text(x, y, content, size=12, weight="normal", anchor="start", extra=""):
    return (f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" '
            f'text-anchor="{anchor}" fill="#20262e" {extra}>{_esc(content)}</text>')


def _esc(text):
    return str(text).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def render_svg(state, out_path, *, title="Карты планеты", dt_my=1.0) -> dict:
    """Собрать автономный SVG: рельеф со скоростями плит, изохроны, все litoforms."""
    ny, nx = _shape(state)
    if not (ny and nx):
        raise ValueError("state has no grids to draw")
    masks, notes = derive_litoform_masks(state)
    arrows = plate_motion(state, dt_my)

    # V4 vector-first: векторные особенности из state (table vector-feature).
    # Если для панели есть вектор — рендерим его напрямую, без маршевых квадратов.
    vectors_by_name: dict[str, list] = {}
    try:
        static_layer = state.get("layers", {}).get("static", {}) or {}
        # vector_features — особенности (точки/полигоны); plate_outlines —
        # гладкие контуры плит с litoform ContinentalCrust/OceanicCrust (V1/V4).
        for field in ("lithosphere.vector_features", "lithosphere.plate_outlines"):
            table = static_layer.get(field)
            if not isinstance(table, dict):
                continue
            for rec in table.get("data", []) or []:
                if not isinstance(rec, dict):
                    continue
                lito = (rec.get("properties") or {}).get("litoform")
                geom = rec.get("geometry")
                if lito and isinstance(geom, dict):
                    vectors_by_name.setdefault(lito, []).append(geom)
    except Exception:
        vectors_by_name = {}

    elevation = _to_ny_nx(_grid(state, ("static", "elevation_m")), ny, nx)
    age_s = _to_ny_nx(_grid(state, ("static", "lithosphere.crust_age_s")), ny, nx)

    panels = []
    # 1. рельеф + скорости
    relief_paths = []
    if elevation:
        emin = min(min(r) for r in elevation)
        emax = max(max(r) for r in elevation)
        step = max(250.0, (emax - emin) / 12.0)
        levels = [emin + k * step for k in range(13)]
        if levels[-1] < emax:
            levels.append(emax + 1e-6)
        relief_paths = _band_paths(elevation, levels, _relief_color)
    panels.append({"key": "relief", "title": f"Рельеф и скорости плит (стрелка = {dt_my:g} млн лет)",
                   "paths": relief_paths,
                   "arrows": arrows,
                   "legend": "стрелки: конец = положение через 1 млн лет (Эйлеров полюс × ω); "
                             f"масштаб {ARROW_PX_PER_DEG:g} px на градус смещения (преувеличен)",
                   "empty": None if elevation else "нет elevation_m"})
    # 2. возраст коры
    if age_s is not None:
        gmax = max(float(v) for row in age_s for v in row) / 31_557_600_000_000_000 or 1.0

        def age_color(v, gmax=gmax):
            t = min(1.0, max(0.0, (float(v) / 31_557_600_000_000_000) / gmax))
            return f"hsl({int(240 - 240 * t)}, 75%, 55%)"

        levels = [gmax * 31_557_600_000_000_000 * k / 8.0 for k in range(9)]
        panels.append({"key": "age", "title": f"Возраст коры (макс. {gmax:.2f} Ga) — изохроны",
                       "paths": _band_paths(age_s, levels, age_color),
                       "arrows": [], "legend": "цвет: молодой (синий) → древний (красный)",
                       "empty": None})
    else:
        panels.append({"key": "age", "title": "Возраст коры", "paths": [], "arrows": [],
                       "legend": "", "empty": "нет crust_age_s в state"})
    # 3. сводная карта
    combined = [[0] * nx for _ in range(ny)]
    legend = {}
    for code, name in enumerate(LITOFORM_TYPES, 1):
        if any(any(r) for r in masks[name]):
            legend[code] = name
            for j in range(ny):
                for i in range(nx):
                    if masks[name][j][i] and not combined[j][i]:
                        combined[j][i] = code
    combined_paths = []
    for code in legend:
        only = [[code if v == code else 0 for v in row] for row in combined]
        combined_paths.extend(_mask_paths([[1 if v else 0 for v in row] for row in only], _hsl(code)))
    panels.append({"key": "combined", "title": f"Сводная карта особенностей ({len(legend)} видов)",
                   "paths": combined_paths,
                   "arrows": [], "legend": ", ".join(f"{c}={n}" for c, n in list(legend.items())[:8])
                   + (" …" if len(legend) > 8 else ""),
                   "empty": None if legend else "нет особенностей с данными"})
    # 4. по панели на каждую особенность
    for name, meta in LITOFORM_TYPES.items():
        mask = masks[name]
        cells = sum(sum(r) for r in mask)
        color = _hsl(sum(ord(ch) for ch in name))
        # V4 vector-first: прямой рендер векторных записей state, если они есть.
        vec_geoms = vectors_by_name.get(name)
        paths = _vector_geometry_paths(vec_geoms, color) if vec_geoms else []
        arc_only = name in MOTION_ARC_LITOFORMS
        if not paths and not arc_only:
            # Растровый fallback только для ВНУТРИПЛИТНЫХ объектов (volcano/LIP/
            # hotspot/...), у которых ещё нет собственного векторного источника.
            # Для межплитных дуг и фаултов (arc_only) откат на растр запрещён.
            # Редкие особенности (точки/кластеры) рисуем кружками: контуры
            # маршевых квадратов дают пустые или микроскопические полигоны.
            if cells and cells < 200:
                paths = _dot_paths(mask, color, ny, nx)
            else:
                paths = _mask_paths(mask, color) if cells else []
            if not paths and cells:
                paths = _dot_paths(mask, color, ny, nx)
        if arc_only:
            empty = None if paths else "нет векторной дуги движения"
        else:
            empty = None if (cells or paths) else notes.get(name, "пусто")
        panels.append({
            "key": name, "title": f"{name} ({meta.get('role', '')}) — {cells} клеток",
            "paths": paths,
            "arrows": [], "legend": notes.get(name, ""),
            "empty": empty,
        })

    cols = 2
    rows = math.ceil(len(panels) / cols)
    block_h = TITLE_H + PANEL_H + LEGEND_H
    total_h = HEADER_H + rows * block_h + MARGIN
    total_w = MARGIN * 2 + cols * PANEL_W + MARGIN

    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{total_w}" height="{total_h}" '
             f'viewBox="0 0 {total_w} {total_h}" font-family="Segoe UI, Arial, sans-serif">',
             '<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="5" '
             'markerHeight="5" orient="auto-start-reverse"><path d="M 0 0 L 10 5 L 0 10 z" fill="#c0392b"/></marker></defs>',
             '<rect width="100%" height="100%" fill="#f7f8fa"/>',
             '<script><![CDATA[function togglePanel(id){var el=document.getElementById("panel-"+id);'
             'if(el){el.style.display=(el.style.display==="none")?"":"none";}}]]></script>',
             _text(MARGIN, 30, title, size=20, weight="bold")]
    if arrows:
        max_arrow = max(a["displacementDeg"] for a in arrows)
        parts.append(_text(MARGIN, 50, f"плит в движении: {len(arrows)}; максимум за {dt_my:g} млн лет: "
                                      f"{max_arrow:.3f}°; заголовок панели — скрыть/показать по клику", size=12))
    for index, panel in enumerate(panels):
        col = index % cols
        row = index // cols
        x = MARGIN + col * (PANEL_W + MARGIN)
        y = HEADER_H + row * block_h
        parts.append(f'<g id="panel-{index}" class="panel">')
        parts.append(f'<g onclick="togglePanel({index})" style="cursor:pointer">')
        parts.append(_text(x, y + 16, panel["title"], size=13, weight="bold"))
        parts.append('</g>')
        my = y + TITLE_H
        parts.append(f'<rect x="{x}" y="{my}" width="{PANEL_W}" height="{PANEL_H}" '
                     f'fill="#eef1f4" stroke="#c8d0d8"/>')
        parts.append(f'<g transform="translate({x},{my})">')
        parts.extend(panel["paths"])
        parts.append('</g>')
        if panel["empty"]:
            parts.append(_text(x + PANEL_W / 2, my + PANEL_H / 2, panel["empty"], size=14,
                               anchor="middle", extra='fill="#8a94a0"'))
        for arrow in panel["arrows"]:
            parts.extend(_arrow_svg(arrow, x, my))
        if panel["legend"]:
            parts.append(_text(x, my + PANEL_H + 15, panel["legend"], size=11))
        parts.append('</g>')
    parts.append('</svg>')
    svg = "\n".join(parts) + "\n"
    path = Path(out_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(svg, encoding="utf-8", newline="\n")
    return {
        "out": str(path), "panels": len(panels),
        "litoforms_with_data": sorted(k for k, v in masks.items() if any(any(r) for r in v)),
        "arrows": len(arrows), "bytes": path.stat().st_size,
    }


def _arrow_svg(arrow, ox, oy):
    x0, y0 = _project(arrow["lat0"], arrow["lon0"], PANEL_W, PANEL_H)
    x1, y1 = _project(arrow["lat1"], arrow["lon1"], PANEL_W, PANEL_H)
    disp = arrow["displacementDeg"]
    scale = max(ARROW_PX_PER_DEG * disp, 6.0) / max(1e-9, math.hypot(x1 - x0, y1 - y0))
    x1 = x0 + (x1 - x0) * scale
    y1 = y0 + (y1 - y0) * scale
    out = []
    for (ax, ay), (bx, by) in _arrow_segments(x0, y0, x1, y1, PANEL_W):
        out.append(f'<line x1="{ox + ax:.2f}" y1="{oy + ay:.2f}" x2="{ox + bx:.2f}" '
                   f'y2="{oy + by:.2f}" stroke="#c0392b" stroke-width="1.6" marker-end="url(#arrow)"/>')
    out.append(_text(ox + x0 + 4, oy + y0 - 4, f"{disp:.2f}°", size=9, extra='fill="#c0392b"'))
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Render planet maps to one standalone SVG")
    ap.add_argument("--state", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--title", default="Карты планеты")
    ap.add_argument("--dt-my", type=float, default=1.0)
    args = ap.parse_args(argv)
    state = json.loads(Path(args.state).read_text(encoding="utf-8"))
    report = render_svg(state, args.out, title=args.title, dt_my=args.dt_my)
    print(json.dumps(report, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
