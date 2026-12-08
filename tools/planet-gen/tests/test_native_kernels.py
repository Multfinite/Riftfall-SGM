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


def _moisture_inputs(ny: int = 24, nx: int = 48):
    """Deterministic small-grid inputs for moisture step-range tests."""
    lat = np.linspace(90.0 - 90.0 / ny, -90.0 + 90.0 / ny, ny, dtype=np.float64)
    lon = np.linspace(-180.0 + 180.0 / nx, 180.0 - 180.0 / nx, nx, dtype=np.float64)
    lon2, lat2 = np.meshgrid(lon, lat)
    # Smooth synthetic fields (deterministic, no RNG).
    u = (8.0 * np.sin(np.radians(lat2) * 2.0) + 2.0 * np.cos(np.radians(lon2 / 2.0))).astype(np.float64)
    v = (1.5 * np.cos(np.radians(lat2) * 3.0) * np.sin(np.radians(lon2 / 3.0))).astype(np.float64)
    t_sfc = (18.0 + 12.0 * np.cos(np.radians(lat2)) - 3.0 * (np.sin(np.radians(lon2)) ** 2)).astype(np.float64)
    height_m = (200.0 * np.sin(np.radians(lat2) * 2.0) * np.cos(np.radians(lon2)) + 500.0
                * np.maximum(0.0, np.sin(np.radians(lon2 * 1.5)) * np.cos(np.radians(lat2 * 2.0)))).astype(np.float64)
    # Simple land/water mask: water band + patch.
    is_water = (np.abs(lat2) < 20.0) | ((lon2 > 30.0) & (lon2 < 90.0) & (lat2 > 10.0) & (lat2 < 50.0))
    is_water = np.ascontiguousarray(is_water.astype(np.uint8))
    return {
        "u": np.ascontiguousarray(u),
        "v": np.ascontiguousarray(v),
        "t_sfc": np.ascontiguousarray(t_sfc),
        "height_m": np.ascontiguousarray(height_m),
        "is_water": is_water,
        "lat_deg": np.ascontiguousarray(lat, dtype=np.float64),
    }


def _moisture_init_state(inp: dict, *, pressure_pa=101325.0, gravity=9.81):
    # Match Python moisture_budget init: w = 0.5*w_sat.
    t = inp["t_sfc"]
    e_s = 611.2 * np.exp(17.625 * t / (243.04 + t))
    w_sat = 0.35 * 0.622 * e_s / gravity
    ny, nx = t.shape
    w = np.ascontiguousarray(0.5 * w_sat, dtype=np.float64)
    zeros = lambda: np.zeros((ny, nx), dtype=np.float64)
    return w, zeros(), zeros(), zeros(), zeros()


def _run_moisture(inp: dict, *, steps: int, split: int | None = None, backend: str):
    dt_seconds = 6.0 * 3600.0
    pressure_pa = 101325.0
    gravity = 9.81
    radius_m = 6371000.0
    w_max_mm = 300.0
    convergence_k = 0.1
    w, p_ls, p_conv, p_oro, evap = _moisture_init_state(inp, pressure_pa=pressure_pa, gravity=gravity)
    common = dict(
        u=inp["u"], v=inp["v"], t_sfc=inp["t_sfc"], height_m=inp["height_m"],
        is_water=inp["is_water"], lat_deg=inp["lat_deg"],
        dt_seconds=dt_seconds, pressure_pa=pressure_pa, gravity=gravity,
        radius_m=radius_m, w_max_mm=w_max_mm, convergence_k=convergence_k,
    )
    if split is None:
        native_kernels.moisture_step_range(
            w, p_ls=p_ls, p_conv=p_conv, p_oro=p_oro, evap=evap,
            step_from=0, step_to=steps, backend=backend, **common)
    else:
        native_kernels.moisture_step_range(
            w, p_ls=p_ls, p_conv=p_conv, p_oro=p_oro, evap=evap,
            step_from=0, step_to=split, backend=backend, **common)
        native_kernels.moisture_step_range(
            w, p_ls=p_ls, p_conv=p_conv, p_oro=p_oro, evap=evap,
            step_from=split, step_to=steps, backend=backend, **common)
    return {"w": w, "p_ls": p_ls, "p_conv": p_conv, "p_oro": p_oro, "evap": evap}


