#!/usr/bin/env python3
"""Проверки legacy external plugin ABI: загрузка, порядок, параметры, отказ.

Встроенные landform-плагины (plateau, volcano, ...) живут только в
``planetgen.landforms.forms`` и проверяются ``test_landforms*.py``. Каталог
``plugins/`` — это точка расширения для сторонних ``*.py``/``*.dll``; тонких
re-export обёрток над встроенными формами там больше нет (решение владельца,
2026-12-19). Поэтому legacy loader тестируется на временных внешних плагинах.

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


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def _flat_field(nx: int, ny: int, value: float) -> list[list[float]]:
    return [[value] * (nx + 1) for _ in range(ny + 1)]


# Внешние плагины для временного каталога. alpha — land-gated (activate
# пропускает океан), beta — всегда активен; вместе покрывают порядок,
# параметры, применение и gating без зависимости от встроенных форм.
_ALPHA = '''
NAME = "alpha"
PARAMETERS = {"delta": 10.0}

def activate(ctx):
    return any(value > 0.0 for row in ctx.field for value in row)

def apply(ctx):
    delta = float(ctx.params.get("delta", 1.0))
    for j, row in enumerate(ctx.field):
        for i, value in enumerate(row):
            row[i] = value + delta
'''

_BETA = '''
NAME = "beta"
PARAMETERS = {"step": 3.0}

def activate(ctx):
    return True

def apply(ctx):
    step = float(ctx.params.get("step", 1.0))
    for j, row in enumerate(ctx.field):
        for i, value in enumerate(row):
            row[i] = value + step
'''

_BROKEN = """
NAME='broken'
PARAMETERS={}
def apply(ctx):
    raise RuntimeError('бум')
"""


def main() -> int:
    nx, ny = 60, 30

    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        (tmp_path / "alpha.py").write_text(_ALPHA, encoding="utf-8")
        (tmp_path / "beta.py").write_text(_BETA, encoding="utf-8")

        plugins = load_plugins(tmp_path)
        names = [plugin.name for plugin in plugins]
        check("внешние плагины найдены", {"alpha", "beta"} <= set(names), str(names))
        check("плагины отсортированы по имени", names == sorted(names), str(names))
        check("у плагинов есть параметры",
              all(plugin.parameters for plugin in plugins),
              str([p.parameters for p in plugins]))

        # --- плагины реально меняют поле -----------------------------------
        field = _flat_field(nx, ny, 500.0)
        context = PluginContext(field=field, nx=nx, ny=ny, width=360.0, height=180.0)
        applied = apply_plugins(plugins, context)
        check("оба плагина применились", {"alpha", "beta"} <= set(applied), str(applied))
        maximum = max(value for row in field for value in row)
        minimum = min(value for row in field for value in row)
        check("плагины изменили рельеф", maximum > 500.0 and minimum >= 500.0,
              f"мин {minimum:.0f}, макс {maximum:.0f}")

        # --- параметры из --set доходят до внешнего плагина ----------------
        overrides = parse_overrides(["plugin.alpha.delta=42", "plugin.beta.step=7"])
        check("разбор --set plugin.*",
              overrides == {"alpha": {"delta": 42}, "beta": {"step": 7}},
              str(overrides))
        tuned = load_plugins(tmp_path, overrides)
        alpha = next(plugin for plugin in tuned if plugin.name == "alpha")
        beta = next(plugin for plugin in tuned if plugin.name == "beta")
        check("переопределение попало в параметры alpha",
              alpha.parameters["delta"] == 42, str(alpha.parameters))
        check("переопределение попало в параметры beta",
              beta.parameters["step"] == 7, str(beta.parameters))

        # --- условие активации соблюдается (land-gated alpha на океане) ----
        ocean_only = _flat_field(nx, ny, -3000.0)
        ocean_ctx = PluginContext(field=ocean_only, nx=nx, ny=ny, width=360.0, height=180.0)
        ocean_applied = apply_plugins(plugins, ocean_ctx)
        check("на океане land-only alpha не ставится", "alpha" not in ocean_applied,
              str(ocean_applied))

    # --- неверный формат --set отвергается --------------------------------
    bad = False
    try:
        parse_overrides(["alpha.delta=3"])
    except ValueError:
        bad = True
    check("неверный формат --set отвергается", bad)

    # --- сломанный плагин не роняет генерацию ------------------------------
    with tempfile.TemporaryDirectory() as tmp:
        broken = Path(tmp) / "broken.py"
        broken.write_text(_BROKEN, encoding="utf-8")
        faulty = load_plugins(tmp)
        check("сломанный плагин загружается", len(faulty) == 1, str(faulty))
        field2 = _flat_field(nx, ny, 10.0)
        ctx2 = PluginContext(field=field2, nx=nx, ny=ny, width=360.0, height=180.0)
        survived = apply_plugins(faulty, ctx2)
        check("ошибка плагина не роняет генерацию", survived == [], str(survived))

    # --- нативный ABI: битый файл отвергается с сообщением ----------------
    with tempfile.TemporaryDirectory() as tmp:
        bogus = Path(tmp) / "bogus.dll"
        bogus.write_bytes(b"not a library")
        loaded = load_plugins(tmp)
        check("битый .dll не загружается молча", loaded == [], str(loaded))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
