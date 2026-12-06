"""Годовая температура v1 (EBM): каноническая сетка и fill-изогипсы.

Канон [А] (SW-0034, G1 КВУ 26.11.2026): `maps/climate/temperature-annual.json`
(схема `planet.temperature/1`, сетка 72x37, шаг 5°), для отображения —
дериват `maps/climate/temperature-annual.geojson` (fill-изогипсы с
color/level, order 310, легенда в °C).

Физика — энергобалансовая модель (EBM) в годовом среднем:
инсоляция `S/S0 = starLuminosityLSun / starDistanceAU^2 = 40/6.25 = 6.4`
[В]; поглощение `(1 − bondAlbedo)·S/S0 ≈ 0.96` при альбедо 0.85;
равновесная `Teq = [S(1−A)/(4·σ·ε)]^¼`, ε ≈ 1. Широтное распределение —
численный интеграл годовой инсоляции по орбите с наклоном оси
из `spin.json` (эксцентриситет принят 0 — орбита не задана,
документированная гипотеза [Г]). Местный рельеф: lapse-rate −6.5 K/км
только на суше (h > 0), океан без поправки; поправка континентальности
`±CONT_ADJ_C·(cont − 0.5)` из `contGrid` (материк теплее в годовом среднем,
эвристика [Г]). Калибровка по земным константам (S0, σ) — гипотеза [Г].

Всё помечено `producer.stage = "ENERGY_BALANCE"`.
"""

from __future__ import annotations

import json
import math
from pathlib import Path

SCHEMA = "planet.temperature/1"

LON_MIN = -180.0
LON_STEP = 5.0
LON_COUNT = 72
LAT_MIN = -90.0
LAT_STEP = 5.0
LAT_COUNT = 37

FIELD_FILE = "climate/temperature-annual.json"
GEOJSON_FILE = "climate/temperature-annual.geojson"

# Земные метеорологические константы [А]: всё не указанное — как у Земли.
SOLAR_CONSTANT_S0_W_M2 = 1361.0
STEFAN_BOLTZMANN_W_M2_K4 = 5.670374419e-8
EMISSIVITY = 1.0
LAPSE_RATE_K_PER_KM = 6.5
# Амплитуда поправки континентальности, °C при cont 0…1 [Г, эвристика].
CONT_ADJ_C = 6.0
# Порог встраивания деривата в страницу (байт): больше — fetch при включении.
EMBED_BYTES_LIMIT = 1_000_000
# Шаг поясов деривата, °C.
BAND_STEP_C = 5.0

# Астрономические месяцы [А] (SW-0034): равные секторы солнечной долготы
# от равноденствия; календарный месяц — отдельное поле, в физике не участвует.
CLIMATE_MONTHS = {
    "monthCountAstro": 12,
    "sectorDeg": 30.0,
    "phaseOffsetDeg": 0.0,
    "monthCalendar": 12,
    "note": ("астрономический месяц — сектор солнечной долготы 30° от "
             "равноденствия; календарный (12) — только подпись, в физике "
             "не участвует [А]"),
}

# Цветовая шкала поясов, °C → RGB: холодный синий → тёплый красный.
# Холодный конец повторяет пример легенды OVERLAYS.md (§2: #2b3f8f, #3d5aa8).
TEMP_STOPS = (
    (-40.0, (43, 63, 143)),
    (-20.0, (61, 90, 168)),
    (-5.0, (110, 180, 150)),
    (5.0, (232, 200, 90)),
    (15.0, (221, 122, 58)),
    (25.0, (189, 58, 46)),
    (40.0, (143, 31, 31)),
)


def temp_color(low_c: float) -> str:
    """Цвет пояса по нижней границе: кусочно-линейная шкала TEMP_STOPS."""
    stops = TEMP_STOPS
    if low_c <= stops[0][0]:
        rgb = stops[0][1]
    elif low_c >= stops[-1][0]:
        rgb = stops[-1][1]
    else:
        rgb = stops[-1][1]
        for (x0, c0), (x1, c1) in zip(stops, stops[1:]):
            if x0 <= low_c <= x1:
                t = (low_c - x0) / (x1 - x0) if x1 > x0 else 0.0
                rgb = tuple(round(a + (b - a) * t) for a, b in zip(c0, c1))
                break
    return "#%02x%02x%02x" % rgb


