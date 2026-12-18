"""Тектоника во времени: шаги движения плит вперёд и возобновление с момента.

Плита движется по модели Эйлера: поворот вокруг своего полюса на `omega·dt`.
Один шаг симуляции = повернуть зёрна всех плит, пересчитать карту меток и
контуры, сохранить снимок `riftfall.tectonics-step/1` с моментом `t_my`.
Возобновление читает последний снимок из каталога и продолжает с него.

В конце (по желанию) экспортируется ресурс `planet.plate-history/1`
(manifest + кадры) — его читает симуляция как внешнюю историю плит.
"""
from __future__ import annotations

import json
import math
from dataclasses import replace
from pathlib import Path

from .plates import (
    Plate, _areas, _cells_from_labels, _label_grid, _map_of, _rescue_small_plates,
    _unit_of, trace_outlines,
)

STEP_SCHEMA = "riftfall.tectonics-step/1"
SECONDS_PER_YEAR = 31_557_600.0


def _rotate(v, axis, angle):
    """Формула Родрига: поворот вектора вокруг оси на угол (радианы)."""
    ax, ay, az = axis
    cross = (ay * v[2] - az * v[1], az * v[0] - ax * v[2], ax * v[1] - ay * v[0])
    dot = ax * v[0] + ay * v[1] + az * v[2]
    c, s = math.cos(angle), math.sin(angle)
    return (v[0] * c + cross[0] * s + ax * dot * (1 - c),
            v[1] * c + cross[1] * s + ay * dot * (1 - c),
            v[2] * c + cross[2] * s + az * dot * (1 - c))


def advance_plates(plates: list[Plate], dt_my: float, *, grid=(720, 360),
                   width: float = 360.0, height: float = 180.0,
                   points_range: tuple[int, int] = (24, 160)) -> list[Plate]:
    """Сдвинуть все плиты на `dt_my` млн лет и пересчитать их геометрию."""
    count = len(plates)
    seeds = []
    for plate in plates:
        x, y = plate.seed_point
        unit = _unit_of(x, y, width, height)
        axis = _unit_of(plate.pole_lon + 180.0, 90.0 - plate.pole_lat, width, height)
        moved = _rotate(unit, axis, math.radians(plate.omega_deg_my * dt_my))
        norm = math.sqrt(sum(v * v for v in moved)) or 1.0
        seeds.append(tuple(v / norm for v in moved))

    weights = [plate.weight for plate in plates]
    radii = [plate.radius_deg for plate in plates]
    cols, rows = grid
    labels = _label_grid(seeds, weights, cols, rows, radii)
    areas = _areas(labels, count, width, height)
    areas = _rescue_small_plates(labels, seeds, radii, areas, count, width, height)
    cells = _cells_from_labels(labels, count, width, height)
    outlines = trace_outlines(labels, count, width, height, points_range[0], points_range[1])

    out = []
    for index, plate in enumerate(plates):
        out.append(replace(
            plate,
            seed_point=_map_of(seeds[index], width, height),
            cells=[list(piece) for piece in cells[index]],
            outline=[list(piece) for piece in outlines[index]],
            area_value=areas[index],
        ))
    return out


def to_snapshot(plates: list[Plate], t_my: float, grid) -> dict:
    return {
        "schema": STEP_SCHEMA,
        "t_my": round(float(t_my), 6),
        "grid": [int(grid[0]), int(grid[1])],
        "plates": [
            {
                "plateId": int(p.plate_id),
                "seedX": round(float(p.seed_point[0]), 6),
                "seedY": round(float(p.seed_point[1]), 6),
                "poleLat": round(float(p.pole_lat), 6),
                "poleLon": round(float(p.pole_lon), 6),
                "omegaDegMy": round(float(p.omega_deg_my), 6),
                "crust": p.crust,
                "radiusDeg": round(float(p.radius_deg), 6),
                "weight": float(p.weight),
                "targetPoints": int(p.target_points),
                "age": float(p.age),
                "meanHeightM": float(p.mean_height_m),
            }
            for p in plates
        ],
    }


def from_snapshot(doc: dict) -> tuple[list[Plate], float]:
    if doc.get("schema") != STEP_SCHEMA:
        raise ValueError(f"unsupported snapshot schema: {doc.get('schema')!r}")
    plates = [
        Plate(
            plate_id=int(r["plateId"]),
            seed_point=(float(r["seedX"]), float(r["seedY"])),
            crust=str(r.get("crust") or "mixed"),
            pole_lat=float(r.get("poleLat") or 0.0),
            pole_lon=float(r.get("poleLon") or 0.0),
            omega_deg_my=float(r.get("omegaDegMy") or 0.0),
            weight=float(r.get("weight") or 0.0),
            target_points=int(r.get("targetPoints") or 0),
            radius_deg=float(r.get("radiusDeg") or 1.0),
            age=float(r.get("age") or 0.0),
            mean_height_m=float(r.get("meanHeightM") or 0.0),
        )
        for r in doc.get("plates", [])
    ]
    return plates, float(doc.get("t_my") or 0.0)


def snapshot_name(t_my: float) -> str:
    return f"tectonic-step-{int(round(t_my * 1000)):012d}.json"


