from __future__ import annotations

import argparse
import json
from pathlib import Path

from .plugins import PluginRegistry, parse_overrides
from .runtime import step_state
from .state import load_state, save_state


def main() -> int:
    ap = argparse.ArgumentParser(description="World simulation tick runner (SIM-0)")
    ap.add_argument("--state", required=True, help="Input planet.state/1 JSON")
    ap.add_argument("--out", default="out", help="Output directory")
    ap.add_argument("--steps", type=int, default=1)
    ap.add_argument("--dt-seconds", type=int, default=86400)
    ap.add_argument("--plugins", default=str(Path(__file__).resolve().parents[1] / "plugins"), help="Plugin directory")
    ap.add_argument("--set", action="append", default=[], metavar="plugin.<id>.<key>=value", help="Plugin parameter override")
    ap.add_argument("--strict", action="store_true", help="Fail on plugin errors")
    args = ap.parse_args()

    state = load_state(args.state)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    registry = PluginRegistry()
    overrides = parse_overrides(args.set)
    loaded = registry.load_python_dir(args.plugins, overrides=overrides)
    # also allow plugin params via --set by mutating loaded plugins (for known ids)
    for pid, ov in overrides.items():
        try:
            p = registry.get(pid)
            p.parameters.update(ov)
        except Exception:
            pass

    for _ in range(max(0, args.steps)):
        state = step_state(state, dt_seconds=args.dt_seconds, registry=registry, strict=bool(args.strict))
        save_state(out / f"state.t{int(state['meta']['t']):06d}.json", state)
    save_state(out / "state.latest.json", state)
    (out / "plugins.json").write_text(json.dumps([p.summary() for p in loaded], ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    budget = (state.get("provenance") or {}).get("budget")
    if budget is not None:
        (out / "budget-report.json").write_text(json.dumps(budget, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(json.dumps({"schema": state.get("schema"), "t": state.get("meta", {}).get("t"), "steps": args.steps, "plugins": [p.id for p in loaded], "enabledPlugins": [p.id for p in loaded if bool(p.parameters.get('enabled', True))], "budget": (budget or {}).get("status")}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
