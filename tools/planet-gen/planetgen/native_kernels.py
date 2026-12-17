"""ctypes-обёртка над нативными ядрами planet-gen (D4).

Загрузка shared library (dll/so/dylib) по платформе; при отсутствии библиотеки
или несовпадении ABI используется чистый Python fallback (нулевой климат-риск).

Первый порт: point_in_polygon_batch (эквивалент planetgen.torus.point_in_polygon).
"""

from __future__ import annotations

import ctypes
import math
import os
import sys
from pathlib import Path
from typing import Iterable, Sequence

import numpy as np

from . import torus

PG_ABI_VERSION = 1
PG_OK = 0
PG_ERR_BAD_ARGUMENT = 1
PG_ERR_NOT_IMPLEMENTED = 2
PG_ERR_INTERNAL = 3

_STATUS_NAMES = {
    PG_OK: "PG_OK",
    PG_ERR_BAD_ARGUMENT: "PG_ERR_BAD_ARGUMENT",
    PG_ERR_NOT_IMPLEMENTED: "PG_ERR_NOT_IMPLEMENTED",
    PG_ERR_INTERNAL: "PG_ERR_INTERNAL",
}


class NativeKernelError(RuntimeError):
    """Ошибка нативного ядра (non-zero status)."""


def _library_names() -> list[str]:
    if sys.platform.startswith("win"):
        return ["planetgen_kernels.dll"]
    if sys.platform == "darwin":
        return ["libplanetgen_kernels.dylib", "planetgen_kernels.dylib"]
    return ["libplanetgen_kernels.so", "planetgen_kernels.so"]


def _candidate_paths() -> list[Path]:
    candidates: list[Path] = []
    env = os.environ.get("PLANETGEN_KERNELS_LIB")
    if env:
        candidates.append(Path(env))

    here = Path(__file__).resolve()
    pkg_dir = here.parent            # tools/planet-gen/planetgen
    planetgen_dir = pkg_dir.parent   # tools/planet-gen
    native_dir = planetgen_dir / "native"
    repo_root = planetgen_dir.parent.parent  # repo root (contains tools/)

    names = _library_names()
    for name in names:
        # Stable in-repo location (preferred for local builds).
        candidates.append(native_dir / "bin" / name)
        # Legacy / build-tree locations.
        candidates.append(native_dir / name)
        candidates.append(native_dir / "build" / name)
        candidates.append(native_dir / "build" / "Release" / name)
        candidates.append(native_dir / "build" / "Debug" / name)
        candidates.append(native_dir / "build" / "lib" / name)
        candidates.append(native_dir / "build" / "bin" / name)
        # Next to the package and repo-relative fallback.
        candidates.append(pkg_dir / name)
        candidates.append(repo_root / "tools" / "planet-gen" / "native" / "bin" / name)
        candidates.append(Path.cwd() / name)

    # Unique, preserve order.
    seen: set[str] = set()
    out: list[Path] = []
    for path in candidates:
        key = str(path)
        if key not in seen:
            seen.add(key)
            out.append(path)
    return out


def _load_library() -> ctypes.CDLL | None:
    for path in _candidate_paths():
        if not path.is_file():
            continue
        try:
            lib = ctypes.CDLL(str(path))
        except OSError:
            continue
        if not hasattr(lib, "pg_abi_version"):
            continue
        try:
            lib.pg_abi_version.argtypes = []
            lib.pg_abi_version.restype = ctypes.c_int32
            version = int(lib.pg_abi_version())
        except Exception:
            continue
        if version != PG_ABI_VERSION:
            continue
        _configure_signatures(lib)
        return lib
    return None


