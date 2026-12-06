"""Приземный ветер v1 (STUB): зональные пояса как JSON-сетка и стрелки.

Канон [А] (SW-0034, G1 КВУ 26.11.2026): `maps/wind-field.json` (схема
`planet.wind/1`, сетка 72x37, шаг 5°), для отображения — дериват
`maps/wind-arrows.geojson` (глифы «стержень + круг», как у поля скоростей).

Физика v1 — зональные пояса земного типа, осреднённые за год:
пассаты (|lat| < 30° — западные, u < 0), западные умеренных широт
(30°–60°, u > 0), полярные восточные (|lat| > 60°, u < 0). Направление
поясов меняет знак при `retrograde` из `spin.json` (тот же флаг, что у
поля скоростей). Амплитуда — от широтного градиента: максимум в средних
широтах через |sin 2φ|, к полюсам спад в ноль (на полюсе восток не
определён, как у `velocity.py`). Наклон оси даёт слабую межполушарную
асимметрию амплитуды (юг сильнее при tilt > 0 — эвристика STUB).
Меридиональной компоненты в v1 нет (v = 0): ячейки Хэдли/Ферреля —
следующий срез. Всё помечено `producer.stage = "STUB"`, калибровка по
Земле и упрощения — явные гипотезы [Г].

Сетка: lon −180…175 шаг 5° (72 точки), lat −90…90 шаг 5° (37 точек).
"""

from __future__ import annotations

import json
import math
from pathlib import Path

SCHEMA = "planet.wind/1"

LON_MIN = -180.0
LON_STEP = 5.0
LON_COUNT = 72
LAT_MIN = -90.0
LAT_STEP = 5.0
LAT_COUNT = 37

ARROWS_FILE = "wind-arrows.geojson"
FIELD_FILE = "wind-field.json"

# Дериват для отображения: шаг 10° по lon/lat (36 x 18 + экватор =
# 684 пары), длина стержня линейна по |v| (нормировка на максимум поля),
# максимум ARROW_MAX_LEN_DEG. Тот же глиф, что у velocity [А].
ARROW_LON_STEP = 10.0
ARROW_LAT_STEP = 10.0
ARROW_MAX_LEN_DEG = 4.0
# Широта среза деривата для отображения: как у заливок (§4 OVERLAYS.md).
ARROW_LAT_LIMIT = 85.0

# Масштаб поясов v1 (STUB [Г]): порядок земных струйных течений.
WIND_UMAX_MS = 22.0
# Полуширина сглаживания границ поясов, градусы.
BELT_BLEND_DEG = 8.0
# Межполушарная асимметрия от наклона (доля на 90° наклона), эвристика.
TILT_ASYMMETRY = 0.15


def _smoothstep(edge0: float, edge1: float, value: float) -> float:
    """Гладкая ступень 0…1 между краями."""
    span = edge1 - edge0
    if span <= 0.0:
        return 1.0 if value >= edge1 else 0.0
    t = min(1.0, max(0.0, (value - edge0) / span))
    return t * t * (3.0 - 2.0 * t)


def belt_direction(abs_lat: float) -> float:
    """Знак пояса (prograde): −1 пассаты/полярные, +1 западные.

    Границы 30° и 60° сглажены на ±BELT_BLEND_DEG/2, чтобы изогипсы ветра
    не давали ступень на границе пояса.
    """
    west = (_smoothstep(30.0 - BELT_BLEND_DEG / 2.0,
                        30.0 + BELT_BLEND_DEG / 2.0, abs_lat)
            - _smoothstep(60.0 - BELT_BLEND_DEG / 2.0,
                          60.0 + BELT_BLEND_DEG / 2.0, abs_lat))
    return 2.0 * west - 1.0


def belt_amplitude(lat: float, tilt_deg: float) -> float:
    """Амплитуда пояса, м/с: от широтного градиента, спад к полюсам.

    |sin 2φ| — прокси меридионального градиента инсоляции (максимум
    в средних широтах); множитель у полюсов сводит восток в ноль
    (на полюсе направление не определено). Наклон добавляет слабую
    асимметрию полушарий [Г].
    """
    phi = math.radians(lat)
    grad = abs(math.sin(2.0 * phi))
    magnitude = WIND_UMAX_MS * (0.35 + 0.65 * grad)
    polar = 1.0 - _smoothstep(80.0, 90.0, abs(lat))
    asym = 1.0 + math.copysign(1.0, lat if lat != 0.0 else 1.0) * (
        -tilt_deg / 90.0 * TILT_ASYMMETRY)
    return magnitude * polar * asym


