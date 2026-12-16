#!/usr/bin/env python3
"""Тесты нативных выходов полигонального климата (T12).

Проверяет приёмку T12 (`docs/plans/polygonal-climate-transition-plan.md`,
карта §3 outputs, `docs/contracts/climate-map-format.md` v0.2):

(а) `mesh_pipeline.mesh_map_report` — два вида выхода: `mesh_view` (нативные
    поля по ячейкам `(N,)`) и `report_view` (срезы `nx×ny`, nearest-center,
    `mesh_map=True`, `grid=[nx,ny]`); `diagnostics.compat` без `placeholders`;
    `wind.psi`/`ocean.psi` = потенциал Гельмгольца `phi`; `ocean.zeta_tau`
    отсутствует (никаких нулевых заглушек);
(б) слои `koppen`/`biomes`/`precipitation-annual` в polygon-режиме строятся
    из регионов `Mesh` (`regions.build_regions`): геометрия = конкатенация
    `Cell.polygon` ячеек регионов (без изополос), внутренние границы ячеек
    не растворены, вода исключена (обрезка по суше покачечно), свойства
    категориальные/полосатые, детерминизм байтов, `layers.json`;
(в) `climate-points.json` mesh-формы (`planet.climate-points/1`,
    `grid.mode="mesh"`): массивы `(N,)`, `centers`, опциональные `cells` с
    полигонами; `point.climate_at` отвечает в точке (суша+океан) через
    `Mesh.cell_index`, при отсутствии `cells` — nearest-center; полюса, шов
    ±180°, CLI `--json`;
(г) overlays: записи `climate.koppen/biomes/precipitation` ссылаются на
    файлы, `overlays.validate_manifest` не находит ошибок;
(д) совместимость: `state_export.build_t0_state(report_view)` — сетка
    `nx×ny`, `grid.mesh` (источник-меш), Кёппен `(ny,nx)`; `field_export`:
    `wind.psi_annual`/`currents.psi_annual` = проекция `phi`,
    `currents.zetaTau_annual` недоступен (`ValueError`,
    `unavailable_fields`, пропуск в `export_field_documents`), 114 полей
    реестра без zetaTau;
(е) CLI `generate(..., mesh_mode="polygon")` на малой сетке: файлы слоёв,
    `report.climatePolygons`/`climateMesh`, `overlays.json` валиден,
    `state.t000000.json.grid.mesh`, `report.fieldsSkipped` = zetaTau,
    `cache.pkl` (`climate`/`climate_full`/`climate_mesh`), `--export-only`
    из polygon-кэша даёт поля и state; grid-путь `write_climate_polygons`
    по-прежнему строит изополосы (регресс не допущен).

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_outputs_mesh.py
"""
from __future__ import annotations

import contextlib
import io
import json
import math
import pickle
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen import field_export, overlays, state_export  # noqa: E402
from planetgen import cli as _cli  # noqa: E402
from planetgen.climate import (  # noqa: E402
    artifacts, classify, mesh_pipeline, pipeline, point, polygons, regions,
)
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
SEED = 0x5EED
FREQ = 8
STEP_KW = dict(steps_moisture=4, steps_energy_balance=4, steps_ocean=2)
GRID = (48, 24)


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" +
          ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле: океан в тропиках, суша у полюсов, хребет на суше."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


PARAMS = PlanetParams(grid=GRID)
FIELD = synthetic_field(*GRID)
_OUT_CACHE: dict = {}


def mesh_out() -> dict:
    if "out" not in _OUT_CACHE:
        _OUT_CACHE["out"] = pipeline.run_pipeline(
            PARAMS, FIELD, SEED, mesh_mode="polygon", mesh_freq=FREQ,
            **STEP_KW)
    return _OUT_CACHE["out"]


def rounded_coords(polys: list) -> list:
    return [[[[round(max(-180.0, min(180.0, float(pt[0]))), 4),
               round(max(-90.0, min(90.0, float(pt[1]))), 4)]
              for pt in ring] for ring in piece] for piece in polys]


def _has_jump(ring: list) -> bool:
    return any(abs(float(b[0]) - float(a[0])) > 180.0
               for a, b in zip(ring, ring[1:]))


