"""GeoJSON из тех же данных, что и SVG.

Одна и та же карта выходит в двух видах: SVG — для документа и печати,
GeoJSON — для картографического рендерера (MapLibre), где зум не ограничен
растром. Оба вида собираются из одного расчёта, поэтому разойтись не могут.

Долгота = `x − 180`, широта = `90 − y` — то же соглашение, что и в векторе
берега и в реках, поэтому слои ложатся друг на друга без сдвигов.
"""

from __future__ import annotations

import json


def _feature(geometry: dict, properties: dict) -> dict:
    return {"type": "Feature", "geometry": geometry, "properties": properties}


def _polygon(rings) -> dict:
    return {"type": "Polygon", "coordinates": [[list(point) for point in ring]
                                               for ring in rings]}


def _multi_polygon(polygons) -> dict:
    return {
        "type": "MultiPolygon",
        "coordinates": [
            [[list(point) for point in ring] for ring in polygon]
            for polygon in polygons
        ],
    }


def _to_degrees(point) -> list[float]:
    """Координаты карты → долгота и широта."""
    x, y = point
    return [round(x - 180.0, 4), round(90.0 - y, 4)]


def plates_collection(plates, total_area: float) -> dict:
    """Плиты: полигон, тип коры, полюс Эйлера, средняя высота.

    У плиты `outline` — список отдельных колец (кусков), а не полигон с
    дырками, поэтому каждое кольцо становится своим полигоном MultiPolygon.
    """
    features = []
    for plate in plates:
        pieces = plate.outline or plate.cells
        rings = [piece for piece in pieces if len(piece) >= 3]
        if not rings:
            continue
        # `outline` и `cells` живут в координатах карты (0…360, 0…180), а
        # GeoJSON ждёт долготу и широту — переводим здесь, один раз.
        features.append(_feature({
            "type": "MultiPolygon",
            "coordinates": [[[_to_degrees(point) for point in ring]] for ring in rings],
        }, {
            "plateId": plate.plate_id,
            "crust": plate.crust,
            "poleLat": round(plate.pole_lat, 3),
            "poleLon": round(plate.pole_lon, 3),
            "omegaDegMy": round(plate.omega_deg_my, 4),
            "radiusDeg": round(plate.radius_deg, 2),
            "meanHeightM": round(plate.mean_height_m, 1),
            "areaFraction": round(plate.area() / total_area, 5) if total_area else 0.0,
        }))
    return {"type": "FeatureCollection", "features": features}


def plate_poles_collection(plates) -> dict:
    """Эйлеровы полюса плит точками: по одной фиче на плиту.

    Принимает объекты плит (`Plate` с полями `plate_id`, `crust`, `pole_lat`,
    `pole_lon`, `omega_deg_my`) или словари с теми же ключами — так слой можно
    восстановить и из атрибутов `plates.geojson`, и из `report["plates"]`
    без пересчёта мира. Контракт свойств фичи: ровно `plateId`, `crust`,
    `poleLat`, `poleLon`, `omegaDegMy`; координаты — `[poleLon, poleLat]`.
    """
    features = []
    for plate in plates:
        if isinstance(plate, dict):
            plate_id = plate["plateId"]
            crust = plate["crust"]
            pole_lat = plate["poleLat"]
            pole_lon = plate["poleLon"]
            omega = plate["omegaDegMy"]
        else:
            plate_id = plate.plate_id
            crust = plate.crust
            pole_lat = plate.pole_lat
            pole_lon = plate.pole_lon
            omega = plate.omega_deg_my
        features.append(_feature({
            "type": "Point",
            "coordinates": [round(float(pole_lon), 3), round(float(pole_lat), 3)],
        }, {
            "plateId": plate_id,
            "crust": crust,
            "poleLat": round(float(pole_lat), 3),
            "poleLon": round(float(pole_lon), 3),
            "omegaDegMy": round(float(omega), 4),
        }))
    return {"type": "FeatureCollection", "features": features}


def relief_collection(bands, colors) -> dict:
    """Пояса высот: полигоны изолиний, цвет и границы пояса."""
    features = []
    for (low, high, polygons), color in zip(bands, colors):
        if not polygons:
            continue
        features.append(_feature(_multi_polygon(polygons), {
            "levelM": round(low, 1),
            "maxM": round(high, 1),
            "color": color,
        }))
    return {"type": "FeatureCollection", "features": features}


