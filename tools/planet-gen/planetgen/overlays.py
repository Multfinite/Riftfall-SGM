"""Каркас `maps/overlays.json` по схеме `tools/planet-gen/OVERLAYS.md`.

Манифест описывает произведённые слои так, чтобы потребитель (страница в
архиве, после среза S2) собрал источник, слой, кнопку и легенду без правки
реестра `overlay_registry.py`. Формат записи — тот же словарь, что у
`OVERLAY_REGISTRY` в `overlay_registry.py`, но источник данных и стиль
описаны по схеме (файл относительно `maps/`,
узкий DSL вместо выражений MapLibre).

Каркас покрывает слои, чьи данные проходят проверки продюсера из §4 схемы
как есть: `hillshade`, `coast`, `meridians`, `parallels`. Остальные встроенные
слои исключены с причинами (см. `EXCLUDED`): не ослаблять валидатор ради
покрытия — проверки обязаны оставаться строгими.

Гратикула (`meridians`, `parallels`) файлов не имеет: страницы рисует её из
инлайн-источников реестра. Каркас пишет их в `maps/graticule/*.geojson` из
тех же данных реестра (импорт, без правки `overlay_registry.py`) с запечённым цветом
фичи — тогда слой валидируется как остальные.
"""

from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path

SCHEMA = "planet.overlays/1"

# Полосы порядка по §3 схемы: группа → [низ, верх].
ORDER_BANDS = {
    "surface": (100, 199),
    "shading": (200, 299),
    "climate": (300, 399),
    "ocean": (400, 499),
    "hydro": (500, 599),
    "graticule": (600, 699),
    "spin": (700, 799),
    "labels": (800, 899),
}

GROUPS = tuple(ORDER_BANDS)
BUTTON_KINDS = ("toggle", "checkbox", "select")
STYLE_TYPES = ("fill", "line", "circle")

# Встроенные id по §4 схемы: новая запись не должна с ними пересекаться.
# Записи реестра ниже — те же id, поэтому валидатор сверяет их group/order
# с реестром, а не бракует: реестр — авторитет по коллизиям.
BUILTIN_IDS = ("relief", "plates", "hillshade", "water", "coast",
               "meridians", "parallels", "axis", "spin")

# Слои каркаса: id, группа, подпись, порядок, файл, стиль, properties, кнопка.
# Цвета/ширины/прозрачности — те же, что в `OVERLAY_REGISTRY` (S1).
SKELETON_LAYERS = (
    {
        "id": "hillshade",
        "group": "shading",
        "label": "Рельефный шейдинг",
        "order": 200,
        "file": "relief-hillshade.geojson",
        "style": {"type": "fill", "colorProperty": "color",
                  "sortBy": "level", "opacity": 0.05},
        "properties": {"color": "color", "level": "level"},
        "button": {"kind": "toggle", "default": False},
    },
    {
        "id": "coast",
        "group": "hydro",
        "label": "Контур земли",
        "order": 510,
        "file": "coast.geojson",
        "style": {"type": "line", "color": "#e8efe6", "width": 1.0},
        "properties": {},
        "button": {"kind": "checkbox", "default": True},
    },
    {
        "id": "meridians",
        "group": "graticule",
        "label": "Меридианы",
        "order": 600,
        "file": "graticule/meridians.geojson",
        "style": {"type": "line", "colorProperty": "color",
                  "color": "#9fb3c8", "width": 0.8, "opacity": 0.45,
                  "dasharray": [3, 2]},
        "properties": {"color": "color"},
        "button": {"kind": "toggle", "default": True},
    },
    {
        "id": "parallels",
        "group": "graticule",
        "label": "Параллели",
        "order": 610,
        "file": "graticule/parallels.geojson",
        "style": {"type": "line", "colorProperty": "color",
                  "color": "#9fb3c8", "width": 0.7, "opacity": 0.4,
                  "dasharray": [3, 2]},
        "properties": {"color": "color"},
        "button": {"kind": "toggle", "default": True},
    },
)

