"""Поле скоростей вращения планеты: каноническая JSON-сетка и стрелки.

Канон [А] (решение владельца): поле хранится JSON-сеткой
`maps/velocity-field.json` (схема `planet.velocity/1`), для отображения
из неё деривируется MapLibre-совместимый `maps/velocity-arrows.geojson`
через общий механизм оверлеев (запись реестра `velocity`).

Физика — жёсткое вращение твёрдого тела: v = omega x r, где omega = 2pi / period
вдоль оси спина, r = R * p(lon, lat). Знак по `retrograde` из `spin.json`
(`false` — prograde, [А] КВУ 25.11.2026, вариант A). (u, v) — проекция v
на местные орты east/north. Наклон оси учитывается через тот же базис,
что `spinBasis` в `showcase.py` (только вектор оси n).

Сетка: lon -180...175 шаг 5° (72 точки), lat -90...90 шаг 5° (37 точек).
"""

from __future__ import annotations

import json
import math
from pathlib import Path

SCHEMA = "planet.velocity/1"

LON_MIN = -180.0
LON_STEP = 5.0
LON_COUNT = 72
LAT_MIN = -90.0
LAT_STEP = 5.0
LAT_COUNT = 37

ARROWS_FILE = "velocity-arrows.geojson"
FIELD_FILE = "velocity-field.json"

# Дериват для отображения ([А] КВУ, глиф "тонкий стержень + круг"):
# шаг 10° по lon/lat (36 x 18 = 648 пар), чтобы отдельная стрелка читалась
# в обычном globe-виде, а не сливалась в полосы. Длина стержня линейна
# по |v| (нормировка на максимум поля), максимум ARROW_MAX_LEN_DEG.
ARROW_LON_STEP = 10.0
ARROW_LAT_STEP = 10.0
ARROW_MAX_LEN_DEG = 4.0
# Широта среза деривата для отображения: как у заливок (§4 OVERLAYS.md).
ARROW_LAT_LIMIT = 85.0


def spin_axis(spin: dict) -> list[float]:
    """Ось вращения n — та же формула, что spinBasis в showcase.py (SPIN_JS)."""
    tilt = math.radians(float(spin.get("axisTiltDeg") or 0.0))
    az = math.radians(float(spin.get("axisAzimuthDeg") or 0.0))
    return [math.sin(tilt) * math.cos(az),
            math.sin(tilt) * math.sin(az),
            math.cos(tilt)]


def unit_vector(lon_deg: float, lat_deg: float) -> list[float]:
    """Единичный вектор точки; lon=atan2(y,x), lat=asin(z) — как spinLonLat."""
    lon = math.radians(lon_deg)
    lat = math.radians(lat_deg)
    return [math.cos(lat) * math.cos(lon),
            math.cos(lat) * math.sin(lon),
            math.sin(lat)]


def east_north(lon_deg: float, lat_deg: float) -> tuple[list[float], list[float]]:
    """Местные орты east/north в той же параметризации, что unit_vector."""
    lon = math.radians(lon_deg)
    lat = math.radians(lat_deg)
    east = [-math.sin(lon), math.cos(lon), 0.0]
    north = [-math.sin(lat) * math.cos(lon),
             -math.sin(lat) * math.sin(lon),
             math.cos(lat)]
    return east, north


def _cross(a: list[float], b: list[float]) -> list[float]:
    return [a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]]


def _dot(a: list[float], b: list[float]) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _norm(vector: list[float]) -> list[float]:
    length = math.sqrt(_dot(vector, vector)) or 1.0
    return [vector[0] / length, vector[1] / length, vector[2] / length]


def velocity_at(lon_deg: float, lat_deg: float, spin: dict,
                radius_km: float) -> tuple[float, float, float]:
    """Скорость в точке: (u east, v north, speed), м/с. v = omega x r."""
    period = float(spin.get("periodSeconds") or 86400.0)
    if period <= 0:
        raise ValueError(f"periodSeconds должен быть > 0, есть {period!r}")
    sign = -1.0 if spin.get("retrograde") else 1.0
    omega = sign * 2.0 * math.pi / period
    axis = spin_axis(spin)
    radius_m = float(radius_km) * 1000.0
    point = unit_vector(lon_deg, lat_deg)
    radius_vec = [radius_m * coord for coord in point]
    omega_vec = [omega * coord for coord in axis]
    velocity = _cross(omega_vec, radius_vec)
    east, north = east_north(lon_deg, lat_deg)
    u = _dot(velocity, east)
    v = _dot(velocity, north)
    return u, v, math.hypot(u, v)


