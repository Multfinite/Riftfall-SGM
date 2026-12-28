"""Единые палитры легенд карт — цвета взяты с Википедии.

Все цвета данных и легенд в генераторе берутся отсюда, а не задаются
литералами в модулях отрисовки. Источники (проверено 2026-12-28):

* **Гипсометрия/батиметрия** — Wikipedia:WikiProject Maps/Topographic maps
  (таблица высотных и глубинностных оттенков; реки и берег `#0978AB`):
  https://en.wikipedia.org/wiki/Wikipedia:WikiProject_Maps/Topographic_maps
  Положительные оттенки (низ → верх): зелёные низменности, бурые средние
  высоты, светлые/белые вершины; отрицательные (мелко → глубоко): светлый
  голубой → насыщенный синий.
* **Климат Кёппена** — легенда статьи Wikipedia «Köppen climate classification»
  (31 цвет, включая As):
  https://en.wikipedia.org/wiki/K%C3%B6ppen_climate_classification
* **Биомы** — Wikimedia Commons `File:Biomes of the world.svg` (14 биомов WWF
  + Rock and Ice; сопоставление с 12 биомами Уиттекера — в ``BIOME_COLORS``):
  https://commons.wikimedia.org/wiki/File:Biomes_of_the_world.svg
* **Градиентные шкалы** — Wikipedia:WikiProject Maps/Gradient maps (схемы
  ColorBrewer): https://en.wikipedia.org/wiki/Wikipedia:WikiProject_Maps/Gradient_maps
  Осадки — PuBu-9 (светло → тёмно-синий), температура и возраст коры —
  RdYlBu-11 (развёрнутая: холод → тепло), морской лёд — Blues-9
  (открытая вода тёмно-синяя → лёд белый, как на картах сплочённости льда),
  категориальные — Paired-12.
* **Течения** — Wikimedia Commons `File:Corrientes-oceanicas-en.svg`
  (тёплое `#FF0000`, холодное `#0000FF`, нейтральное `#000000`):
  https://commons.wikimedia.org/wiki/File:Corrientes-oceanicas-en.svg
* **Тип коры плит** — Wikimedia Commons `File:Plates_tect2_en.svg`
  (континентальная `#CAA595`, океаническая `#BFCFAF`, смешанная `#7FA172`):
  https://commons.wikimedia.org/wiki/File:Plates_tect2_en.svg
* **Возраст океанической коры** — Wikimedia Commons `File:Oceanic_crust_age.png`
  (синий — молодая кора, красный — древняя) + шкала RdYlBu-11 (Gradient maps):
  https://commons.wikimedia.org/wiki/File:Oceanic_crust_age.png
"""
from __future__ import annotations

# ── Гипсометрия и батиметрия (Topographic maps) ─────────────────────────────

# WikiProject Maps/Topographic maps: список положительных оттенков от высоких
# к низким; здесь развёрнут в естественный порядок «низ → верх».
TOPO_POSITIVE_STOPS = (
    "#acd0a5", "#94bf8b", "#a8c68f", "#bdcc96", "#d1d7ab",
    "#e1e4b5", "#efebc0", "#e8e1b6", "#ded6a3", "#d3ca9d",
    "#cab982", "#c3a76b", "#b9985a", "#aa8753", "#ac9a7c",
    "#baae9a", "#cac3b8", "#e0ded8", "#f5f4f2",
)
# Отрицательные высоты: от мелководья к глубине.
TOPO_NEGATIVE_STOPS = (
    "#d8f2fe", "#c6ecff", "#b9e3ff", "#acdbfb", "#a1d2f7",
    "#96c9f0", "#8dc1ea", "#84b9e3", "#79b2de", "#71abd8",
)
TOPO_DEPRESSION = "#a7dfd2"   # впадины (Topographic maps)
TOPO_WATER = "#0978ab"        # реки и береговая линия (Topographic maps)
TOPO_LAND_UNDEFINED = "#e0e0e0"
TOPO_BOUNDARY = "#646464"

LAND_ELEVATION_MAX_M = 6000.0
OCEAN_DEPTH_MAX_M = 11000.0


def _hex_to_rgb(color: str) -> tuple[int, int, int]:
    value = color.lstrip("#")
    return int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16)


def _rgb_to_hex(rgb) -> str:
    return "#%02x%02x%02x" % tuple(max(0, min(255, int(round(v)))) for v in rgb)


def ramp(stops, t: float) -> str:
    """Линейная интерполяция RGB по списку цветов ``stops`` для ``t`` ∈ [0, 1]."""
    t = max(0.0, min(1.0, float(t)))
    if not stops:
        return "#000000"
    if len(stops) == 1:
        return stops[0]
    pos = t * (len(stops) - 1)
    index = min(int(pos), len(stops) - 2)
    frac = pos - index
    a = _hex_to_rgb(stops[index])
    b = _hex_to_rgb(stops[index + 1])
    return _rgb_to_hex(tuple(a[k] + (b[k] - a[k]) * frac for k in range(3)))