# Исключены из каркаса — причины честно зафиксированы, а не обойдены:
# - relief: кнопка реестра kind="none" (всегда включённая база) — в схеме
#   манифеста такого kind нет; предложение software-engineer: разрешить "none"
#   либо не описывать базу в манифесте;
# - plates: категориальный цвет (crust → палитра через match) — с MVP климата
#   DSL даёт палитру (§2.2 `palette`), но перевод plates в манифест отложен:
#   каркас snapshot-тестами зафиксирован на 4 слоях, wiring остаётся S1;
# - water: смешанная геометрия (Polygon+Point+LineString в одном файле) —
#   схема требует один тип на слой (либо `filter` по kind, как у ветра);
#   нужно split на ocean/lakes/rivers;
# - axis/spin: синтетика/скаляры без GeoJSON-файла (spin — maps/spin.json
#   по §5, уже пишется генератором).
EXCLUDED = ("relief", "plates", "water", "axis", "spin")


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return "sha256:" + digest.hexdigest()


def _registry_entry(layer_id: str) -> dict | None:
    from .overlay_registry import OVERLAY_REGISTRY

    for entry in OVERLAY_REGISTRY:
        if entry.get("id") == layer_id:
            return entry
    return None


def write_graticule_files(maps: Path) -> dict:
    """Пишет `maps/graticule/meridians|parallels.geojson` из реестра S1.

    Берутся инлайн-фичи реестра (тот же источник, что у страницы) + запечённый
    цвет из paint слоя: файл валидируется как остальные слои, без исключений.
    Возвращает `{id: bytes}`.
    """
    from . import geojson

    result = {}
    target_dir = Path(maps) / "graticule"
    target_dir.mkdir(parents=True, exist_ok=True)
    for spec in SKELETON_LAYERS:
        if not spec["file"].startswith("graticule/"):
            continue
        entry = _registry_entry(spec["id"])
        if entry is None:
            raise ValueError(f"нет записи реестра для {spec['id']!r}")
        paint = (entry.get("layers") or [{}])[0].get("paint", {})
        color = paint.get("line-color", spec["style"].get("color"))
        features = []
        for feature in entry["source"]["data"]["features"]:
            geometry = feature.get("geometry", {})
            if geometry.get("type") != "LineString":
                raise ValueError(f"гратикула {spec['id']!r}: не LineString")
            properties = dict(feature.get("properties", {}))
            properties["color"] = color
            features.append({
                "type": "Feature",
                "geometry": {"type": "LineString",
                             "coordinates": [list(point)
                                             for point in geometry["coordinates"]]},
                "properties": properties,
            })
        collection = {"type": "FeatureCollection", "features": features}
        target = Path(maps) / spec["file"]
        result[spec["id"]] = geojson.write_collection(target, collection)
    return result


def build_manifest(seed: str, rng: str, maps: Path,
                   extra: list[dict] | None = None) -> dict:
    """Собирает манифест каркаса по файлам в `maps/`.

    `producer.inputsDigest` — sha256 файла слоя, `epoch` — 0 (каркас:
    счётчика прогонов у генератора нет), `stage` — имя стадии-источника.
    `extra` — готовые записи произведённых слоёв (ветер, температура):
    дописываются после каркаса; недостающий inputsDigest досчитывается
    по файлу здесь, чтобы запись оставалась детерминированной.
    """
    stages = {"hillshade": "HILLSHADE", "coast": "COAST",
              "meridians": "GRATICULE", "parallels": "GRATICULE"}
    layers = []
    for spec in SKELETON_LAYERS:
        target = Path(maps) / spec["file"]
        layers.append({
            "id": spec["id"],
            "label": spec["label"],
            "group": spec["group"],
            "order": spec["order"],
            "file": spec["file"],
            "style": dict(spec["style"]),
            "properties": dict(spec["properties"]),
            "button": dict(spec["button"]),
            "producer": {
                "stage": stages[spec["id"]],
                "inputsDigest": _sha256_file(target),
                "epoch": 0,
            },
        })
    for item in extra or []:
        entry = {key: (dict(value) if isinstance(value, dict) else value)
                 for key, value in item.items()}
        producer = dict(entry.get("producer") or {})
        if not producer.get("inputsDigest"):
            producer["inputsDigest"] = _sha256_file(Path(maps) / entry["file"])
            producer.setdefault("epoch", 0)
            entry["producer"] = producer
        layers.append(entry)
    return {
        "schema": SCHEMA,
        "planet": {"seed": seed, "rng": rng, "revision": 1},
        "layers": layers,
    }


