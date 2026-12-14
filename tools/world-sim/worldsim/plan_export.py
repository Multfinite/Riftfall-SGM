"""Export L2 chunk plans to a directory the Minecraft mod reads (plan stage P6.2).

Writes `<out>/c<cx>_<cz>.json` per chunk plus `<out>/world.json` with the world
size. Format matches `build_chunk_plan` (planet.map-plan-l2/1); the mod's
SgmChunkGenerator reads elevation_m / ocean_mask / river_mask from here.
"""
from __future__ import annotations

import json
from pathlib import Path

from .map_import import build_chunk_plan, import_state_to_l1


def export_plans(state, out_dir, *, world_id="earth-0", source_data_version=1,
                 projection_version=1, epoch=0, delta_watermark=0):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    imported = import_state_to_l1(state, world_id=world_id, source_data_version=source_data_version)
    l1 = imported["l1"]
    elev_g = (state.get("layers", {}).get("static", {}) or {}).get("elevation_m", {}).get("data")
    ny = len(elev_g)
    nx = len(elev_g[0]) if ny else 0
    written = 0
    for cz in range(ny):
        for cx in range(nx):
            plan = build_chunk_plan(
                state, l1, world_id=world_id, cx=cx, cz=cz,
                source_data_version=source_data_version,
                projection_version=projection_version,
                epoch=epoch, delta_watermark=delta_watermark)
            if plan is None:
                continue
            path = out / f"c{cx}_{cz}.json"
            path.write_text(json.dumps(plan, ensure_ascii=False, separators=(",", ":")) + "\n",
                            encoding="utf-8", newline="\n")
            written += 1
    meta = {
        "schema": "planet.map-plans/1",
        "worldId": world_id,
        "widthChunks": nx,
        "heightChunks": ny,
        "sourceDataVersion": int(source_data_version),
        "projectionVersion": int(projection_version),
        "epoch": int(epoch),
        "deltaWatermark": int(delta_watermark),
        "planCount": written,
        "filePattern": "c<cx>_<cz>.json",
    }
    (out / "world.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n",
                                    encoding="utf-8", newline="\n")
    return meta