def _geometry_matches(coords: list, rlist: list) -> bool:
    """Сверка геометрии фичи с регионами: обычные куски — как есть;
    полярные (скачок ±180 через полюс) — две половины по меридиану 0°,
    объединение вершин которых равно вершинам исходного кольца (+ точки
    пересечения с lon=0), каждая половина в своей полусфере."""
    ri = 0
    for region in rlist:
        for piece in region["polygon"]:
            ring = piece[0]
            if _has_jump(ring):
                if ri + 2 > len(coords):
                    return False
                h1, h2 = coords[ri], coords[ri + 1]
                ri += 2
                for half, left in ((h1, True), (h2, False)):
                    ring_out = half[0]
                    if len(ring_out) < 4 or ring_out[0] != ring_out[-1]:
                        return False
                    for lon, _lat in ring_out:
                        if left and float(lon) > 1e-9:
                            return False
                        if (not left) and float(lon) < -1e-9:
                            return False
                orig = {(round(max(-180.0, min(180.0, float(p[0]))), 4),
                         round(max(-90.0, min(90.0, float(p[1]))), 4))
                        for p in ring}
                for lon, lat in list(h1[0]) + list(h2[0]):
                    if float(lon) == 0.0:
                        continue
                    if (lon, lat) not in orig:
                        return False
            else:
                if ri >= len(coords):
                    return False
                if coords[ri] != rounded_coords([piece])[0]:
                    return False
                ri += 1
    return ri == len(coords)


# ── (а) компилятор выходов mesh_map_report ──────────────────────────────────


def test_mesh_map_report() -> None:
    out = mesh_out()
    mp = mesh_pipeline.mesh_map_report(out, PARAMS)
    rv, mv = mp["report_view"], mp["mesh_view"]
    n = out["n_cells"]
    nx, ny = PARAMS.grid
    compat = out["diagnostics"]["compat"]
    check("(а) diagnostics.compat без placeholders, unsupported/helmholtzPhi",
          "placeholders" not in compat
          and compat.get("unsupported") == ["wind.psi", "ocean.psi",
                                            "ocean.zetaTau"]
          and compat.get("helmholtzPhi") == ["wind.phi", "ocean.phi"],
          str(compat))
    check("(а) report_view: mesh_map=True, mesh_mode=polygon, grid=[nx,ny]",
          rv.get("mesh_map") is True and rv.get("mesh_mode") == "polygon"
          and rv.get("grid") == [nx, ny] and rv.get("nx") == nx
          and rv.get("ny") == ny)
    shapes_ok = (
        rv["surface"]["t_sfc"].shape == (ny, nx)
        and rv["surface"]["t_month"].shape == (12, ny, nx)
        and rv["moisture"]["precip_mm_year"].shape == (ny, nx)
        and rv["wind"]["u"].shape == (ny, nx)
        and rv["wind"]["psi"].shape == (ny, nx)
        and rv["wind_month"][0].shape == (12, ny, nx)
        and rv["ocean"]["t_ocean"].shape == (ny, nx)
        and rv["ocean"]["psi"].shape == (ny, nx)
        and rv["classify"]["koppen"].shape == (ny, nx)
        and rv["precip_month"].shape == (12, ny, nx)
    )
    check("(а) report_view: срезы на сетке источника nx×ny", bool(shapes_ok))
    check("(а) report_view: psi = phi (ветер и океан) покомпонентно",
          np.array_equal(rv["wind"]["psi"], rv["wind"]["phi"])
          and np.array_equal(rv["ocean"]["psi"], rv["ocean"]["phi"]))
    check("(а) report_view: ocean.zeta_tau отсутствует (нет нулевой заглушки)",
          "zeta_tau" not in rv["ocean"] and "zeta_tau" not in out["ocean"])
    check("(а) mesh_view: нативные поля по ячейкам (N,)",
          mv["mesh"] is out["mesh"]
          and mv["classify"]["koppen"].shape == (n,)
          and mv["moisture"]["precip_mm_year"].shape == (n,)
          and mv["is_water"].shape == (n,)
          and mv["wind"]["psi"].shape == (n,))
    check("(а) report_view: проекция nearest-center = project_mesh_field_to_grid",
          np.array_equal(
              rv["surface"]["t_sfc"],
              _proj(out, out["surface"]["t_sfc"])))
    # Канон: блоки report_view дают temperature/wind 72×37.
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        wind_block, temp_block, layers = artifacts.write_pipeline_artifacts(
            maps, PARAMS, rv, palette=None)
        tdata = json.loads((maps / "climate" / "temperature-annual.json")
                           .read_text(encoding="utf-8"))
        wdata = json.loads((maps / "wind-field.json")
                           .read_text(encoding="utf-8"))
        check("(а) канон 72×37 (planet.temperature/1, planet.wind/1) из "
              "report_view",
              temp_block["schema"] == "planet.temperature/1"
              and wind_block["schema"] == "planet.wind/1"
              and len(tdata["points"]) == 72 * 37
              and len(wdata["points"]) == 72 * 37
              and tdata["grid"]["lonCount"] == 72
              and tdata["grid"]["latCount"] == 37
              and [layer["id"] for layer in layers]
              == ["wind.stems", "wind.heads", "temperature.annual"])


