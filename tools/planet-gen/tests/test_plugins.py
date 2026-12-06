#!/usr/bin/env python3
"""Проверки плагинов рельефа: контракт, порядок, параметры, отказ.

Запуск: python tests/test_plugins.py       (код возврата 0 — всё прошло)
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.plugins import (  # noqa: E402
    PluginContext,
    apply_plugins,
    load_plugins,
    parse_overrides,
)

FAILURES = 0
ROOT = Path(__file__).resolve().parents[1]
PLUGINS = ROOT / "plugins"


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def _flat_field(nx: int, ny: int, value: float) -> list[list[float]]:
    return [[value] * (nx + 1) for _ in range(ny + 1)]


def main() -> int:
    plugins = load_plugins(PLUGINS)
    names = [plugin.name for plugin in plugins]
    check("эталонные плагины найдены", {"plateau", "volcano"} <= set(names), str(names))
    check("плагины отсортированы по имени", names == sorted(names), str(names))
    check("у плагинов есть параметры",
          all(plugin.parameters for plugin in plugins), str([p.parameters for p in plugins]))

    # --- плагин реально меняет поле ---------------------------------------
    nx, ny = 60, 30
    field = _flat_field(nx, ny, 500.0)
    context = PluginContext(field=field, nx=nx, ny=ny, width=360.0, height=180.0)
    applied = apply_plugins(plugins, context)
    check("оба плагина применились", {"plateau", "volcano"} <= set(applied), str(applied))
    maximum = max(value for row in field for value in row)
    minimum = min(value for row in field for value in row)
    check("плагины изменили рельеф", maximum > 500.0 and minimum >= 500.0,
          f"мин {minimum:.0f}, макс {maximum:.0f}")

    # --- параметры из --set доходят до плагина ----------------------------
    overrides = parse_overrides(["plugin.volcano.count=3", "plugin.volcano.height_m=1000"])
    check("разбор --set plugin.*", overrides == {"volcano": {"count": 3, "height_m": 1000}},
          str(overrides))
    tuned = load_plugins(PLUGINS, overrides)
    volcano = next(plugin for plugin in tuned if plugin.name == "volcano")
    check("переопределение попало в параметры плагина",
          volcano.parameters["count"] == 3 and volcano.parameters["height_m"] == 1000,
          str(volcano.parameters))

    bad = False
    try:
        parse_overrides(["volcano.count=3"])
    except ValueError:
        bad = True
    check("неверный формат --set отвергается", bad)

    # --- условие активации соблюдается ------------------------------------
    ocean_only = _flat_field(nx, ny, -3000.0)
    ocean_ctx = PluginContext(field=ocean_only, nx=nx, ny=ny, width=360.0, height=180.0)
    ocean_applied = apply_plugins(plugins, ocean_ctx)
    check("на океане без суши вулканы не ставятся", "volcano" not in ocean_applied,
          str(ocean_applied))

    # --- сломанный плагин не роняет генерацию ------------------------------
    with tempfile.TemporaryDirectory() as tmp:
        broken = Path(tmp) / "broken.py"
        broken.write_text("NAME='broken'\nPARAMETERS={}\ndef apply(ctx):\n    raise RuntimeError('бум')\n",
                          encoding="utf-8")
        faulty = load_plugins(tmp)
        check("сломанный плагин загружается", len(faulty) == 1, str(faulty))
        field2 = _flat_field(nx, ny, 10.0)
        ctx2 = PluginContext(field=field2, nx=nx, ny=ny, width=360.0, height=180.0)
        survived = apply_plugins(faulty, ctx2)
        check("ошибка плагина не роняет генерацию", survived == [], str(survived))

    # --- нативный ABI: файл без экспортов отвергается с сообщением ---------
    with tempfile.TemporaryDirectory() as tmp:
        bogus = Path(tmp) / "bogus.dll"
        bogus.write_bytes(b"not a library")
        loaded = load_plugins(tmp)
        check("битый .dll не загружается молча", loaded == [], str(loaded))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