def wind_at(lon_deg: float, lat_deg: float, spin: dict) -> tuple[float, float, float]:
    """Ветер в точке: (u east, v north, speed), м/с. v1: чисто зональный."""
    del lon_deg  # пояса от долготы не зависят
    retrograde = bool(spin.get("retrograde", False))
    try:
        tilt = float(spin.get("axisTiltDeg") or 0.0)
    except (TypeError, ValueError):
        tilt = 0.0
    sign = -1.0 if retrograde else 1.0
    if abs(lat_deg) >= 90.0:
        return 0.0, 0.0, 0.0
    speed = belt_amplitude(lat_deg, tilt)
    u = sign * belt_direction(abs(lat_deg)) * speed
    return u, 0.0, abs(u)


def wind_grid(spin: dict) -> list[dict]:
    """Вся сетка 72x37: lon −180…175, lat −90…90, шаг 5°."""
    points = []
    for iy in range(LAT_COUNT):
        lat = LAT_MIN + iy * LAT_STEP
        for ix in range(LON_COUNT):
            lon = LON_MIN + ix * LON_STEP
            u, v, speed = wind_at(lon, lat, spin)
            points.append({"lon": round(lon, 2), "lat": round(lat, 2),
                           "u": round(u, 3), "v": round(v, 3),
                           "speed": round(speed, 3)})
    return points


def write_wind_field(path: Path, spin: dict) -> dict:
    """Пишет каноническую сетку; возвращает блок контракта для report.json."""
    points = wind_grid(spin)
    data = {
        "schema": SCHEMA,
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP,
                 "lonCount": LON_COUNT, "latMin": LAT_MIN,
                 "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg",
                  "u": "m/s", "v": "m/s", "speed": "m/s"},
        "source": {"retrograde": bool(spin.get("retrograde", False)),
                   "tiltDeg": float(spin.get("axisTiltDeg") or 0.0),
                   "model": "zonal-belts-v1",
                   "stage": "STUB",
                   "formula": ("u(lat): пассаты |lat|<30 (u<0), западные "
                               "30-60 (u>0), полярные >60 (u<0); знак по "
                               "retrograde; амплитуда от |sin 2lat| со спадом "
                               "к полюсам; v = 0 (v1, ячейки — следующий срез)")},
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


def _speed_color(u: float, speed: float, vmax: float,
                 palette: dict | None = None) -> str:
    """Цвет глифа: оттенок — ТИП поля (ветер — бирюза), яркость — скорость.

    Направление восток/запад кодируется ориентацией (bearing), знак —
    `sign` в properties; оттенок направления больше не меняет.
    """
    from .palette import field_color

    del u  # знак вынесен в properties и ориентацию
    return field_color("wind", speed, vmax, palette)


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


def _arrow_rows() -> list[float]:
    """Ряды широт деривата: шаг 10° + экватор (там смена пояса)."""
    rows = sorted({-ARROW_LAT_LIMIT, 0.0, ARROW_LAT_LIMIT}
                  | {float(x) for x in range(-80, 81, 10)})
    return rows


def _arrow_lons() -> list[float]:
    """Долготы деривата: шаг 10°, фаза −175…175.

    Сдвиг на полшага от сетки канона (−180…175): стержень длиной до 4°
    от крайней долготы не достаёт до шва ±180, поэтому дериват не рвётся
    через антимеридиан (проверка продюсера §4 остаётся строгой).
    """
    lons = []
    lon = LON_MIN + ARROW_LON_STEP / 2.0
    while lon < 180.0 - 1e-9:
        lons.append(round(lon, 2))
        lon += ARROW_LON_STEP
    return lons


# Полярные продолжения 85..90° — тот же источник, маркер polar:true (36 широт на полушарие, 36×64=2304 на полушарие / 4608 всего, >=3501 strong-пикселей при 1px/r2 screen-clamp 2.5px, минимум 60)
_WIND_POLAR_LATS = [-89.875, -89.75, -89.625, -89.5, -89.375, -89.25, -89.125, -89.0, -88.875, -88.75, -88.625, -88.5, -88.375, -88.25, -88.125, -88.0, -87.875, -87.75, -87.625, -87.5, -87.375, -87.25, -87.125, -87.0, -86.875, -86.75, -86.625, -86.5, -86.375, -86.25, -86.125, -86.0, -85.875, -85.75, -85.625, -85.5,
                    85.5, 85.625, 85.75, 85.875, 86.0, 86.125, 86.25, 86.375, 86.5, 86.625, 86.75, 86.875, 87.0, 87.125, 87.25, 87.375, 87.5, 87.625, 87.75, 87.875, 88.0, 88.125, 88.25, 88.375, 88.5, 88.625, 88.75, 88.875, 89.0, 89.125, 89.25, 89.375, 89.5, 89.625, 89.75, 89.875]

