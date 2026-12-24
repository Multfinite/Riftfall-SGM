"""Export L2 chunk plans to a directory the Minecraft mod reads (plan stage P6.2).

Writes `<out>/c<cx>_<cz>.json` per chunk plus `<out>/world.json` with the world
size. Format matches `build_chunk_plan` (planet.map-plan-l2/1); the mod's
SgmChunkGenerator reads elevation_m / ocean_mask / river_mask / surface_class /
koppen / biome_id from here.

CLI:
    python -m worldsim.plan_export --state state.latest.json --out <dir> --world earth-0
"""
from __future__ import annotations

import argparse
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
    from .map_import import cell_grid_shape
    ny, nx = cell_grid_shape(state, elev_g)
    if ny == 0 or nx == 0:
        ny = len(elev_g) if elev_g else 0
        nx = len(elev_g[0]) if (ny and elev_g) else 0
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


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Export L2 chunk plans from planet.state/1")
    ap.add_argument("--state", required=True, help="planet.state/1 JSON")
    ap.add_argument("--out", required=True, help="каталог планов (c<cx>_<cz>.json)")
    ap.add_argument("--world", default="earth-0")
    ap.add_argument("--source-data-version", type=int, default=1)
    ap.add_argument("--projection-version", type=int, default=1)
    ap.add_argument("--epoch", type=int, default=0)
    ap.add_argument("--delta-watermark", type=int, default=0)
    args = ap.parse_args(argv)

    state = json.loads(Path(args.state).read_text(encoding="utf-8"))
    meta = export_plans(
        state, args.out, world_id=args.world,
        source_data_version=args.source_data_version,
        projection_version=args.projection_version,
        epoch=args.epoch, delta_watermark=args.delta_watermark)
    print(json.dumps(meta, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