def velocity_grid(spin: dict, radius_km: float) -> list[dict]:
    """Вся сетка 72x37: lon -180...175, lat -90...90, шаг 5°."""
    points = []
    for iy in range(LAT_COUNT):
        lat = LAT_MIN + iy * LAT_STEP
        for ix in range(LON_COUNT):
            lon = LON_MIN + ix * LON_STEP
            u, v, speed = velocity_at(lon, lat, spin, radius_km)
            points.append({"lon": round(lon, 2), "lat": round(lat, 2),
                           "u": round(u, 3), "v": round(v, 3),
                           "speed": round(speed, 3)})
    return points


def write_velocity_field(path: Path, spin: dict, radius_km: float) -> dict:
    """Пишет каноническую сетку; возвращает блок контракта для report.json."""
    points = velocity_grid(spin, radius_km)
    period = float(spin.get("periodSeconds") or 86400.0)
    data = {
        "schema": SCHEMA,
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP,
                 "lonCount": LON_COUNT, "latMin": LAT_MIN,
                 "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg",
                  "u": "m/s", "v": "m/s", "speed": "m/s"},
        "source": {"spin": "maps/spin.json",
                   "planetRadiusKm": float(radius_km),
                   "periodSeconds": period,
                   "retrograde": bool(spin.get("retrograde", False)),
                   "formula": ("v = omega x r, omega = 2*pi/period вдоль оси спина "
                               "(знак по retrograde); (u, v) — проекция "
                               "на местные east/north")},
        "points": points,
    }
    text = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    Path(path).write_text(text, encoding="utf-8", newline="\n")
    top = max(point["speed"] for point in points)
    return {"schema": SCHEMA,
            "file": str(Path(path).name and ("maps/" + Path(path).name)),
            "points": len(points),
            "stepDeg": LON_STEP,
            "units": dict(data["units"]),
            "source": dict(data["source"]),
            "maxSpeedMS": round(top, 3),
            "bytes": len(text.encode("utf-8"))}


def _speed_color(speed: float, vmax: float, retrograde: bool,
                 palette: dict | None = None) -> str:
    """Цвет глифа: оттенок — ТИП поля, яркость — скорость [А].

    Поле скоростей всегда янтарное (#f5a301 по умолчанию, wiki_palette.GLYPH_COLORS), внутри оттенка
    градиент приглушённый -> яркий по speed/vmax. Направление кодируется
    ориентацией глифа (bearing), retrograde — знаком `sign` в properties;
    цвет направления больше не кодирует.
    """
    from .palette import field_color

    del retrograde  # знак вынесен в properties и ориентацию
    return field_color("velocity", speed, vmax, palette)


def _destination(lon_deg: float, lat_deg: float, bearing_deg: float,
                 dist_deg: float) -> tuple[float, float]:
    """Точка на угловом расстоянии dist по пеленгу bearing от (lon, lat)."""
    lat = math.radians(lat_deg)
    bearing = math.radians(bearing_deg)
    dist = math.radians(dist_deg)
    sin_lat2 = (math.sin(lat) * math.cos(dist)
                + math.cos(lat) * math.sin(dist) * math.cos(bearing))
    lat2_rad = math.asin(max(-1.0, min(1.0, sin_lat2)))
    lon2 = (math.radians(lon_deg) + math.atan2(
        math.sin(bearing) * math.sin(dist) * math.cos(lat),
        math.cos(dist) - math.sin(lat) * math.sin(lat2_rad)))
    lon2 = (math.degrees(lon2) + 540.0) % 360.0 - 180.0
    return round(lon2, 4), round(math.degrees(lat2_rad), 4)


# Полярные продолжения 85..90° — тот же источник, маркер polar:true (9 широт на полушарие, 18×36=648 пар, >=3501)
_VELOCITY_POLAR_LATS = [-89.5, -89.0, -88.5, -88.0, -87.5, -87.0, -86.5, -86.0, -85.5,
                        85.5, 86.0, 86.5, 87.0, 87.5, 88.0, 88.5, 89.0, 89.5]


