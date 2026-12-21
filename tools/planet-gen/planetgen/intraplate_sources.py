"""B4: оффлайн ETL-векторизация ВНУТРИПЛИТНЫХ объектов из растровых масок.

Это одноразовая миграция ``raster -> vector`` с явным provenance
``etl:mask-vectorize@<version>``: геометрия берётся ТОЛЬКО из уже существующих
масок состояния (legacy-вход миграции) и сохраняется как векторные
vector-feature records ``planet.geology/vector-feature/1``. После ETL state
хранит векторные фичи; маски остаются retiring legacy-источником одноразовой
конвертации, а не источником на каждый рендер/экспорт.

Зона B4 — внутриплитные и верхнеплитные коровые объекты с точечными/
полигональными векторными источниками (ровно 13 типов из доски
vector-native-raster-removal-board.md, строка B4):

    volcano, LIP, hotspot, seamount, pluton, ophiolite, island-arc,
    slab-edge, terrane, extended/transitional/passive-margin crust, basin.

Это НЕ межплитные Эйлеровы дуги и НЕ фаулты движения: ridge/rift/subduction/
suture/transform/fracture и их растровые proxy в этот модуль не входят. Для дуг
движения растровый откат запрещён архитектурой
(docs/architecture/vector-tectonic-core-uml.md): их строит vector_voronoi /
typed_lines из векторного относительного движения плит. Здесь переиспользуются
только ОФФЛАЙН-конвертеры ``vector_features.mask_grid_to_points`` /
``mask_grid_to_geometry`` / ``vector_record`` — как одноразовые ETL-функции,
а не как рантайм-фолбэк вьювера или экспорта.

Честность по тонким маскам-дугам. В legacy-генераторе ``state_export`` часть
перечисленных масок рождается как 1-клеточные граничные/соседние ленты
(``slab_edge``, ``island_arc_id``, ``ophiolite_id``, ``transitional_crust``,
``passive_margin``; разреженные кластеры ``pluton_id``; смешанный
``terrane_id``). Маршевые квадраты ``mask_grid_to_geometry`` для такой тонкой
линии/ленты возвращают ``None`` (проверено на синтетической сетке 16x32:
горизонтальная линия в одну клетку -> полигона нет). ETL в этом случае НЕ
выдумывает геометрию, НЕ расширяет маску и НЕ переключается молча на линию:
маска честно попадает в ``report["skipped"]`` с причиной, а тип остаётся
задокументированным остатком до решения владельца (отдельный offline
centerline/ribbon ETL или более толстый исходный слой). Точечные типы
(volcano/hotspot/seamount) и площадные пятна (диск LIP, расширенная кора-полка,
бассейны) векторизуются надёжно; общий механизм поддерживает все 13 типов,
когда входная маска имеет площадь/id-коды.

Чистота: функции не делают файлового/сетевого IO, не читают рантайм state и не
импортируют ``state_export``/``field``/``plates``/``tectonics``/
``litoform_view``/``vector_voronoi``. Вход — готовые маски: geo_field card
``{"data": [[...]]}`` или сырой список сетки, плюс ``ny``/``nx``.

См. docs/plans/vector-native-raster-removal-board.md, строка B4; приёмка —
синтетические point/area маски, provenance на каждой фиче, отсутствие IO.
"""
from __future__ import annotations

from . import vector_features as vf

ETL_VERSION = "1.0.0"
ETL_PROVENANCE = f"etl:mask-vectorize@{ETL_VERSION}"
ETL_RECORD_TYPE = "lithosphere_feature"

# B4 allowlist: (field_id, mode, record_id, input_source).
#   mode: "point"   -> центры id-кодов (MultiPoint + properties.ids);
#         "polygon" -> контур/заливка маски (Polygon/MultiPolygon).
#   input_source: "features" -> card/grid в словаре _lithosphere_features;
#                 "basin"    -> отдельный hydro basin_id (kwarg basin_grid),
#                              в _lithosphere_features basin не входит.
# litoform для 12 lithosphere-полей берётся из vector_features.FEATURE_VECTOR_SPEC
# (единый источник имён); basin в SPEC нет — для него явное "Basin".
_REGISTRY: tuple[tuple[str, str, str, str], ...] = (
    ("lithosphere.volcano_id",                  "point",   "feat:volcano_id",                  "features"),
    ("lithosphere.hot_spot_id",                 "point",   "feat:hot_spot_id",                 "features"),
    ("lithosphere.seamount_id",                 "point",   "feat:seamount_id",                 "features"),
    ("lithosphere.large_igneous_province_id",   "polygon", "feat:large_igneous_province_id",   "features"),
    ("lithosphere.pluton_id",                   "polygon", "feat:pluton_id",                   "features"),
    ("lithosphere.ophiolite_id",                "polygon", "feat:ophiolite_id",                "features"),
    ("lithosphere.island_arc_id",               "polygon", "feat:island_arc_id",               "features"),
    ("lithosphere.slab_edge",                    "polygon", "feat:slab_edge",                   "features"),
    ("lithosphere.terrane_id",                   "polygon", "feat:terrane_id",                  "features"),
    ("lithosphere.extended_continental_crust",  "polygon", "feat:extended_continental_crust",  "features"),
    ("lithosphere.transitional_crust",          "polygon", "feat:transitional_crust",          "features"),
    ("lithosphere.passive_margin",              "polygon", "feat:passive_margin",              "features"),
    ("lithosphere.basin_id",                     "polygon", "feat:basin",                       "basin"),
)