def bathy_color(height_m: float) -> str:
    """Цвет отрицательной высоты (Topographic maps, мелко → глубоко)."""
    t = max(0.0, min(1.0, -float(height_m) / OCEAN_DEPTH_MAX_M))
    return ramp(TOPO_NEGATIVE_STOPS, t)


def land_color(height_m: float) -> str:
    """Цвет положительной высоты (Topographic maps, низ → верх)."""
    t = max(0.0, min(1.0, float(height_m) / LAND_ELEVATION_MAX_M))
    return ramp(TOPO_POSITIVE_STOPS, t)


def height_color(height_m: float) -> str:
    """Цвет рельефа по высоте: океан — батиметрия, суша — гипсометрия."""
    value = float(height_m)
    if value <= 0.0:
        return bathy_color(value)
    return land_color(value)


def hypsometric_anchors() -> list[tuple[float, str]]:
    """Опорные точки шкалы высот ``[(м, #rrggbb), ...]`` для совместимости."""
    anchors: list[tuple[float, str]] = []
    depth_count = len(TOPO_NEGATIVE_STOPS)
    for index, color in enumerate(TOPO_NEGATIVE_STOPS):
        height = -OCEAN_DEPTH_MAX_M * (1.0 - index / max(1, depth_count - 1))
        anchors.append((round(height, 1), color))
    land_count = len(TOPO_POSITIVE_STOPS)
    for index, color in enumerate(TOPO_POSITIVE_STOPS):
        height = LAND_ELEVATION_MAX_M * index / max(1, land_count - 1)
        anchors.append((round(height, 1), color))
    return anchors


# ── Кёппен (Wikipedia «Köppen climate classification») ──────────────────────

KOPPEN_COLORS = {
    "Af": "#0000fe", "Am": "#0077ff", "Aw": "#46a9fa", "As": "#79baec",
    "BWh": "#fe0000", "BWk": "#fe9695",
    "BSh": "#f5a301", "BSk": "#ffdb63",
    "Csa": "#ffff00", "Csb": "#c6c700", "Csc": "#969600",
    "Cwa": "#96ff96", "Cwb": "#63c764", "Cwc": "#329633",
    "Cfa": "#c6ff4e", "Cfb": "#66ff33", "Cfc": "#33c701",
    "Dsa": "#ff00fe", "Dsb": "#c600c7", "Dsc": "#963295", "Dsd": "#966495",
    "Dwa": "#abb1ff", "Dwb": "#5a77db", "Dwc": "#4c51b5", "Dwd": "#320087",
    "Dfa": "#00ffff", "Dfb": "#38c7ff", "Dfc": "#007e7d", "Dfd": "#00455e",
    "ET": "#b2b2b2", "EF": "#686868",
}


def koppen_color(label: str, fallback_index: int = 0) -> str:
    """Цвет класса Кёппена по строке (``Af``, ``Cfb``...); неизвестный — из Paired."""
    if label in KOPPEN_COLORS:
        return KOPPEN_COLORS[label]
    return CATEGORICAL_COLORS[fallback_index % len(CATEGORICAL_COLORS)]


# ── Биомы (File:Biomes of the world.svg) ────────────────────────────────────

# Цвета 14 биомов WWF + Rock and Ice из File:Biomes of the world.svg.
WWF_BIOME_COLORS = {
    "tropical_subtropical_moist_broadleaf": "#447821",
    "tropical_subtropical_dry_broadleaf": "#d4aa00",
    "tropical_subtropical_coniferous": "#66ff00",
    "temperate_broadleaf_mixed": "#71c837",
    "temperate_coniferous": "#005500",
    "taiga_boreal": "#2ca05a",
    "tropical_subtropical_grassland_savanna": "#ffdd55",
    "temperate_grassland_savanna": "#cdde87",
    "flooded_grassland_savanna": "#80b3ff",
    "montane_grassland_shrubland": "#c6afe9",
    "tundra": "#87decd",
    "mediterranean_forest_woodland_scrub": "#c87137",
    "deserts_xeric_shrublands": "#fff6d5",
    "mangroves": "#d400aa",
    "rock_and_ice": "#ececec",
}

# Соответствие 12 биомов Уиттекера (climate/classify.py WHITTAKER_BIOMES)
# биомам WWF из File:Biomes of the world.svg.
BIOME_COLORS = {
    "TropicalRainForest": WWF_BIOME_COLORS["tropical_subtropical_moist_broadleaf"],
    "TropicalSeasonalForest": WWF_BIOME_COLORS["tropical_subtropical_dry_broadleaf"],
    "Savanna": WWF_BIOME_COLORS["tropical_subtropical_grassland_savanna"],
    "SubtropicalDesert": WWF_BIOME_COLORS["deserts_xeric_shrublands"],
    "WoodlandShrubland": WWF_BIOME_COLORS["mediterranean_forest_woodland_scrub"],
    "TemperateRainForest": WWF_BIOME_COLORS["temperate_coniferous"],
    "TemperateDeciduousForest": WWF_BIOME_COLORS["temperate_broadleaf_mixed"],
    "TemperateGrassland": WWF_BIOME_COLORS["temperate_grassland_savanna"],
    "BorealForest": WWF_BIOME_COLORS["taiga_boreal"],
    "DesertScrub": WWF_BIOME_COLORS["deserts_xeric_shrublands"],
    "Tundra": WWF_BIOME_COLORS["tundra"],
    "PolarIce": WWF_BIOME_COLORS["rock_and_ice"],
}


