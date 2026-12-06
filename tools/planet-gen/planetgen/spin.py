"""Спин планеты: дескриптор `maps/spin.json` для страницы превью.

Спин — вращение тела целиком (спека Г §4), поэтому это скаляры манифеста,
а не пространственная карта. Страница строит из них ось, полюса, экватор
вращения и стрелки; сам файл — единственный источник этих чисел.

Направление вращения: **`retrograde=false` — prograde, `true` — обратное**
`[А]` (решение КВУ 25.11.2026, вариант A). В спеке Г §4 зафиксирован только
`periodSeconds > 0`; флаг добавляет направление, не меняя канон периода.
Варианты «знак периода» и «отдельная строка направления» отклонены.
"""

from __future__ import annotations

import json
from pathlib import Path

SCHEMA = "planet.spin/1"

DEFAULTS = {
    "periodSeconds": 86400.0,
    "axisTiltDeg": 0.0,
    "axisAzimuthDeg": 0.0,
    "retrograde": False,
    "tidalLock": False,
}


def spin_descriptor(params) -> dict:
    """Собирает дескриптор спина из параметров генерации."""
    return {
        "schema": SCHEMA,
        "periodSeconds": float(params.rotation_period_seconds),
        "axisTiltDeg": float(params.rotation_axis_tilt_deg),
        "axisAzimuthDeg": float(params.rotation_axis_azimuth_deg),
        "retrograde": bool(params.rotation_retrograde),
        "tidalLock": bool(params.rotation_tidal_lock),
    }


def write_spin_json(path: Path, params) -> dict:
    """Пишет `maps/spin.json` и возвращает дескриптор."""
    data = spin_descriptor(params)
    path.write_text(
        json.dumps(data, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8", newline="\n",
    )
    return data