def _configure_signatures(lib: ctypes.CDLL) -> None:
    lib.pg_point_in_polygon_batch.argtypes = [
        ctypes.POINTER(ctypes.c_double),
        ctypes.c_int32,
        ctypes.POINTER(ctypes.c_double),
        ctypes.c_int32,
        ctypes.POINTER(ctypes.c_uint8),
    ]
    lib.pg_point_in_polygon_batch.restype = ctypes.c_int32

    # moisture step range (CPU scalar reference)
    if hasattr(lib, "pg_moisture_step_range"):
        lib.pg_moisture_step_range.argtypes = [
            ctypes.POINTER(ctypes.c_double),   # w (in/out)
            ctypes.POINTER(ctypes.c_double),   # u
            ctypes.POINTER(ctypes.c_double),   # v
            ctypes.POINTER(ctypes.c_double),   # t_sfc
            ctypes.POINTER(ctypes.c_double),   # height_m
            ctypes.POINTER(ctypes.c_uint8),    # is_water
            ctypes.POINTER(ctypes.c_double),   # lat_deg
            ctypes.c_int32,                    # ny
            ctypes.c_int32,                    # nx
            ctypes.c_double,                   # dt_seconds
            ctypes.c_double,                   # pressure_pa
            ctypes.c_double,                   # gravity
            ctypes.c_double,                   # radius_m
            ctypes.c_double,                   # w_max_mm
            ctypes.c_double,                   # convergence_k
            ctypes.c_int32,                    # step_from
            ctypes.c_int32,                    # step_to
            ctypes.POINTER(ctypes.c_double),   # p_ls (in/out)
            ctypes.POINTER(ctypes.c_double),   # p_conv (in/out)
            ctypes.POINTER(ctypes.c_double),   # p_oro (in/out)
            ctypes.POINTER(ctypes.c_double),   # evap (in/out)
        ]
        lib.pg_moisture_step_range.restype = ctypes.c_int32

    # ocean step range (CPU scalar reference)
    if hasattr(lib, "pg_ocean_step_range"):
        lib.pg_ocean_step_range.argtypes = [
            ctypes.POINTER(ctypes.c_double),   # psi (in/out)
            ctypes.POINTER(ctypes.c_double),   # t_ocean (in/out)
            ctypes.POINTER(ctypes.c_double),   # t_sfc
            ctypes.POINTER(ctypes.c_double),   # u_wind
            ctypes.POINTER(ctypes.c_double),   # v_wind
            ctypes.POINTER(ctypes.c_uint8),    # is_water
            ctypes.c_int32,                    # ny
            ctypes.c_int32,                    # nx
            ctypes.c_double,                   # dx_m
            ctypes.c_double,                   # dy_m
            ctypes.c_double,                   # dt_seconds
            ctypes.c_double,                   # relax_seconds
            ctypes.c_double,                   # diffusivity_m2s
            ctypes.c_double,                   # friction_rate
            ctypes.c_int32,                    # jacobi_iterations
            ctypes.c_int32,                    # step_from
            ctypes.c_int32,                    # step_to
        ]
        lib.pg_ocean_step_range.restype = ctypes.c_int32


_LIB: ctypes.CDLL | None | False = False


def get_lib() -> ctypes.CDLL | None:
    """Возвращает загруженную библиотеку или None (fallback)."""
    global _LIB
    if _LIB is False:
        _LIB = _load_library()
    return _LIB


def native_available() -> bool:
    return get_lib() is not None


def set_num_threads(n: int) -> bool:
    """Set native/OpenMP thread count. Returns True if applied."""
    if n is None or int(n) <= 0:
        return False
    os.environ["OMP_NUM_THREADS"] = str(int(n))
    lib = get_lib()
    if lib is None:
        return False
    fn = getattr(lib, "pg_set_num_threads", None)
    if fn is None:
        return False
    try:
        fn.argtypes = [ctypes.c_int]
        fn.restype = None
        fn(int(n))
        return True
    except Exception:
        return False


def _status_name(code: int) -> str:
    return _STATUS_NAMES.get(int(code), f"PG_ERR_{int(code)}")