def hillshade_collection(bands, colors) -> dict:
    """Векторный шейдинг: «стопка» уровней тени, как у поясов высот.

    Геометрия фичи — область `shade >= shade` (нижняя граница уровня), а не
    узкая полоса: страница рисует фичи по возрастанию `level`, и следующая
    перекрывает предыдущую. `shade` — нижняя граница уровня 0..1, `color` —
    серый цвет его середины (`#rrggbb`), `opacity` — 1.0.

    `opacity` — всегда 1.0: при частичной прозрачности нижние уровни
    просвечивают через верхние, и цвет полосы искажается. Полупрозрачный
    оверлей поверх цветного рельефа с такой «стопкой» невозможен — для него
    нужны непересекающиеся полосы.
    """
    features = []
    for index, ((low, _high, polygons), color) in enumerate(zip(bands, colors)):
        if not polygons:
            continue
        features.append(_feature(_multi_polygon(polygons), {
            "level": index,
            "shade": round(low, 4),
            "color": color,
            "opacity": 1.0,
        }))
    return {"type": "FeatureCollection", "features": features}


def split_antimeridian(line):
    """Режет линию на меридиане ±180°.

    Без этого отрезок, переходящий через шов карты (например, с 179° на −179°),
    рисуется через весь мир: на глобусе появляются длинные белые «шипы» из
    берега. Скачок долготы больше 180° — признак перехода через шов.
    """
    parts = []
    current = [line[0]]
    for index in range(1, len(line)):
        previous = line[index - 1]
        point = line[index]
        if abs(point[0] - previous[0]) > 180.0:
            if len(current) >= 2:
                parts.append(current)
            current = [point]
        else:
            current.append(point)
    if len(current) >= 2:
        parts.append(current)
    return parts


def coast_collection(chains) -> dict:
    """Берег линиями: тот же вектор, что уходит в SVG."""
    features = []
    for line in chains:
        if len(line) < 2:
            continue
        for piece in split_antimeridian(line):
            features.append(_feature(
                {"type": "LineString",
                 "coordinates": [[round(lon, 4), round(lat, 4)] for lon, lat in piece]},
                {"kind": "coast"},
            ))
    return {"type": "FeatureCollection", "features": features}


def water_collection(land_polygons, lakes, rivers_geo, nx: int, ny: int,
                     width: float, height: float) -> dict:
    """Вода: океан (карта с дырками-материками), озёра точками, реки линиями.

    `rivers_geo` — уже переведённые в градусы русла (`vector.river_lines`),
    `lakes` — найденные озёра с индексами центра и уровнем перелива.
    """
    features = []

    # Океан = вся карта минус суша: внешнее кольцо по рамке, дырки — кольца
    # суши. Это корректный GeoJSON и не требует булевых операций.
    holes = []
    for polygon in land_polygons:
        for ring in polygon:
            if len(ring) >= 3:
                holes.append(ring)
    border = [(-180.0, -90.0), (180.0, -90.0), (180.0, 90.0), (-180.0, 90.0),
              (-180.0, -90.0)]
    features.append(_feature(
        _polygon([border] + holes), {"kind": "ocean", "levelM": 0.0}
    ))

    for lake in lakes:
        cx, cy = lake["center"]
        features.append(_feature(
            {"type": "Point", "coordinates": [
                round((cx + 0.5) * width / nx - 180.0, 4),
                round(90.0 - (cy + 0.5) * height / ny, 4),
            ]},
            {"kind": "lake", "areaCells": lake["area_cells"],
             "surfaceM": round(lake["level"], 1)},
        ))

    for chain in rivers_geo:
        if len(chain) < 2:
            continue
        for piece in split_antimeridian(chain):
            features.append(_feature(
                {"type": "LineString",
                 "coordinates": [[round(lon, 4), round(lat, 4)] for lon, lat in piece]},
                {"kind": "river"},
            ))
    return {"type": "FeatureCollection", "features": features}


def write_collection(path, collection: dict) -> int:
    """Пишет GeoJSON компактно (без отступов) и возвращает число байт."""
    text = json.dumps(collection, ensure_ascii=False, separators=(",", ":"))
    path.write_text(text, encoding="utf-8", newline="\n")
    return len(text.encode("utf-8"))