def insolation_ratio(distance_au: float, luminosity_lsun: float) -> float:
    """S/S0 = L / d^2 [В]: для текущего теста 40/6.25 = 6.4."""
    return float(luminosity_lsun) / (float(distance_au) ** 2)


def equilibrium_temp_c(s_over_s0: float, albedo: float) -> float:
    """Равновесная температура Teq, °C: [S0·(S/S0)·(1−A)/(4·σ·ε)]^¼."""
    absorbed = SOLAR_CONSTANT_S0_W_M2 * s_over_s0 * (1.0 - albedo)
    teq_k = (absorbed / (4.0 * STEFAN_BOLTZMANN_W_M2_K4 * EMISSIVITY)) ** 0.25
    return teq_k - 273.15


def annual_insolation(lat_deg: float, s_over_s0: float,
                      tilt_deg: float, steps: int = 720) -> float:
    """Годовое среднее инсоляции в широте, Вт/м²: интеграл по орбите.

    Солнечная долгота равными шагами (по долготе, не по времени [А]);
    склонение δ = asin(sin ε · sin λs); суточная инсоляция по H0.
    Эксцентриситет 0 [Г]: орбита не задана, годовая средняя от e почти
    не зависит.
    """
    obl = math.radians(tilt_deg)
    phi = math.radians(lat_deg)
    flux = SOLAR_CONSTANT_S0_W_M2 * s_over_s0
    total = 0.0
    for step in range(steps):
        lon = 2.0 * math.pi * step / steps
        decl = math.asin(max(-1.0, min(1.0, math.sin(obl) * math.sin(lon))))
        cos_h0 = -math.tan(phi) * math.tan(decl)
        if cos_h0 <= -1.0:
            h0 = math.pi
        elif cos_h0 >= 1.0:
            h0 = 0.0
        else:
            h0 = math.acos(cos_h0)
        total += (h0 * math.sin(phi) * math.sin(decl)
                  + math.cos(phi) * math.cos(decl) * math.sin(h0))
    return flux * total / (math.pi * steps)


def zonal_temp_c(lat_deg: float, s_over_s0: float, albedo: float,
                 tilt_deg: float) -> float:
    """Зональная годовая температура, °C: локальное излучательное равновесие
    от годовой инсоляции широты."""
    absorbed = annual_insolation(lat_deg, s_over_s0, tilt_deg) * (1.0 - albedo)
    temp_k = (absorbed / (STEFAN_BOLTZMANN_W_M2_K4 * EMISSIVITY)) ** 0.25
    return temp_k - 273.15


def cont_from_labels(labels, crusts, nx: int, ny: int):
    """Континентальность из кэша без contGrid: метки плит + коры.

    `labels` — сетка индексов плит, `crusts` — коры по тем же индексам.
    Дискретная (1/0/0.5), ближайший сосед — fallback для кэшей, записанных
    до появления `contGrid`; новые прогоны несут непрерывную сетку.
    Возвращает None, если восстановить не из чего.
    """
    if not labels or not crusts:
        return None
    rows = len(labels)
    cols = len(labels[0]) if rows else 0
    if not rows or not cols:
        return None
    mapping = {"continental": 1.0, "oceanic": 0.0, "mixed": 0.5}
    grid = []
    for j in range(ny + 1):
        label_row = labels[min(rows - 1, int(j * rows / (ny + 1)))]
        out = []
        for i in range(nx + 1):
            plate = label_row[int(round(i * cols / nx)) % cols]
            crust = crusts[plate] if 0 <= plate < len(crusts) else None
            out.append(mapping.get(crust, 0.5))
        grid.append(out)
    return grid


def temperature_field(field, nx: int, ny: int, cont, params) -> list[list[float]]:
    """Поле годовой температуры, °C: сетка (ny+1)x(nx+1), как `field`.

    `field` — высоты, м (суша h > 0); `cont` — континентальность 0…1
    той же сетки (или None — без поправки). Зональная база + lapse-rate
    на суше + континентальность.
    """
    s_over_s0 = insolation_ratio(params.star_distance_au,
                                 params.star_luminosity_lsun)
    albedo = params.bond_albedo
    tilt = params.rotation_axis_tilt_deg
    zonal = [zonal_temp_c(90.0 - 180.0 * j / ny, s_over_s0, albedo, tilt)
             for j in range(ny + 1)]
    grid = []
    for j in range(ny + 1):
        base = zonal[j]
        row = []
        for i in range(nx + 1):
            height = field[j][i]
            value = base
            if height > 0.0:
                value -= LAPSE_RATE_K_PER_KM * height / 1000.0
            if cont is not None:
                value += CONT_ADJ_C * (cont[j][i] - 0.5)
            row.append(value)
        grid.append(row)
    return grid


