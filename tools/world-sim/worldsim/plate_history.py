"""Read-only importer for the minimal ``planet.plate-history/1`` resource.

Scope (W1-I1.0):
    This module is a *data adapter*.  It loads a plate-history resource,
    validates it, and samples plate snapshots at a geological time.  It never
    mutates simulation state and never simulates plate motion.  There is no
    coupling to ``worldsim.runtime`` / ``state`` / ``delta`` / ``field_export``.

Contract (own minimal contract, allowed by decisions Q10/Q2)::

    <resource>/manifest.json
    {
      "schema": "planet.plate-history/1",   # required, exact
      "id": "string",                        # optional, opaque
      "grid": "latlon",                      # optional, v1 only "latlon" (Q8)
      "time_unit": "s",                      # optional, v1 only "s" (Q3)
      "mode": "linear" | "static",           # optional default, Q7
      "frames": [                            # required, non-empty
        {"t_s": 0, "file": "frame_0000.json"},
        {"t_s": 1000000000, "file": "frame_1000.json"}
      ]
    }

    <resource>/<file>  (paths resolved relative to manifest.json)
    {
      "t_s": 0,                              # required, uint64 seconds (Q3)
      "plates": [                            # required, list (may be empty)
        {
          "id": "plate-alpha",               # required, non-empty str
          "lon": 0.0,                        # required, [-180, 180]
          "lat": -12.5,                      # required, [-90, 90]
          "boundary_type": "divergent",      # optional, opaque str
          "crust_type": "oceanic"            # optional, opaque str
        }
      ]
    }

Semantics:
    * ``mode="static"``  -> piecewise-constant: hold the last frame whose
      ``t_s <= requested t_s`` (first frame before the first snapshot).
    * ``mode="linear"``  -> piecewise-linear lon/lat between the two bracketing
      frames; longitude uses the shortest arc across the antimeridian.
      Categorical fields (``boundary_type``, ``crust_type``) are never
      interpolated -- they are carried from the lower frame.
    * A resource with exactly ONE frame is forced to ``static`` regardless of
      the requested mode (single snapshot => plates do not move).

Missing resource is not an exception: :func:`load_plate_history` returns a
:class:`LoadResult` with ``status="skipped"`` and ``skipped=True`` and a
``reason`` of ``resource_not_found``.  Malformed resources return
``status="error"`` with ``reason="validation_error"`` (the strict validators
:func:`validate_manifest` / :func:`validate_frame` raise
:class:`PlateHistoryError` instead).

TODO (Q10/Q2): add a GPlates -> ``planet.plate-history/1`` offline converter.
This module intentionally does not depend on GPlates or on any SIM layer.
"""

from __future__ import annotations

import json
import math
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping, Optional, Sequence, Tuple

__all__ = [
    "SCHEMA_ID",
    "MODES",
    "UINT64_MAX",
    "PlateHistoryError",
    "Plate",
    "Frame",
    "PlateSample",
    "LoadResult",
    "PlateHistory",
    "validate_manifest",
    "validate_frame",
    "load_plate_history",
]

SCHEMA_ID = "planet.plate-history/1"
MODES = ("linear", "static")
UINT64_MAX = 2**64 - 1

_GRID_V1 = "latlon"
_TIME_UNIT_V1 = "s"


class PlateHistoryError(ValueError):
    """Raised by strict validators when a manifest or frame is malformed."""


# --------------------------------------------------------------------------- #
# Data model (immutable, read-only)
# --------------------------------------------------------------------------- #
@dataclass(frozen=True)
class Plate:
    """One plate snapshot record in a frame (lat/lon degrees, v1 grid)."""

    id: str
    lon: float
    lat: float
    boundary_type: Optional[str] = None
    crust_type: Optional[str] = None


@dataclass(frozen=True)
class Frame:
    """One time slice of plate records."""

    t_s: int
    plates: Tuple[Plate, ...]


@dataclass(frozen=True)
class PlateSample:
    """Result of sampling the history at a geological time.

    ``source_frames`` is a pair of frame indices: ``(i, i)`` for a static
    sample, ``(i, i + 1)`` for a linear interpolation.  ``interpolated`` is
    True only for a real linear blend (bracketing, non-degenerate interval).
    """

    t_s: int
    mode: str
    plates: Tuple[Plate, ...]
    source_frames: Tuple[int, int]
    interpolated: bool


