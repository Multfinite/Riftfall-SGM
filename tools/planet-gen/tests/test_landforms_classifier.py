#!/usr/bin/env python3
"""T-LF-05: landform classifier grid + masks + determinism."""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.landforms import (
    CLASSIFIER_ID,
    CLASSIFIER_READS,
    CLASSIFIER_WRITES,
    IS_MASKS,
    LANDFORM_CLASS_NAMES,
    LANDFORM_CLASS_VALUES,
    LandformClass,
    apply_classifier_to_extras,
    classify_landforms,
    classifier_manifest,
    is_basin,
    is_hill,
    is_landform,
    is_mid_ocean_ridge,
    is_mountain,
    is_none,
    is_plateau,
    is_ridge,
    is_shelf,
    is_trench,
)
from planetgen.landforms.classifier import node_grid_to_cell
from planetgen.landforms.registry import load_landforms

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def _grid(ny: int, nx: int, value: float) -> list[list[float]]:
    return [[float(value) for _ in range(nx)] for _ in range(ny)]


def main() -> int:
    # schema enum
    check("T-LF-05 enum range 0..14", LANDFORM_CLASS_VALUES == tuple(range(0, 15)), str(LANDFORM_CLASS_VALUES))
    check("T-LF-05 enum names complete", len(LANDFORM_CLASS_NAMES) == 15, str(len(LANDFORM_CLASS_NAMES)))
    expected = {
        0: "none", 1: "mountain", 2: "hill", 3: "plateau", 4: "basin", 5: "ridge", 6: "canyon",
        7: "volcano", 8: "abyssal_hill", 9: "impact_crater", 10: "dune_field",
        11: "mid_ocean_ridge", 12: "trench", 13: "rift", 14: "shelf",
    }
    check("T-LF-05 enum mapping", LANDFORM_CLASS_NAMES == expected, str(LANDFORM_CLASS_NAMES))
    check("T-LF-05 classifier manifest id", CLASSIFIER_ID == "topography.landform_classifier", CLASSIFIER_ID)
    check("T-LF-05 reads/writes", CLASSIFIER_READS == ("relief.height",) and CLASSIFIER_WRITES == ("topography.landform_class", "topography.landform_id"), str((CLASSIFIER_READS, CLASSIFIER_WRITES)))

    # masks
    check("T-LF-05 is_none", is_none(LandformClass.NONE) and not is_none(LandformClass.HILL))
    check("T-LF-05 is_mountain", is_mountain(1) and not is_mountain(2))
    check("T-LF-05 is_shelf", is_shelf(LandformClass.SHELF))
    check("T-LF-05 masks cover all names", set(IS_MASKS.keys()) == set(expected.values()), str(sorted(IS_MASKS.keys())))
    for name, fn in IS_MASKS.items():
        code = {v: k for k, v in expected.items()}[name]
        check(f"T-LF-05 mask {name}", fn(code) is True and all((k == code) == fn(k) for k in expected))

    # grid classification: craft a deterministic synthetic height field
    ny, nx = 9, 12
    field = _grid(ny, nx, -3500.0)  # abyssal plain baseline
    # shelf on left
    for j in range(ny):
        for i in range(0, 2):
            field[j][i] = -100.0
    # trench
    for j in range(2, 7):
        field[j][5] = -6500.0
    # mid-ocean ridge
    for j in range(1, 8):
        field[j][8] = -1800.0
        field[j][7] = -2600.0
        field[j][9] = -2600.0
    # land hill / mountain / plateau / basin / ridge
    for j in range(1, 4):
        for i in range(2, 4):
            field[j][i] = 500.0  # hill
    for j in range(6, 9):
        for i in range(1, 4):
            field[j][i] = 2200.0  # mountain/high land
    # plateau: high but flat interior (set neighborhood flat)
    for j in range(4, 7):
        for i in range(9, 12):
            field[j][i] = 1200.0
    # basin on land: local depression
    field[2][3] = -120.0
    field[2][2] = 200.0
    field[1][3] = 200.0
    field[3][3] = 200.0
    field[2][4] = 200.0

    r1 = classify_landforms(field, width=12.0, height=9.0, radius_m=10000.0)
    r2 = classify_landforms(field, width=12.0, height=9.0, radius_m=10000.0)

    classes = r1["landform_class"]
    ids = r1["landform_id"]
    check("T-LF-05 class grid shape", len(classes) == ny and all(len(row) == nx for row in classes), f"{len(classes)}x{len(classes[0]) if classes else 0}")
    check("T-LF-05 id grid shape", len(ids) == ny and all(len(row) == nx for row in ids), f"{len(ids)}x{len(ids[0]) if ids else 0}")
    check("T-LF-05 values are valid codes", all(v in expected for row in classes for v in row), "invalid code")
    check("T-LF-05 ids non-negative ints", all(isinstance(v, int) and v >= 0 for row in ids for v in row))

    # semantic spot checks (deterministic expectations for this synthetic field/domain)
    check("T-LF-05 shelf classified", classes[0][0] == LandformClass.SHELF, str(classes[0][0]))
    check("T-LF-05 trench classified", classes[4][5] == LandformClass.TRENCH, str(classes[4][5]))
    check("T-LF-05 mid-ocean ridge area not none", classes[4][8] != LandformClass.NONE, str(classes[4][8]))
    check("T-LF-05 mountain/high land classified", classes[7][2] in (LandformClass.MOUNTAIN, LandformClass.RIDGE, LandformClass.PLATEAU, LandformClass.HILL), str(classes[7][2]))
    # Flat high plateau (1200 m, all 3x3 neighbors identical) is deterministically PLATEAU.
    check("T-LF-05 plateau/interior classified as plateau", classes[5][10] == LandformClass.PLATEAU, str(classes[5][10]))
    # The enclosed hollow at [2][3] is BELOW sea level (-120 m), so it is shallow
    # ocean / an inland sea: the land-only BASIN branch does not apply and the
    # depth thresholds map it to SHELF. The old allowed set included NONE plus
    # unrelated classes, so the check could pass even if the cell was NONE; pin
    # the concrete deterministic class instead (V-LF2-MIN-01).
    check("T-LF-05 enclosed below-sea-level hollow classified as shelf", classes[2][3] == LandformClass.SHELF, str(classes[2][3]))
    present = {v for row in classes for v in row}
    check("T-LF-05 multiple classes present", len(present) >= 3, str(sorted(present)))

    # determinism
    check("T-LF-05 deterministic class grid", r1["landform_class"] == r2["landform_class"])
    check("T-LF-05 deterministic id grid", r1["landform_id"] == r2["landform_id"])
    check("T-LF-05 deterministic stats", r1["stats"] == r2["stats"], str((r1["stats"], r2["stats"])))

    # extras wiring helper
    extras: dict = {}
    out = apply_classifier_to_extras(field, extras, width=12.0, height=9.0, radius_m=10000.0)
    check("T-LF-05 extras landform_class", extras.get("landform_class") == out["landform_class"])
    check("T-LF-05 extras landform_id", extras.get("landform_id") == out["landform_id"])
    check("T-LF-05 extras manifest", extras["landform_classifier"]["manifest"]["id"] == CLASSIFIER_ID, str(extras.get("landform_classifier")))
    check("T-LF-05 extras stats", isinstance(extras["landform_classifier"].get("stats"), dict))

    # -- V-LF2-BLOCK-01 regression: node [ny+1][nx+1] -> cell [ny][nx] --------
    # build_field/solve_planet produce a node-centered elevation grid; the
    # contract (landforms design §4.1, Q-LF4) says landform_class/landform_id
    # are cell [ny][nx]. The classifier averages node corners to cell centers
    # when the input is explicitly flagged as a node grid.
    small_node = [
        [0.0, 10.0, 20.0],
        [10.0, 20.0, 30.0],
        [20.0, 30.0, 40.0],
    ]  # 3x3 node -> 2x2 cell
    small_cell = node_grid_to_cell(small_node)
    check("T-LF-05 node->cell helper shape",
          len(small_cell) == 2 and all(len(r) == 2 for r in small_cell), str(small_cell))
    check("T-LF-05 node->cell 4-corner average",
          abs(small_cell[0][0] - 10.0) < 1e-9 and abs(small_cell[1][1] - 30.0) < 1e-9,
          str(small_cell))

    node_field = _grid(13, 25, -1000.0)  # (ny+1, nx+1) node grid for a (24, 12) cell domain
    rn = classify_landforms(node_field, width=360.0, height=180.0, radius_m=6371000.0,
                            input_is_node=True)
    check("T-LF-05 node input -> cell class shape (12x24)",
          len(rn["landform_class"]) == 12
          and all(len(r) == 24 for r in rn["landform_class"]),
          f"{len(rn['landform_class'])}x{len(rn['landform_class'][0]) if rn['landform_class'] else 0}")
    check("T-LF-05 node input -> cell id shape (12x24)",
          len(rn["landform_id"]) == 12 and all(len(r) == 24 for r in rn["landform_id"]))
    # The explicit node flag must equal classifying the pre-averaged cell grid.
    pre_cell = node_grid_to_cell(node_field)
    rc = classify_landforms(pre_cell, width=360.0, height=180.0, radius_m=6371000.0)
    check("T-LF-05 node flag equals pre-averaged cell classification",
          rn["landform_class"] == rc["landform_class"]
          and rn["landform_id"] == rc["landform_id"])
    # apply_classifier_to_extras stores cell-shaped grids for node input too.
    node_extras: dict = {}
    out_node = apply_classifier_to_extras(node_field, node_extras, width=360.0, height=180.0,
                                          radius_m=6371000.0, input_is_node=True)
    check("T-LF-05 extras node->cell class shape",
          len(node_extras["landform_class"]) == 12
          and all(len(r) == 24 for r in node_extras["landform_class"]))
    check("T-LF-05 extras node result matches returned",
          node_extras["landform_class"] == out_node["landform_class"]
          and node_extras["landform_id"] == out_node["landform_id"])

    # -- V-LF2-MIN-04: declarative single-writer check -----------------------
    # Only classifier_manifest() may write topography.landform_class/id; no
    # builtin relief landform (plateau/volcano) declares those writes.
    all_manifests = [lf.manifest for lf in load_landforms(None, include_builtin=True)]
    all_manifests.append(classifier_manifest())
    landform_writers = [m.id for m in all_manifests
                        if set(m.writes) & set(CLASSIFIER_WRITES)]
    check("T-LF-05 only classifier writes topography.landform_*",
          landform_writers == [CLASSIFIER_ID], str(landform_writers))
    for manifest in all_manifests:
        if manifest.id == CLASSIFIER_ID:
            continue
        overlap = set(manifest.writes) & set(CLASSIFIER_WRITES)
        check(f"T-LF-05 manifest {manifest.id} does not write landform_*",
              not overlap, str(sorted(overlap)))
    classifier_manifest_obj = classifier_manifest()
    check("T-LF-05 classifier manifest id/writes exact",
          classifier_manifest_obj.id == CLASSIFIER_ID
          and tuple(classifier_manifest_obj.writes) == CLASSIFIER_WRITES,
          str((classifier_manifest_obj.id, classifier_manifest_obj.writes)))

    # -- V-LF2-MIN-06: is_landform unknown name -> clear error ---------------
    check("T-LF-05 is_landform known name",
          is_landform(LandformClass.MOUNTAIN, "mountain")
          and not is_landform(LandformClass.HILL, "mountain"))
    unknown_raises = False
    unknown_msg = ""
    try:
        is_landform(1, "mountin")  # deliberate typo
    except KeyError as exc:
        unknown_raises = True
        unknown_msg = str(exc)
    check("T-LF-05 is_landform unknown name raises clear KeyError",
          unknown_raises and "mountin" in unknown_msg and "mountain" in unknown_msg,
          unknown_msg)

    # no tectonic inputs: function signature has no tectonic arg (smoke via call)
    try:
        classify_landforms(field)
        ok = True
    except Exception as e:  # noqa: BLE001
        ok = False
        check("T-LF-05 no tectonics required", False, str(e))
    if ok:
        check("T-LF-05 no tectonics required", True)

    print(f"\nT-LF-05 result: {'ALL OK' if FAILURES == 0 else str(FAILURES) + ' FAILURE(S)'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
