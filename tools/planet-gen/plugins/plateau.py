"""Плоскогорья: сглаженные поднятые площадки на суше.

Второй эталонный плагин: показывает, что объект может не только поднимать
точки, но и сглаживать участок — плоскогорье выравнивает высоту внутри
пятна, а не просто добавляет горб.

Форма пятна не круглая: радиус гуляет по азимуту на несколько гармоник, а к
краю подъём сходит на нет плавно. Ровный круг с резкой границей читался на
карте как наклеенная монета, а не как рельеф.
"""

import math
import random

NAME = "plateau"
PARAMETERS = {
    "count": 4,
    "uplift_m": 1400.0,
    "radius_deg": 6.0,
    "flatten": 0.7,
    # Насколько радиус пятна гуляет по азимуту (доля радиуса) и какую долю
    # радиуса занимает плавный сход к краю.
    "edge_irregularity": 0.35,
    "rim_fraction": 0.35,
}


def activate(ctx):
    return any(value > 0.0 for row in ctx.field for value in row)


def _harmonics(irregularity: float, rng) -> list:
    """Гармоники формы пятна: номер, амплитуда и фаза по азимуту."""
    irregularity = max(0.0, min(0.9, irregularity))
    return [(index, irregularity * 0.55 / index, rng.uniform(0.0, 2.0 * math.pi))
            for index in (2, 3, 5)]


def _radius_at(azimuth: float, radius: float, harmonics) -> float:
    factor = 1.0
    for index, amplitude, phase in harmonics:
        factor += amplitude * math.sin(index * azimuth + phase)
    return radius * max(0.3, factor)


def apply(ctx):
    rows = ctx.ny + 1
    cols = ctx.nx + 1
    land = [(j, i) for j, row in enumerate(ctx.field)
            for i, value in enumerate(row) if value > 0.0]
    if not land:
        return
    count = int(ctx.params.get("count", 4))
    uplift = float(ctx.params.get("uplift_m", 1400.0))
    radius = float(ctx.params.get("radius_deg", 6.0))
    flatten = max(0.0, min(1.0, float(ctx.params.get("flatten", 0.7))))
    irregularity = float(ctx.params.get("edge_irregularity", 0.35))
    rim = max(0.05, min(0.9, float(ctx.params.get("rim_fraction", 0.35))))
    rng = random.Random(2718)

    for _ in range(count):
        j, i = land[rng.randrange(len(land))]
        lat = 90.0 - 180.0 * j / ctx.ny
        lon = 360.0 * i / ctx.nx - 180.0
        harmonics = _harmonics(irregularity, rng)
        inside = []
        weights = []
        for jj in range(rows):
            row_lat = 90.0 - 180.0 * jj / ctx.ny
            for ii in range(cols):
                row_lon = 360.0 * ii / ctx.nx - 180.0
                dlat = row_lat - lat
                dlon = abs(row_lon - lon)
                dlon = min(dlon, 360.0 - dlon) * math.cos(math.radians(lat))
                distance = math.hypot(dlat, dlon)
                if distance > radius:
                    continue
                azimuth = math.atan2(dlat, dlon) if distance > 1e-9 else 0.0
                local = _radius_at(azimuth, radius, harmonics)
                if distance > local:
                    continue
                # Плавный сход к краю: ровная ступень давала резкую кромку.
                t = distance / local
                weight = 1.0 if t <= 1.0 - rim else (1.0 - t) / rim
                weight = max(0.0, min(1.0, weight))
                inside.append((jj, ii))
                weights.append(weight * weight * (3.0 - 2.0 * weight))
        if not inside:
            continue
        mean = sum(ctx.field[jj][ii] for jj, ii in inside) / len(inside)
        for (jj, ii), weight in zip(inside, weights):
            value = ctx.field[jj][ii]
            ctx.field[jj][ii] = (value * (1.0 - flatten * weight)
                                 + mean * flatten * weight + uplift * weight)
