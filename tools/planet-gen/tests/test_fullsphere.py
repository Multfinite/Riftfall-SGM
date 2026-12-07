#!/usr/bin/env python3
"""Стражи полной сферы (FULLSPHERE-01): векторные карты без обрезки ±85°.

Решение владельца (2026-12-07): обрезка векторных карт по ±85° была
вынужденной для архивного MapLibre-превью; генератор данные не режет,
решения по отображению — за потребителем.

Проверяется:
1. дефолт `vector_lat_clamp_deg` = 90.0 (полная сфера);
2. `clamp_latitudes(clamp_deg=90)` — no-op (поле не меняется);
3. берег через проводку cli (params → clamp → coastlines) доходит за ±85°
   и не выходит за ±90;
4. пояса высот и векторный hillshade на полной сфере: максимум |lat| ровно 90;
5. меридианы гратикулы: полная широта -90…90;
6. диск шапки (capvector) фиксирован 84,5…90° и не зависит от зажима;
7. валидатор манифеста пропускает заливку до ±90°.

Запуск: python tests/test_fullsphere.py
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import capvector, hillshade, isobands, overlays, vector  # noqa: E402
from planetgen.bands import band_levels  # noqa: E402
from planetgen.field import solve_planet  # noqa: E402
from planetgen.overlay_registry import _meridian_feature  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

WIDTH, HEIGHT = 360.0, 180.0
NX, NY = 120, 60
FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def rings_max_abs_lat(bands) -> float:
    """Максимум |lat| по всем полигонам поясов [(low, high, polygons)]."""
    worst = 0.0
    for _low, _high, polygons in bands:
        for polygon in polygons:
            for ring in polygon:
                for _lon, lat in ring:
                    worst = max(worst, abs(lat))
    return worst


def rings_in_range(bands) -> bool:
    """Все координаты поясов в диапазоне широты GeoJSON [-90, 90]."""
    for _low, _high, polygons in bands:
        for polygon in polygons:
            for ring in polygon:
                for _lon, lat in ring:
                    if not -90.0 <= lat <= 90.0:
                        return False
    return True


def main() -> int:
    seed = 0x5EED
    params = PlanetParams(plates_min=12, plates_max=12, grid=(NX, NY),
                          band_step_m=1000.0, land_fraction=0.32)
    plates, field = solve_planet(seed, WIDTH, HEIGHT, params, "pcg32")

    # 1. Дефолт — полная сфера.
    check("дефолт vector_lat_clamp_deg = 90",
          PlanetParams().vector_lat_clamp_deg == 90.0,
          f"{PlanetParams().vector_lat_clamp_deg}")

    # 2. Зажим 90° — no-op: поле не меняется.
    clamped = vector.clamp_latitudes(field, NX, NY,
                                     clamp_deg=params.vector_lat_clamp_deg)
    check("clamp_latitudes(90) — no-op", clamped == field)
    old = vector.clamp_latitudes(field, NX, NY, clamp_deg=85.0)
    check("clamp_latitudes(85) по-прежнему работает", old != field,
          "совместимость --set vectorLatClampDeg=85")

    # 3. Берег через проводку params (как в cli.py): за старой обрезкой.
    coast = vector.coastlines(clamped, NX, NY, WIDTH, HEIGHT,
                              tolerance_deg=params.coast_simplify_deg)
    coast_max = max(abs(lat) for chain in coast for _lon, lat in chain)
    check("берег доходит за ±85°", coast_max > 85.0, f"max|lat|={coast_max}")
    check("берег не выходит за ±90°", coast_max <= 90.0, f"max|lat|={coast_max}")
    raw_coast = vector.coastlines(field, NX, NY, WIDTH, HEIGHT,
                                  tolerance_deg=params.coast_simplify_deg)
    check("берег при дефолте = берег необработанного поля", coast == raw_coast)

    # 4. Пояса высот и hillshade: максимум |lat| ровно 90, диапазон GeoJSON.
    levels = band_levels(-10000.0, 10000.0, 1000.0)
    bands = isobands.build_bands(
        clamped, NX, NY, levels, WIDTH, HEIGHT,
        tolerance_deg=params.band_tolerance_deg, step=2,
        fine_levels=(0.0,), lat_limit_deg=params.vector_lat_clamp_deg)
    bands_max = rings_max_abs_lat(bands)
    check("пояса: максимум |lat| = 90", bands_max == 90.0, f"max={bands_max}")
    check("пояса: координаты в [-90, 90]", rings_in_range(bands))

    shade = hillshade.smooth_shade(
        hillshade.shade_grid(field, NX, NY, (params.hillshade_azimuth_deg,
                                            params.hillshade_zenith_deg),
                             params.planet_radius_km),
        NX, NY, params.hillshade_vector_smoothing_cells)
    _coll, shade_bands, _shade, _range = hillshade.build_hillshade_vector(
        field, NX, NY, levels=params.hillshade_levels,
        lat_limit_deg=params.vector_lat_clamp_deg, shade=shade)
    shade_max = rings_max_abs_lat(shade_bands)
    check("hillshade: максимум |lat| = 90", shade_max == 90.0, f"max={shade_max}")
    check("hillshade: координаты в [-90, 90]", rings_in_range(shade_bands))
    _grid, _snx, _sny, lat_top = hillshade.resample_shade(
        shade, NX, NY, params.vector_lat_clamp_deg, step=3)
    check("resample_shade: lat_top = 90", lat_top == 90.0, f"{lat_top}")

    # 5. Меридианы: полная широта -90…90, шаг 2°.
    meridian = _meridian_feature(30.0)
    lats = [point[1] for point in meridian["geometry"]["coordinates"]]
    check("меридиан начинается на -90", lats[0] == -90.0, f"{lats[0]}")
    check("меридиан заканчивается на 90", lats[-1] == 90.0, f"{lats[-1]}")
    check("меридиан покрывает всю широту (шаг 2°)",
          lats == [float(lat) for lat in range(-90, 91, 2)],
          f"{len(lats)} точек")

    # 6. Диск шапки: фиксированное окно 84,5…90°, не зависит от зажима.
    check("кромка диска шапки фиксирована 84,5°",
          capvector.CAP_LIMIT_DEG == 84.5, f"{capvector.CAP_LIMIT_DEG}")
    expected_rows = round((90.0 - 84.5) / 180.0 * NY)
    check("строки диска шапки не зависят от зажима",
          capvector.cap_rows(NY) == expected_rows,
          f"{capvector.cap_rows(NY)} против {expected_rows}")
    cap_bands = capvector.cap_relief_bands(clamped, NX, NY, levels, north=True)
    cap_max = rings_max_abs_lat(cap_bands)
    cap_min = 90.0
    for _low, _high, polygons in cap_bands:
        for polygon in polygons:
            for ring in polygon:
                for _lon, lat in ring:
                    cap_min = min(cap_min, lat)
    check("диск шапки доходит до полюса 90°", cap_max == 90.0, f"max={cap_max}")
    check("диск шапки не ниже кромки 84,5°", cap_min >= 84.5, f"min={cap_min}")

    # 7. Валидатор манифеста пропускает заливку до ±90°.
    with tempfile.TemporaryDirectory() as tmp:
        maps = Path(tmp)
        (maps / "graticule").mkdir()
        # Кольцо уплотнено, как у генератора (vector.densify_ring):
        # без промежуточных точек ребро -180…180 рвётся через антимеридиан.
        lons = [float(v) for v in range(-180, 181, 10)]
        ring = [[lon, -90.0] for lon in lons] \
            + [[lon, 90.0] for lon in reversed(lons)]
        fill_at_poles = {
            "type": "FeatureCollection", "features": [{
                "type": "Feature",
                "properties": {"color": "#112233", "level": 0},
                "geometry": {"type": "Polygon", "coordinates": [ring]},
            }],
        }
        (maps / "relief-hillshade.geojson").write_text(
            json.dumps(fill_at_poles), encoding="utf-8")
        line = {"type": "FeatureCollection", "features": [{
            "type": "Feature", "properties": {},
            "geometry": {"type": "LineString",
                         "coordinates": [[0.0, -90.0], [0.0, 90.0]]},
        }]}
        (maps / "coast.geojson").write_text(json.dumps(line), encoding="utf-8")
        graticule = {"type": "FeatureCollection", "features": [{
            "type": "Feature", "properties": {"color": "#9fb3c8"},
            "geometry": {"type": "LineString",
                         "coordinates": [[30.0, lat]
                                        for lat in range(-90, 91, 2)]},
        }]}
        for name in ("meridians.geojson", "parallels.geojson"):
            (maps / "graticule" / name).write_text(
                json.dumps(graticule), encoding="utf-8")
        manifest = overlays.build_manifest("seed", "pcg32", maps)
        errors = overlays.validate_manifest(manifest, maps)
        check("валидатор манифеста пропускает заливку до ±90°", not errors,
              "; ".join(errors))

    print()
    if FAILURES:
        print(f"FAIL: {FAILURES} проверок провалено")
        return 1
    print("OK: полная сфера")
    return 0


if __name__ == "__main__":
    sys.exit(main())
