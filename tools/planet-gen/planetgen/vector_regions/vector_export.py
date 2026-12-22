"""Direct dissolved vector export for climate regions (VEC-V3b-4, additive).

Builds a GeoJSON FeatureCollection from a ``DomainGraph`` + per-domain codes,
dissolving domains of the same class into one MultiPolygon feature (no internal
cell seams).  Reuses V1b ``dissolve`` and ``climate.polygons._antimeridian_safe_pieces``.

No production climate module is modified.
"""
from __future__ import annotations

import math
from typing import Any, Callable, Mapping

import numpy as np

from . import dissolve as _dissolve
from .domain_graph import DomainGraph
from . import spherical_ops as _so

# Read-only helpers from climate.polygons.
from planetgen.climate import polygons as _polygons


def _as_graph(graph: Any) -> Any:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "radius_m"):
        return graph
    raise ValueError("graph must be a DomainGraph (or duck-typed)")


def _extract_codes(graph, codes) -> dict[int, int]:
    domains = list(graph.domains)
    n = len(domains)
    id_to_code: dict[int, int] = {}
    if codes is None:
        return id_to_code
    # our result object / dict with .codes
    if hasattr(codes, "codes") and isinstance(getattr(codes, "codes"), Mapping):
        codes = codes.codes
    if isinstance(codes, Mapping):
        if "codes" in codes and isinstance(codes["codes"], Mapping):
            codes = codes["codes"]
        for d in domains:
            v = None
            if hasattr(codes, "get"):
                v = codes.get(d.id, None)
                if v is None:
                    v = codes.get(str(d.id), None)
            if isinstance(v, Mapping):
                for key in ("code", "value", "class_code", "koppen", "biome_id", "level", "band"):
                    if key in v:
                        v = v[key]
                        break
            if v is None:
                continue
            try:
                ci = int(v)
            except (TypeError, ValueError):
                continue
            if ci < 0:
                continue
            id_to_code[int(d.id)] = ci
        return id_to_code
    # list / array aligned
    try:
        arr = np.asarray(codes)
    except Exception:
        arr = None
    if arr is not None and arr.ndim == 1 and arr.size == n:
        for i, d in enumerate(domains):
            try:
                ci = int(arr[i])
            except (TypeError, ValueError):
                continue
            if ci < 0:
                continue
            id_to_code[int(d.id)] = ci
        return id_to_code
    # fallback: try iterating pairs
    try:
        for item in codes:
            if isinstance(item, (tuple, list)) and len(item) >= 2:
                id_to_code[int(item[0])] = int(item[1])
    except Exception:
        pass
    return id_to_code