def _bilinear(grid, nx: int, ny: int, lon: float, lat: float) -> float:
    """Билинейная выборка из сетки (ny+1)x(nx+1) в точке lon/lat."""
    fx = (lon + 180.0) / 360.0 * nx
    fy = (90.0 - lat) / 180.0 * ny
    x0 = max(0, min(nx - 1, int(math.floor(fx))))
    y0 = max(0, min(ny - 1, int(math.floor(fy))))
    tx, ty = fx - x0, fy - y0
    x1, y1 = min(nx, x0 + 1), min(ny, y0 + 1)
    return (grid[y0][x0] * (1 - tx) * (1 - ty)
            + grid[y0][x1] * tx * (1 - ty)
            + grid[y1][x0] * (1 - tx) * ty
            + grid[y1][x1] * tx * ty)


def temperature_grid_points(temp, nx: int, ny: int) -> list[dict]:
    """Канон 72x37: выборка поля в узлах сетки 5°."""
    points = []
    for iy in range(LAT_COUNT):
        lat = LAT_MIN + iy * LAT_STEP
        for ix in range(LON_COUNT):
            lon = LON_MIN + ix * LON_STEP
            value = _bilinear(temp, nx, ny, lon, lat)
            points.append({"lon": round(lon, 2), "lat": round(lat, 2),
                           "tempC": round(value, 2)})
    return points


def band_levels_for(values: list[float], step: float = BAND_STEP_C) -> list[float]:
    """Границы поясов 5°C, покрывающие диапазон с запасом на шаг."""
    low = math.floor(min(values) / step) * step
    high = math.ceil(max(values) / step) * step
    levels = []
    edge = low
    while edge < high + step / 2.0:
        levels.append(round(edge, 6))
        edge += step
    if len(levels) < 2:
        levels.append(round(high + step, 6))
    return levels


def temperature_collection(bands) -> dict:
    """Дериват: fill-изогипсы с color/level/tempC/unit/label."""
    features = []
    for low, high, polygons in bands:
        if not polygons:
            continue
        color = temp_color(low)
        mid = (low + high) / 2.0
        features.append({
            "type": "Feature",
            "geometry": {"type": "MultiPolygon",
                         "coordinates": [[[list(point) for point in ring]
                                          for ring in polygon]
                                         for polygon in polygons]},
            "properties": {
                "color": color,
                "level": round(low, 1),
                "tempC": round(mid, 1),
                "unit": "°C",
                "label": f"{low:g}...{high:g} °C",
            },
        })
    return {"type": "FeatureCollection", "features": features}


# ── полярные продолжения 85..90° (тот же источник, polar:true) ─────────────
_TEMP_CAP_LIMIT_DEG = 85.0
_TEMP_CAP_DEPTH_DEG = 90.0 - _TEMP_CAP_LIMIT_DEG  # 5°


def _temp_cap_rows(ny: int, limit_deg: float = _TEMP_CAP_LIMIT_DEG) -> int:
    rows = int(round((90.0 - limit_deg) / 180.0 * ny))
    return max(1, min(ny, rows))


def _temp_subgrid(field, nx: int, ny: int, north: bool, rows: int):
    if north:
        sub = [list(field[j]) for j in range(rows + 1)]
    else:
        sub = [list(field[j]) for j in range(ny - rows, ny + 1)]
    return sub


def _temp_supersample_2x(sub, snx: int, sny: int):
    hnx, hny = snx * 2, sny * 2
    rows = len(sub)
    cols = len(sub[0]) if rows else 0
    high = []
    for j in range(hny + 1):
        fj = j / 2.0
        j0 = min(int(fj), rows - 2) if rows >= 2 else 0
        tj = fj - j0
        row = []
        for i in range(hnx + 1):
            fi = i / 2.0
            i0 = min(int(fi), cols - 2) if cols >= 2 else 0
            ti = fi - i0
            top = sub[j0][i0] * (1.0 - ti) + sub[j0][i0 + 1] * ti if cols >= 2 else sub[j0][i0]
            bottom = sub[j0 + 1][i0] * (1.0 - ti) + sub[j0 + 1][i0 + 1] * ti if rows >= 2 and cols >= 2 else top
            row.append(top * (1.0 - tj) + bottom * tj)
        high.append(row)
    return high, hnx, hny