@dataclass(frozen=True)
class LoadResult:
    """Explicit outcome of :func:`load_plate_history`.

    ``status`` is one of ``"ok"``, ``"skipped"``, ``"error"``.
    ``skipped`` is True only when the resource is absent by design; callers can
    branch on it without catching exceptions.  ``history`` is non-None only
    when ``status == "ok"``.  ``reason`` is a short machine-readable code:
    ``resource_not_found``, ``validation_error``, ``io_error`` or ``None``.
    """

    status: str
    skipped: bool
    reason: Optional[str]
    path: Optional[str]
    history: Optional["PlateHistory"] = None
    error: Optional[str] = None


# --------------------------------------------------------------------------- #
# Validation
# --------------------------------------------------------------------------- #
def _is_uint64(value: Any) -> bool:
    """True for a non-bool int in [0, UINT64_MAX]."""
    return isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= UINT64_MAX


def _is_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _check_str(value: Any, where: str) -> str:
    if not isinstance(value, str) or not value:
        raise PlateHistoryError(f"{where} must be a non-empty string")
    return value


def validate_manifest(manifest: Any) -> dict:
    """Validate a parsed manifest dict and return it unchanged.

    Checks: schema id, non-empty frame list, uint64 increasing ``t_s``,
    relative non-empty frame ``file`` names, and optional v1-only ``grid``,
    ``time_unit`` and ``mode`` fields.
    """
    if not isinstance(manifest, Mapping):
        raise PlateHistoryError("manifest must be a JSON object")

    if manifest.get("schema") != SCHEMA_ID:
        raise PlateHistoryError(
            f"manifest.schema must be {SCHEMA_ID!r}, got {manifest.get('schema')!r}"
        )

    if "id" in manifest:
        _check_str(manifest["id"], "manifest.id")

    if manifest.get("grid", _GRID_V1) != _GRID_V1:
        raise PlateHistoryError(
            f"v1 supports only grid={_GRID_V1!r}, got {manifest.get('grid')!r}"
        )

    if manifest.get("time_unit", _TIME_UNIT_V1) != _TIME_UNIT_V1:
        raise PlateHistoryError(
            f"v1 supports only time_unit={_TIME_UNIT_V1!r}, got {manifest.get('time_unit')!r}"
        )

    mode = manifest.get("mode")
    if mode is not None and mode not in MODES:
        raise PlateHistoryError(f"manifest.mode must be one of {MODES}, got {mode!r}")

    frames = manifest.get("frames")
    if not isinstance(frames, Sequence) or isinstance(frames, (str, bytes)) or len(frames) == 0:
        raise PlateHistoryError("manifest.frames must be a non-empty list")
    previous: Optional[int] = None
    for i, entry in enumerate(frames):
        where = f"manifest.frames[{i}]"
        if not isinstance(entry, Mapping):
            raise PlateHistoryError(f"{where} must be an object")
        t_s = entry.get("t_s")
        if not _is_uint64(t_s):
            raise PlateHistoryError(f"{where}.t_s must be a uint64 seconds integer")
        if previous is not None and t_s <= previous:
            raise PlateHistoryError(f"{where}.t_s must be strictly increasing")
        previous = t_s
        _check_str(entry.get("file"), f"{where}.file")

    return dict(manifest)


def validate_frame(frame: Any, expected_t_s: Optional[int] = None) -> dict:
    """Validate a parsed frame dict and return it unchanged.

    Checks: uint64 ``t_s`` (optionally equal to the manifest entry), plate list,
    unique non-empty plate ids, finite lon/lat within degree ranges, and
    optional opaque categorical strings.
    """
    if not isinstance(frame, Mapping):
        raise PlateHistoryError("frame must be a JSON object")

    t_s = frame.get("t_s")
    if not _is_uint64(t_s):
        raise PlateHistoryError("frame.t_s must be a uint64 seconds integer")
    if expected_t_s is not None and t_s != expected_t_s:
        raise PlateHistoryError(f"frame.t_s={t_s} does not match manifest t_s={expected_t_s}")

    plates = frame.get("plates")
    if not isinstance(plates, list):
        raise PlateHistoryError("frame.plates must be a list")

    seen = set()
    for i, plate in enumerate(plates):
        where = f"frame.plates[{i}]"
        if not isinstance(plate, Mapping):
            raise PlateHistoryError(f"{where} must be an object")
        plate_id = _check_str(plate.get("id"), f"{where}.id")
        if plate_id in seen:
            raise PlateHistoryError(f"{where}.id duplicates plate id {plate_id!r}")
        seen.add(plate_id)

        lon = plate.get("lon")
        lat = plate.get("lat")
        if not _is_number(lon) or not -180.0 <= float(lon) <= 180.0:
            raise PlateHistoryError(f"{where}.lon must be a finite degree value in [-180, 180]")
        if not _is_number(lat) or not -90.0 <= float(lat) <= 90.0:
            raise PlateHistoryError(f"{where}.lat must be a finite degree value in [-90, 90]")

        for key in ("boundary_type", "crust_type"):
            if key in plate and plate[key] is not None:
                _check_str(plate[key], f"{where}.{key}")

    return dict(frame)