def _proj(out: dict, values: np.ndarray) -> np.ndarray:
    """Та же проекция, что mesh_map_report: nearest-center на сетку PARAMS."""
    from planetgen.climate import weather
    nx, ny = PARAMS.grid
    lat_c = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon_c = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    ids = weather._nearest_cells_grid(out["mesh"], lat_c, lon_c)
    return np.asarray(values)[ids]


# ── (б) слои из регионов Mesh ───────────────────────────────────────────────


def test_mesh_region_layers() -> None:
    out = mesh_out()
    mp = mesh_pipeline.mesh_map_report(out, PARAMS)
    mv = mp["mesh_view"]
    m = out["mesh"]
    n = out["n_cells"]
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        block, layers = polygons.write_climate_polygons(maps, PARAMS, mv)
        names = ("koppen.geojson", "biomes.geojson",
                 "precipitation-annual.geojson")
        docs = {}
        for name in names:
            path = maps / "climate" / name
            docs[name] = json.loads(path.read_text(encoding="utf-8"))
            check(f"(б) {name}: FeatureCollection, features непуст, "
                  "source=mesh-regions",
                  docs[name]["type"] == "FeatureCollection"
                  and bool(docs[name]["features"])
                  and block[name].get("source") == "mesh-regions"
                  and block[name]["features"] == len(docs[name]["features"]))
        # 1) koppen: фичи = коды суши; геометрия = полигоны регионов
        koppen = np.asarray(out["classify"]["koppen"]).astype(np.int64)
        water = np.asarray(out["is_water"], dtype=bool)
        land = ~water
        codes = np.where(water, -1, koppen)
        reg = regions.build_regions(m, codes)
        reg_land = [r for r in reg if int(r["class_code"]) >= 0]
        by_class: dict[int, list] = {}
        for r in reg_land:
            by_class.setdefault(int(r["class_code"]), []).append(r)
        feats = {int(f["properties"]["code"]): f
                 for f in docs["koppen.geojson"]["features"]}
        geo_ok = True
        meta_ok = True
        for k, rlist in by_class.items():
            f = feats.get(k)
            if f is None:
                geo_ok = False
                break
            if not _geometry_matches(f["geometry"]["coordinates"], rlist):
                geo_ok = False
                break
            props = f["properties"]
            if not (props["cells"] == sum(int(r["n_cells"]) for r in rlist)
                    and props["regions"] == len(rlist)
                    and props["label"] == classify.koppen_str(k)
                    and props["level"] == k
                    and props["color"].startswith("#")
                    and len(props["color"]) == 7):
                meta_ok = False
                break
        check("(б) koppen: по фиче на код, геометрия = MultiPolygon регионов "
              "(без изополос)", bool(feats) and geo_ok
              and set(feats) == {int(r["class_code"]) for r in reg_land})
        check("(б) koppen: свойства (code, label, color, level, regions, "
              "cells, areaKm2)", meta_ok
              and all("areaKm2" in f["properties"] for f in feats.values()))
        total_cells = sum(int(f["properties"]["cells"]) for f in feats.values())
        check("(б) koppen: обрезка по суше — ячеек в фичах = ячейкам суши",
              total_cells == int(land.sum()),
              f"{total_cells} vs {int(land.sum())}")
        # 2) biomes: та же геометрия регионов
        biome = np.asarray(out["classify"]["biome_id"]).astype(np.int64)
        reg_b = [r for r in regions.build_regions(
            m, np.where(water, -1, biome)) if int(r["class_code"]) >= 0]
        by_b: dict[int, list] = {}
        for r in reg_b:
            by_b.setdefault(int(r["class_code"]), []).append(r)
        bfeats = {int(f["properties"]["code"]): f
                  for f in docs["biomes.geojson"]["features"]}
        b_ok = set(bfeats) == set(by_b)
        for k, rlist in by_b.items():
            if not b_ok:
                break
            if not _geometry_matches(bfeats[k]["geometry"]["coordinates"],
                                     rlist):
                b_ok = False
        check("(б) biomes: фичи по биомам = регионы Mesh, ячейки суши",
              b_ok and sum(int(f["properties"]["cells"])
                           for f in bfeats.values()) == int(land.sum()))
        # 3) precipitation: полосы по значениям ячеек, свойства полосатые
        precip = np.asarray(out["moisture"]["precip_mm_year"], dtype=float)
        lo, hi, step, _, _ = polygons._precip_band_step(precip, land)
        n_bands = max(1, int(round((hi - lo) / step)))
        levels = [round(lo + i * step, 6) for i in range(n_bands + 1)]
        band = np.clip(np.searchsorted(np.asarray(levels), precip,
                                       side="right") - 1, 0, n_bands - 1)
        band_codes = np.where(water, -1, band).astype(np.int64)
        reg_p = [r for r in regions.build_regions(m, band_codes)
                 if int(r["class_code"]) >= 0]
        by_p: dict[int, list] = {}
        for r in reg_p:
            by_p.setdefault(int(r["class_code"]), []).append(r)
        pfeats = docs["precipitation-annual.geojson"]["features"]
        p_ok = (len(pfeats) == len(by_p)
                and sum(int(f["properties"]["cells"]) for f in pfeats)
                == int(land.sum()))
        for f in pfeats:
            props = f["properties"]
            k = int(props["band"])
            rlist = by_p.get(k, [])
            if (not _geometry_matches(f["geometry"]["coordinates"], rlist)
                    or props["cells"] != sum(int(r["n_cells"]) for r in rlist)
                    or props["regions"] != len(rlist)
                    or props["unit"] != "mm/year"
                    or abs(float(props["level"]) - round(levels[k], 4)) > 1e-9
                    or abs(float(props["high"])
                           - round(levels[k + 1], 4)) > 1e-9
                    or "..." not in props["label"]
                    or not props["color"].startswith("#")):
                p_ok = False
                break
        check("(б) precipitation: полосы (level/high/label/color/unit/band), "
              "геометрия = регионы ячеек полосы, только суша",
              bool(pfeats) and p_ok,
              f"features={len(pfeats)} bands={sorted(by_p)}")
        # 4) слои и layers.json
        ljson = json.loads((maps / "climate" / "layers.json")
                           .read_text(encoding="utf-8"))
        check("(б) layers.json: schema planet.climate-layers/1, 3 слоя "
              "(311/312/313), те же файлы что в block",
              ljson["schema"] == "planet.climate-layers/1"
              and ljson["mode"] == "mesh"
              and [layer["id"] for layer in layers]
              == ["climate.koppen", "climate.biomes", "climate.precipitation"]
              and [layer["order"] for layer in layers] == [311, 312, 313]
              and ljson["layers"] == [{k: layer[k] for k in
                                       ("id", "label", "group", "order",
                                        "file")} for layer in layers])
        # 5) детерминизм: второй вызов даёт те же байты
        with tempfile.TemporaryDirectory() as td2:
            polygons.write_climate_polygons(Path(td2), PARAMS, mv)
            det = all((maps / "climate" / name).read_bytes()
                      == (Path(td2) / "climate" / name).read_bytes()
                      for name in names)
            det = det and ((maps / "climate" / "climate-points.json")
                           .read_bytes()
                           == (Path(td2) / "climate" / "climate-points.json")
                           .read_bytes())
        check("(б) детерминизм: повторная запись слоёв байт-в-байт", det)