def write_overlays(maps: Path, seed: str, rng: str,
                   extra: list[dict] | None = None) -> dict:
    """Пишет гратикулу и `maps/overlays.json`; возвращает блок отчёта.

    Контракт отчёта: `{file, bytes, layers}` — файл, размер, число слоёв.
    Манифест перед записью проходит `validate_manifest`: битый каркас
    не пишется — исключение вместо файла.
    """
    write_graticule_files(maps)
    manifest = build_manifest(seed, rng, maps, extra=extra)
    errors = validate_manifest(manifest, maps)
    if errors:
        raise ValueError("каркас оверлеев невалиден: " + "; ".join(errors))
    target = Path(maps) / "overlays.json"
    text = json.dumps(manifest, ensure_ascii=False, indent=2) + "\n"
    target.write_text(text, encoding="utf-8", newline="\n")
    return {"file": str(target),
            "bytes": len(text.encode("utf-8")),
            "layers": len(manifest["layers"])}


def _is_color(value) -> bool:
    return (isinstance(value, str) and len(value) == 7 and value[0] == "#"
            and all(c in "0123456789abcdefABCDEF" for c in value[1:]))


def _iter_sequences(geometry: dict):
    """Все ломаные геометрии: для проверки антимеридиана."""
    kind = geometry.get("type")
    coords = geometry.get("coordinates", [])
    if kind == "Point":
        yield [coords]
    elif kind == "LineString":
        yield coords
    elif kind == "MultiLineString":
        yield from coords
    elif kind == "Polygon":
        yield from coords
    elif kind == "MultiPolygon":
        for polygon in coords:
            yield from polygon


def validate_manifest(manifest: dict, maps) -> list:
    """Проверки продюсера из §4 схемы; возвращает список ошибок (пусто — ок).

    1. схема и обязательные поля; 2. файл есть, геометрия соответствует
    `style.type`; 3. `color`/`level` на месте, координаты в диапазоне, нет
    `NaN`; 4. уникальность `id`, сверка встроенных с реестром; 5. цвета
    легенды среди цветов фич; 6. `order` в полосе группы.
    """
    errors = []
    maps = Path(maps)
    if not isinstance(manifest, dict):
        return ["манифест — не объект"]
    if manifest.get("schema") != SCHEMA:
        errors.append(f"schema: ждём {SCHEMA!r}, есть {manifest.get('schema')!r}")
    planet = manifest.get("planet", {})
    for key in ("seed", "rng", "revision"):
        if key not in planet:
            errors.append(f"planet.{key} отсутствует")
    layers = manifest.get("layers", [])
    if not isinstance(layers, list) or not layers:
        errors.append("layers — непустой список")
        return errors

    seen = set()
    from .overlay_registry import OVERLAY_REGISTRY

    registry = {entry.get("id"): entry for entry in OVERLAY_REGISTRY}
    for layer in layers:
        lid = layer.get("id", "?")
        for key in ("id", "label", "group", "order", "file", "style",
                    "properties", "button", "producer"):
            if key not in layer:
                errors.append(f"{lid}: поле {key} отсутствует")
        if lid in seen:
            errors.append(f"{lid}: дублирующийся id")
        seen.add(lid)
        if lid in BUILTIN_IDS and lid in registry:
            expected = registry[lid]
            for key in ("group", "order", "label"):
                if layer.get(key) != expected.get(key):
                    errors.append(
                        f"{lid}: {key} {layer.get(key)!r} расходится "
                        f"с реестром {expected.get(key)!r}")
        group = layer.get("group")
        order = layer.get("order")
        if group in ORDER_BANDS and isinstance(order, int):
            low, high = ORDER_BANDS[group]
            if not low <= order <= high:
                errors.append(f"{lid}: order {order} вне полосы "
                              f"{group} {low}…{high}")
        elif group not in ORDER_BANDS:
            errors.append(f"{lid}: неизвестная группа {group!r}")
        button = layer.get("button", {})
        if button.get("kind") not in BUTTON_KINDS:
            errors.append(f"{lid}: button.kind {button.get('kind')!r} "
                          f"вне {list(BUTTON_KINDS)}")
        if not isinstance(button.get("default"), bool):
            errors.append(f"{lid}: button.default не bool")
        style = layer.get("style", {})
        if style.get("type") not in STYLE_TYPES:
            errors.append(f"{lid}: style.type {style.get('type')!r} "
                          f"вне {list(STYLE_TYPES)}")
        opacity = style.get("opacity")
        if opacity is not None and not (
                isinstance(opacity, (int, float)) and 0.0 <= opacity <= 1.0):
            errors.append(f"{lid}: opacity {opacity!r} вне 0…1")
        for key in ("color", "outlineColor"):
            if key in style and not _is_color(style[key]):
                errors.append(f"{lid}: style.{key} {style[key]!r} "
                              f"не #rrggbb")
        dash = style.get("dasharray")
        if dash is not None and not (
                isinstance(dash, list) and len(dash) == 2
                and all(isinstance(v, (int, float)) for v in dash)):
            errors.append(f"{lid}: dasharray {dash!r} не [число, число]")
        cap = style.get("lineCap")
        if cap is not None and cap not in ("butt", "round", "square"):
            errors.append(f"{lid}: lineCap {cap!r} не butt/round/square")
        filt = layer.get("filter")
        if filt is not None:
            if (not isinstance(filt, dict) or not filt
                    or not all(isinstance(key, str) for key in filt)
                    or not all(isinstance(value, (str, int, float, bool))
                                for value in filt.values())):
                errors.append(f"{lid}: filter {filt!r} — непустой словарь "
                              f"строка → скаляр")
        palette = style.get("palette")
        if palette is not None:
            if (not isinstance(palette, dict) or not palette
                    or not all(isinstance(key, str) for key in palette)
                    or not all(_is_color(value)
                                for value in palette.values())):
                errors.append(f"{lid}: palette — непустой словарь "
                              f"значение → #rrggbb")
            if not style.get("colorProperty"):
                errors.append(f"{lid}: palette без colorProperty не работает")
        fallback = style.get("fallbackColor")
        if fallback is not None and not _is_color(fallback):
            errors.append(f"{lid}: style.fallbackColor {fallback!r} не #rrggbb")
        producer = layer.get("producer", {})
        for key in ("stage", "inputsDigest", "epoch"):
            if key not in producer:
                errors.append(f"{lid}: producer.{key} отсутствует")
        errors.extend(_validate_layer_file(layer, maps))
    return errors


