#!/usr/bin/env python3
"""Проверки C++/ctypes скелета native_kernels (D4).

Сверяет batch point-in-polygon с эталоном planetgen.torus.point_in_polygon
на фиксированных случаях. Нативная библиотека опциональна: если её нет,
тест явно помечает native как skip и проверяет Python fallback.
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import torus  # noqa: E402
from planetgen import native_kernels  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    status = "ok  " if ok else "FAIL"
    print(f"[{status}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def reference(points: np.ndarray, poly: list[tuple[float, float]]) -> np.ndarray:
    out = np.zeros((points.shape[0],), dtype=np.uint8)
    for i, (px, py) in enumerate(points):
        out[i] = 1 if torus.point_in_polygon(float(px), float(py), poly) else 0
    return out


def run_case(name: str,
             points: np.ndarray,
             poly: list[tuple[float, float]],
             *,
             backend: str) -> None:
    poly_arr = np.asarray(poly, dtype=np.float64)
    got = native_kernels.point_in_polygon_batch(points, poly_arr, backend=backend)
    want = reference(points, poly)
    same = np.array_equal(got, want)
    detail = ""
    if not same:
        bad = np.where(got != want)[0]
        i = int(bad[0])
        detail = (f"first mismatch idx={i} point={points[i].tolist()} "
                  f"got={int(got[i])} want={int(want[i])}")
    check(name, same, detail)


def fixed_cases() -> list[tuple[str, np.ndarray, list[tuple[float, float]]]]:
    square = [(0.0, 0.0), (2.0, 0.0), (2.0, 2.0), (0.0, 2.0)]
    concave = [(0.0, 0.0), (4.0, 0.0), (4.0, 4.0), (2.0, 1.0), (0.0, 4.0)]
    triangle = [(-1.0, -1.0), (3.0, -1.0), (1.0, 2.5)]

    grid_x, grid_y = np.meshgrid(np.linspace(-2, 5, 29), np.linspace(-2, 5, 27))
    grid = np.stack([grid_x.ravel(), grid_y.ravel()], axis=1).astype(np.float64)

    fixed_points = np.array([
        [1.0, 1.0],   # inside square
        [3.0, 3.0],   # outside
        [-1.0, 0.0],  # outside
        [0.5, 0.5],   # inside
        [1.0, 0.5],   # inside concave
        [2.0, 2.5],   # concave cavity (outside)
        [3.5, 2.0],   # inside concave right lobe
        [1.0, 0.0],   # on triangle edge-ish / boundary case (match python)
        [10.0, 10.0], # far outside
        [-0.5, -0.5], # outside
    ], dtype=np.float64)

    # Fixed pseudo-random but deterministic points.
    rng = np.random.default_rng(0x5EED)
    random_points = (rng.random((200, 2)) * 6.0 - 1.0).astype(np.float64)

    return [
        ("square fixed points", fixed_points, square),
        ("square grid", grid, square),
        ("concave fixed points", fixed_points, concave),
        ("concave random", random_points, concave),
        ("triangle grid", grid, triangle),
        ("triangle random", random_points, triangle),
    ]


def main() -> None:
    cases = fixed_cases()

    # Python fallback is the mandatory correctness check (no compiler needed).
    for name, points, poly in cases:
        run_case(f"python fallback: {name}", points, poly, backend="python")

    # Native backend is optional.
    if native_kernels.native_available():
        for name, points, poly in cases:
            run_case(f"native: {name}", points, poly, backend="native")
        check("native library available", True)
    else:
        print("[skip] native: compiler/lib not available (planetgen_kernels not found/ABI mismatch)")
        check("native library absent -> fallback path is valid", True)

    # Shape/empty sanity.
    empty = np.zeros((0, 2), dtype=np.float64)
    poly = np.asarray([(0.0, 0.0), (1.0, 0.0), (0.0, 1.0)], dtype=np.float64)
    out = native_kernels.point_in_polygon_batch(empty, poly, backend="python")
    check("empty input returns empty uint8 mask", out.shape == (0,) and out.dtype == np.uint8)

    print(f"\nSummary: {FAILURES} failure(s)")
    raise SystemExit(1 if FAILURES else 0)


if __name__ == "__main__":
    main()