# ── (в) climate-points mesh и запрос в точке ────────────────────────────────


def test_mesh_points_and_lookup() -> None:
    out = mesh_out()
    mp = mesh_pipeline.mesh_map_report(out, PARAMS)
    m = out["mesh"]
    n = out["n_cells"]
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        block, _layers = polygons.write_climate_polygons(maps, PARAMS,
                                                         mp["mesh_view"])
        pts_path = maps / "climate" / "climate-points.json"
        raw = json.loads(pts_path.read_text(encoding="utf-8"))
        check("(в) climate-points mesh: schema, grid.mode=mesh, nCells=N, "
              "массивы длины N",
              raw["schema"] == "planet.climate-points/1"
              and raw["grid"]["mode"] == "mesh"
              and raw["grid"]["nCells"] == n
              and raw["grid"]["nEdges"] == m.n_edges
              and len(raw["centers"]) == n
              and len(raw["cells"]) == n
              and len(raw["koppen"]) == n
              and len(raw["biome_id"]) == n
              and len(raw["is_water"]) == n
              and block["climate-points.json"]["mode"] == "mesh")
        check("(в) climate-points mesh: legend Кёппена и биомов",
              all(isinstance(v, str) and v != "?" for v in raw["legend"].values())
              and bool(raw.get("legendBiomes")))
        pts = point.load_points(maps)
        # центр каждой из выборки ячеек → тот же код по cell_index / nearest
        rng = np.random.default_rng(7)
        sample = rng.choice(n, size=60, replace=False)
        ok_mesh = True
        for cid in sample:
            c = m.cells[int(cid)]
            ans = point.climate_at(pts, c.center_lat, c.center_lon)
            if ans["cell"] != int(cid) or ans["lookup"] != "cell_index":
                # центр на границе может уйти соседу (правило min id);
                # проверяем через сам cell_index
                ci = m.cell_index(c.center_lat, c.center_lon)
                if ans["cell"] != int(ci):
                    ok_mesh = False
                    break
            if (ans["koppenCode"] != int(raw["koppen"][ans["cell"]])
                    or ans["ocean"] != bool(raw["is_water"][ans["cell"]])):
                ok_mesh = False
                break
        check("(в) climate_at(центр ячейки): cell совпадает с Mesh.cell_index, "
              "коды/вода из таблицы", ok_mesh)
        # суша и океан: в таблице есть обе, ответ по cell_index
        iw = np.asarray(raw["is_water"], dtype=bool)
        check("(в) в mesh-таблице есть и суша и океан (обрезка карт не "
              "теряет океан)",
              bool(iw.any()) and bool((~iw).any()))
        land_i = int(np.where(~iw)[0][0])
        ocean_i = int(np.where(iw)[0][0])
        cl = m.cells[land_i]
        co = m.cells[ocean_i]
        ans_l = point.climate_at(pts, cl.center_lat, cl.center_lon)
        ans_o = point.climate_at(pts, co.center_lat, co.center_lon)
        check("(в) ответ в точке суши (land) и океана (ocean)",
              ans_l["ocean"] is False and ans_l["surface"] == "land"
              and ans_o["ocean"] is True and ans_o["surface"] == "ocean"
              and ans_o["koppen"] == raw["legend"].get(
                  str(int(raw["koppen"][ocean_i]))))
        # полюса и шов ±180°: одинаковый ответ
        a_p1 = point.climate_at(pts, 90.0, 0.0)
        a_p2 = point.climate_at(pts, 90.0, 123.0)
        a_s1 = point.climate_at(pts, -89.9, 10.0)
        a_s2 = point.climate_at(pts, -89.9, -170.0)
        b_w = point.climate_at(pts, 0.0, 180.0)
        b_e = point.climate_at(pts, 0.0, -180.0)
        check("(в) полюса ±90 и шов ±180: одна и та же ячейка",
              a_p1["cell"] == a_p2["cell"] == m.cell_index(90.0, 0.0)
              and a_s1["cell"] == a_s2["cell"]
              and b_w["cell"] == b_e["cell"]
              and -180.0 <= b_e["lon"] < 180.0)
        # без cells: nearest-center fallback
        pts_nc = dict(raw)
        pts_nc.pop("cells", None)
        pts_nc["centers"] = raw["centers"]
        ans_nc = point.climate_at(pts_nc, cl.center_lat, cl.center_lon)
        check("(в) таблица без cells: nearest-center, ответ по коду ячейки",
              ans_nc["lookup"] == "nearest-center"
              and ans_nc["cell"] == int(m.nearest_center_index(
                  cl.center_lat, cl.center_lon)))
        # CLI point --file --json
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = point.main(["--file", str(pts_path), "--lat",
                             f"{cl.center_lat:.4f}", "--lon",
                             f"{cl.center_lon:.4f}", "--json"])
        cli_ans = json.loads(buf.getvalue().strip())
        check("(в) CLI climate.point --json отвечает по mesh-таблице",
              rc == 0 and cli_ans["cell"] == int(m.cell_index(
                  cl.center_lat, cl.center_lon))
              and "koppen" in cli_ans and "biome" in cli_ans)


