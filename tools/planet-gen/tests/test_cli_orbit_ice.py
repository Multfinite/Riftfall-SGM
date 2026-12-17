#!/usr/bin/env python3
"""Проверки проброса orbit/season/ice параметров через CLI --set и --dump-params.

Запуск: python tests/test_cli_orbit_ice.py       (код возврата 0 — всё прошло)
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

FAILURES = 0

# Все новые поля из docs/design/orbit-seasons-sea-ice/README.md §4 (16 полей).
NEW_SETS = [
    "orbit_eccentricity=0.0167",
    "orbit_perihelion_longitude_deg=283.0",
    "orbit_period_days=365.2422",
    "heat_capacity_ocean_j_m2_k=3.0e8",
    "heat_capacity_land_j_m2_k=4.0e6",
    "sea_ice_enabled=false",
    "sea_ice_freeze_temp_c=-1.5",
    "sea_ice_growth_m_per_day_k=0.004",
    "sea_ice_melt_m_per_day_k=0.008",
    "sea_ice_max_thickness_m=2.5",
    "sea_ice_full_fraction_thickness_m=0.6",
    "ice_bridge_enabled=true",
    "ice_bridge_fraction_threshold=0.8",
    "ice_bridge_thickness_threshold_m=0.7",
    "ice_albedo_passes=3",
    "ice_ocean_passes=4",
]

# Ожидаемые значения в выводе dump_params (формат `имя = repr(значение)`).
EXPECTED_DUMP = {
    "orbit_eccentricity": "0.0167",
    "orbit_perihelion_longitude_deg": "283.0",
    "orbit_period_days": "365.2422",
    "heat_capacity_ocean_j_m2_k": "300000000.0",
    "heat_capacity_land_j_m2_k": "4000000.0",
    "sea_ice_enabled": "False",
    "sea_ice_freeze_temp_c": "-1.5",
    "sea_ice_growth_m_per_day_k": "0.004",
    "sea_ice_melt_m_per_day_k": "0.008",
    "sea_ice_max_thickness_m": "2.5",
    "sea_ice_full_fraction_thickness_m": "0.6",
    "ice_bridge_enabled": "True",
    "ice_bridge_fraction_threshold": "0.8",
    "ice_bridge_thickness_threshold_m": "0.7",
    "ice_albedo_passes": "3",
    "ice_ocean_passes": "4",
}


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def run_cli(args: list[str]) -> subprocess.CompletedProcess:
    """Запускает `python -X utf8 -m planetgen.cli <args>` с cwd tools/planet-gen."""
    return subprocess.run(
        [sys.executable, "-X", "utf8", "-m", "planetgen.cli", *args],
        cwd=ROOT, capture_output=True, encoding="utf-8",
    )


def parse_dump(text: str) -> dict:
    """Разбирает вывод dump_params (`имя = значение`) в словарь."""
    result = {}
    for line in text.splitlines():
        if " = " in line:
            key, _, value = line.partition(" = ")
            result[key.strip()] = value.strip()
    return result


def combined_output(result: subprocess.CompletedProcess) -> str:
    return result.stdout + result.stderr


def main() -> int:
    # 1. --dump-params без --set: работает как раньше (умолчания).
    r = run_cli(["--dump-params"])
    check("dump без --set: rc=0", r.returncode == 0,
          f"rc={r.returncode}, err={r.stderr[-200:]}")
    out = parse_dump(r.stdout)
    check("dump без --set: land_fraction = 0.3",
          out.get("land_fraction") == "0.3", f"got {out.get('land_fraction')!r}")
    check("dump без --set: orbit_eccentricity = 0.0",
          out.get("orbit_eccentricity") == "0.0", f"got {out.get('orbit_eccentricity')!r}")

    # 2. --dump-params с новыми параметрами через --set: rc=0, значения в выводе.
    args = ["--dump-params"]
    for item in NEW_SETS:
        args += ["--set", item]
    r = run_cli(args)
    check("dump с --set новых полей: rc=0", r.returncode == 0,
          f"rc={r.returncode}, out={r.stdout[-200:]}, err={r.stderr[-200:]}")
    out = parse_dump(r.stdout)
    for name, value in EXPECTED_DUMP.items():
        check(f"dump: {name} = {value}", out.get(name) == value,
              f"got {out.get(name)!r}")

    # 3. to_dict (JSON-структура): новые значения в ключах rotation/climate.
    from planetgen.params import PlanetParams

    params = PlanetParams()
    for item in NEW_SETS:
        name, _, raw = item.partition("=")
        params.set_field(name, raw)
    params.validate()
    data = params.to_dict()
    for section, key, value in [
        ("rotation", "orbitEccentricity", 0.0167),
        ("rotation", "orbitPerihelionLongitudeDeg", 283.0),
        ("rotation", "orbitPeriodDays", 365.2422),
    ]:
        check(f"to_dict {section}.{key}", data[section].get(key) == value,
              f"got {data[section].get(key)!r}")
    for key, value in {
        "heatCapacityOceanJM2K": 3.0e8,
        "heatCapacityLandJM2K": 4.0e6,
        "seaIceEnabled": False,
        "seaIceFreezeTempC": -1.5,
        "seaIceGrowthMPerDayK": 0.004,
        "seaIceMeltMPerDayK": 0.008,
        "seaIceMaxThicknessM": 2.5,
        "seaIceFullFractionThicknessM": 0.6,
        "iceBridgeEnabled": True,
        "iceBridgeFractionThreshold": 0.8,
        "iceBridgeThicknessThresholdM": 0.7,
        "iceAlbedoPasses": 3,
        "iceOceanPasses": 4,
    }.items():
        check(f"to_dict climate.{key}", data["climate"].get(key) == value,
              f"got {data['climate'].get(key)!r}")

    # 4. --set без '=' -> rc!=0, понятная ошибка.
    r = run_cli(["--dump-params", "--set", "land_fraction"])
    check("--set без '=': rc!=0", r.returncode != 0, f"rc={r.returncode}")
    check("--set без '=': понятная ошибка",
          "ожидается ИМЯ=ЗНАЧЕНИЕ" in combined_output(r),
          combined_output(r)[-120:])

    # 5. --set неизвестный параметр -> ошибка.
    r = run_cli(["--dump-params", "--set", "bogus=1"])
    check("--set неизвестный: rc!=0", r.returncode != 0, f"rc={r.returncode}")
    check("--set неизвестный: ошибка",
          "неизвестный параметр" in combined_output(r),
          combined_output(r)[-120:])

    # 6. невалидное значение orbit_eccentricity=1.0 -> rc=2, ошибка validate.
    r = run_cli(["--dump-params", "--set", "orbit_eccentricity=1.0"])
    check("orbit_eccentricity=1.0: rc=2", r.returncode == 2, f"rc={r.returncode}")
    check("orbit_eccentricity=1.0: ошибка validate",
          "ошибка параметров" in r.stdout,
          r.stdout[-160:])

    # 7. невалидное значение sea_ice_freeze_temp_c=1 -> rc=2, ошибка validate.
    r = run_cli(["--dump-params", "--set", "sea_ice_freeze_temp_c=1"])
    check("sea_ice_freeze_temp_c=1: rc=2", r.returncode == 2, f"rc={r.returncode}")
    check("sea_ice_freeze_temp_c=1: ошибка validate",
          "ошибка параметров" in r.stdout,
          r.stdout[-160:])

    # 8. существующий --set для старого поля (land_fraction=0.4) работает.
    r = run_cli(["--dump-params", "--set", "land_fraction=0.4"])
    check("land_fraction=0.4: rc=0", r.returncode == 0,
          f"rc={r.returncode}, err={r.stderr[-200:]}")
    out = parse_dump(r.stdout)
    check("land_fraction=0.4 отражён в dump",
          out.get("land_fraction") == "0.4", f"got {out.get('land_fraction')!r}")

    # 9. Порядок обычного generate не сломан: --set -> validate -> run.
    #    Невалидный --set даёт rc=2 до запуска тяжёлого generate.
    r = run_cli(["--seed", "0x5eed", "--out", str(ROOT),
                  "--set", "orbit_eccentricity=1.0"])
    check("generate-путь: невалидный --set rc=2", r.returncode == 2,
          f"rc={r.returncode}, out={r.stdout[-120:]}")
    check("generate-путь: ошибка validate",
          "ошибка параметров" in r.stdout,
          r.stdout[-160:])

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