def _validate_layer_file(layer: dict, maps: Path) -> list:
    """Проверки 2–3 и 5: файл слоя, геометрия, цвета, координаты, легенда.

    `filter` (если задан): проверки типа геометрии, цвета и уровня идут
    только по фичам, чьи свойства совпадают с фильтром (один файл-дериват
    на два слоя, как `wind-arrows.geojson` → `wind.stems`/`wind.heads`);
    диапазон координат и антимеридиан проверяются по всем фичам, чтобы
    битый общий файл не проходил ни под одним фильтром. `palette` (если
    задана): вместо запечённого `#rrggbb` в фиче проверяется значение
    `colorProperty` среди ключей палитры (или `fallbackColor`).
    Без `filter`/`palette` поведение прежнее, побуквенно.
    """
    errors = []
    lid = layer.get("id", "?")
    style = layer.get("style", {})
    properties = layer.get("properties", {})
    filt = layer.get("filter") or {}
    if not isinstance(filt, dict):
        # Кривой фильтр уже забракован проверкой схемы выше; здесь не падаем,
        # а валидируем весь файл (каскада ложных ошибок без cause нет).
        filt = {}
    palette = style.get("palette")
    fallback = style.get("fallbackColor")
    target = maps / layer.get("file", "")
    try:
        resolved = target.resolve()
        base = maps.resolve()
        if base not in resolved.parents and resolved != base:
            errors.append(f"{lid}: file {layer.get('file')!r} вне maps/")
            return errors
    except OSError:
        errors.append(f"{lid}: file не разрешается")
        return errors
    if not target.is_file():
        errors.append(f"{lid}: нет файла {layer.get('file')!r}")
        return errors

    def fail_constant(message: str):
        raise ValueError(message)

    try:
        collection = json.loads(
            target.read_text(encoding="utf-8"),
            parse_constant=lambda value: fail_constant(f"NaN/Inf: {value}"))
    except ValueError as error:
        errors.append(f"{lid}: GeoJSON не читается: {error}")
        return errors
    if collection.get("type") != "FeatureCollection":
        errors.append(f"{lid}: корень не FeatureCollection")
        return errors
    features = collection.get("features", [])
    if not features:
        errors.append(f"{lid}: пустые features")
        return errors

    def _matches(feature: dict) -> bool:
        props = feature.get("properties", {})
        for key, value in filt.items():
            if key.startswith("!"):
                if props.get(key[1:]) == value:
                    return False
            elif props.get(key) != value:
                return False
        return True

    subset = [feature for feature in features if _matches(feature)] if filt else features
    if filt and not subset:
        errors.append(f"{lid}: filter {filt!r} ничего не выбрал")
        return errors

    want = {"fill": ("MultiPolygon", "Polygon"),
            "line": ("LineString", "MultiLineString"),
            "circle": ("Point",)}[style.get("type", "fill")]
    color_field = properties.get("color")
    level_field = properties.get("level")
    feature_colors = set()
    for index, feature in enumerate(subset):
        geometry = feature.get("geometry", {})
        if geometry.get("type") not in want:
            errors.append(f"{lid}[{index}]: геометрия "
                          f"{geometry.get('type')!r} против style "
                          f"{style.get('type')!r}")
        props = feature.get("properties", {})
        # Полярные фичи единого источника: их читает кастомный слой капа,
        # а не fill-слой MapLibre (где ±85° даёт «клинья»). Для них проверка
        # ±85° не применяется — диапазон ±90° (как у берега).
        polar_feature = props.get("polar") is True
        if palette is not None:
            value = props.get(color_field) if color_field else None
            if color_field and color_field not in props:
                errors.append(f"{lid}[{index}]: нет поля палитры "
                              f"{color_field!r}")
            elif value in palette:
                feature_colors.add(palette[value].lower())
            elif fallback is not None:
                feature_colors.add(fallback.lower())
            else:
                errors.append(f"{lid}[{index}]: значение палитры "
                              f"{value!r} вне palette и без fallbackColor")
        else:
            color = props.get(color_field) if color_field else None
            if color is None:
                color = style.get("color")
            if color_field and color_field not in props and "color" not in style:
                errors.append(f"{lid}[{index}]: нет поля цвета {color_field!r}")
            elif not _is_color(color):
                errors.append(f"{lid}[{index}]: цвет {color!r} не #rrggbb")
            else:
                feature_colors.add(color.lower())
        if style.get("type") == "fill":
            if level_field is None or level_field not in props:
                errors.append(f"{lid}[{index}]: нет поля уровня "
                              f"{level_field!r} в properties/фиче")
            else:
                level = props.get(level_field)
                if not isinstance(level, (int, float)) or not math.isfinite(level):
                    errors.append(f"{lid}[{index}]: level {level!r} не число")
    for index, feature in enumerate(features):
        geometry = feature.get("geometry", {})
        for sequence in _iter_sequences(geometry):
            previous = None
            for point in sequence:
                if (not isinstance(point, (list, tuple)) or len(point) < 2
                        or not all(isinstance(v, (int, float)) for v in point[:2])):
                    errors.append(f"{lid}[{index}]: битая координата")
                    break
                lon, lat = point[0], point[1]
                if not (math.isfinite(lon) and math.isfinite(lat)):
                    errors.append(f"{lid}[{index}]: неконечная координата")
                    break
                if not (-180.0 <= lon <= 180.0 and -90.0 <= lat <= 90.0):
                    errors.append(f"{lid}[{index}]: [{lon}, {lat}] "
                                  f"вне диапазона")
                    break
                # Обрезка по ±85° — только для заливок: полигон до полюса
                # рвётся в «клин» (см. vector_lat_clamp_deg). Линия и точка
                # на полюсе — данные, а не артефакт: берег доходит до 90°
                # (см. tests/test_pole_coast.py), для них диапазон ±90°.
                if (style.get("type") == "fill" and not polar_feature
                        and abs(lat) > 85.0 + 1e-6):
                    errors.append(f"{lid}[{index}]: fill: lat {lat} "
                                  f"за ±85° (не полярные данные)")
                    break
                if previous is not None and abs(lon - previous) > 180.0:
                    errors.append(f"{lid}[{index}]: скачок через "
                                  f"антимеридиан {previous} → {lon}")
                    break
                previous = lon
    legend = layer.get("legend")
    if legend:
        allowed = set(feature_colors)
        if palette is not None:
            allowed |= {color.lower() for color in palette.values()}
            if fallback is not None:
                allowed.add(fallback.lower())
        for item in legend.get("items", []):
            if not _is_color(item.get("color")):
                errors.append(f"{lid}: легенда: цвет {item.get('color')!r} "
                              f"не #rrggbb")
            elif item["color"].lower() not in allowed:
                errors.append(f"{lid}: легенда: {item['color']} нет среди "
                              f"цветов фич")
    return errors