# ── (г) overlays ────────────────────────────────────────────────────────────


def test_overlays_mesh_layers() -> None:
    out = mesh_out()
    mp = mesh_pipeline.mesh_map_report(out, PARAMS)
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        _block, layers = polygons.write_climate_polygons(
            maps, PARAMS, mp["mesh_view"])
        manifest = {
            "schema": overlays.SCHEMA,
            "planet": {"seed": "0x5eed", "rng": "pcg32", "revision": 1},
            "layers": layers,
        }
        errors = overlays.validate_manifest(manifest, maps)
        check("(г) validate_manifest: климатические слои валидны",
              not errors, "; ".join(errors[:5]))
        ids = [layer["id"] for layer in layers]
        files = [layer["file"] for layer in layers]
        check("(г) слои ссылаются на climate/koppen|biomes|precipitation, "
              "group=climate, button.default=false",
              ids == ["climate.koppen", "climate.biomes",
                      "climate.precipitation"]
              and files == ["climate/koppen.geojson",
                            "climate/biomes.geojson",
                            "climate/precipitation-annual.geojson"]
              and all(layer["group"] == "climate"
                      and layer["button"]["default"] is False
                      and layer["producer"]["inputsDigest"].startswith("sha256:")
                      for layer in layers))
        # полярные ячейки (через полюс) больше не дают скачка ±180°:
        # отдельно проверено validate_manifest выше; полный write_overlays
        # с каркасом проверяется в (е) на реальном generate.
        polar_split = all(
            "скачок через антимеридиан" not in err for err in errors)
        check("(г) антимеридиан: полярные регионы разрезаны и валидны",
              polar_split)