def _as_points_xy(points: Sequence[Sequence[float]] | np.ndarray) -> np.ndarray:
    arr = np.ascontiguousarray(points, dtype=np.float64)
    if arr.ndim != 2 or arr.shape[1] != 2:
        raise ValueError(f"points must have shape (N, 2), got {arr.shape}")
    return arr


def _as_poly_xy(poly: Sequence[Sequence[float]] | np.ndarray) -> np.ndarray:
    arr = np.ascontiguousarray(poly, dtype=np.float64)
    if arr.ndim != 2 or arr.shape[1] != 2:
        raise ValueError(f"poly must have shape (M, 2), got {arr.shape}")
    return arr


def point_in_polygon_batch_py(points: Sequence[Sequence[float]] | np.ndarray,
                              poly: Sequence[Sequence[float]] | np.ndarray) -> np.ndarray:
    """Чистый Python fallback: батч над planetgen.torus.point_in_polygon."""
    pts = _as_points_xy(points)
    pl = _as_poly_xy(poly)
    poly_tuples: list[tuple[float, float]] = [(float(x), float(y)) for x, y in pl]
    out = np.zeros((pts.shape[0],), dtype=np.uint8)
    for i, (px, py) in enumerate(pts):
        out[i] = 1 if torus.point_in_polygon(float(px), float(py), poly_tuples) else 0
    return out


def point_in_polygon_batch(points: Sequence[Sequence[float]] | np.ndarray,
                           poly: Sequence[Sequence[float]] | np.ndarray,
                           *,
                           backend: str = "auto") -> np.ndarray:
    """Batch point-in-polygon.

    backend: "auto" | "native" | "python".
    Возвращает np.ndarray uint8 формы (N,), 1=inside, 0=outside.
    """
    if backend not in {"auto", "native", "python"}:
        raise ValueError(f"unknown backend: {backend!r}")

    pts = _as_points_xy(points)
    pl = _as_poly_xy(poly)

    lib = get_lib() if backend in {"auto", "native"} else None
    if backend == "native" and lib is None:
        raise NativeKernelError("native backend requested but planetgen_kernels library is not available")

    if lib is None:
        return point_in_polygon_batch_py(pts, pl)

    out = np.zeros((pts.shape[0],), dtype=np.uint8)
    if pts.shape[0] == 0:
        return out

    rc = lib.pg_point_in_polygon_batch(
        pts.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        ctypes.c_int32(pts.shape[0]),
        pl.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        ctypes.c_int32(pl.shape[0]),
        out.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
    )
    if int(rc) != PG_OK:
        raise NativeKernelError(f"pg_point_in_polygon_batch failed: {_status_name(int(rc))} ({int(rc)})")
    return out



# --- Moisture step range (D4) ------------------------------------------------

_MOISTURE_W_SAT_SCALE = 0.35 * 0.622
_MOISTURE_MAGNUS_A = 611.2
_MOISTURE_MAGNUS_B = 17.625
_MOISTURE_MAGNUS_C = 243.04
_MOISTURE_TAU_CLOUD_S = 6.0e3
_MOISTURE_TAU_CONV_S = 6.0 * 3600.0
_MOISTURE_W_CRIT_FRACTION = 0.8
_MOISTURE_EVAP_TIMESCALE_S = 12.0 * 3600.0
_MOISTURE_ORO_COLUMN_M = 1.0 / 100.0
_MOISTURE_SHADOW_LAND_M = 300.0e3
_MOISTURE_SHADOW_OCEAN_M = 1500.0e3
_MOISTURE_RHO_AIR = 1.2
_MOISTURE_MASS_TINY = 1.0e-12


def _as_2d_f64(name: str, arr, ny: int, nx: int) -> np.ndarray:
    a = np.ascontiguousarray(arr, dtype=np.float64)
    if a.shape != (ny, nx):
        raise ValueError(f"{name}: shape {a.shape} != ({ny}, {nx})")
    return a


