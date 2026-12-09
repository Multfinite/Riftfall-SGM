from __future__ import annotations

import argparse
import json
from pathlib import Path

from .runtime import step_state
from .state import load_state, save_state


def main() -> int:
    ap = argparse.ArgumentParser(description="World simulation tick runner (SIM-0 skeleton)")
    ap.add_argument("--state", required=True, help="Input planet.state/1 JSON")
    ap.add_argument("--out", default="out", help="Output directory")
    ap.add_argument("--steps", type=int, default=1)
    ap.add_argument("--dt-seconds", type=int, default=86400)
    args = ap.parse_args()

    state = load_state(args.state)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    for i in range(max(0, args.steps)):
        state = step_state(state, dt_seconds=args.dt_seconds)
        save_state(out / f"state.t{int(state['meta']['t']):06d}.json", state)
    save_state(out / "state.latest.json", state)
    print(json.dumps({"schema": state.get("schema"), "t": state.get("meta", {}).get("t"), "steps": args.steps}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
