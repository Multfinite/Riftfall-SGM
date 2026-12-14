#!/usr/bin/env python3
"""Тесты каркаса геополей `planet.state/1` и geo/water-срезов `planet.field/1`.

Срез W1-G1V1 (задача task_mxitogw2_0031_0s7i6o):
- G1/G2/G3/G5/G7: схема, форма поля, tier, ссылки, proxy/provenance;
- G6: полные таксономии boundary/fault/resources + `other` [А] Q6;
- G14: cell-сетка [ny][nx] у новых полей;
- [А] Q3: crust_age_s — uint64 секунд, 0 = нет данных, не Ma и не dtSeconds;
- [А] Q5/Q9: домен `resources.*` и расширение реестра planet.field/1.

Запуск: python tests/test_geology_scaffold.py
"""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

# Консоли Windows пишут в cp1251: системные символы в выводе ломаются.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import field_export  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402
from planetgen.state_export import (  # noqa: E402
    BASIN_TYPE_NAMES,
    BOUNDARY_TYPE_NAMES,
    DEPOSIT_CLASS_NAMES,
    FAULT_TYPE_NAMES,
    GEO_TIME_DTYPE,
    GEO_TIME_UNITS,
    ORE_CLASS_NAMES,
    RESOURCE_KIND_NAMES,
    boundary_type_code,
    build_t0_state,
)

FAILURES = 0

