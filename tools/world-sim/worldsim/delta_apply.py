from __future__ import annotations

import argparse
import json
from pathlib import Path

from .delta import apply_state_delta
from .state import load_state, save_state


def main() -> int:
    ap = argparse.ArgumentParser(description="Apply planet.state-delta/1 to a base planet.state/1 snapshot")
    ap.add_argument("--base", required=True, help="Base full snapshot (planet.state/1 JSON)")
    ap.add_argument("--delta", required=True, help="Delta file (planet.state-delta/1 JSON)")
    ap.add_argument("--out", required=True, help="Output reconstructed full state JSON")
    args = ap.parse_args()

    base = load_state(args.base)
    delta = json.loads(Path(args.delta).read_text(encoding="utf-8"))
    out = apply_state_delta(base, delta)
    save_state(args.out, out)
    print(json.dumps({"schema": out.get("schema"), "t": (out.get("meta") or {}).get("t"), "base": args.base, "delta": args.delta, "out": args.out}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