def _max_abs_diff(a: dict, b: dict) -> tuple[float, str]:
    worst = 0.0
    worst_name = ""
    for k in a:
        d = float(np.max(np.abs(a[k] - b[k])))
        if d > worst:
            worst = d
            worst_name = k
    return worst, worst_name


def run_moisture_case(name: str, *, backend: str, steps: int = 20, tol: float = 1e-9) -> None:
    inp = _moisture_inputs()
    got = _run_moisture(inp, steps=steps, split=None, backend=backend)
    ref = _run_moisture(inp, steps=steps, split=None, backend="python")
    diff, field = _max_abs_diff(got, ref)
    check(name, diff <= tol, f"max_abs_diff={diff:.3e} field={field} tol={tol:.1e}")


def run_moisture_tests() -> None:
    inp = _moisture_inputs()
    # Python reference self-check: split must be identical to full (same code path).
    full = _run_moisture(inp, steps=20, split=None, backend="python")
    split = _run_moisture(inp, steps=20, split=7, backend="python")
    diff, field = _max_abs_diff(full, split)
    check("moisture python: range-split identical", diff == 0.0, f"max_abs_diff={diff:.3e} field={field}")

    # Native tests (optional).
    if not native_kernels.native_available():
        print("[skip] moisture native: library not available")
        check("moisture native absent -> python path valid", True)
        return

    # Main comparison: native vs python reference (small grid, several steps).
    # Tolerance: float64 scalar reference should be very close; allow small FP drift
    # from exp/floor/libm differences across compilers/platforms.
    tol = 1e-9
    run_moisture_case("moisture native vs python (24x48, 20 steps)", backend="native", steps=20, tol=tol)
    run_moisture_case("moisture native vs python (24x48, 3 steps)", backend="native", steps=3, tol=tol)

    # Range-split on native: must match full native run (same kernel).
    full_n = _run_moisture(inp, steps=20, split=None, backend="native")
    split_n = _run_moisture(inp, steps=20, split=7, backend="native")
    diff, field = _max_abs_diff(full_n, split_n)
    check("moisture native: range-split identical", diff == 0.0, f"max_abs_diff={diff:.3e} field={field}")

    # Cross-check: split native vs full python.
    diff, field = _max_abs_diff(split_n, full)
    check("moisture native split vs python full", diff <= tol, f"max_abs_diff={diff:.3e} field={field} tol={tol:.1e}")



def _ocean_inputs(ny: int = 24, nx: int = 48):
    lat = np.linspace(90.0 - 90.0 / ny, -90.0 + 90.0 / ny, ny, dtype=np.float64)
    lon = np.linspace(-180.0 + 180.0 / nx, 180.0 - 180.0 / nx, nx, dtype=np.float64)
    lon2, lat2 = np.meshgrid(lon, lat)
    u_wind = (8.0 * np.sin(np.radians(lat2) * 2.0) + 2.0 * np.cos(np.radians(lon2 / 2.0))).astype(np.float64)
    v_wind = (1.5 * np.cos(np.radians(lat2) * 3.0) * np.sin(np.radians(lon2 / 3.0))).astype(np.float64)
    t_sfc = (18.0 + 12.0 * np.cos(np.radians(lat2)) - 3.0 * (np.sin(np.radians(lon2)) ** 2)).astype(np.float64)
    is_water = (np.abs(lat2) < 20.0) | ((lon2 > 30.0) & (lon2 < 90.0) & (lat2 > 10.0) & (lat2 < 50.0))
    is_water = np.ascontiguousarray(is_water.astype(np.uint8))
    dx_m = 2.0 * np.pi * 6371000.0 / nx
    dy_m = np.pi * 6371000.0 / ny
    return {
        "u_wind": np.ascontiguousarray(u_wind),
        "v_wind": np.ascontiguousarray(v_wind),
        "t_sfc": np.ascontiguousarray(t_sfc),
        "is_water": is_water,
        "dx_m": dx_m,
        "dy_m": dy_m,
    }