def _frame_from_dict(frame: dict) -> Frame:
    return Frame(
        t_s=int(frame["t_s"]),
        plates=tuple(
            Plate(
                id=str(p["id"]),
                lon=float(p["lon"]),
                lat=float(p["lat"]),
                boundary_type=p.get("boundary_type"),
                crust_type=p.get("crust_type"),
            )
            for p in frame["plates"]
        ),
    )


# --------------------------------------------------------------------------- #
# History + sampling
# --------------------------------------------------------------------------- #
def _shortest_lon(lon0: float, lon1: float, alpha: float) -> float:
    """Linear blend of longitudes along the shortest arc (antimeridian safe)."""
    delta = ((lon1 - lon0 + 180.0) % 360.0) - 180.0
    lon = lon0 + alpha * delta
    # Normalize into [-180, 180).
    return ((lon + 180.0) % 360.0) - 180.0


class PlateHistory:
    """Validated, immutable plate snapshots with read-only sampling."""

    def __init__(
        self,
        manifest: Mapping[str, Any],
        frames: Sequence[Frame],
        source_path: Optional[str] = None,
    ) -> None:
        self._schema = str(manifest.get("schema", SCHEMA_ID))
        self._id = manifest.get("id")
        self._default_mode = str(manifest.get("mode", "static"))
        self._source_path = source_path
        self._frames = tuple(frames)
        # Manifest-declared frame file names, read-only and used only by the
        # W2-HIST provenance summary (frameId / frameSha256).  Manually built
        # histories may omit them; sampling never consults this tuple.
        self._frame_files = tuple(
            str(entry["file"])
            for entry in manifest.get("frames", [])
            if isinstance(entry, Mapping) and "file" in entry
        )
        if not self._frames:
            raise PlateHistoryError("PlateHistory requires at least one frame")

    @property
    def schema(self) -> str:
        return self._schema

    @property
    def id(self) -> Optional[str]:
        return self._id

    @property
    def source_path(self) -> Optional[str]:
        return self._source_path

    @property
    def frames(self) -> Tuple[Frame, ...]:
        return self._frames

    @property
    def frame_count(self) -> int:
        return len(self._frames)

    @property
    def frame_files(self) -> Tuple[str, ...]:
        """Manifest frame file names, aligned with :attr:`frames` by index.

        Read-only provenance metadata; it has no effect on sampling.
        """

        return self._frame_files

    @property
    def default_mode(self) -> str:
        return self._default_mode

    @property
    def effective_mode(self) -> str:
        """Mode actually applied: a single snapshot always forces static."""
        return "static" if self.frame_count == 1 else self._default_mode

    def _resolve_mode(self, mode: Optional[str]) -> str:
        chosen = self._default_mode if mode is None else mode
        if chosen not in MODES:
            raise ValueError(f"mode must be one of {MODES}, got {chosen!r}")
        return "static" if self.frame_count == 1 else chosen

    def _bracket(self, t_s: int) -> Tuple[int, int]:
        """Return indices (i, j) with frames[i].t_s <= t_s <= frames[j].t_s."""
        if t_s <= self._frames[0].t_s:
            return 0, 0
        last = len(self._frames) - 1
        if t_s >= self._frames[last].t_s:
            return last, last
        lo, hi = 0, last
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if self._frames[mid].t_s <= t_s:
                lo = mid
            else:
                hi = mid
        return lo, hi

    def _static_index(self, t_s: int) -> int:
        """Last frame at or before t_s, or 0 if t_s precedes the first frame."""
        index = 0
        for i, frame in enumerate(self._frames):
            if frame.t_s <= t_s:
                index = i
            else:
                break
        return index

    def sample(self, t_s: int, mode: Optional[str] = None) -> PlateSample:
        """Sample plate snapshots at geological time ``t_s`` (uint64 seconds).

        Pure/read-only: the stored frames are immutable and are not changed.
        """
        if not _is_uint64(t_s):
            raise ValueError("t_s must be a uint64 seconds integer")
        applied = self._resolve_mode(mode)

        if applied == "static" or self.frame_count == 1:
            i = self._static_index(t_s)
            frame = self._frames[i]
            return PlateSample(
                t_s=t_s,
                mode="static",
                plates=frame.plates,
                source_frames=(i, i),
                interpolated=False,
            )

        i, j = self._bracket(t_s)
        lower, upper = self._frames[i], self._frames[j]
        if i == j:
            return PlateSample(
                t_s=t_s,
                mode="linear",
                plates=lower.plates,
                source_frames=(i, i),
                interpolated=False,
            )

        span = upper.t_s - lower.t_s
        alpha = (t_s - lower.t_s) / span
        upper_by_id = {plate.id: plate for plate in upper.plates}
        blended = []
        for plate in lower.plates:
            other = upper_by_id.get(plate.id)
            if other is None:
                # Plate absent in the upper frame: held unchanged (no motion).
                blended.append(plate)
                continue
            blended.append(
                Plate(
                    id=plate.id,
                    lon=_shortest_lon(plate.lon, other.lon, alpha),
                    lat=plate.lat + alpha * (other.lat - plate.lat),
                    boundary_type=plate.boundary_type,
                    crust_type=plate.crust_type,
                )
            )
        # Plates that only appear in the upper frame are carried unchanged.
        lower_ids = {plate.id for plate in lower.plates}
        blended.extend(plate for plate in upper.plates if plate.id not in lower_ids)

        return PlateSample(
            t_s=t_s,
            mode="linear",
            plates=tuple(blended),
            source_frames=(i, j),
            interpolated=True,
        )