def _temp_base_ring(north: bool, limit_deg: float = _TEMP_CAP_LIMIT_DEG):
    if north:
        ring = [(-180.0, limit_deg), (180.0, limit_deg),
                (180.0, 90.0), (-180.0, 90.0), (-180.0, limit_deg)]
    else:
        ring = [(-180.0, -90.0), (180.0, -90.0),
                (180.0, -limit_deg), (-180.0, -limit_deg), (-180.0, -90.0)]
    from . import vector as _vector
    return _vector.densify_ring(ring)


def _temp_clamp_ring(ring, north: bool, limit_deg: float = _TEMP_CAP_LIMIT_DEG):
    if north:
        lo, hi = limit_deg, 90.0
    else:
        lo, hi = -90.0, -limit_deg
    return [(lon, min(hi, max(lo, lat))) for lon, lat in ring]


def _temp_clamp_bands(bands, north: bool, limit_deg: float = _TEMP_CAP_LIMIT_DEG):
    out = []
    for low, high, polygons in bands:
        out.append((low, high, [[_temp_clamp_ring(ring, north, limit_deg)
                                 for ring in polygon]
                                for polygon in polygons]))
    return out


def _temp_cap_polygons_on_subgrid(sub, snx: int, sny: int, level: float,
                                   segments, lat_top: float,
                                   tolerance_deg: float):
    from . import vector as _vector
    step_x = 360.0 / snx if snx else 360.0
    step_y = _TEMP_CAP_DEPTH_DEG / sny if sny else _TEMP_CAP_DEPTH_DEG
    return _vector.level_polygons(
        sub, snx + 2, sny + 2, level,
        width=step_x * (snx + 2), height=step_y * (sny + 2),
        tolerance_deg=tolerance_deg, segments=segments,
        x_offset=1.0, y_offset=1.0, lat_top=lat_top,
    )


def _cap_temperature_bands(field, nx: int, ny: int, levels, *, north: bool,
                            tolerance_deg: float = 0.08):
    """Пояса температуры в окне шапки 85..90°: тот же алгоритм, что глобальные."""
    from . import isobands as _isobands
    from . import vector as _vector
    rows = _temp_cap_rows(ny, _TEMP_CAP_LIMIT_DEG)
    sub = _temp_subgrid(field, nx, ny, north, rows)
    # шаг сетки — строки поля без прореживания: окно узкое, точность выше
    sub, snx, sny = _temp_supersample_2x(sub, nx, rows)
    padded = _isobands._with_moat(sub, snx, sny)
    segments = _vector.segments_for_levels(padded, snx + 2, sny + 2, levels)
    lat_top = 90.0 if north else -_TEMP_CAP_LIMIT_DEG
    bands = []
    for index in range(len(levels) - 1):
        low, high = levels[index], levels[index + 1]
        polygons = _temp_cap_polygons_on_subgrid(
            padded, snx, sny, low, segments[low], lat_top, tolerance_deg)
        if not polygons and index == 0:
            polygons = [[_temp_base_ring(north)]]
        bands.append((low, high, polygons))
    return _temp_clamp_bands(bands, north)