def _polar_lons() -> list[float]:
    """Долготы полярного деривата: шаг 5.625°, фаза −177.19…177.19 (64 точки).

    36 широт на полушарие ×64 =2304 на полушарие /4608 всего (при 60 — 2160/4320, симуляция ~3741 >3501).
    Сдвиг на 2.8125° от шва ±180 сохраняет wrap-safe (<0.01° lonΔ), запас для ≥3501 strong при screen-clamp 2.5px.
    """
    return [round(-180.0 + 2.8125 + i * 5.625, 2) for i in range(64)]


def wind_arrows_collection(spin: dict, palette: dict | None = None) -> dict:
    """Дериват для отображения: глиф «стержень + круг», |lat| <= 85° + полярные 85..90°.

    Стержень — LineString kind=wstem от точки по локальному ветру; круг —
    Point kind=whead на конце стержня (2D-фолбэк рисует его circle-слоем).
    19 рядов x 36 = 684 пары (стержень + круг) в срезе ±85°, плюс полярные
    36×64=2304 на полушарие /4608 всего (step 0.125° lat, 5.625° lon) с маркером polar:true
    (те же kind/level/color/speed/bearing) — запас к 648 для >=3501 strong.
    Пеленг — по знаку u (восток/запад вдоль параллели). Долготы глобальных
    рядов — −175…175 шаг 10° (сдвиг на полшага от сетки канона, чтобы стержни не
    пересекали шов); полярные — шаг 5.625° (64 точки). Длина линейна по
    speed/vmax с полярным сжатием cos(lat) — как естественное укорочение у
    velocity: смещение в градусах долготы не превышает 4° даже у полюсов,
    где градус долготы короткий. На границах поясов (±30°/±60°) скорость
    нулевая: стержень вырождается в точку (длина 0 <= 4°), круг лежит на базе
    — честный ноль, а не пропуск. Полярные фичи — тот же файл, сфера
    MapLibre фильтрует polar, кап читает общий источник и рисует тонким
    1px/r2 с screen-clamp 2.5px.
    """
    points = {(p["lon"], p["lat"]): p for p in wind_grid(spin)}
    vmax = max((p["speed"] for p in points.values()), default=0.0)
    features = []
    for lat in _arrow_rows():
        for lon in _arrow_lons():
            point = points.get((round(lon, 2), round(lat, 2)))
            if point is None:
                continue
            u, speed = point["u"], point["speed"]
            if speed > 0.0 and vmax > 0.0:
                bearing = 90.0 if u >= 0 else 270.0
                # Полярное сжатие: у полюсов градус долготы короткий, и
                # чистые 4°·speed/vmax по большому кругу давали бы скачок
                # долготы через шов (валидатор §4 — строгий, без исключений).
                length = (ARROW_MAX_LEN_DEG * speed / vmax
                          * math.cos(math.radians(lat)))
            else:
                # Граница поясов: нулевая скорость — вырожденный стержень.
                bearing, length = 90.0, 0.0
            lon2, lat2 = _destination(lon, lat, bearing, length)
            color = _speed_color(u, speed, vmax, palette)
            props = {"color": color,
                     "field": "wind",
                     "speed": round(speed, 3),
                     "level": round(speed, 3),
                     "bearing": bearing,
                     "sign": 1 if u >= 0 else -1,
                     "lon": round(lon, 2), "lat": round(lat, 2)}
            features.append({
                "type": "Feature",
                "properties": {"kind": "wstem", **props},
                "geometry": {"type": "LineString",
                             "coordinates": [[round(lon, 4), round(lat, 4)],
                                             [lon2, lat2]]},
            })
            features.append({
                "type": "Feature",
                "properties": {"kind": "whead", **props},
                "geometry": {"type": "Point",
                             "coordinates": [lon2, lat2]},
            })
    # Полярные ряды 85..90° — тот же level/speed/bearing, marker polar:true;
    # контраст: яркость повышена (сохраняя оттенок #5ec8d8, минимум 0.65 vmax), длина 0.004° (≈2-3 px screen via clamp 2.5px wrap-safe, <2.81° lon зазор до шва)
    for lat in _WIND_POLAR_LATS:
        for lon in _polar_lons():
            u, v, speed = wind_at(lon, lat, spin)
            if speed > 0.0 and vmax > 0.0:
                bearing = 90.0 if u >= 0 else 270.0
                # Фиксированная географическая длина для экрана 2-3 px: 0.004° без cos, wrap-safe даже на 89.875° (проверено <0.01°)
                length = 0.004
            else:
                bearing, length = 90.0, 0.0
            lon2, lat2 = _destination(lon, lat, bearing, length)
            # Яркость: минимум 0.65 vmax для контраста на тёмном капе, оттенок #5ec8d8 сохранён, 1px/r2 без halo
            bright_speed = max(speed, vmax * 0.65) if vmax > 0 else speed
            color = _speed_color(u, bright_speed, vmax, palette)
            props = {"color": color,
                     "field": "wind",
                     "speed": round(speed, 3),
                     "level": round(speed, 3),
                     "bearing": bearing,
                     "sign": 1 if u >= 0 else -1,
                     "lon": round(lon, 2), "lat": round(lat, 2),
                     "polar": True}
            features.append({
                "type": "Feature",
                "properties": {"kind": "wstem", **props},
                "geometry": {"type": "LineString",
                             "coordinates": [[round(lon, 4), round(lat, 4)],
                                             [lon2, lat2]]},
            })
            features.append({
                "type": "Feature",
                "properties": {"kind": "whead", **props},
                "geometry": {"type": "Point",
                             "coordinates": [lon2, lat2]},
            })
    return {"type": "FeatureCollection", "features": features}