def moisture_step_range_py(
    w: np.ndarray,
    u: np.ndarray,
    v: np.ndarray,
    t_sfc: np.ndarray,
    height_m: np.ndarray,
    is_water: np.ndarray,
    lat_deg: np.ndarray,
    *,
    dt_seconds: float,
    pressure_pa: float,
    gravity: float,
    radius_m: float,
    w_max_mm: float,
    convergence_k: float,
    step_from: int,
    step_to: int,
    p_ls: np.ndarray,
    p_conv: np.ndarray,
    p_oro: np.ndarray,
    evap: np.ndarray,
) -> None:
    """Python reference for pg_moisture_step_range (same semantics as C kernel).

    Mutates w, p_ls, p_conv, p_oro, evap in place. Contract: caller initializes
    w (usually 0.5*w_sat) and accumulators (zeros) before the first range.
    """
    from .climate.wind import derivatives, divergence

    ny, nx = int(w.shape[0]), int(w.shape[1])
    dx_m = 2.0 * math.pi * radius_m / nx
    dy_m = math.pi * radius_m / ny
    area = np.broadcast_to(np.cos(np.radians(lat_deg))[:, None], (ny, nx))

    # V06/M4: guard Magnus overflow at very low T (same as moisture.saturation_vapor_pressure).
    t_safe = np.where(t_sfc < -240.0, -240.0, t_sfc)
    denom_t = _MOISTURE_MAGNUS_C + t_safe
    denom_t = np.where(denom_t <= 0.0, 1.0, denom_t)
    e_s = _MOISTURE_MAGNUS_A * np.exp(_MOISTURE_MAGNUS_B * t_safe / denom_t)
    e_s = np.where(t_sfc < -240.0, 0.0, e_s)
    denom = pressure_pa - 0.378 * e_s
    if float(np.min(denom)) <= 0.0:
        raise ValueError("e_s >= p/0.378: invalid atmosphere/temperature")
    q_sat = 0.622 * e_s / denom
    w_sat = _MOISTURE_W_SAT_SCALE * e_s / gravity

    dh_dx, dh_dy = derivatives(np.asarray(height_m, dtype=float), dx_m, dy_m)
    up_slope = np.maximum(0.0, u * dh_dx + v * dh_dy)
    oro_rate = _MOISTURE_RHO_AIR * q_sat * _MOISTURE_ORO_COLUMN_M * up_slope

    speed = np.hypot(u, v)
    land_f = np.exp(-speed * dt_seconds / _MOISTURE_SHADOW_LAND_M)
    ocean_f = np.exp(-speed * dt_seconds / _MOISTURE_SHADOW_OCEAN_M)

    rows = np.arange(ny, dtype=np.int64)[:, None]
    cols = np.arange(nx, dtype=np.int64)[None, :]
    dj = -v * dt_seconds / dy_m
    di = u * dt_seconds / dx_m
    sj = rows - dj
    si = cols - di
    j0 = np.floor(sj).astype(np.int64)
    i0 = np.floor(si).astype(np.int64)
    aj = sj - j0
    ai = si - i0
    j0m = j0 % ny
    j1m = (j0 + 1) % ny
    i0m = i0 % nx
    i1m = (i0 + 1) % nx
    w00 = (1.0 - aj) * (1.0 - ai)
    w10 = aj * (1.0 - ai)
    w01 = (1.0 - aj) * ai
    w11 = aj * ai

    for _step in range(int(step_from), int(step_to)):
        f = w
        w_dep = (w00 * f[j0m, i0m] + w10 * f[j1m, i0m] +
                 w01 * f[j0m, i1m] + w11 * f[j1m, i1m])
        w_adv = np.where(is_water, w_sat + (w_dep - w_sat) * ocean_f, w_dep * land_f)
        w_adv = np.clip(w_adv, 0.0, w_max_mm)
        mass_in = float((w * area).sum())
        mass_out = float((w_adv * area).sum())
        if mass_out > _MOISTURE_MASS_TINY:
            w_adv = w_adv * (mass_in / mass_out)

        p_ls_step = np.maximum(0.0, w - w_sat) / _MOISTURE_TAU_CLOUD_S
        w_crit = _MOISTURE_W_CRIT_FRACTION * w_sat
        p_conv_th = np.maximum(0.0, w - w_crit) / _MOISTURE_TAU_CONV_S
        conv = np.maximum(0.0, -divergence(w * u, w * v, dx_m, dy_m))
        p_conv_step = p_conv_th + convergence_k * conv
        e_rate = np.where(is_water, np.maximum(0.0, w_sat - w) / _MOISTURE_EVAP_TIMESCALE_S, 0.0)

        w[:] = w_adv + dt_seconds * (e_rate - p_ls_step - p_conv_step - oro_rate)
        p_ls[:] = p_ls + dt_seconds * p_ls_step
        p_conv[:] = p_conv + dt_seconds * p_conv_step
        p_oro[:] = p_oro + dt_seconds * oro_rate
        evap[:] = evap + dt_seconds * e_rate


