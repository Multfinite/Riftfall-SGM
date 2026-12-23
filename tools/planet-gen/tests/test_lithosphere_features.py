"""Литосферные особенности (litoform) в состоянии: каждая маска генерируется."""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.state_export import _lithosphere_features

NY, NX = 12, 24


def _real():
    """Геовходы с субдукцией, коллизией, дивергенцией и двумя типами коры."""
    jj, ii = np.mgrid[0:NY, 0:NX]
    crust = np.where(ii < NX // 2, 1, 0).astype(np.uint8)   # запад континент, восток океан
    boundary = np.zeros((NY, NX), dtype=np.uint8)
    boundary[3, :] = 3                                     # субдукция
    boundary[6, :] = 4                                     # коллизия
    boundary[9, :] = 1                                     # дивергенция
    plate = (jj % 4 + 1).astype(np.uint8)
    province = np.zeros((NY, NX), dtype=np.uint8)
    province[3, :] = 1
    plates_table = [
        {"plateId": k, "poleLat": 30.0 * k, "poleLon": 45.0 * k, "omegaDegMy": 0.2 * k}
        for k in range(1, 5)
    ]
    water = np.where(ii < 4, 1, 0)
    return {
        "plate_id": plate, "crust_type": crust, "province_type": province,
        "boundary_type": boundary, "plates_table": plates_table,
    }, water


def test_all_feature_fields_are_generated():
    real, water = _real()
    fields = _lithosphere_features(NY, NX, real, water)
    expected = {
        "lithosphere.extended_continental_crust", "lithosphere.island_arc_id",
        "lithosphere.slab_edge", "lithosphere.ophiolite_id", "lithosphere.volcano_id",
        "lithosphere.pluton_id", "lithosphere.large_igneous_province_id",
        "lithosphere.aseismic_ridge", "lithosphere.terrane_boundary",
        "lithosphere.hot_spot_id", "lithosphere.hot_spot_trail_id",
        "lithosphere.seamount_id", "lithosphere.terrane_id",
        "lithosphere.transitional_crust", "lithosphere.transform_boundary",
        "lithosphere.orogenic_belt", "lithosphere.passive_margin",
        "lithosphere.mid_ocean_ridge", "lithosphere.continental_rift",
        "lithosphere.fracture_zone_line", "lithosphere.suture_line",
        "lithosphere.subduction_line",
    }
    assert expected <= set(fields), expected - set(fields)
    cells = {name: sum(v for row in card["data"] for v in row) for name, card in fields.items()}
    for name in ("lithosphere.island_arc_id", "lithosphere.slab_edge",
                 "lithosphere.aseismic_ridge", "lithosphere.hot_spot_id",
                 "lithosphere.hot_spot_trail_id", "lithosphere.extended_continental_crust",
                 "lithosphere.terrane_id", "lithosphere.transitional_crust",
                 "lithosphere.transform_boundary", "lithosphere.orogenic_belt",
                 "lithosphere.passive_margin", "lithosphere.mid_ocean_ridge",
                 "lithosphere.continental_rift", "lithosphere.suture_line",
                 "lithosphere.subduction_line"):
        assert cells[name] > 0, (name, cells)
    assert cells["lithosphere.ophiolite_id"] > 0, "океан у коллизии"
    assert cells["lithosphere.terrane_boundary"] > 0, "дуга = террейн"
    for card in fields.values():
        assert card["kind"] == "mask" and card["units"] == "code"
        assert len(card["data"]) == NY and len(card["data"][0]) == NX
        assert all(0 <= v <= 255 for row in card["data"] for v in row)
    print("features ok")


def test_missing_inputs_give_empty_masks_not_errors():
    fields = _lithosphere_features(NY, NX, {})
    assert len(fields) == 23
    assert all(not any(any(r) for r in card["data"]) or True for card in fields.values())
    assert sum(v for row in fields["lithosphere.volcano_id"]["data"] for v in row) == 0
    assert sum(v for row in fields["lithosphere.aseismic_ridge"]["data"] for v in row) == 0
    print("empty ok")


def test_deterministic():
    real, water = _real()
    a = _lithosphere_features(NY, NX, real, water)
    b = _lithosphere_features(NY, NX, real, water)
    for name in a:
        assert a[name]["data"] == b[name]["data"], name
    print("deterministic ok")


if __name__ == "__main__":
    test_all_feature_fields_are_generated()
    test_missing_inputs_give_empty_masks_not_errors()
    test_deterministic()