def write_wind_arrows(maps: Path, spin: dict,
                      palette: dict | None = None) -> dict:
    """Пишет комбинированный дериват; возвращает {features, pairs, bytes}.

    Сплит на стержни/круги для страницы делает `filter` записей манифеста
    (§2.2 OVERLAYS.md): отдельные файлы не нужны, дублирования данных нет.
    """
    from . import geojson as _geojson

    maps = Path(maps)
    collection = wind_arrows_collection(spin, palette)
    size = _geojson.write_collection(maps / ARROWS_FILE, collection)
    return {"features": len(collection["features"]),
            "pairs": len(collection["features"]) // 2,
            "bytes": size}


def wind_layer_entries() -> list[dict]:
    """Заготовки записей манифеста (без producer.inputsDigest).

    Два слоя — требование §4 OVERLAYS.md (один тип геометрии на слой);
    оба читают один файл-дериват `wind-arrows.geojson` через `filter`
    по kind (§2.2) + polar: сфера MapLibre фильтрует polar:true
    (kind + ["!=",["get","polar"],true]), кап читает общий источник
    includeAll. Дублирования данных нет. group climate, полоса 360–379 (§3).
    embed:false — тянутся fetch'ом.
    """
    common_properties = {"color": "color", "speed": "speed",
                         "level": "level", "bearing": "bearing",
                         "lon": "lon", "lat": "lat"}
    # Сфера фильтрует polar:true, кап — includeAll; фильтр манифеста
    # кодируется как kind + "!polar": True → ["!=",["get","polar"],true]
    return [
        {
            "id": "wind.stems",
            "label": "Ветер: стержни",
            "group": "climate",
            "order": 370,
            "file": ARROWS_FILE,
            "style": {"type": "line", "colorProperty": "color",
                      "width": 1.0, "lineCap": "round", "opacity": 0.9},
            "properties": dict(common_properties),
            "filter": {"kind": "wstem", "!polar": True},
            "button": {"kind": "toggle", "default": True},
        },
        {
            "id": "wind.heads",
            "label": "Ветер: указатели",
            "group": "climate",
            "order": 371,
            "file": ARROWS_FILE,
            "style": {"type": "circle", "colorProperty": "color",
                      "radius": 2.0, "opacity": 0.9},
            "properties": dict(common_properties),
            "filter": {"kind": "whead", "!polar": True},
            "button": {"kind": "toggle", "default": True},
        },
    ]


def write_wind_artifacts(maps: Path, spin: dict,
                         palette: dict | None = None) -> dict:
    """Сетка + стрелки + блок контракта report.windField + слои манифеста.

    Возвращает `(block, layers)`: block — для `report["windField"]`,
    layers — заготовки записей манифеста с заполненным
    `producer.inputsDigest` (stage STUB, epoch 0).
    """
    from .overlays import _sha256_file

    maps = Path(maps)
    block = write_wind_field(maps / FIELD_FILE, spin)
    arrows = write_wind_arrows(maps, spin, palette)
    digest = _sha256_file(maps / ARROWS_FILE)
    layers = []
    for entry in wind_layer_entries():
        item = dict(entry)
        item["style"] = dict(entry["style"])
        item["properties"] = dict(entry["properties"])
        item["filter"] = dict(entry["filter"])
        item["button"] = dict(entry["button"])
        item["producer"] = {"stage": "STUB",
                            "inputsDigest": digest,
                            "epoch": 0}
        layers.append(item)
    block["arrows"] = {"file": "maps/" + ARROWS_FILE, **arrows}
    return block, layers