def write_temperature_artifacts(maps, params, field, nx: int, ny: int,
                                cont) -> tuple[dict, dict]:
    """Канон + дериват + контракты: (block для report, layer для манифеста).

    `cont` — континентальность сетки (ny+1)x(nx+1) или None.
    """
    from . import geojson as _geojson
    from . import isobands as _isobands

    maps = Path(maps)
    s_over_s0 = insolation_ratio(params.star_distance_au,
                                 params.star_luminosity_lsun)
    tilt = params.rotation_axis_tilt_deg
    temp = temperature_field(field, nx, ny, cont, params)
    flat = [value for row in temp for value in row]
    levels = band_levels_for(flat)
    points = temperature_grid_points(temp, nx, ny)

    field_target = maps / FIELD_FILE
    data = {
        "schema": SCHEMA,
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP,
                 "lonCount": LON_COUNT, "latMin": LAT_MIN,
                 "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg", "tempC": "°C"},
        "source": {"albedo": float(params.bond_albedo),
                   "sOverS0": round(s_over_s0, 6),
                   "tiltDeg": float(tilt),
                   "eccentricity": 0.0,
                   "model": "ebm-annual-v1",
                   "stage": "ENERGY_BALANCE",
                   "formula": ("T(lat) = [Q(lat)(1-A)/σ]^1/4: Q — годовой "
                               "интеграл инсоляции с наклоном; "
                               "−6.5 K/км на суше (h>0); "
                               "+6.0·(cont−0.5) °C континентальность")},
        "months": dict(CLIMATE_MONTHS),
        "points": points,
    }
    text = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    field_target.parent.mkdir(parents=True, exist_ok=True)
    field_target.write_text(text, encoding="utf-8", newline="\n")

    bands = _isobands.build_bands(
        temp, nx, ny, levels, width=360.0, height=180.0,
        tolerance_deg=params.band_tolerance_deg, step=2,
        fine_levels=(0.0,), lat_limit_deg=params.vector_lat_clamp_deg)
    collection = temperature_collection(bands)

    legend = {"kind": "bands", "unit": "°C", "items": [
        {"label": feat["properties"]["label"],
         "color": feat["properties"]["color"]}
        for feat in collection["features"]]}

    # полярные продолжения 85..90° в том же источнике (те же level/color/tempC)
    for _north in (True, False):
        _cap_bands = _cap_temperature_bands(
            temp, nx, ny, levels, north=_north,
            tolerance_deg=params.band_tolerance_deg)
        for _low, _high, _polys in _cap_bands:
            if not _polys:
                continue
            _color = temp_color(_low)
            _mid = (_low + _high) / 2.0
            collection["features"].append({
                "type": "Feature",
                "geometry": {"type": "MultiPolygon",
                             "coordinates": [[[list(_pt) for _pt in _ring]
                                              for _ring in _poly]
                                             for _poly in _polys]},
                "properties": {
                    "color": _color,
                    "level": round(_low, 1),
                    "tempC": round(_mid, 1),
                    "unit": "°C",
                    "label": f"{_low:g}...{_high:g} °C",
                    "polar": True,
                },
            })

    geo_target = maps / GEOJSON_FILE
    geo_bytes = _geojson.write_collection(geo_target, collection)

    weights = [max(math.cos(math.radians(90.0 - 180.0 * j / ny)), 1e-6)
               for j in range(ny + 1)]
    total_w = sum(w * len(row) for w, row in zip(weights, temp))
    mean_c = (sum(w * sum(row) for w, row in zip(weights, temp)) / total_w
              if total_w else 0.0)
    block = {"schema": SCHEMA,
             "file": "maps/" + FIELD_FILE,
             "points": len(points),
             "stepDeg": LON_STEP,
             "units": dict(data["units"]),
             "source": dict(data["source"]),
             "teqC": round(equilibrium_temp_c(s_over_s0, params.bond_albedo), 2),
             "globalMeanC": round(mean_c, 2),
             "minC": round(min(flat), 2),
             "maxC": round(max(flat), 2),
             "bytes": len(text.encode("utf-8")),
             "geojson": {"file": "maps/" + GEOJSON_FILE,
                         "features": len(collection["features"]),
                         "bands": len(collection["features"]),
                         "bytes": geo_bytes}}
    layer = {
        "id": "temperature.annual",
        "label": "Температура, годовая",
        "group": "climate",
        "order": 310,
        "file": GEOJSON_FILE,
        "style": {"type": "fill", "colorProperty": "color",
                  "sortBy": "level", "opacity": 0.45,
                  "outlineColor": "#0d141c"},
        "properties": {"color": "color", "level": "level",
                       "value": "tempC", "unit": "unit", "label": "label"},
        "button": {"kind": "toggle", "default": True},
        "legend": legend,
    }
    from .overlays import _sha256_file

    layer["producer"] = {"stage": "ENERGY_BALANCE",
                         "inputsDigest": _sha256_file(geo_target),
                         "epoch": 0}
    if geo_bytes <= EMBED_BYTES_LIMIT:
        layer["embed"] = True
    return block, layer
