#!/usr/bin/env python3
"""Проверки новых орбитальных/сезонных/ледовых параметров PlanetParams (P2).

Запуск: python tests/test_params_orbit_ice.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import PlanetParams

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def expect_valueerror(fn, name):
    try:
        fn()
        check(name, False, "ожидался ValueError")
        return False
    except ValueError:
        check(name, True)
        return True


def main() -> int:
    # --- 0. PlanetParams() default не падает ---
    try:
        p = PlanetParams()
        p.validate()
        check("PlanetParams() default", True)
    except Exception as e:
        check("PlanetParams() default", False, repr(e))
        return 1

    # --- 1. Дефолты новых полей ---
    p = PlanetParams()
    defaults = {
        "orbit_eccentricity": 0.0,
        "orbit_perihelion_longitude_deg": 0.0,
        "orbit_period_days": 365.25,
        "heat_capacity_ocean_j_m2_k": 2.0e8,
        "heat_capacity_land_j_m2_k": 5.0e6,
        "sea_ice_enabled": True,
        "sea_ice_freeze_temp_c": -1.9,
        "sea_ice_growth_m_per_day_k": 0.003,
        "sea_ice_melt_m_per_day_k": 0.010,
        "sea_ice_max_thickness_m": 3.0,
        "sea_ice_full_fraction_thickness_m": 0.5,
        "ice_bridge_enabled": True,
        "ice_bridge_fraction_threshold": 0.9,
        "ice_bridge_thickness_threshold_m": 0.5,
        "ice_albedo_passes": 2,
        "ice_ocean_passes": 2,
    }
    for k, v in defaults.items():
        got = getattr(p, k)
        ok = (got == v) if not isinstance(v, float) else (got == v)
        check(f"default {k}", ok, f"{got!r} != {v!r}")

    # --- 2. Старые поля на месте ---
    old_fields = ["rotation_period_seconds", "rotation_axis_tilt_deg", "rotation_retrograde",
                  "land_fraction", "gravity_m_s2", "ocean_albedo", "grid"]
    for k in old_fields:
        check(f"old field present: {k}", hasattr(p, k))

    # --- 3. to_dict содержит ключи/значения ---
    d = p.to_dict()
    rot = d.get("rotation", {})
    for key, val in [("orbitEccentricity", 0.0), ("orbitPerihelionLongitudeDeg", 0.0),
                     ("orbitPeriodDays", 365.25)]:
        check(f"to_dict rotation has {key}", key in rot, str(rot))
        check(f"to_dict rotation {key} value", rot.get(key) == val, f"{rot.get(key)!r}")
    clim = d.get("climate", {})
    clim_expected = {
        "heatCapacityOceanJM2K": 2.0e8,
        "heatCapacityLandJM2K": 5.0e6,
        "seaIceEnabled": True,
        "seaIceFreezeTempC": -1.9,
        "seaIceGrowthMPerDayK": 0.003,
        "seaIceMeltMPerDayK": 0.010,
        "seaIceMaxThicknessM": 3.0,
        "seaIceFullFractionThicknessM": 0.5,
        "iceBridgeEnabled": True,
        "iceBridgeFractionThreshold": 0.9,
        "iceBridgeThicknessThresholdM": 0.5,
        "iceAlbedoPasses": 2,
        "iceOceanPasses": 2,
    }
    for key, val in clim_expected.items():
        check(f"to_dict climate has {key}", key in clim, str(clim))
        check(f"to_dict climate {key} value", clim.get(key) == val, f"{clim.get(key)!r} != {val!r}")

    # --- 4. set_field меняет float/int/bool ---
    p2 = PlanetParams()
    p2.set_field("orbit_eccentricity", "0.0167")
    check("set_field float orbit_eccentricity", abs(p2.orbit_eccentricity - 0.0167) < 1e-12,
          repr(p2.orbit_eccentricity))
    p2.set_field("ice_albedo_passes", "3")
    check("set_field int ice_albedo_passes", p2.ice_albedo_passes == 3, repr(p2.ice_albedo_passes))
    p2.set_field("sea_ice_enabled", "false")
    check("set_field bool sea_ice_enabled", p2.sea_ice_enabled is False, repr(p2.sea_ice_enabled))
    p2.set_field("ice_bridge_enabled", "1")
    check("set_field bool ice_bridge_enabled", p2.ice_bridge_enabled is True, repr(p2.ice_bridge_enabled))
    p2.set_field("heat_capacity_ocean_j_m2_k", "1e7")
    check("set_field float heat_capacity", abs(p2.heat_capacity_ocean_j_m2_k - 1e7) < 1e-6,
          repr(p2.heat_capacity_ocean_j_m2_k))

    # --- 5. Валидные границы проходят ---
    def make(**kw):
        pp = PlanetParams(**kw)
        pp.validate()
        return pp
    try:
        make(orbit_eccentricity=0.0)
        make(orbit_eccentricity=0.94)
        make(orbit_perihelion_longitude_deg=0.0)
        make(orbit_perihelion_longitude_deg=359.9)
        make(orbit_period_days=1.0)
        make(heat_capacity_ocean_j_m2_k=1e-9)
        make(heat_capacity_land_j_m2_k=1e-9)
        make(sea_ice_freeze_temp_c=-0.001)
        make(sea_ice_growth_m_per_day_k=1e-9)
        make(sea_ice_melt_m_per_day_k=0.0)
        make(sea_ice_max_thickness_m=1e-9)
        make(sea_ice_full_fraction_thickness_m=1e-9)
        make(ice_bridge_fraction_threshold=0.0)
        make(ice_bridge_fraction_threshold=1.0)
        make(ice_bridge_thickness_threshold_m=1e-9)
        make(ice_albedo_passes=1)
        make(ice_ocean_passes=1)
        check("valid boundaries pass", True)
    except Exception as e:
        check("valid boundaries pass", False, repr(e))

    # --- 6. ValueError на невалидных ---
    def invalid(**kw):
        pp = PlanetParams(**kw)
        pp.validate()

    expect_valueerror(lambda: invalid(orbit_eccentricity=-0.1), "e=-0.1 raises")
    expect_valueerror(lambda: invalid(orbit_eccentricity=0.96), "e=0.96 raises")
    try:
        pp = PlanetParams(orbit_eccentricity=float("nan"))
        pp.validate()
        check("e=NaN raises", False, "no ValueError")
    except ValueError:
        check("e=NaN raises", True)
    expect_valueerror(lambda: invalid(orbit_perihelion_longitude_deg=-1), "perihelion=-1 raises")
    expect_valueerror(lambda: invalid(orbit_perihelion_longitude_deg=360), "perihelion=360 raises")
    expect_valueerror(lambda: invalid(orbit_period_days=0), "period=0 raises")
    expect_valueerror(lambda: invalid(heat_capacity_ocean_j_m2_k=0), "heat cap ocean<=0 raises")
    expect_valueerror(lambda: invalid(heat_capacity_land_j_m2_k=-1), "heat cap land<=0 raises")
    expect_valueerror(lambda: invalid(sea_ice_growth_m_per_day_k=0), "growth<=0 raises")
    expect_valueerror(lambda: invalid(sea_ice_melt_m_per_day_k=-0.1), "melt<0 raises")
    expect_valueerror(lambda: invalid(sea_ice_max_thickness_m=0), "max<=0 raises")
    expect_valueerror(lambda: invalid(sea_ice_full_fraction_thickness_m=0), "full<=0 raises")
    expect_valueerror(lambda: invalid(ice_bridge_fraction_threshold=-0.1), "bridge frac<0 raises")
    expect_valueerror(lambda: invalid(ice_bridge_fraction_threshold=1.1), "bridge frac>1 raises")
    expect_valueerror(lambda: invalid(ice_bridge_thickness_threshold_m=0), "bridge thick<=0 raises")
    expect_valueerror(lambda: invalid(ice_albedo_passes=0), "albedo passes<1 raises")
    expect_valueerror(lambda: invalid(ice_ocean_passes=0), "ocean passes<1 raises")
    # V06/M5: obliquity/tilt must be [0,90] (OrbitConfig/design contract)
    expect_valueerror(lambda: invalid(rotation_axis_tilt_deg=90.1), "tilt>90 raises")
    expect_valueerror(lambda: invalid(rotation_axis_tilt_deg=-1.0), "tilt<0 raises")
    p90 = PlanetParams(rotation_axis_tilt_deg=90.0); p90.validate(); check("tilt=90 valid", True)
    # sea_ice_freeze_temp_c must be <0
    expect_valueerror(lambda: invalid(sea_ice_freeze_temp_c=0), "freeze>=0 raises")
    try:
        pp = PlanetParams(sea_ice_freeze_temp_c=float("nan"))
        pp.validate()
        check("freeze NaN raises", False, "no ValueError")
    except ValueError:
        check("freeze NaN raises", True)

    # bool fields accept bool (no validation) — ensure default unchanged
    pp = PlanetParams(sea_ice_enabled=False, ice_bridge_enabled=False)
    pp.validate()
    check("bool fields accept bool", (pp.sea_ice_enabled is False and pp.ice_bridge_enabled is False))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