_BASIN_LITOFORM = "Basin"

# Документированные остатки/риски: почему тип может не дать полигон на текущих
# legacy-масках state_export и что нужно для закрытия (эскалация лиду/владельцу).
# Это НЕ молча пропущенные типы: заметки отдаются в report["remainderNotes"] и
# перечисляются в финальном отчёте субагента.
REMAINDER_NOTES: dict[str, str] = {
    "lithosphere.slab_edge":
        "legacy mask = subduction & neighbour(~subduction): 1-cell edge line; "
        "offline area contour (mask_grid_to_geometry) may return None; ETL skips "
        "honestly and invents no geometry; needs a dedicated offline line/ribbon "
        "source or a thicker source mask (owner/lead decision).",
    "lithosphere.island_arc_id":
        "legacy mask = ~subduction & continental & neighbour(subduction): 1-cell "
        "upper-plate fringe; same thin-line contour risk as slab_edge.",
    "lithosphere.ophiolite_id":
        "legacy mask = oceanic & neighbour(collision): 1-cell obduction fringe; "
        "a thin band may not area-contour into a polygon.",
    "lithosphere.transitional_crust":
        "legacy mask = continental & neighbour(oceanic): 1-cell margin fringe; "
        "thin line-like mask may not area-contour.",
    "lithosphere.passive_margin":
        "legacy mask = continental & neighbour(oceanic) & ~convergent: 1-cell "
        "passive-margin fringe; thin line-like mask may not area-contour.",
    "lithosphere.pluton_id":
        "legacy mask = continental neighbours of sparse volcano cells: small "
        "clusters rather than filled areas; contour may be empty/degenerate.",
    "lithosphere.terrane_id":
        "legacy mask mixes province terranes with arc/collision-neighbour "
        "fringes; fringe-dominated inputs may not area-contour, while filled "
        "province terrane regions do.",
    "lithosphere.basin_id":
        "not produced by _lithosphere_features: hydro basin_id is a separate "
        "input; pass it via basin_grid (geo_field card or raw mask/grid).",
}

# Типы из FEATURE_VECTOR_SPEC, которые НЕ входят в B4-13 и намеренно не в реестре.
#  - transform_boundary + line-kind (ridge/rift/fracture/suture/subduction):
#    межплитные дуги/фаулты движения; для них растровый откат запрещён — только
#    векторная дуга относительного движения (vector_voronoi / typed_lines).
#  - hot_spot_trail_id / aseismic_ridge / orogenic_belt / terrane_boundary:
#    соседние полигональные маски, но не перечислены в B4; часть из них
#    (aseismic_ridge в state_export = divergent boundary proxy) граничного
#    происхождения. Остаются на существующем пути vector_records_from_features /
#    будущих волнах; B4 их молча не покрывает и геометрию за них не выдумывает.
OUT_OF_B4_SCOPE: tuple[str, ...] = (
    "lithosphere.transform_boundary",
    "lithosphere.mid_ocean_ridge",
    "lithosphere.continental_rift",
    "lithosphere.fracture_zone_line",
    "lithosphere.suture_line",
    "lithosphere.subduction_line",
    "lithosphere.hot_spot_trail_id",
    "lithosphere.aseismic_ridge",
    "lithosphere.orogenic_belt",
    "lithosphere.terrane_boundary",
)


def _resolve_litoform(field_id: str) -> str | None:
    """Имя litoform из FEATURE_VECTOR_SPEC (единый источник), basin — особый случай."""
    if field_id == "lithosphere.basin_id":
        return _BASIN_LITOFORM
    spec = vf.FEATURE_VECTOR_SPEC.get(field_id)
    return spec[0] if spec else None


