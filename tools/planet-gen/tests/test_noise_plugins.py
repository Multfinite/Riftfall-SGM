#!/usr/bin/env python3
"""Порты шумовых плагинов SGM и многоалгоритмический стек EdgeNoiseStack."""
from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.noise_plugins import (  # noqa: E402
    EdgeNoiseStack,
    GaborNoise,
    curl_potential,
    gabor_default_angle,
    perlin_noise,
    ridged_simplex_noise,
    simplex_noise,
    value_noise,
)
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def main() -> int:
    seed = 0x5EED
    lon, lat = 0.37, -0.21
    plugins = {
        "value": lambda: value_noise(lon, lat, seed),
        "perlin": lambda: perlin_noise(lon, lat, seed),
        "simplex": lambda: simplex_noise(lon, lat, seed),
        "ridged_simplex": lambda: ridged_simplex_noise(lon, lat, seed),
        "curl": lambda: curl_potential(lon, lat, seed),
        "gabor": lambda: GaborNoise(seed).sample(lon, lat),
    }
    for name, fn in plugins.items():
        a, b = fn(), fn()
        check(f"{name}: детерминирован", a == b, f"{a} != {b}")
        check(f"{name}: конечен", math.isfinite(a), str(a))
        check(f"{name}: в диапазоне", -1.0 <= a <= 1.0, str(a))
        check(f"{name}: чувствителен к сиду",
              fn() != (value_noise(lon, lat, seed ^ 0x1234)
                       if name == "value" else
                       perlin_noise(lon, lat, seed ^ 0x1234)
                       if name == "perlin" else
                       simplex_noise(lon, lat, seed ^ 0x1234)
                       if name == "simplex" else
                       ridged_simplex_noise(lon, lat, seed ^ 0x1234)
                       if name == "ridged_simplex" else
                       curl_potential(lon, lat, seed ^ 0x1234)
                       if name == "curl" else
                       GaborNoise(seed ^ 0x1234).sample(lon, lat)))
    check("gabor: угол по сиду детерминирован",
          gabor_default_angle(seed) == gabor_default_angle(seed))
    g1 = GaborNoise(seed, frequency=2.0, anisotropy=2.5, sigma=0.2)
    g2 = GaborNoise(seed ^ 0x55, frequency=2.0, anisotropy=2.5, sigma=0.2)
    vals1 = [g1.sample(lon + i * 0.02, lat) for i in range(20)]
    vals2 = [g2.sample(lon + i * 0.02, lat) for i in range(20)]
    check("gabor: разные сиды дают разные поля", vals1 != vals2)
    check("gabor: не константа", max(vals1) - min(vals1) > 1e-4)

    params = PlanetParams()
    stack = EdgeNoiseStack(0xDB9D7A95, "pcg32", params)
    check("стек: fBm + все алгоритмы + два Gabor",
          set(stack.SOURCES) == {"fbm", "value", "perlin", "simplex",
                                 "ridged_simplex", "curl", "gabor_a", "gabor_b"})
    check("стек: веса задают итоговый шум",
          abs(sum(stack.WEIGHTS[k] for k in stack.SOURCES) - 1.0) < 1e-9)
    vals = [stack.sample(lon + i * 0.03, lat + (i % 5) * 0.01) for i in range(60)]
    check("стек: детерминирован",
          vals == [stack.sample(lon + i * 0.03, lat + (i % 5) * 0.01) for i in range(60)])
    check("стек: конечен и в [-1, 1]",
          all(math.isfinite(v) and -1.0 <= v <= 1.0 for v in vals))
    check("стек: не константа", max(vals) - min(vals) > 0.01,
          f"размах {max(vals) - min(vals):.4f}")
    stack2 = EdgeNoiseStack(0xDB9D7A95 ^ 1, "pcg32", params)
    check("стек: сид меняет шум",
          vals[0] != stack2.sample(lon, lat))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