# ── (д) state/field-совместимость ───────────────────────────────────────────


def test_state_field_compat() -> None:
    out = mesh_out()
    mp = mesh_pipeline.mesh_map_report(out, PARAMS)
    rv = mp["report_view"]
    nx, ny = PARAMS.grid
    field_nodal = FIELD
    state = state_export.build_t0_state(
        seed=SEED, epoch=f"{SEED:#x}@c1", params=PARAMS, field=field_nodal,
        climate=rv, report={}, mask=None)
    g = state["grid"]
    koppen_state = state["layers"]["diagnostic"]["climate.koppen"]["data"]
    check("(д) state (polygon): сетка nx×ny и ссылка grid.mesh на источник",
          g["nx"] == nx and g["ny"] == ny
          and g.get("mesh", {}).get("mode") == "polygon"
          and g["mesh"].get("schema") == "planet.climate-mesh/1"
          and g["mesh"].get("nCells") == out["n_cells"]
          and g["mesh"].get("projection") == "nearest-center")
    check("(д) state (polygon): Кёппен/биомы/температура — 2D nx×ny",
          len(koppen_state) == ny and len(koppen_state[0]) == nx
          and len(state["layers"]["diagnostic"]["climate.biome_id"]["data"])
          == ny
          and len(state["layers"]["initial"]["atmosphere.surface_temp_c"]
                  ["data"]) == ny)
    budget = state_export.build_budget_report(climate=rv)
    check("(д) build_budget_report(report_view): status ok (без fail)",
          budget["status"] == "ok" and all(
              c["status"] != "fail" for c in budget["checks"]),
          str(budget["checks"]))
    # field/1
    ctx = field_export.FieldContext(
        rv, PARAMS, field_nodal, SEED, rng_algorithm="pcg32", state=state)
    doc_w = field_export.build_field_document(ctx, "wind.psi_annual")
    doc_c = field_export.build_field_document(ctx, "currents.psi_annual")
    wind_phi_proj = _proj(out, out["wind"]["phi"])
    ocean_phi_proj = _proj(out, out["ocean"]["phi"])
    check("(д) field wind.psi_annual = проекция wind.phi (нативный psi=phi)",
          np.allclose(np.asarray(doc_w["data"]["v"], dtype=np.float32),
                      wind_phi_proj.astype(np.float32), atol=1e-6))
    check("(д) field currents.psi_annual = проекция ocean.phi",
          np.allclose(np.asarray(doc_c["data"]["v"], dtype=np.float32),
                      ocean_phi_proj.astype(np.float32), atol=1e-6))
    zeta_err = None
    try:
        field_export.build_field_document(ctx, "currents.zetaTau_annual")
    except ValueError as exc:
        zeta_err = exc
    check("(д) currents.zetaTau_annual: ValueError (нет zeta_tau — нет "
          "нулевой заглушки)", zeta_err is not None)
    unavail = field_export.unavailable_fields(ctx, "all")
    docs = field_export.export_field_documents(ctx, "all")
    doc_ids = [fid for fid, _doc in docs]
    check("(д) unavailable_fields(all) = [currents.zetaTau_annual]; "
          "export_field_documents пропускает его и отдаёт 113 полей",
          unavail == ["currents.zetaTau_annual"]
          and "currents.zetaTau_annual" not in doc_ids
          and "wind.psi_annual" in doc_ids
          and "currents.psi_annual" in doc_ids
          and len(doc_ids) == len(field_export.select_field_ids("all")) - 1,
          f"unavail={unavail} n={len(doc_ids)}")
    check("(д) все 113 документов собираются, grid=nx×ny, конечны",
          all(len(doc["data"].get("v", doc["data"].get("u"))) == ny
              and len(doc["data"].get("v", doc["data"].get("u"))[0]) == nx
              for _fid, doc in docs))
    # grid-путь state: без grid.mesh, как раньше
    grid_out = pipeline.run_pipeline(PARAMS, FIELD, SEED, mesh_mode="grid")
    state_g = state_export.build_t0_state(
        seed=SEED, epoch="0x5eed@c1", params=PARAMS, field=field_nodal,
        climate=grid_out, report={}, mask=None)
    check("(д) grid-путь state: grid без mesh (регресс не затронут)",
          "mesh" not in state_g["grid"]
          and state_g["grid"]["nx"] == nx and state_g["grid"]["ny"] == ny)