def velocity_arrows_collection(spin: dict, radius_km: float,
                               palette: dict | None = None) -> dict:
    """Дериват для отображения: глиф "стержень + круг", |lat| <= 85° + полярные 85..90°.

    Стержень — LineString kind=vstem от точки по локальной скорости, длина
    линейна по speed/vmax (на полюсе 0); круг — Point kind=vhead на конце
    стержня (2D-фолбэк рисует его circle-слоем). Направление — касательная
    к параллели (восток для prograde, знак по retrograde); радиальных
    лучей нет — они физически неверны. Шаг 10° по долготе, ряды -85...85
    шаг 10° + экватор: 19 рядов x 36 = 684 пары (стержень + круг) в срезе
    ±85°, плюс полярные ряды 85..90° с маркером polar:true (те же
    kind/level/color/speed/bearing). Полярные фичи — тот же файл, сфера
    MapLibre фильтрует polar, кап читает общий источник и рисует тонким
    1px/r2.
    """
    period = float(spin.get("periodSeconds") or 86400.0)
    omega = 2.0 * math.pi / period
    vmax = omega * float(radius_km) * 1000.0
    retrograde = bool(spin.get("retrograde", False))
    features = []
    # Ряды широт: шаг 10° + экватор (там максимум скорости и длины).
    rows = sorted({-ARROW_LAT_LIMIT, 0.0, ARROW_LAT_LIMIT}
                  | {float(x) for x in range(-80, 81, 10)})
    lon = LON_MIN
    lons = []
    while lon < 180.0 - 1e-9:
        lons.append(round(lon, 2))
        lon += ARROW_LON_STEP
    for lat in rows:
        for lon in lons:
            u, v, speed = velocity_at(lon, lat, spin, radius_km)
            if speed > 0:
                bearing = (math.degrees(math.atan2(u, v)) + 360.0) % 360.0
                length = ARROW_MAX_LEN_DEG * speed / vmax if vmax > 0 else 0.0
                lon2, lat2 = _destination(lon, lat, bearing, length)
                color = _speed_color(speed, vmax, retrograde, palette)
                props = {"color": color,
                         "field": "velocity",
                         "speed": round(speed, 3),
                         "level": round(speed, 3),
                         "bearing": round(bearing, 2),
                         # retrograde — знак (направление уже в bearing): -1 обратное.
                         "sign": -1 if retrograde else 1,
                         "lon": round(lon, 2), "lat": round(lat, 2)}
                features.append({
                    "type": "Feature",
                    "properties": {"kind": "vstem", **props},
                    "geometry": {"type": "LineString",
                                 "coordinates": [[round(lon, 4), round(lat, 4)],
                                                [lon2, lat2]]},
                })
                features.append({
                    "type": "Feature",
                    "properties": {"kind": "vhead", **props},
                    "geometry": {"type": "Point",
                                 "coordinates": [lon2, lat2]},
                })
    # Полярные ряды 85..90° — тот же цвет/level/speed/bearing, marker polar:true
    for lat in _VELOCITY_POLAR_LATS:
        for lon in lons:
            u, v, speed = velocity_at(lon, lat, spin, radius_km)
            if speed > 0:
                bearing = (math.degrees(math.atan2(u, v)) + 360.0) % 360.0
                length = ARROW_MAX_LEN_DEG * speed / vmax if vmax > 0 else 0.0
                lon2, lat2 = _destination(lon, lat, bearing, length)
                color = _speed_color(speed, vmax, retrograde, palette)
                props = {"color": color,
                         "field": "velocity",
                         "speed": round(speed, 3),
                         "level": round(speed, 3),
                         "bearing": round(bearing, 2),
                         "sign": -1 if retrograde else 1,
                         "lon": round(lon, 2), "lat": round(lat, 2),
                         "polar": True}
                features.append({
                    "type": "Feature",
                    "properties": {"kind": "vstem", **props},
                    "geometry": {"type": "LineString",
                                 "coordinates": [[round(lon, 4), round(lat, 4)],
                                                [lon2, lat2]]},
                })
                features.append({
                    "type": "Feature",
                    "properties": {"kind": "vhead", **props},
                    "geometry": {"type": "Point",
                                 "coordinates": [lon2, lat2]},
                })
    return {"type": "FeatureCollection", "features": features}


def write_velocity_arrows(path: Path, spin: dict, radius_km: float,
                          palette: dict | None = None) -> dict:
    """Пишет GeoJSON стрелок; возвращает {features, bytes}."""
    from . import geojson as _geojson

    collection = velocity_arrows_collection(spin, radius_km, palette)
    size = _geojson.write_collection(path, collection)
    return {"features": len(collection["features"]), "bytes": size}


def write_velocity_artifacts(maps: Path, spin: dict,
                             radius_km: float,
                             palette: dict | None = None) -> dict:
    """Сетка + стрелки + блок контракта report.velocityField."""
    maps = Path(maps)
    field = write_velocity_field(maps / FIELD_FILE, spin, radius_km)
    arrows = write_velocity_arrows(maps / ARROWS_FILE, spin, radius_km,
                                   palette)
    block = dict(field)
    block["arrows"] = {"file": "maps/" + ARROWS_FILE, **arrows,
                       "pairs": arrows["features"] // 2}
    return block