def moisture_step_range(
    w: np.ndarray,
    u: np.ndarray,
    v: np.ndarray,
    t_sfc: np.ndarray,
    height_m: np.ndarray,
    is_water: np.ndarray,
    lat_deg: np.ndarray,
    *,
    dt_seconds: float,
    pressure_pa: float,
    gravity: float,
    radius_m: float,
    w_max_mm: float,
    convergence_k: float,
    step_from: int,
    step_to: int,
    p_ls: np.ndarray,
    p_conv: np.ndarray,
    p_oro: np.ndarray,
    evap: np.ndarray,
    backend: str = "auto",
) -> None:
    """Run moisture step range [step_from, step_to) (0-based), mutating buffers.

    backend: "auto" | "native" | "python".
    Contract: caller initializes w (usually 0.5*w_sat) and accumulators (zeros)
    before the first range. Final global evap rebalance / annualization / rh stays in Python.
    """
    if backend not in {"auto", "native", "python"}:
        raise ValueError(f"unknown backend: {backend!r}")

    w0 = np.asarray(w)
    p_ls0 = np.asarray(p_ls)
    p_conv0 = np.asarray(p_conv)
    p_oro0 = np.asarray(p_oro)
    evap0 = np.asarray(evap)
    ny, nx = int(w0.shape[0]), int(w0.shape[1])
    w = _as_2d_f64("w", w0, ny, nx)
    u = _as_2d_f64("u", u, ny, nx)
    v = _as_2d_f64("v", v, ny, nx)
    t_sfc = _as_2d_f64("t_sfc", t_sfc, ny, nx)
    height_m = _as_2d_f64("height_m", height_m, ny, nx)
    is_water_arr = np.ascontiguousarray(is_water, dtype=np.uint8)
    if is_water_arr.shape != (ny, nx):
        raise ValueError(f"is_water: shape {is_water_arr.shape} != ({ny}, {nx})")
    lat_deg = np.ascontiguousarray(lat_deg, dtype=np.float64)
    if lat_deg.shape != (ny,):
        raise ValueError(f"lat_deg: shape {lat_deg.shape} != ({ny},)")
    p_ls = _as_2d_f64("p_ls", p_ls0, ny, nx)
    p_conv = _as_2d_f64("p_conv", p_conv0, ny, nx)
    p_oro = _as_2d_f64("p_oro", p_oro0, ny, nx)
    evap = _as_2d_f64("evap", evap0, ny, nx)

    def _copy_back():
        if w0 is not w:
            w0[...] = w
        if p_ls0 is not p_ls:
            p_ls0[...] = p_ls
        if p_conv0 is not p_conv:
            p_conv0[...] = p_conv
        if p_oro0 is not p_oro:
            p_oro0[...] = p_oro
        if evap0 is not evap:
            evap0[...] = evap

    lib = get_lib() if backend in {"auto", "native"} else None
    if backend == "native" and lib is None:
        raise NativeKernelError("native backend requested but planetgen_kernels library is not available")
    if lib is not None and not hasattr(lib, "pg_moisture_step_range"):
        if backend == "native":
            raise NativeKernelError("native library has no pg_moisture_step_range symbol")
        lib = None

    if lib is None:
        moisture_step_range_py(
            w, u, v, t_sfc, height_m, is_water_arr, lat_deg,
            dt_seconds=dt_seconds, pressure_pa=pressure_pa, gravity=gravity,
            radius_m=radius_m, w_max_mm=w_max_mm, convergence_k=convergence_k,
            step_from=step_from, step_to=step_to,
            p_ls=p_ls, p_conv=p_conv, p_oro=p_oro, evap=evap,
        )
        _copy_back()
        return

    rc = lib.pg_moisture_step_range(
        w.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        u.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        v.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        t_sfc.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        height_m.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        is_water_arr.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
        lat_deg.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        ctypes.c_int32(ny),
        ctypes.c_int32(nx),
        ctypes.c_double(dt_seconds),
        ctypes.c_double(pressure_pa),
        ctypes.c_double(gravity),
        ctypes.c_double(radius_m),
        ctypes.c_double(w_max_mm),
        ctypes.c_double(convergence_k),
        ctypes.c_int32(step_from),
        ctypes.c_int32(step_to),
        p_ls.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        p_conv.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        p_oro.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        evap.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
    )
    if int(rc) == PG_ERR_NOT_IMPLEMENTED and backend == "auto":
        moisture_step_range_py(
            w, u, v, t_sfc, height_m, is_water_arr, lat_deg,
            dt_seconds=dt_seconds, pressure_pa=pressure_pa, gravity=gravity,
            radius_m=radius_m, w_max_mm=w_max_mm, convergence_k=convergence_k,
            step_from=step_from, step_to=step_to,
            p_ls=p_ls, p_conv=p_conv, p_oro=p_oro, evap=evap,
        )
        _copy_back()
        return
    if int(rc) != PG_OK:
        raise NativeKernelError(f"pg_moisture_step_range failed: {_status_name(int(rc))} ({int(rc)})")
    _copy_back()