INTRAPLATE_SOURCES: tuple[dict[str, str], ...] = tuple(
    {
        "fieldId": fid,
        "litoform": _resolve_litoform(fid) or "",
        "mode": mode,
        "recordId": rid,
        "source": src,
    }
    for fid, mode, rid, src in _REGISTRY
)
INTRAPLATE_FIELD_IDS: tuple[str, ...] = tuple(s["fieldId"] for s in INTRAPLATE_SOURCES)
_BY_FIELD: dict[str, dict[str, str]] = {s["fieldId"]: s for s in INTRAPLATE_SOURCES}


def _grid_from(mask_or_grid: object) -> list | None:
    """Достать list-сетку из geo_field card {"data": [...]} или вернуть список как есть.

    ETL принимает готовые маски в двух формах: card-словарь с ключом ``data``
    (так их отдаёт ``_lithosphere_features`` / state) либо сырой list[list].
    Любой другой тип (None, numpy наружу не передаётся — state делает
    ``.tolist()``) считается отсутствующей сеткой.
    """
    if isinstance(mask_or_grid, dict):
        data = mask_or_grid.get("data")
        return data if isinstance(data, list) else None
    if isinstance(mask_or_grid, list):
        return mask_or_grid
    return None


def _mask_nonempty(grid: list) -> bool:
    """Есть ли хотя бы одна истинная ячейка (значение id/кода или 1)."""
    try:
        for row in grid:
            for value in row:
                if value:
                    return True
    except (TypeError, ValueError):
        return False
    return False


def vectorize_intraplate_mask(field_id: str, mask_or_grid: object, ny: int, nx: int, *,
                              litoform: str, mode: str, record_id: str | None = None,
                              etl_version: str = ETL_VERSION,
                              extra_properties: dict | None = None) -> dict | None:
    """Одна маска -> vector-feature record с ETL-provenance, либо ``None``.

    Чистая offline-функция: никакого файлового/сетевого IO и state. Геометрия
    берётся из ``vf.mask_grid_to_points`` (``mode="point"``) или
    ``vf.mask_grid_to_geometry`` (``mode="polygon"``) — это одноразовые ETL
    конвертеры, а не рантайм-фолбэк вьювера.

    ``None`` означает «из этой маски нельзя получить векторную геометрию»
    (нет сетки, пустая маска или тонкая/не контурящаяся линия); вызывающий
    фиксирует причину в отчёте, геометрия не выдумывается.
    """
    if not isinstance(field_id, str) or not field_id:
        raise ValueError("field_id must be a non-empty string")
    if not isinstance(litoform, str) or not litoform:
        raise ValueError(f"unresolved litoform for field {field_id!r}")
    if mode not in ("point", "polygon"):
        raise ValueError(f"unsupported ETL mode {mode!r} for {field_id!r}")

    grid = _grid_from(mask_or_grid)
    if grid is None or not ny or not nx or not _mask_nonempty(grid):
        return None

    ny_i, nx_i = int(ny), int(nx)
    if mode == "point":
        geom = vf.mask_grid_to_points(grid, ny_i, nx_i)
    else:
        geom = vf.mask_grid_to_geometry(grid, ny_i, nx_i)
    if not geom:
        return None

    provenance = f"etl:mask-vectorize@{etl_version}"
    rid = record_id or f"feat:{field_id.split('.')[-1]}"
    properties: dict = {
        "fieldId": field_id,
        "sourceMask": field_id,
        "geometryKind": mode,
        "provenance": provenance,
        "etlVersion": etl_version,
    }
    if extra_properties:
        properties.update(extra_properties)

    rec = vf.vector_record(
        rid, ETL_RECORD_TYPE, litoform, geom,
        properties=properties, producer=provenance)
    if not rec:
        return None

    # vector_record ставит верхнеуровневый source="generated"; для ETL явно
    # помечаем все metadata-маркеры происхождения как одноразовую конвертацию
    # raster->vector. Свойство provenance уже лежит в properties; дублируем его
    # также верхнеуровнево (аддитивный ключ record), чтобы контракт
    # source/producer/provenance был виден и на верхнем уровне записи.
    rec["source"] = provenance
    rec["provenance"] = provenance
    return rec


def vectorize_basin_mask(basin_grid: object, ny: int, nx: int, *,
                         etl_version: str = ETL_VERSION,
                         extra_properties: dict | None = None) -> dict | None:
    """Hydro ``basin_id`` (отдельный вход, не ``_lithosphere_features``) -> Basin record.

    Принимает geo_field card ``{"data": [[...]]}`` или сырой список маски/сетки.
    Возвращает Polygon/MultiPolygon vector-feature с provenance или ``None``,
    если бассейнов нет / маска не контурится.
    """
    spec = _BY_FIELD["lithosphere.basin_id"]
    return vectorize_intraplate_mask(
        spec["fieldId"], basin_grid, ny, nx,
        litoform=spec["litoform"], mode=spec["mode"], record_id=spec["recordId"],
        etl_version=etl_version, extra_properties=extra_properties)