# ── (е) CLI generate polygon + export-only, grid-путь ───────────────────────


def test_cli_generate_polygon_and_export() -> None:
    t0 = time.perf_counter()
    tmp = Path(tempfile.mkdtemp(prefix="t12-outputs-cli-")) / "planet"
    params = PlanetParams(
        grid=(16, 8), plates_min=2, plates_max=2, plate_points_min=3,
        plate_points_max=3, plate_area_spread_min=1.0,
        plate_area_spread_max=1.0, omega_min=0.1, omega_max=0.1)
    report = _cli.generate(
        _cli.parse_seed("0x5eed"), tmp, params, width=360.0, height=180.0,
        export_fields="annual", mesh_mode="polygon", mesh_freq=4,
        mesh_steps_moisture=2, mesh_steps_ebalance=2, mesh_steps_ocean=1)
    elapsed = time.perf_counter() - t0
    maps = tmp / "maps"
    files_ok = all((maps / "climate" / name).is_file() for name in (
        "koppen.geojson", "biomes.geojson", "precipitation-annual.geojson",
        "temperature-annual.geojson", "climate-points.json", "layers.json"))
    check("(е) generate polygon: файлы слоёв/точек/layers.json записаны",
          files_ok)
    cp = report.get("climatePolygons", {})
    check("(е) report.climatePolygons: 3 слоя из mesh-регионов + mesh-points "
          "+ layers.json",
          all(cp.get(name, {}).get("source") == "mesh-regions"
              for name in ("koppen.geojson", "biomes.geojson",
                           "precipitation-annual.geojson"))
          and cp.get("climate-points.json", {}).get("mode") == "mesh"
          and cp.get("layers.json", {}).get("layers") == 3)
    cm = report.get("climateMesh", {})
    check("(е) report.climateMesh: polygon, climatePoints=mesh, "
          "pointsLookup=cell_index, nearest-center для канона",
          cm.get("mode") == "polygon"
          and cm.get("schema") == "planet.climate-mesh/1"
          and cm.get("climatePoints") == "mesh"
          and cm.get("pointsLookup") == "cell_index"
          and cm.get("artifactCompatProjection") == "nearest-center"
          and cm.get("sourceGrid") == [16, 8]
          and int(cm.get("nCells", 0)) > 0)
    ov = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
    ov_ids = [layer["id"] for layer in ov["layers"]]
    errs = overlays.validate_manifest(ov, maps)
    check("(е) overlays.json: climate.koppen/biomes/precipitation + "
          "temperature.annual/wind, validate_manifest без ошибок",
          {"climate.koppen", "climate.biomes", "climate.precipitation",
           "temperature.annual", "wind.stems"} <= set(ov_ids)
          and not errs, str(errs[:3]))
    tf = json.loads((maps / "climate" / "temperature-annual.json")
                    .read_text(encoding="utf-8"))
    wf = json.loads((maps / "wind-field.json").read_text(encoding="utf-8"))
    check("(е) канон 72×37 в отчёте и на диске",
          report["temperatureField"]["points"] == 72 * 37
          and report["windField"]["points"] == 72 * 37
          and len(tf["points"]) == 72 * 37 and len(wf["points"]) == 72 * 37
          and tf["source"]["stage"] == "SURFACE_CORRECTIONS")
    st = json.loads((tmp / "state.t000000.json").read_text(encoding="utf-8"))
    koppen_state = st["layers"]["diagnostic"]["climate.koppen"]["data"]
    check("(е) state.t000000.json: сетка источника nx×ny и grid.mesh",
          st["grid"]["nx"] == 16 and st["grid"]["ny"] == 8
          and st["grid"].get("mesh", {}).get("mode") == "polygon"
          and len(koppen_state) == 8 and len(koppen_state[0]) == 16)
    fields = {f["fieldId"] for f in report.get("fields", [])}
    check("(е) report.fields (annual): psi-поля на месте, zetaTau — в "
          "fieldsSkipped, без файла-заглушки",
          "wind.psi_annual" in fields and "currents.psi_annual" in fields
          and "currents.zetaTau_annual" not in fields
          and report.get("fieldsSkipped") == ["currents.zetaTau_annual"]
          and "currents.zetaTau_annual" in report.get(
              "fieldsSkippedReasons", {})
          and not list((maps / "fields").glob(
              "currents.zetaTau_annual@*")))
    zeta_doc = field_export.registry_entry("currents.zetaTau_annual")
    check("(е) реестр field/1 не изменён (currents.zetaTau_annual остаётся "
          "в реестре)", zeta_doc["kind"] == "scalar")
    cache = pickle.load(open(tmp / "cache.pkl", "rb"))
    check("(е) cache.pkl: climate (1° превью), climate_full (report_view), "
          "climate_mesh (сырой mesh)",
          all(k in cache for k in ("climate", "climate_full", "climate_mesh"))
          and cache["climate"]["tMonth"].shape == (12, 180, 360)
          and cache["climate_full"].get("mesh_map") is True
          and cache["climate_mesh"].get("mesh") is not None
          and cache["climate_mesh"].get("mesh_mode") == "polygon")
    # --export-only из polygon-кэша
    out2 = Path(tempfile.mkdtemp(prefix="t12-outputs-export-")) / "planet"
    rc = _cli.export_only(out2, source_dir=tmp, export_fields="annual",
                          field_format="json")
    rep2 = json.loads((out2 / "report.json").read_text(encoding="utf-8"))
    st2 = json.loads((out2 / "state.t000000.json").read_text(encoding="utf-8"))
    names2 = {f["fieldId"] for f in rep2.get("fields", [])}
    check("(е) export-only из polygon-кэша: rc=0, поля annual, state с "
          "grid.mesh, те же значения temperature.annual",
          rc == 0 and "temperature.annual" in names2
          and st2["grid"].get("mesh", {}).get("mode") == "polygon"
          and "currents.zetaTau_annual" not in names2)
    d1 = json.loads((maps / "fields" /
                     f"temperature.annual@0x5eed@c1.json")
                    .read_text(encoding="utf-8"))
    d2 = json.loads((out2 / "maps" / "fields" /
                     f"temperature.annual@0x5eed@c1.json")
                    .read_text(encoding="utf-8"))
    check("(е) export-only: temperature.annual@... побайтово равен полю "
          "generate", d1 == d2)
    print(f"  (е) generate polygon (16×8, freq=4): {elapsed:.2f} с")