def save_snapshot(directory, plates: list[Plate], t_my: float, grid) -> str:
    out = Path(directory)
    out.mkdir(parents=True, exist_ok=True)
    path = out / snapshot_name(t_my)
    path.write_text(json.dumps(to_snapshot(plates, t_my, grid), ensure_ascii=False) + "\n",
                    encoding="utf-8", newline="\n")
    return str(path)


def latest_snapshot(directory) -> tuple[list[Plate], float, str] | None:
    out = Path(directory)
    if not out.is_dir():
        return None
    files = sorted(out.glob("tectonic-step-*.json"))
    if not files:
        return None
    path = files[-1]
    doc = json.loads(path.read_text(encoding="utf-8"))
    plates, t_my = from_snapshot(doc)
    return plates, t_my, str(path)


def run_steps(plates: list[Plate], steps: int, dt_my: float, out_dir, *,
              resume_dir=None, grid=(720, 360), width: float = 360.0,
              height: float = 180.0, points_range: tuple[int, int] = (24, 160),
              export_history: bool = True, world_id: str = "earth-0") -> dict:
    """Пройти `steps` шагов по `dt_my` млн лет, сохраняя снимки и историю плит.

    Resume: если `resume_dir` задан и содержит снимок, старт берётся с его
    момента `t_my` и состояния плит; новые шаги дописываются в `out_dir`.
    """
    if steps < 0:
        raise ValueError("tectonic steps must be >= 0")
    if dt_my <= 0:
        raise ValueError("tectonic step (Myr) must be > 0")
    out = Path(out_dir) if out_dir else None
    t_my = 0.0
    resumed_from = None
    if resume_dir:
        loaded = latest_snapshot(resume_dir)
        if loaded is not None:
            plates, t_my, resumed_from = loaded
            if out is None:
                out = Path(resume_dir)
    if out is not None:
        save_snapshot(out, plates, t_my, grid)

    history_frames = []
    if export_history:
        history_frames.append(_history_frame(plates, t_my, width, height))
    for _ in range(steps):
        plates = advance_plates(plates, dt_my, grid=grid, width=width, height=height,
                                points_range=points_range)
        t_my = round(t_my + dt_my, 6)
        if out is not None:
            save_snapshot(out, plates, t_my, grid)
        if export_history:
            history_frames.append(_history_frame(plates, t_my, width, height))

    summary = {
        "status": "ok", "steps": steps, "stepMy": dt_my, "tMy": t_my,
        "resumedFrom": resumed_from, "dir": str(out) if out else None,
        "plateCount": len(plates),
    }
    if export_history and history_frames and out is not None:
        summary["history"] = export_plate_history(out / "plate-history", history_frames, world_id=world_id)
    return {"plates": plates, "t_my": t_my, "summary": summary}


def _history_frame(plates: list[Plate], t_my: float, width: float, height: float) -> dict:
    """Кадр planet.plate-history/1: плита -> широта/долгота (latlon)."""
    records = []
    for plate in plates:
        x, y = plate.seed_point
        lon = (x / width) * 360.0 - 180.0
        lat = 90.0 - (y / height) * 180.0
        records.append({
            "id": f"plate-{int(plate.plate_id)}",
            "lon": round(lon, 6),
            "lat": round(max(-90.0, min(90.0, lat)), 6),
            "crust_type": plate.crust,
        })
    return {"t_my": round(float(t_my), 6), "plates": records}


def export_plate_history(directory, frames: list[dict], *, world_id: str = "earth-0") -> dict:
    """Записать ресурс `planet.plate-history/1`: manifest.json + frames/*.json."""
    out = Path(directory)
    (out / "frames").mkdir(parents=True, exist_ok=True)
    entries = []
    for index, frame in enumerate(frames):
        t_s = int(round(float(frame["t_my"]) * 1_000_000.0 * SECONDS_PER_YEAR))
        name = f"frames/frame_{index:04d}.json"
        (out / name).write_text(
            json.dumps({"t_s": t_s, "plates": frame["plates"]}, ensure_ascii=False) + "\n",
            encoding="utf-8", newline="\n")
        entries.append({"t_s": t_s, "file": name})
    # Контракт требует строго возрастающих t_s: равные моменты схлопываются.
    deduped = []
    for entry in entries:
        if deduped and entry["t_s"] <= deduped[-1]["t_s"]:
            deduped[-1] = entry
        else:
            deduped.append(entry)
    manifest = {
        "schema": "planet.plate-history/1",
        "id": world_id,
        "grid": "latlon",
        "time_unit": "s",
        "mode": "linear" if len(deduped) > 1 else "static",
        "frames": deduped,
    }
    (out / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                                       encoding="utf-8", newline="\n")
    return {"manifest": str(out / "manifest.json"), "frameCount": len(deduped),
            "mode": manifest["mode"], "tSpanMy": frames[-1]["t_my"] - frames[0]["t_my"] if frames else 0}


def main(argv=None) -> int:
    """CLI-снимок уже сохранённой траектории: проверка и сводка без пересчёта."""
    import argparse
    from .params import PlanetParams

    ap = argparse.ArgumentParser(description="Inspect saved tectonic trajectory")
    ap.add_argument("--dir", required=True)
    args = ap.parse_args(argv)
    loaded = latest_snapshot(args.dir)
    if loaded is None:
        print(json.dumps({"status": "empty", "dir": args.dir}))
        return 0
    plates, t_my, path = loaded
    print(json.dumps({"status": "ok", "tMy": t_my, "plates": len(plates), "file": path}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