# --- Ocean step range (D4) ---------------------------------------------------

_OCEAN_RHO_AIR = 1.2
_OCEAN_DRAG_COEFF = 1.3e-3
_OCEAN_RHO_WATER = 1025.0
_OCEAN_MIXED_LAYER_M = 100.0
_OCEAN_THERMAL_EXPANSION_K = 2.0e-4
_OCEAN_HALINE_CONTRACTION_PPT = 7.6e-4
_OCEAN_SALINITY_REF_PPT = 35.0
_OCEAN_TEMP_REF_C = 0.0
_OCEAN_K_TH_DEFAULT = 2.0e4


def ocean_step_range_py(
    psi: np.ndarray,
    t_ocean: np.ndarray,
    t_sfc: np.ndarray,
    u_wind: np.ndarray,
    v_wind: np.ndarray,
    is_water: np.ndarray,
    *,
    dx_m: float,
    dy_m: float,
    dt_seconds: float,
    relax_seconds: float,
    diffusivity_m2s: float,
    friction_rate: float,
    jacobi_iterations: int,
    step_from: int,
    step_to: int,
) -> None:
    """Python reference for pg_ocean_step_range (same semantics as C kernel).

    Mutates psi and t_ocean in place.
    Contract: caller initializes t_ocean before first range (usually t_sfc.copy()).
    psi is recomputed deterministically from wind stress each call.
    """
    from .climate.ocean import (
        wind_stress,
        stress_vorticity,
        streamfunction,
        thermohaline_current,
        salinity_from_forcing,
    )
    from .climate.wind import derivatives

    water = np.asarray(is_water, dtype=bool)
    t_s = np.asarray(t_sfc, dtype=np.float64)

    # Steps 1-2: wind stress + vorticity.
    tau_x, tau_y = wind_stress(u_wind, v_wind)
    zeta_tau = stress_vorticity(tau_x, tau_y, dx_m, dy_m, water)

    # Steps 3-4: streamfunction + currents.
    psi_out = streamfunction(zeta_tau, dx_m, dy_m, water,
                             friction_rate=friction_rate,
                             jacobi_iterations=jacobi_iterations)
    _, dpsi_dy = derivatives(psi_out, dx_m, dy_m)
    dpsi_dx, _ = derivatives(psi_out, dx_m, dy_m)
    u_cur = -dpsi_dy
    v_cur = dpsi_dx

    # Step 5: thermohaline (defaults: S=S0, e_minus_p=0).
    salinity = salinity_from_forcing(_OCEAN_SALINITY_REF_PPT, 0.0)
    u_th, v_th = thermohaline_current(t_s, salinity, dx_m, dy_m, _OCEAN_K_TH_DEFAULT)
    u_total = np.where(water, u_cur + u_th, 0.0)
    v_total = np.where(water, v_cur + v_th, 0.0)

    # Step 6: advect temperature over [step_from, step_to).
    t = np.asarray(t_ocean, dtype=np.float64).copy()
    ny, nx = t.shape
    dt = float(dt_seconds)
    relax_w = dt / float(relax_seconds)
    diff_w = dt * float(diffusivity_m2s)
    rows = np.arange(ny)[:, None]
    cols = np.arange(nx)[None, :]
    dj = -v_total * dt / dy_m
    di = u_total * dt / dx_m
    sj = rows - dj
    si = cols - di
    j0 = np.floor(sj).astype(np.int64)
    i0 = np.floor(si).astype(np.int64)
    aj = sj - j0
    ai = si - i0
    j0m = j0 % ny
    j1m = (j0 + 1) % ny
    i0m = i0 % nx
    i1m = (i0 + 1) % nx
    w00 = (1.0 - aj) * (1.0 - ai)
    w10 = aj * (1.0 - ai)
    w01 = (1.0 - aj) * ai
    w11 = aj * ai
    for _step in range(int(step_from), int(step_to)):
        f = t
        t_dep = (w00 * f[j0m, i0m] + w10 * f[j1m, i0m] +
                 w01 * f[j0m, i1m] + w11 * f[j1m, i1m])
        # Periodic Laplacian (same as ocean.py).
        lap = np.empty_like(t_dep)
        lap[:, 1:-1] = (t_dep[:, 2:] - 2.0 * t_dep[:, 1:-1] + t_dep[:, :-2]) / dx_m ** 2
        lap[:, 0] = (t_dep[:, 1] - 2.0 * t_dep[:, 0] + t_dep[:, -1]) / dx_m ** 2
        lap[:, -1] = (t_dep[:, 0] - 2.0 * t_dep[:, -1] + t_dep[:, -2]) / dx_m ** 2
        lap[1:-1, :] += (t_dep[2:, :] - 2.0 * t_dep[1:-1, :] + t_dep[:-2, :]) / dy_m ** 2
        lap[0, :] += (t_dep[1, :] - 2.0 * t_dep[0, :] + t_dep[-1, :]) / dy_m ** 2
        lap[-1, :] += (t_dep[0, :] - 2.0 * t_dep[-1, :] + t_dep[-2, :]) / dy_m ** 2
        t = (t_dep + diff_w * lap + relax_w * t_s) / (1.0 + relax_w)

    psi[:] = np.asarray(psi_out, dtype=np.float64)
    t_ocean[:] = t