def run_intraplate_etl(features: object, ny: int, nx: int, *,
                       basin_grid: object = None,
                       etl_version: str = ETL_VERSION) -> dict:
    """Пакетная offline ETL по B4-реестру внутриплитных масок.

    ``features`` — dict ``fieldId -> geo_field card {"data": [[...]]}`` ИЛИ
    сырой grid (результат ``state_export._lithosphere_features``; card data уже
    переведён в list через ``.tolist()``). Значения-сам списки тоже принимаются.

    ``basin_grid`` — отдельная hydro-маска/сетка ``lithosphere.basin_id``;
    basin не входит в ``_lithosphere_features``. Если ``None``, basin попадает в
    ``notSupplied`` (это ожидаемо: вход не был передан в offline-вызов).

    Возвращает JSON-подобный dict-отчёт:

    * ``records`` — успешно векторизованные vector-feature dict (с provenance);
    * ``skipped`` — маска передана/есть в features, но векторной геометрии нет
      (пустая или тонкая не контурящаяся линия); причина зафиксирована;
    * ``notSupplied`` — вход отсутствует (поле не передано в features или
      basin_grid=None); это не ошибка генерации, а граница offline-входа;
    * ``supported`` / ``outOfB4Scope`` / ``remainderNotes`` / provenance/version.

    Никаких файловых/сетевых обращений и чтения state: только чистые функции
    над переданными масками.
    """
    features = features if isinstance(features, dict) else {}
    records: list[dict] = []
    skipped: list[dict] = []
    not_supplied: list[dict] = []

    for spec in INTRAPLATE_SOURCES:
        fid = spec["fieldId"]
        lito = spec["litoform"]
        mode = spec["mode"]
        rid = spec["recordId"]
        source = spec["source"]
        base = {"fieldId": fid, "litoform": lito, "mode": mode, "recordId": rid}

        if not lito:
            skipped.append({**base,
                            "reason": "unresolved litoform (not in FEATURE_VECTOR_SPEC)"})
            continue

        if source == "basin":
            if basin_grid is None:
                not_supplied.append({**base, "reason": REMAINDER_NOTES[fid]})
                continue
            mask_in: object = basin_grid
        else:
            if fid not in features:
                not_supplied.append({**base,
                                     "reason": "field absent from supplied features dict"})
                continue
            mask_in = features.get(fid)

        grid = _grid_from(mask_in)
        if grid is None:
            skipped.append({**base,
                            "reason": "no list grid under card 'data' (or unsupported input type)"})
            continue
        if not _mask_nonempty(grid):
            skipped.append({**base,
                            "reason": "empty mask (all zero); no feature geometry on this input"})
            continue

        rec = vectorize_intraplate_mask(
            fid, grid, ny, nx, litoform=lito, mode=mode, record_id=rid,
            etl_version=etl_version)
        if rec is None:
            skipped.append({**base, "reason": (
                "offline %s converter produced no geometry; legacy mask may be a "
                "thin 1-cell line/fringe that does not area-contour; no geometry "
                "invented (documented B4 remainder)" % mode)})
            continue
        records.append(rec)

    return {
        "provenance": f"etl:mask-vectorize@{etl_version}",
        "version": etl_version,
        "recordSchema": vf.VECTOR_RECORD_SCHEMA,
        "recordType": ETL_RECORD_TYPE,
        "supported": list(INTRAPLATE_FIELD_IDS),
        "outOfB4Scope": list(OUT_OF_B4_SCOPE),
        "records": records,
        "skipped": skipped,
        "notSupplied": not_supplied,
        "remainderNotes": dict(REMAINDER_NOTES),
    }


def vectorize_intraplate_features(features: object, ny: int, nx: int, *,
                                  basin_grid: object = None,
                                  etl_version: str = ETL_VERSION) -> list[dict]:
    """Удобная обёртка: только ``records`` из :func:`run_intraplate_etl` (list[dict]).

    Диагностика пропусков/остатков — в полном отчёте ``run_intraplate_etl``.
    """
    return run_intraplate_etl(
        features, ny, nx, basin_grid=basin_grid, etl_version=etl_version)["records"]


__all__ = [
    "ETL_VERSION",
    "ETL_PROVENANCE",
    "ETL_RECORD_TYPE",
    "INTRAPLATE_SOURCES",
    "INTRAPLATE_FIELD_IDS",
    "OUT_OF_B4_SCOPE",
    "REMAINDER_NOTES",
    "vectorize_intraplate_mask",
    "vectorize_basin_mask",
    "run_intraplate_etl",
    "vectorize_intraplate_features",
]