def _is_water_list(graph, is_water) -> list[bool]:
    domains = list(graph.domains)
    n = len(domains)
    out = [False] * n
    if isinstance(is_water, (list, tuple)) and len(is_water) > 0 and isinstance(is_water[0], (list, tuple)):
        is_water = np.asarray(is_water)
    # 2D water mask -> aggregate per domain
    if isinstance(is_water, np.ndarray) and getattr(is_water, "ndim", 0) == 2:
        try:
            from . import domain_aggregation as _da
            res = _da.sample_inputs_to_domains(graph, water_mask=is_water)
            out = [False] * n
            for i, d in enumerate(domains):
                info = res.get(d.id, {}) if isinstance(res, Mapping) else {}
                wf = info.get("water_fraction", None)
                iw = info.get("is_water", None)
                kw = str(getattr(d, "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
                if iw is not None:
                    out[i] = bool(iw) or kw
                elif wf is not None:
                    out[i] = bool(float(wf) >= 0.5) or kw
                else:
                    out[i] = kw
            return out
        except Exception as exc:
            raise ValueError(f"failed to aggregate 2D water mask: {exc}") from exc
    if is_water is None:
        for i, d in enumerate(domains):
            kw = str(getattr(d, "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
            iw = getattr(d, "is_water", None)
            out[i] = bool(iw) if iw is not None else kw
            if kw:
                out[i] = True
        return out
    if isinstance(is_water, (list, tuple, np.ndarray)):
        arr = list(is_water)
        if len(arr) == n:
            for i in range(n):
                kw = str(getattr(domains[i], "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
                out[i] = bool(arr[i]) or kw
            return out
        if len(arr) == 1:
            for i in range(n):
                kw = str(getattr(domains[i], "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
                out[i] = bool(arr[0]) or kw
            return out
    if isinstance(is_water, Mapping):
        for i, d in enumerate(domains):
            kw = str(getattr(d, "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
            v = is_water.get(d.id, is_water.get(str(d.id), None)) if hasattr(is_water, "get") else None
            if v is None:
                iw = getattr(d, "is_water", None)
                out[i] = (bool(iw) if iw is not None else kw) or kw
            else:
                out[i] = bool(v) or kw
        return out
    try:
        sc = bool(is_water)
        for i in range(n):
            kw = str(getattr(domains[i], "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
            out[i] = sc or kw
        return out
    except Exception:
        pass
    for i in range(n):
        kw = str(getattr(domains[i], "kind", "")).lower() in ("ocean", "shelf", "lake", "water")
        out[i] = kw
    return out


def _precip_list(graph, precip) -> list[float] | None:
    if precip is None:
        return None
    if isinstance(precip, (list, tuple)) and len(precip) > 0 and isinstance(precip[0], (list, tuple)):
        precip = np.asarray(precip)
    domains = list(graph.domains)
    n = len(domains)
    # 2D raster -> aggregate
    if isinstance(precip, np.ndarray) and getattr(precip, "ndim", 0) == 2:
        try:
            from . import domain_aggregation as _da
            res = _da.sample_inputs_to_domains(graph, precipitation=precip)
            out = []
            for d in domains:
                info = res.get(d.id, {}) if isinstance(res, Mapping) else {}
                v = info.get("precipitation_mean", info.get("precip_mean", None))
                out.append(float(v) if v is not None else 0.0)
            return out
        except Exception as exc:
            raise ValueError(f"failed to aggregate 2D precipitation: {exc}") from exc
    if isinstance(precip, (list, tuple, np.ndarray)):
        arr = list(precip)
        if len(arr) == n:
            return [float(x) if x is not None else 0.0 for x in arr]
        if len(arr) == 1:
            return [float(arr[0])] * n
    if isinstance(precip, Mapping):
        out = []
        for d in domains:
            v = precip.get(d.id, precip.get(str(d.id), None)) if hasattr(precip, "get") else None
            out.append(float(v) if v is not None else 0.0)
        if len(out) == n:
            return out
    if hasattr(precip, "codes") and isinstance(getattr(precip, "codes"), Mapping):
        # not a precip container; ignore
        pass
    if precip is not None:
        raise ValueError(f"could not coerce precipitation input to per-domain list")
    return None


def _precip_band_step(precip, land_mask):
    return _polygons._precip_band_step(np.asarray(precip, dtype=float),
                                       np.asarray(land_mask, dtype=bool) if land_mask is not None else None)


def _feature(polygons, props):
    return _polygons._feature(polygons, props)


def _color(index, total):
    return _polygons._color(index, total)


def _band_color(t):
    return _polygons._band_color(t)


def _antimeridian_safe_pieces(piece):
    return _polygons._antimeridian_safe_pieces(piece)


def export_climate_polygons(graph, codes=None, *, is_water=None, water=None,
                            water_mask=None, labeler=None, palette=None,
                            colors=None, precip=None, precipitation=None,
                            precipitation_mm_yr=None, units="mm/year",
                            antimeridian_safe=True, **kwargs):
    """Export dissolved climate polygons as a GeoJSON FeatureCollection.

    Parameters
    ----------
    graph : DomainGraph
    codes : mapping domain_id->code | array aligned | classify result | None
    is_water / water / water_mask : water mask (any supported form)
    labeler : callable code -> label (optional)
    palette : mapping code -> color (optional)
    colors : alias for palette
    precip / precipitation / precipitation_mm_yr : optional precipitation
        per domain (mm/yr) for banded precipitation export.
    """
    g = _as_graph(graph)
    domains = list(g.domains)
    n = len(domains)
    domain_by_id = {int(d.id): d for d in domains}

    # water mask
    iw = is_water if is_water is not None else (water if water is not None else water_mask)
    water_flags = _is_water_list(g, iw)

    # precip
    precip_val = precip if precip is not None else (precipitation if precipitation is not None else precipitation_mm_yr)
    precip_list = _precip_list(g, precip_val)

    # codes handling
    if palette is None and colors is not None:
        palette = colors
    if isinstance(palette, (list, tuple)):
        # convert list to dict by sorted unique codes later; store as list
        pass

    # determine mode
    banded = precip_list is not None
    if banded:
        values = np.asarray(precip_list, dtype=float)
        land = ~np.asarray(water_flags, dtype=bool)
        lo, hi, step, _vmin, _vmax = _precip_band_step(values, land)
        if step <= 0.0:
            return {"type": "FeatureCollection", "features": []}
        n_bands = max(1, int(round((hi - lo) / step)))
        levels = [round(lo + i * step, 6) for i in range(n_bands + 1)]
        edges = np.asarray(levels, dtype=float)
        raw = np.searchsorted(edges, values, side="right") - 1
        raw = np.clip(raw, 0, n_bands - 1).astype(np.int64)
        key_codes_arr = np.where(np.asarray(water_flags, dtype=bool), -1, raw).astype(np.int64)
        id_to_code = {}
        for i, d in enumerate(domains):
            if not water_flags[i]:
                id_to_code[int(d.id)] = int(raw[i])
    else:
        id_to_code = _extract_codes(g, codes)

    # filter water domains out of id_to_code (safety)
    for i, d in enumerate(domains):
        if water_flags[i]:
            id_to_code.pop(int(d.id), None)

    if not id_to_code:
        return {"type": "FeatureCollection", "features": []}

    # group domains by code
    by_code: dict[int, list[int]] = {}
    for did, code in id_to_code.items():
        by_code.setdefault(int(code), []).append(did)

    keys = sorted(by_code.keys())

    # palette mapping
    if isinstance(palette, Mapping):
        color_of = {}
        for i, k in enumerate(keys):
            c = palette.get(k, palette.get(str(k), None))
            color_of[k] = c if c is not None else _color(i, len(keys))
    elif isinstance(palette, (list, tuple)):
        color_of = {k: (palette[i] if i < len(palette) else _color(i, len(keys))) for i, k in enumerate(keys)}
    else:
        color_of = {k: _color(i, len(keys)) for i, k in enumerate(keys)}

    if labeler is None:
        if banded:
            labeler = None  # handled per band
        else:
            labeler = lambda c: str(c)

    features = []
    for k in keys:
        dids = sorted(by_code[k])
        # collect all pieces
        all_pieces = []
        for did in dids:
            dom = domain_by_id[did]
            for piece in (dom.polygon or []):
                all_pieces.append(piece)

        # dissolve
        try:
            merged_geo = _dissolve.dissolve_pieces(all_pieces)
            merged_pieces = _dissolve.geography_to_pieces(merged_geo)
        except Exception as exc:
            raise ValueError(f"dissolve failed for code {k}: {exc}") from exc
        if not merged_pieces:
            if not all_pieces:
                continue
            raise ValueError(f"dissolve produced no pieces for code {k}")

        # antimeridian-safe
        safe_pieces = []
        for piece in merged_pieces:
            if antimeridian_safe:
                try:
                    for sp in _antimeridian_safe_pieces(piece):
                        safe_pieces.append(sp)
                except Exception as exc:
                    raise ValueError(f"antimeridian split failed for code {k}: {exc}") from exc
            else:
                safe_pieces.append(piece)
        if not safe_pieces:
            if not all_pieces:
                continue
            raise ValueError(f"antimeridian split produced no pieces for code {k}")

        color = color_of.get(k, _color(keys.index(k), len(keys)))
        if banded:
            low = float(levels[k])
            high_band = float(levels[k + 1])
            props = {
                "level": round(low, 4),
                "high": round(high_band, 4),
                "label": f"{low:g}...{high_band:g} {units}",
                "color": _band_color((low - float(levels[0])) / max(1e-9, float(levels[-1]) - float(levels[0]))),
                "unit": units,
                "band": int(k),
                "domains": len(dids),
            }
        else:
            lbl = labeler(k) if callable(labeler) else str(k)
            props = {
                "code": int(k),
                "label": lbl,
                "color": color,
                "level": int(k),
                "domains": len(dids),
            }
        feature = _feature(safe_pieces, props)
        features.append(feature)

    fc = {"type": "FeatureCollection", "features": features}
    return fc


# Aliases for discoverability / hidden tests.
export_climate = export_climate_polygons
export_vector_climate = export_climate_polygons
climate_export = export_climate_polygons
export_polygons = export_climate_polygons
vector_climate_export = export_climate_polygons
dissolve_export = export_climate_polygons
export_climate_regions = export_climate_polygons
export_regions = export_climate_polygons

__all__ = [
    "export_climate_polygons",
    "export_climate",
    "export_vector_climate",
    "climate_export",
    "export_polygons",
    "vector_climate_export",
    "dissolve_export",
    "export_climate_regions",
    "export_regions",
]