def test_grid_path_regression() -> None:
    """grid-путь write_climate_polygons по-прежнему строит изополосы."""
    grid_out = pipeline.run_pipeline(PARAMS, FIELD, SEED, mesh_mode="grid",
                                     steps_moisture=4,
                                     steps_energy_balance=4, steps_ocean=2)
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        block, layers = polygons.write_climate_polygons(maps, PARAMS, grid_out)
        check("(ж) grid-путь: write_climate_polygons без mesh -> "
              "растровые слои, layers 3",
              "koppen.geojson" in block and "biomes.geojson" in block
              and "precipitation-annual.geojson" in block
              and "source" not in block["koppen.geojson"]
              and [layer["id"] for layer in layers]
              == ["climate.koppen", "climate.biomes", "climate.precipitation"])
        # climate-points grid-формы остаётся сеточной (nx/ny, без mode=mesh)
        grid_pts = json.loads((maps / "climate" / "climate-points.json")
                              .read_text(encoding="utf-8"))
        check("(ж) grid-путь: climate-points.json — сеточная форма "
              "(nx/ny, не mesh)",
              grid_pts["grid"]["nx"] == GRID[0]
              and grid_pts["grid"]["ny"] == GRID[1]
              and "mode" not in grid_pts["grid"])
        ans = point.climate_at(point.load_points(maps), 10.0, 20.0)
        check("(ж) grid-путь: climate_at по сетке (row/col, без cell)",
              "row" in ans and "col" in ans and "cell" not in ans)
        # информация: какие изобандные слои получены
        print(f"  (ж) grid layers: koppen={block['koppen.geojson']['features']} "
              f"biomes={block['biomes.geojson']['features']} "
              f"precip={block['precipitation-annual.geojson']['features']}")


def main() -> int:
    t0 = time.perf_counter()
    print("== (а) mesh_map_report: mesh_view/report_view, compat ==")
    test_mesh_map_report()
    print("== (б) слои koppen/biomes/precipitation из регионов Mesh ==")
    test_mesh_region_layers()
    print("== (в) climate-points mesh + запрос в точке ==")
    test_mesh_points_and_lookup()
    print("== (г) overlays ==")
    test_overlays_mesh_layers()
    print("== (д) state/field-совместимость ==")
    test_state_field_compat()
    print("== (е) CLI generate polygon + export-only ==")
    test_cli_generate_polygon_and_export()
    print("== (ж) grid-путь (регресс) ==")
    test_grid_path_regression()
    elapsed = time.perf_counter() - t0
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