def biome_color(name: str, fallback_index: int = 0) -> str:
    """Цвет биома по имени Уиттекера; неизвестный — из Paired."""
    if name in BIOME_COLORS:
        return BIOME_COLORS[name]
    return CATEGORICAL_COLORS[fallback_index % len(CATEGORICAL_COLORS)]


# ── Градиентные шкалы (Gradient maps / ColorBrewer) ─────────────────────────

# ColorBrewer PuBu-9 (светло → тёмно-синий): годовые осадки.
PRECIP_STOPS = (
    "#fff7fb", "#ece7f2", "#d0d1e6", "#a6bddb", "#74a9cf",
    "#3690c0", "#0570b0", "#045a8d", "#023858",
)
# ColorBrewer RdYlBu-11, развёрнутая (холод → тепло): температура и возраст коры.
RDYLB10_REVERSED = (
    "#313695", "#4575b4", "#74add1", "#abd9e9", "#e0f3f8", "#ffffbf",
    "#fee090", "#fdae61", "#f46d43", "#d73027", "#a50026",
)
TEMPERATURE_ANCHORS_C = tuple(
    (-40.0 + index * 80.0 / (len(RDYLB10_REVERSED) - 1), color)
    for index, color in enumerate(RDYLB10_REVERSED)
)
# Морской лёд: ColorBrewer Blues-9, развёрнутая (открытая вода → лёд).
ICE_STOPS = (
    "#08306b", "#08519c", "#2171b5", "#4292c6", "#6baed6",
    "#9ecae1", "#c6dbef", "#deebf7", "#f7fbff",
)
# ColorBrewer Paired-12: качественные категории.
CATEGORICAL_COLORS = (
    "#a6cee3", "#1f78b4", "#b2df8a", "#33a02c", "#fb9a99", "#e31a1c",
    "#fdbf6f", "#ff7f00", "#cab2d6", "#6a3d9a", "#ffff99", "#b15928",
)
# ColorBrewer YlGnBu-9: скорость ветра/потока (стрелки).
WIND_SPEED_STOPS = (
    "#ffffd9", "#edf8b1", "#c7e9b4", "#7fcdbb", "#41b6c4",
    "#1d91c0", "#225ea8", "#253494", "#081d58",
)


def precip_color(t: float) -> str:
    return ramp(PRECIP_STOPS, t)


def ice_color(t: float) -> str:
    return ramp(ICE_STOPS, t)


def crust_age_color(t: float) -> str:
    """Возраст коры: молодой (синий) → древний (красный)."""
    return ramp(RDYLB10_REVERSED, t)


def temperature_color(temp_c: float) -> str:
    """Цвет температуры °C по шкале RdYlBu-11 (холод → тепло)."""
    value = float(temp_c)
    anchors = TEMPERATURE_ANCHORS_C
    if value <= anchors[0][0]:
        return anchors[0][1]
    if value >= anchors[-1][0]:
        return anchors[-1][1]
    for (low, low_color), (high, high_color) in zip(anchors, anchors[1:]):
        if low <= value <= high:
            frac = (value - low) / (high - low) if high > low else 0.0
            a = _hex_to_rgb(low_color)
            b = _hex_to_rgb(high_color)
            return _rgb_to_hex(tuple(a[k] + (b[k] - a[k]) * frac for k in range(3)))
    return anchors[-1][1]


# ── Течения (File:Corrientes-oceanicas-en.svg) ──────────────────────────────

CURRENT_COLORS = {"warm": "#ff0000", "cold": "#0000ff", "neutral": "#000000"}

# ── Тип коры плит (File:Plates_tect2_en.svg) ────────────────────────────────

CRUST_COLORS = {
    "continental": "#caa595",
    "oceanic": "#bfcfaf",
    "mixed": "#7fa172",
}

# ── Глифы полей (цвета — из палитр Википедии) ───────────────────────────────

GLYPH_COLORS = {
    "velocity": "#f5a301",  # BSh из легенды Кёппена (тёплый янтарь)
    "wind": "#46a9fa",      # Aw из легенды Кёппена (голубой)
    "current": "#0077ff",   # Am из легенды Кёппена (синий)
}

# Вода/суша на схематичных картах (Gradient maps: вода #FFFFFF, суша без
# значения #E0E0E0, границы #646464; для панели воды используются оттенки
# Topographic maps).
MAP_OCEAN_FILL = "#b9e3ff"
MAP_LAND_FILL = TOPO_LAND_UNDEFINED
OPPOSITE_ARROW_COLOR = "#e41a1c"  # ColorBrewer Set1-9 (Gradient maps)