# --------------------------------------------------------------------------- #
# Loader
# --------------------------------------------------------------------------- #
def _resolve_manifest_path(path: Path) -> Optional[Path]:
    if path.is_dir():
        candidate = path / "manifest.json"
        return candidate if candidate.is_file() else None
    if path.name == "manifest.json":
        return path if path.is_file() else None
    if path.is_file():
        return path
    return None


def load_plate_history(path: str | Path, mode: Optional[str] = None) -> LoadResult:
    """Load and validate a ``planet.plate-history/1`` resource.

    ``path`` may be the resource directory (containing ``manifest.json``) or a
    manifest file itself.  Frame files are resolved relative to the manifest.

    Absent resource -> ``status="skipped"``, ``skipped=True``,
    ``reason="resource_not_found"`` (never raises).
    Malformed resource -> ``status="error"``, ``reason="validation_error"`` or
    ``"io_error"``, with a human-readable ``error`` message.

    ``mode`` overrides the manifest default; a single frame still forces
    static.
    """
    source = Path(path)
    manifest_path = _resolve_manifest_path(source)
    if manifest_path is None:
        return LoadResult(
            status="skipped",
            skipped=True,
            reason="resource_not_found",
            path=str(source),
        )

    if mode is not None and mode not in MODES:
        return LoadResult(
            status="error",
            skipped=False,
            reason="validation_error",
            path=str(source),
            error=f"mode must be one of {MODES}, got {mode!r}",
        )

    try:
        raw_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest = validate_manifest(raw_manifest)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        return LoadResult(
            status="error",
            skipped=False,
            reason="io_error",
            path=str(source),
            error=f"cannot read manifest: {exc}",
        )
    except PlateHistoryError as exc:
        return LoadResult(
            status="error",
            skipped=False,
            reason="validation_error",
            path=str(source),
            error=str(exc),
        )

    base = manifest_path.parent
    frames: list[Frame] = []
    for i, entry in enumerate(manifest["frames"]):
        frame_path = Path(entry["file"])
        if not frame_path.is_absolute():
            frame_path = base / frame_path
        try:
            raw_frame = json.loads(frame_path.read_text(encoding="utf-8"))
            frame = validate_frame(raw_frame, expected_t_s=entry["t_s"])
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
            return LoadResult(
                status="error",
                skipped=False,
                reason="io_error",
                path=str(source),
                error=f"cannot read manifest.frames[{i}] file {entry['file']!r}: {exc}",
            )
        except PlateHistoryError as exc:
            return LoadResult(
                status="error",
                skipped=False,
                reason="validation_error",
                path=str(source),
                error=f"manifest.frames[{i}] file {entry['file']!r}: {exc}",
            )
        frames.append(_frame_from_dict(frame))

    if mode is not None:
        manifest = dict(manifest, mode=mode)

    return LoadResult(
        status="ok",
        skipped=False,
        reason=None,
        path=str(source),
        history=PlateHistory(manifest, frames, source_path=str(manifest_path)),
    )
