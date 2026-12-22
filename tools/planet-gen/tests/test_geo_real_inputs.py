#!/usr/bin/env python3
"""W2-GEN: реальные geo-поля t=0 из plates/field/hydro и CLI state wiring.

Проверки:
- plate_id/crust_type/crust_age_s/province_type — из plates.py + AGE_SCALE_S [Г];
- boundary_type/strain_rate/fault_density — из field.py PlateMotion/_boundary_kind [А] Q6;
- basin/lake/river — из hydro.py (priority-flood → lakes → rivers);
- resources.* остаётся расширяемым каркасом [А] Q5;
- cli.generate передаёт построенный t0_state в FieldContext (geo-срез ≠ заглушка).

Запуск: python tests/test_geo_real_inputs.py
"""

from __future__ import annotations

import json
import math
import sys
import tempfile
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import hydro  # noqa: E402
from planetgen.cli import generate, parse_seed  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402
from planetgen.plates import build_plates  # noqa: E402
from planetgen.state_export import (  # noqa: E402
    AGE_SCALE_S,
    BASIN_TYPE_NAMES,
    BOUNDARY_TYPE_NAMES,
    CRUST_TYPE_NAMES,
    FAULT_TYPE_NAMES,
    build_t0_state,
    write_t0_state,
)

FAILURES = 0
SEED = 0x5EED
NY, NX = 12, 24


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def make_inputs():
    params = PlanetParams(grid=(NX, NY), plates_min=6, plates_max=6)
    plates = build_plates(SEED, 360.0, 180.0, 6, "pcg32", grid=(NX, NY))
    # Узловое поле: океан вверху, наклонная суша внизу, впадина → озеро.
    # Наклон нужен, чтобы направление стока дало настоящие цепочки рек.
    field = [[(-4000.0 if j < NY // 3
               else 500.0 + (NY - j) * 50.0 + (NX - i) * 10.0)
              for i in range(NX + 1)] for j in range(NY + 1)]
    field[NY // 2][NX // 2] = 100.0
    fill = hydro.priority_flood(field, NX, NY)
    lakes = hydro.find_lakes(field, fill, NX, NY)
    cos_lat = [max(math.cos(math.radians(90.0 - 180.0 * j / NY)), 1e-6)
               for j in range(NY)]
    receiver, area = hydro.flow_directions(field, fill, NX, NY, cos_lat)
    cell_area = 4.0 * math.pi * params.planet_radius_km ** 2 / (NX * NY)
    rivers = hydro.trace_rivers(receiver, area, field, fill, NX, NY, cos_lat,
                                cell_area, min_area_km2=1.0, max_nodes=200)
    mask = [[0] * NX for _ in range(NY)]
    for lake in lakes:
        for ci, cj in lake["cells"]:
            if 0 <= ci < NX and 0 <= cj < NY:
                mask[cj][ci] = 1
    water = np.asarray([[1 if field[j][i] <= 0 else 0
                         for i in range(NX)] for j in range(NY)], dtype=np.uint8)
    climate = {
        "version": 1, "grid": [NX, NY], "is_water": water,
        "t_annual": np.full((NY, NX), 10.0, dtype=np.float32),
        "moisture": {
            "cloudiness": np.full((NY, NX), 0.4, dtype=np.float32),
            "p_annual": np.full((NY, NX), 500.0, dtype=np.float32),
            "e_annual": np.full((NY, NX), 450.0, dtype=np.float32),
        },
    }
    return params, plates, field, lakes, rivers, mask, climate


def build(**extra):
    params, plates, field, lakes, rivers, mask, climate = make_inputs()
    return build_t0_state(
        seed=SEED, epoch=f"{SEED:#x}@c1", params=params, field=field,
        climate=climate, report={"pluginSummaries": []},
        plates=plates, lakes=lakes, rivers=rivers, mask=mask, **extra)


def flat(obj, layer, key):
    return [v for row in obj["layers"][layer][key]["data"] for v in row]


def main() -> int:
    state = build()
    layers = state["layers"]

    # --- плиты/кора/возраст ---
    plate_ids = flat(state, "static", "lithosphere.plate_id")
    check("plate_id: реальные метки плит, не заглушка=1",
          len(set(plate_ids)) > 1 and all(1 <= v <= 6 for v in plate_ids),
          f"unique={sorted(set(plate_ids))}")
    crust = flat(state, "static", "lithosphere.crust_type")
    check("crust_type: код из CRUST_TYPES владеющей плиты",
          set(crust) <= set(range(len(CRUST_TYPE_NAMES))) and len(set(crust)) >= 2,
          f"values={sorted(set(crust))}")
    ages = flat(state, "static", "lithosphere.crust_age_s")
    expected = sorted({int(round(p.age * AGE_SCALE_S)) for p in build_plates(
        SEED, 360.0, 180.0, 6, "pcg32", grid=(NX, NY))})
    check("Q3/[Г]: crust_age_s = uint64 round(age*AGE_SCALE_S)",
          all(isinstance(v, int) and v >= 0 for v in ages)
          and any(v > 0 for v in ages) and set(ages) <= set(expected),
          f"sample={sorted(set(ages))[:3]} expected={expected[:3]}")
    check("crust_age_s ≤ 1 Ga (AGE_SCALE_S)", max(ages) <= AGE_SCALE_S, max(ages))
    prov = flat(state, "static", "lithosphere.province_type")
    check("province_type: прокси по коре плиты", set(prov) <= {0, 1, 3}, sorted(set(prov)))
    table = layers["static"]["lithosphere.plates"]["data"]
    check("G5: plate_id разрешается в таблице plates",
          {int(v) for v in plate_ids} <= {r["plateId"] for r in table}
          and all(r["ageUnit"] == "s" for r in table), f"rows={len(table)}")

    # --- границы (vector-native): дуги в vector_features ---
    vf_table = layers["static"].get("lithosphere.vector_features", {}).get("data", [])
    litoforms = set()
    geom_types = set()
    for r in vf_table:
        if isinstance(r, dict):
            litoforms.add((r.get("properties") or {}).get("litoform"))
            geom_types.add((r.get("geometry") or {}).get("type"))
    motion = {"MidOceanRidge", "ContinentalRift", "SubductionZone",
              "Transform", "FractureZone", "Suture", "IslandArc"}
    check("vector_features: межплитные дуги присутствуют",
          len(litoforms & motion) >= 2, "litoforms=%s" % sorted(litoforms))
    motion_geoms = {(r.get("geometry") or {}).get("type") for r in vf_table
                    if isinstance(r, dict)
                    and (r.get("properties") or {}).get("litoform") in motion}
    check("vector_features: межплитные дуги - LineString/MultiLineString",
          bool(motion_geoms) and motion_geoms <= {"LineString", "MultiLineString"},
          "motion geom=%s" % sorted(str(g) for g in motion_geoms))
    derived_ids = ("lithosphere.fault_id", "lithosphere.fault_type")
    diag_ids = ("lithosphere.boundary_type", "lithosphere.strain_rate")
    present_derived = [layers["static"][k] for k in derived_ids if k in layers["static"]]
    present_diag = [layers["diagnostic"][k] for k in diag_ids if k in layers.get("diagnostic", {})]
    check("state: сетки границ/фаултов - производный кэш из дуг",
          len(present_derived) == 2 and len(present_diag) == 2
          and all(o.get("cache") == "derived-regenerable"
                  and o.get("derivedFrom") == "lithosphere.vector_features"
                  for o in present_derived + present_diag)
          and all(any(v for row in (o.get("data") or []) for v in row)
                  for o in present_derived + present_diag),
          "static=%s" % [k for k in layers["static"] if "boundary" in k or "fault" in k])
    intraplate = {"Volcano", "SlabEdge", "IslandArc", "TerraneBoundary",
                  "Ophiolite", "Pluton", "LargeIgneousProvince"}
    check("vector_features: внутриплитные записи из ETL присутствуют",
          len(litoforms & intraplate) >= 2, "litoforms=%s" % sorted(litoforms))

    # --- бассейны/реки/озёра (hydro.py) ---
    rivers = layers["static"]["hydrosphere.river_network"]["data"]
    lake_ids = flat(state, "static", "hydrosphere.lake_id")
    river_mask = flat(state, "static", "hydrosphere.river_mask")
    check("G2.5: river_network записан из hydro",
          len(rivers) > 0 and all(r["recordSchema"] == "planet.geology/record/1"
                                  and len(r["nodes"]) >= 2 for r in rivers),
          f"rivers={len(rivers)}")
    check("river_mask/lake_id — реальные маски",
          any(v == 1 for v in river_mask) and any(v > 0 for v in lake_ids),
          f"river_cells={sum(river_mask)}, lakes={sorted(set(lake_ids))}")
    discharge = flat(state, "initial", "hydrosphere.river_discharge_m3s")
    lake_level = flat(state, "initial", "hydrosphere.lake_level_m")
    sediment = flat(state, "initial", "lithosphere.sediment_thickness_m")
    check("G15: discharge/lake_level ≥ 0; sediment — прокси озёр",
          all(v >= 0 for v in discharge) and any(v > 0 for v in discharge)
          and all(v >= 0 for v in lake_level) and any(v > 0 for v in lake_level)
          and any(v > 0 for v in sediment))
    basin_types = flat(state, "static", "lithosphere.basin_type")
    check("basin_type из таксономии", set(basin_types)
          <= set(range(len(BASIN_TYPE_NAMES))))

    # --- ресурсы остаются расширяемым каркасом ---
    check("Q5: resources.* — расширяемый scaffold, не реальные руды",
          set(flat(state, "diagnostic", "resources.ore_class")) == {0}
          and set(flat(state, "diagnostic", "resources.ore_potential")) == {0.0})

    # --- provenance / детерминизм / JSON ---
    gt = state["provenance"]["geologicalTime"]
    geo_in = state["provenance"]["geoInputs"]
    check("[Г]: AGE_SCALE_S зафиксирован в provenance",
          gt["ageScaleSeconds"] == AGE_SCALE_S
          and "[Г]" in state["provenance"]["proxy"]["ageScale"])
    check("provenance.geoInputs фиксирует реальные входы",
          geo_in["plates"] and geo_in["lakes"] and geo_in["rivers"]
          and geo_in["lakeMask"])
    check("G13: одинаковый вход → равный state",
          json.dumps(state, sort_keys=True) == json.dumps(build(), sort_keys=True))
    with tempfile.TemporaryDirectory() as td:
        path = Path(td) / "state.json"
        write_t0_state(path, state)
        loaded = json.loads(path.read_text(encoding="utf-8"))
        check("JSON roundtrip без NaN/ Inf", loaded["layers"]["static"]
              ["lithosphere.plate_id"]["data"] == layers["static"]
              ["lithosphere.plate_id"]["data"])

    # --- CLI wiring: FieldContext.state после t0_state ---
    tmp = Path(tempfile.mkdtemp(prefix="geo-cli-")) / "planet"
    report = generate(parse_seed("0x5eed"), tmp,
                      PlanetParams(grid=(NX, NY), plates_min=6, plates_max=6),
                      export_fields="annual", field_format="json",
                      export_on_ready=True)
    cli_state = json.loads((tmp / "state.t000000.json").read_text(encoding="utf-8"))
    epoch = f"{SEED:#x}@c1"
    slice_path = tmp / "maps" / "fields" / f"geo.plate_id@{epoch}.json"
    check("CLI: geo-срез записан", slice_path.is_file(), str(slice_path))
    if slice_path.is_file():
        doc = json.loads(slice_path.read_text(encoding="utf-8"))
        rows = doc["data"]["v"]
        canonical = cli_state["layers"]["static"]["lithosphere.plate_id"]["data"]
        check("CLI: срез = plate_id из построенного state", rows == canonical)
        check("CLI: срез содержит реальные плиты, не заглушку",
              len({v for row in rows for v in row}) > 1)
        check("CLI: provenance среза указывает на stateField",
              doc["provenance"].get("stateField") == "lithosphere.plate_id")
    check("CLI: report.fields заполнен",
          any(e["fieldId"] == "geo.plate_id" for e in report.get("fields", [])))

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