REQUIRED = {
    "static": [
        "lithosphere.plate_id", "lithosphere.crust_type", "lithosphere.crust_age_s",
        "lithosphere.province_type", "lithosphere.plates",
        "lithosphere.basin_id", "lithosphere.basin_type",
        "lithosphere.fault_id", "lithosphere.fault_type",
        "hydrosphere.river_mask", "hydrosphere.lake_id",
        "hydrosphere.river_network",
    ],
    "initial": [
        "lithosphere.sediment_thickness_m", "energy.heat_flow_wm2",
        "hydrosphere.river_discharge_m3s",
    ],
    "diagnostic": [
        "lithosphere.boundary_type", "lithosphere.strain_rate",
        "lithosphere.fault_density", "lithosphere.seismic_potential",
        "resources.ore_class", "resources.ore_potential",
        "resources.resource_kind", "resources.deposit_class",
        "resources.confidence",
    ],
    "event": ["lithosphere.seismic_event"],
    "history": ["lithosphere.plate_history_ref"],
}


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def make_climate(ny: int, nx: int) -> dict:
    water = np.zeros((ny, nx), dtype=np.uint8)
    water[:, : nx // 2] = 1  # детерминированная суша/океан для crust_type proxy
    return {
        "version": 1,
        "grid": [nx, ny],
        "is_water": water,
        "t_annual": np.full((ny, nx), 10.0, dtype=np.float32),
        "moisture": {
            "cloudiness": np.full((ny, nx), 0.4, dtype=np.float32),
            "p_annual": np.full((ny, nx), 500.0, dtype=np.float32),
            "e_annual": np.full((ny, nx), 450.0, dtype=np.float32),
        },
    }


def finite(obj) -> bool:
    if isinstance(obj, bool):
        return True
    if isinstance(obj, (int, float)):
        return bool(np.isfinite(float(obj)))
    if isinstance(obj, list):
        return all(finite(item) for item in obj)
    if isinstance(obj, dict):
        return all(finite(value) for value in obj.values())
    return True


def main() -> int:
    ny, nx = 4, 8
    params = PlanetParams(grid=(nx, ny))
    field = [[0.0] * (nx + 1) for _ in range(ny + 1)]
    climate = make_climate(ny, nx)
    state = build_t0_state(
        seed=0x5EED, epoch="0x5eed@c1", params=params, field=field,
        climate=climate, report={"pluginSummaries": []},
    )

    # --- базовая схема не сломана ---
    check("G1: schema/t=0", state.get("schema") == "planet.state/1"
          and state["meta"].get("t") == 0)
    check("G1: event/history — аддитивные слои",
          "event" in state["layers"] and "history" in state["layers"])
    check("static elevation/proxy без регрессии",
          "elevation_m" in state["layers"]["static"]
          and state["layers"]["initial"]["cryosphere.sea_ice_fraction"]["proxy"] is True)

    # --- G2/G3/G14: карточки полей ---
    for layer, ids in REQUIRED.items():
        for fid in ids:
            obj = state["layers"].get(layer, {}).get(fid)
            if obj is None:
                check(f"{layer}.{fid}: присутствует", False)
                continue
            required = {"kind", "units", "data", "tier", "source"}
            # Канонический контейнер истории — только field+record contract (§5.1):
            # без layout/proxy/interpolation на поле (сводка живёт в externalRefs/record).
            is_history_ref = layer == "history" and fid == "lithosphere.plate_history_ref"
            if not is_history_ref:
                required.add("proxy")
            ok = (required <= set(obj)
                  and obj["tier"] in {"must", "should", "could"}
                  and obj["source"] in {"generated", "imported", "derived"})
            if is_history_ref:
                ok = ok and obj.get("recordSchema") == "planet.geology/record/1" \
                    and not ({"layout", "proxy", "interpolation", "producer"} & set(obj))
            if obj.get("kind") == "table":
                ok = ok and isinstance(obj["data"], list)
            else:
                rows = obj["data"]
                ok = ok and obj.get("layout") == "cell" and len(rows) == ny \
                    and all(len(row) == nx for row in rows)
            check(f"{layer}.{fid}: kind/units/tier/data/layout", ok)

    for layer in ("static", "initial"):
        check(f"G2: нет NaN/Inf в {layer}",
              finite(state["layers"][layer]))

    # --- [А] Q3: uint64 секунды, 0 = нет данных; не Ma и не dtSeconds ---
    age = state["layers"]["static"]["lithosphere.crust_age_s"]
    age_rows = age["data"]
    check("Q3: crust_age_s units=s, dtype=uint64",
          age["units"] == GEO_TIME_UNITS and age.get("dtype") == GEO_TIME_DTYPE
          and age.get("zero") == 0, age)
    check("Q3: crust_age_s — целые нули (epoch/no data)",
          all(isinstance(v, int) and v == 0 for row in age_rows for v in row))
    check("Q3: crust_age_s не Ma и не шаг симуляции",
          age["units"] != "Ma" and age.get("dtype") == "uint64"
          and state["meta"].get("dtSeconds") == 86400
          and all(v == 0 for row in age_rows for v in row),
          age.get("note"))
    gt = state["provenance"].get("geologicalTime", {})
    check("Q3: provenance.geologicalTime записан",
          gt.get("unit") == "s" and gt.get("dtype") == "uint64"
          and "not Ma" in gt.get("note", ""))

    # --- G4/G5: ссылки ---
    plate_rows = state["layers"]["static"]["lithosphere.plate_id"]["data"]
    plates = state["layers"]["static"]["lithosphere.plates"]["data"]
    check("G4: plate_id задан в каждой ячейке",
          all(v == 1 for row in plate_rows for v in row))
    check("G5: plate_id=1 разрешается в таблице plates",
          len(plates) == 1 and plates[0].get("plateId") == 1
          and plates[0].get("recordSchema") == "planet.geology/record/1"
          and plates[0].get("crustAgeS") == 0)

    # --- G6/Q6: таксономии + other + маппинг convergent/divergent/transform ---
    blegend = state["layers"]["diagnostic"]["lithosphere.boundary_type"]["legend"]
    flayer = state["layers"]["static"]["lithosphere.fault_type"]["legend"]
    for name, legend in (("boundary_type", blegend), ("fault_type", flayer)):
        check(f"Q6: {name} содержит other и undefined/unknown",
              "other" in legend.values()
              and ("undefined" in legend.values() or "unknown" in legend.values()))
    check("Q6: маппинг convergent|divergent|transform доступен",
          {"convergent", "divergent", "transform"} <= set(BOUNDARY_TYPE_NAMES))
    check("Q6: GEN convergent/divergent/transform → код канона",
          boundary_type_code("convergent") == BOUNDARY_TYPE_NAMES.index("convergent")
          and boundary_type_code("divergent") == BOUNDARY_TYPE_NAMES.index("divergent")
          and boundary_type_code("transform") == BOUNDARY_TYPE_NAMES.index("transform"))
    check("Q6: уточнения subduction/collision/fracture_zone и other",
          boundary_type_code("convergent", "oceanic", "continental")
          == BOUNDARY_TYPE_NAMES.index("subduction")
          and boundary_type_code("convergent", "continental", "continental")
          == BOUNDARY_TYPE_NAMES.index("collision")
          and boundary_type_code("transform", has_slip=False)
          == BOUNDARY_TYPE_NAMES.index("fracture_zone")
          and boundary_type_code("unknown-kind") == BOUNDARY_TYPE_NAMES.index("other"))
    check("Q6: каталог fault_type полный", {"normal", "reverse", "thrust",
          "strike_slip", "transform_fault", "other"} <= set(FAULT_TYPE_NAMES))
    ore = state["layers"]["diagnostic"]["resources.ore_class"]["legend"]
    check("Q5/G17: resources.* расширяем (other/unknown)",
          {"other", "unknown"} <= set(ORE_CLASS_NAMES)
          and "other" in ore.values()
          and {"other", "unknown"} <= set(RESOURCE_KIND_NAMES)
          and "other" in DEPOSIT_CLASS_NAMES
          and "other" in BASIN_TYPE_NAMES)

    # --- heat flow / drainage proxy ---
    heat = state["layers"]["initial"]["energy.heat_flow_wm2"]
    check("heat_flow: W/m2, 0.09 baseline proxy",
          heat["units"] == "W/m2" and heat["proxy"] is True
          and all(v == np.float32(0.09) for row in heat["data"] for v in row))
    river = state["layers"]["static"]["hydrosphere.river_mask"]
    check("drainage: river_mask/lake_id/river_network — заглушки",
          river["units"] == "code"
          and all(v == 0 for row in river["data"] for v in row)
          and state["layers"]["static"]["hydrosphere.river_network"]["data"] == [])

    # --- G7/Q5/Q1: provenance ---
    prov = state["provenance"]
    check("G7: provenance.proxy заполнен для геополей",
          {"crustAge", "plateId", "boundaryType", "heatFlow", "resources"}
          <= set(prov.get("proxy", {})))
    check("Q5: алиасы lithosphere.ore_* сохранены",
          prov.get("aliases", {}).get("lithosphere.ore_potential")
          == "resources.ore_potential")
    check("Q1: externalRefs пуст (история не импортирована)",
          prov.get("externalRefs") == [])
    check("event/history append-only + recordSchema",
          state["layers"]["event"]["lithosphere.seismic_event"]["appendOnly"] is True
          and state["layers"]["history"]["lithosphere.plate_history_ref"]["appendOnly"] is True)
    hist = state["layers"]["history"]["lithosphere.plate_history_ref"]
    check("Q7/G16: нет кадров истории → поле-контейнер без interpolation (сводка в provenance)",
          "interpolation" not in hist and hist.get("appendOnly") is True
          and hist.get("data") == [])

    # --- G13: детерминизм ---
    state2 = build_t0_state(
        seed=0x5EED, epoch="0x5eed@c1", params=params, field=field,
        climate=make_climate(ny, nx), report={"pluginSummaries": []},
    )
    check("G13: одинаковый вход → побайтово равный state",
          json.dumps(state, sort_keys=True) == json.dumps(state2, sort_keys=True))

    # --- Q9: реестр planet.field/1 ---
    contract_ids = [
        "geo.plate_id", "geo.boundary_type", "geo.seismic_potential",
        "geo.ore_potential", "geo.heat_flow", "geo.lithology_class",
        "water.river_mask",
    ]
    for fid in contract_ids:
        check(f"Q9: реестр содержит {fid}",
              field_export.registry_entry(fid)["fieldId"] == fid)
    check("Q9: алиасы резолвятся в канонические id",
          field_export.registry_entry("lithosphere.ore_potential")["fieldId"] == "geo.ore_potential"
          and field_export.registry_entry("energy.heat_flow_wm2")["fieldId"] == "geo.heat_flow"
          and field_export.registry_entry("hydrosphere.river_mask")["fieldId"] == "water.river_mask")
    try:
        field_export.registry_entry("not.a.field")
        check("F4: неизвестный fieldId → ошибка", False)
    except ValueError:
        check("F4: неизвестный fieldId → ошибка", True)
    all_ids = field_export.select_field_ids("all")
    annual_ids = field_export.select_field_ids("annual")
    check("Q9: селекторы annual/all включают геосрезы",
          all(fid in all_ids for fid in contract_ids)
          and "geo.plate_id" in annual_ids
          and "geo.seismic_potential" in annual_ids
          and len(set(all_ids)) == len(all_ids))

    # Поля, которые создаёт только симуляция (дренаж/ресурсные сетки), в GEN t0
    # отсутствуют по построению; их покрытие проверяют тесты world-sim.
    SIM_ONLY_DIAGNOSTIC = {
        "diagnostic.hydrosphere.flow_direction_d4",
        "diagnostic.hydrosphere.river_discharge_m3s_grid",
        "diagnostic.hydrosphere.drainage_flow_accum_m3_day_grid",
        "diagnostic.resources.resource_potential_grid",
    }

    # Каждое stateField реестра реально существует в state (кроме sim-only диагностик).
    missing = [
        f"{e['stateLayer']}.{e['stateField']}"
        for e in field_export.FIELD_REGISTRY
        if "stateField" in e
        and e["stateField"] not in state["layers"].get(e["stateLayer"], {})
        and f"{e['stateLayer']}.{e['stateField']}" not in SIM_ONLY_DIAGNOSTIC
    ]
    check("Q9: все stateField реестра есть в state (кроме sim-only)", not missing, missing)
    check("Q9: sim-only диагностики отсутствуют в GEN t0 как задумано",
          all(f.split(".", 1)[1] not in state["layers"].get(f.split(".", 1)[0], {})
              for f in SIM_ONLY_DIAGNOSTIC))

    # --- F2/F3/F6 на новом geo-срезе ---
    minimal_climate = {
        "nx": nx, "ny": ny, "version": 1,
        "height_m": np.zeros((ny, nx)),
        "is_water": climate["is_water"],
        "lat": np.zeros(ny),
    }
    ctx = field_export.FieldContext(minimal_climate, params, field, 0x5EED, state=state)
    doc = field_export.build_field_document(ctx, "geo.plate_id")
    rows = doc["data"][field_export.SCALAR_VALUE_KEY]
    check("F2: geo.plate_id data — [ny][nx]",
          len(rows) == ny and all(len(row) == nx for row in rows))
    check("Q9: provenance среза указывает на state и proxy",
          doc["provenance"].get("stateField") == "lithosphere.plate_id"
          and doc["provenance"].get("stateLayer") == "static"
          and doc["provenance"].get("proxy") is True)
    check("F3: JSON re-read == документ",
          json.loads(field_export.field_json_text(doc)) == doc)
    with tempfile.TemporaryDirectory() as td:
        target = Path(td) / field_export.field_filename("geo.plate_id", "0x5eed@c1", "json")
        entry = field_export.write_field_document(target, doc, "json")
        text = target.read_text(encoding="utf-8")
        check("F6: sha256/bytes записанного файла сверены",
              entry["sha256"] == "sha256:" + hashlib.sha256(text.encode("utf-8")).hexdigest()
              and entry["bytes"] == len(text.encode("utf-8")))

    ctx_no_state = field_export.FieldContext(minimal_climate, params, field, 0x5EED)
    doc_no_state = field_export.build_field_document(ctx_no_state, "geo.plate_id")
    rows0 = doc_no_state["data"][field_export.SCALAR_VALUE_KEY]
    check("Q9: без state — нулевая валидная заглушка",
          all(v == 0.0 for row in rows0 for v in row)
          and len(rows0) == ny and all(len(row) == nx for row in rows0))

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