def ocean_step_range(
    psi: np.ndarray,
    t_ocean: np.ndarray,
    t_sfc: np.ndarray,
    u_wind: np.ndarray,
    v_wind: np.ndarray,
    is_water: np.ndarray,
    *,
    dx_m: float,
    dy_m: float,
    dt_seconds: float,
    relax_seconds: float,
    diffusivity_m2s: float,
    friction_rate: float,
    jacobi_iterations: int,
    step_from: int,
    step_to: int,
    backend: str = "auto",
) -> None:
    """Run ocean step range [step_from, step_to) (0-based), mutating psi and t_ocean.

    backend: "auto" | "native" | "python".
    Contract: caller initializes t_ocean before first range (usually t_sfc.copy()).
    psi is recomputed deterministically from wind stress each call.
    """
    if backend not in {"auto", "native", "python"}:
        raise ValueError(f"unknown backend: {backend!r}")

    psi0 = np.asarray(psi)
    t0 = np.asarray(t_ocean)
    ny, nx = int(t0.shape[0]), int(t0.shape[1])
    psi = _as_2d_f64("psi", psi0, ny, nx)
    t_ocean = _as_2d_f64("t_ocean", t0, ny, nx)
    t_sfc = _as_2d_f64("t_sfc", t_sfc, ny, nx)
    u_wind = _as_2d_f64("u_wind", u_wind, ny, nx)
    v_wind = _as_2d_f64("v_wind", v_wind, ny, nx)
    is_water_arr = np.ascontiguousarray(is_water, dtype=np.uint8)
    if is_water_arr.shape != (ny, nx):
        raise ValueError(f"is_water: shape {is_water_arr.shape} != ({ny}, {nx})")

    def _copy_back():
        if psi0 is not psi:
            psi0[...] = psi
        if t0 is not t_ocean:
            t0[...] = t_ocean

    lib = get_lib() if backend in {"auto", "native"} else None
    if backend == "native" and lib is None:
        raise NativeKernelError("native backend requested but planetgen_kernels library is not available")
    if lib is not None and not hasattr(lib, "pg_ocean_step_range"):
        if backend == "native":
            raise NativeKernelError("native library has no pg_ocean_step_range symbol")
        lib = None

    if lib is None:
        ocean_step_range_py(
            psi, t_ocean, t_sfc, u_wind, v_wind, is_water_arr,
            dx_m=dx_m, dy_m=dy_m, dt_seconds=dt_seconds, relax_seconds=relax_seconds,
            diffusivity_m2s=diffusivity_m2s, friction_rate=friction_rate,
            jacobi_iterations=jacobi_iterations, step_from=step_from, step_to=step_to,
        )
        _copy_back()
        return

    rc = lib.pg_ocean_step_range(
        psi.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        t_ocean.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        t_sfc.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        u_wind.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        v_wind.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
        is_water_arr.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
        ctypes.c_int32(ny),
        ctypes.c_int32(nx),
        ctypes.c_double(dx_m),
        ctypes.c_double(dy_m),
        ctypes.c_double(dt_seconds),
        ctypes.c_double(relax_seconds),
        ctypes.c_double(diffusivity_m2s),
        ctypes.c_double(friction_rate),
        ctypes.c_int32(jacobi_iterations),
        ctypes.c_int32(step_from),
        ctypes.c_int32(step_to),
    )
    if int(rc) == PG_ERR_NOT_IMPLEMENTED and backend == "auto":
        ocean_step_range_py(
            psi, t_ocean, t_sfc, u_wind, v_wind, is_water_arr,
            dx_m=dx_m, dy_m=dy_m, dt_seconds=dt_seconds, relax_seconds=relax_seconds,
            diffusivity_m2s=diffusivity_m2s, friction_rate=friction_rate,
            jacobi_iterations=jacobi_iterations, step_from=step_from, step_to=step_to,
        )
        _copy_back()
        return
    if int(rc) != PG_OK:
        raise NativeKernelError(f"pg_ocean_step_range failed: {_status_name(int(rc))} ({int(rc)})")
    _copy_back()

