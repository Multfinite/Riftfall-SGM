"""Ответ на вопрос «какой климат в этой точке?» по таблице climate-points.

Полигональная карта климата обрезана по суше (рельефу), поэтому в океане и
морях полигонов нет. Сам климат модели определён в каждой ячейке — компактная
таблица `maps/climate/climate-points.json` (схема `planet.climate-points/1`)
хранит коды Кёппена, биомы и признак воды, и этот модуль отвечает по широте и
долготе для любой точки, включая океан/море.

Две формы таблицы (обе — `planet.climate-points/1`):

* `grid` (растровый режим `--climate-mesh grid`): `grid.nx/ny/lonMin/latMax/
  lonStep/latStep`, массивы `koppen[r][c]`, `biome_id`, `is_water` — отвечает
  ближайшая ячейка растровой сетки (прежнее поведение);
* `mesh` (полигональный режим, T12): `grid.mode == "mesh"`, `grid.nCells`,
  `centers` (`[lon, lat]` центров ячеек `Mesh`), массивы длины `N` по
  `cell_id`; ячейка точки — **`Mesh.cell_index(lat, lon)`** по полигонам
  `Cell.polygon` (принадлежность ячейке, шов ±180° и полюса учтены,
  контракт `planet.climate-mesh/1` §3.1). При отсутствии индекса полигонов
  в таблице — точный ближайший центр по `centers` (детерминированно, ничья →
  меньший id; помечается `lookup: "nearest-center"`).

CLI:
    python -m planetgen.climate.point --export Q:\\Temp\\Multfinite\\riftfall_export_1440 --lat 0 --lon -150
    python -m planetgen.climate.point --file <maps/climate/climate-points.json> --lat 55.7 --lon 37.6 --json
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

from .classify import biome_name

NEAREST_METHOD = "nearest-center"


def load_points(path_or_dir) -> dict:
    """Читает climate-points.json (файл или каталог экспорта)."""
    p = Path(path_or_dir)
    if p.is_dir():
        candidate = p / "maps" / "climate" / "climate-points.json"
        if not candidate.is_file():
            candidate = p / "climate" / "climate-points.json"
        p = candidate
    data = json.loads(p.read_text(encoding="utf-8"))
    if data.get("schema") != "planet.climate-points/1":
        raise ValueError(f"unsupported schema: {data.get('schema')!r}")
    return data


class _CentersIndex:
    """Быстрый точный поиск ближайшего центра для таблицы mesh-формы.

    Точная семантика `Mesh.nearest_center_index`: максимум скалярного
    произведения единичного вектора точки на центры, ничья → меньший `id`.
    Чистый numpy, индекс строится один раз на словарь таблицы (`_index`).
    """

    def __init__(self, centers):
        import numpy as np

        arr = np.asarray(centers, dtype=float)
        if arr.ndim != 2 or arr.shape[1] != 2 or arr.shape[0] == 0:
            raise ValueError(f"climate-points (mesh): centers формы {arr.shape}")
        self.n = int(arr.shape[0])
        self.lon = arr[:, 0]
        self.lat = arr[:, 1]
        cl = np.cos(np.radians(self.lat))
        lr = np.radians(self.lon)
        self.xyz = np.column_stack([cl * np.cos(lr), cl * np.sin(lr),
                                    np.sin(np.radians(self.lat))])

    def nearest(self, lat: float, lon: float) -> int:
        import numpy as np

        lat_r = math.radians(max(-90.0, min(90.0, float(lat))))
        lon_r = math.radians(((float(lon) + 180.0) % 360.0) - 180.0)
        q = (math.cos(lat_r) * math.cos(lon_r),
             math.cos(lat_r) * math.sin(lon_r), math.sin(lat_r))
        dots = self.xyz @ np.asarray(q, dtype=float)
        return int(np.argmax(dots))  # первый максимум = меньший id


def _mesh_index(points: dict):
    """Индекс mesh-таблицы: `mesh.Mesh` (точные полигоны ячеек), иначе None.

    Если в таблице сохранены полигоны ячеек (`cells[].polygon`, опциональный
    ключ mesh-формы), запрос идёт через `Mesh.cell_index(lat, lon)` —
    геометрическая принадлежность ячейке (контракт `planet.climate-mesh/1`
    §3.1). Иначе — `_CentersIndex` (точный ближайший центр).
    """
    grid = points.get("grid") or {}
    if grid.get("mode") != "mesh":
        return None
    cells_doc = points.get("cells")
    centers = points.get("centers")
    if not centers:
        return None
    if cells_doc and all(isinstance(c, dict) and c.get("polygon") for c in cells_doc):
        try:
            from . import mesh as _mesh_mod

            cells = []
            for i, c in enumerate(cells_doc):
                lon, lat = float(c["center"]["lon"]), float(c["center"]["lat"])
                cells.append(_mesh_mod.Cell(
                    id=i, center_lon=lon, center_lat=lat,
                    area_m2=float(c.get("areaM2", 1.0)),
                    polygon=c["polygon"], neighbors=list(c.get("neighbors", []))))
            return _MeshIndex(_mesh_mod.Mesh(radius_m=1.0, cells=cells, edges=[]))
        except Exception:  # noqa: BLE001 - битые полигоны → nearest-center
            return _CentersIndex(centers)
    return _CentersIndex(centers)


class _MeshIndex:
    """Ленивый индекс `Mesh` из таблицы: `cell_index` со сборкой по запросу.

    Индекс бинов строится при первом запросе (таблица может быть загружена и
    без запросов); при ошибке сборки/поиска — fallback на `nearest_center_index`.
    """

    def __init__(self, mesh_obj):
        self.mesh = mesh_obj
        self._ready = False

    def cell_index(self, lat: float, lon: float) -> int:
        self.mesh._ensure_centers_xyz()
        self.mesh._ensure_index()
        self._ready = True
        return int(self.mesh.cell_index(lat, lon))

    def nearest_center_index(self, lat: float, lon: float) -> int:
        self.mesh._ensure_centers_xyz()
        return int(self.mesh.nearest_center_index(lat, lon))


def _mesh_cell_of(index, lat: float, lon: float) -> tuple[int, str]:
    """Ячейка точки: `cell_index` (полигоны ячеек) или ближайший центр."""
    if isinstance(index, _CentersIndex):
        return index.nearest(lat, lon), NEAREST_METHOD
    try:
        return int(index.cell_index(lat, lon)), "cell_index"
    except Exception:  # noqa: BLE001 - fallback на ближайший центр
        return int(index.nearest_center_index(lat, lon)), NEAREST_METHOD


def _mesh_index_cached(points: dict):
    """Индекс mesh-таблицы с кэшем на времени жизни словаря.

    Словарь JSON-таблицы неизменяем в пределах объекта: ключ `_index`
    (индекс) допустим, как и `_eff` в `cache_climate_fields_mesh`.
    """
    index = points.get("_index")
    if index is None:
        index = _mesh_index(points)
        if index is not None:
            points["_index"] = index
    return index


def _answer(koppen_code: int, biome_id, water: bool, legend: dict,
            biome_legend: dict | None, lat: float, lon: float, **where) -> dict:
    out = {
        "lat": round(lat, 3),
        "lon": round(lon, 3),
        **where,
        "ocean": bool(water),
        "surface": "ocean" if water else "land",
        "koppenCode": int(koppen_code),
        "koppen": (legend or {}).get(str(int(koppen_code)))
                  or _koppen_name(int(koppen_code)),
        "biomeId": int(biome_id) if biome_id is not None else None,
        "biome": ((biome_legend or {}).get(str(int(biome_id)))
                  if biome_id is not None and (biome_legend or {}).get(str(int(biome_id)))
                  else (biome_name(int(biome_id)) if biome_id is not None else None)),
    }
    return out


def climate_at(points: dict, lat: float, lon: float) -> dict:
    """Климат ячейки для точки (lat, lon); широта клампится, долгота заворачивается.

    Растровая форма (`grid.nx/ny`) — прежняя логика: ближайшая ячейка сетки.
    Mesh-форма (`grid.mode == "mesh"`) — ячейка по `centers`/полигонам
    (`cell_index`, иначе ближайший центр); в ответе `cell`, `lookup`.
    """
    grid = points["grid"]
    lon = ((float(lon) + 180.0) % 360.0) - 180.0
    lat = max(-90.0, min(90.0, float(lat)))
    legend = points.get("legend") or {}
    biome_legend = points.get("legendBiomes") or {}
    if grid.get("mode") == "mesh":
        index = _mesh_index_cached(points)
        if index is None:
            raise ValueError("climate-points (mesh): отсутствуют centers")
        cell, lookup = _mesh_cell_of(index, lat, lon)
        code = int(points["koppen"][cell])
        biome = points.get("biome_id")
        biome_id = int(biome[cell]) if biome else None
        water_arr = points.get("is_water")
        water = bool(water_arr[cell]) if water_arr else False
        return _answer(code, biome_id, water, legend, biome_legend, lat, lon,
                       cell=int(cell), lookup=lookup)
    nx = int(grid["nx"])
    ny = int(grid["ny"])
    col = int(math.floor((lon - grid["lonMin"]) / grid["lonStep"])) % nx
    row = int(math.floor((grid["latMax"] - lat) / grid["latStep"]))
    row = max(0, min(ny - 1, row))
    code = int(points["koppen"][row][col])
    biome_id = None
    if points.get("biome_id"):
        biome_id = int(points["biome_id"][row][col])
    water = bool(points["is_water"][row][col]) if points.get("is_water") else False
    return _answer(code, biome_id, water, legend, biome_legend, lat, lon,
                   row=row, col=col)


def _koppen_name(code: int) -> str:
    try:
        from .classify import koppen_str
        return koppen_str(code)
    except Exception:  # noqa: BLE001
        return str(code)


def format_answer(answer: dict) -> str:
    where = "океан/море" if answer["ocean"] else "суша"
    biome = answer.get("biome") or "?"
    cell = answer.get("cell")
    place = f", ячейка {cell}" if cell is not None else ""
    return (f"Точка lat={answer['lat']}, lon={answer['lon']}{place}: {where}; "
            f"климат Кёппена {answer['koppen']} (код {answer['koppenCode']}), "
            f"биом {biome} (id {answer.get('biomeId')})")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Climate at a point (land or ocean)")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--file", help="путь к climate-points.json")
    src.add_argument("--export", help="каталог экспорта (ищет maps/climate/climate-points.json)")
    ap.add_argument("--lat", type=float, required=True)
    ap.add_argument("--lon", type=float, required=True)
    ap.add_argument("--json", action="store_true", help="печатать JSON")
    args = ap.parse_args(argv)
    points = load_points(args.file or args.export)
    answer = climate_at(points, args.lat, args.lon)
    if args.json:
        print(json.dumps(answer, ensure_ascii=False))
    else:
        print(format_answer(answer))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