def _run_ocean(inp: dict, *, steps: int, split: int | None = None, backend: str):
    ny, nx = inp["t_sfc"].shape
    psi = np.zeros((ny, nx), dtype=np.float64)
    t_ocean = np.array(inp["t_sfc"], dtype=np.float64, copy=True)
    common = dict(
        t_sfc=inp["t_sfc"], u_wind=inp["u_wind"], v_wind=inp["v_wind"], is_water=inp["is_water"],
        dx_m=inp["dx_m"], dy_m=inp["dy_m"],
        dt_seconds=86400.0, relax_seconds=15.0 * 86400.0, diffusivity_m2s=1.0e3,
        friction_rate=1.0 / (30.0 * 86400.0), jacobi_iterations=30,
    )
    if split is None:
        native_kernels.ocean_step_range(psi, t_ocean, step_from=0, step_to=steps, backend=backend, **common)
    else:
        native_kernels.ocean_step_range(psi, t_ocean, step_from=0, step_to=split, backend=backend, **common)
        native_kernels.ocean_step_range(psi, t_ocean, step_from=split, step_to=steps, backend=backend, **common)
    return {"psi": psi, "t_ocean": t_ocean}


def run_ocean_case(name: str, *, backend: str, steps: int = 20, tol: float = 1e-8) -> None:
    inp = _ocean_inputs()
    got = _run_ocean(inp, steps=steps, split=None, backend=backend)
    ref = _run_ocean(inp, steps=steps, split=None, backend="python")
    diff, field = _max_abs_diff(got, ref)
    check(name, diff <= tol, f"max_abs_diff={diff:.3e} field={field} tol={tol:.1e}")


def run_ocean_tests() -> None:
    inp = _ocean_inputs()
    # Python reference self-check: split must be identical.
    full = _run_ocean(inp, steps=20, split=None, backend="python")
    split = _run_ocean(inp, steps=20, split=7, backend="python")
    diff, field = _max_abs_diff(full, split)
    check("ocean python: range-split identical", diff == 0.0, f"max_abs_diff={diff:.3e} field={field}")

    if not native_kernels.native_available():
        print("[skip] ocean native: library not available")
        check("ocean native absent -> python path valid", True)
        return

    tol = 1e-8
    run_ocean_case("ocean native vs python (24x48, 20 steps)", backend="native", steps=20, tol=tol)
    run_ocean_case("ocean native vs python (24x48, 3 steps)", backend="native", steps=3, tol=tol)

    # Range-split on native: must match full native run.
    full_n = _run_ocean(inp, steps=20, split=None, backend="native")
    split_n = _run_ocean(inp, steps=20, split=7, backend="native")
    diff, field = _max_abs_diff(full_n, split_n)
    check("ocean native: range-split identical", diff == 0.0, f"max_abs_diff={diff:.3e} field={field}")

    # Cross-check: split native vs full python.
    diff, field = _max_abs_diff(split_n, full)
    check("ocean native split vs python full", diff <= tol, f"max_abs_diff={diff:.3e} field={field} tol={tol:.1e}")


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

    # Moisture step-range (D4).
    run_moisture_tests()

    # Ocean step-range (D4).
    run_ocean_tests()

    print(f"\nSummary: {FAILURES} failure(s)")
    raise SystemExit(1 if FAILURES else 0)


if __name__ == "__main__":
    main()

