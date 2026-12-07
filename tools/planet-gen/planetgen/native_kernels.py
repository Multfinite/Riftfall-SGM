"""ctypes-обёртка над нативными ядрами planet-gen (D4).

Загрузка shared library (dll/so/dylib) по платформе; при отсутствии библиотеки
или несовпадении ABI используется чистый Python fallback (нулевой климат-риск).

Первый порт: point_in_polygon_batch (эквивалент planetgen.torus.point_in_polygon).
"""

from __future__ import annotations

import ctypes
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

    names = _library_names()
    for name in names:
        candidates.append(native_dir / name)
        candidates.append(native_dir / "build" / name)
        candidates.append(native_dir / "build" / "Release" / name)
        candidates.append(native_dir / "build" / "Debug" / name)
        candidates.append(native_dir / "build" / "lib" / name)
        candidates.append(native_dir / "build" / "bin" / name)
        candidates.append(pkg_dir / name)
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


_LIB: ctypes.CDLL | None | False = False


def get_lib() -> ctypes.CDLL | None:
    """Возвращает загруженную библиотеку или None (fallback)."""
    global _LIB
    if _LIB is False:
        _LIB = _load_library()
    return _LIB


def native_available() -> bool:
    return get_lib() is not None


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
