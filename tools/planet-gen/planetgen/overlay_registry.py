"""Реестр оверлеев — единственный источник правды для источников, слоёв,
порядка и кнопок карты (страница превью живёт в отдельном проекте
topology_preview_old, W:/Repositories/topology_preview_old/planetgen_preview).

Провенанс: строки 40-323 planetgen/showcase.py на коммите 2c5a785 ветки
topology (Riftfall-The-Lazarus-Protocol), вынесены при разделении генератора
планеты и браузерного интерфейса (2026-12-06). Оригинал страницы — в архиве;
при правке реестра синхронизируйте обе копии.

Генератор использует реестр для записи geojson-слоёв (graticule, manifest
климатических слоёв) — это часть пайплайна данных, а не интерфейса.
Цвета данных — из палитры Википедии (`wiki_palette`).
"""
from . import wiki_palette as _wp
def _meridian_feature(lon: float) -> dict:
    """Линия меридиана с частым шагом на полной широте −90…90°.

    Та же причина, что у `_axis_feature`: на перспективном глобусе отрезки
    проводятся между спроецированными вершинами, и редкие точки дают хорду
    сквозь шар. Шаг 2° кладёт линию на поверхность. Диапазон — полная сфера
    [А] (FULLSPHERE-01, 2026-12-07): концевые точки на точных полюсах —
    легитимные данные линии (линия, как берег, заканчивается в точке полюса;
    «клин» — артефакт заливки полигона, а меридиан — LineString). Рисовать
    их или прятать под шапкой — решение потребителя.
    """
    return {
        "type": "Feature",
        "properties": {"kind": "meridian"},
        "geometry": {"type": "LineString",
                     "coordinates": [[lon, lat] for lat in range(-90, 91, 2)]},
    }


def _parallel_feature(lat: float) -> dict:
    """Параллель с частым шагом: хорды сквозь шар не годятся и здесь."""
    return {
        "type": "Feature",
        "properties": {"kind": "parallel"},
        "geometry": {"type": "LineString",
                     "coordinates": [[lon, lat] for lon in range(-180, 181, 2)]},
    }


# ---------------------------------------------------------------------------
# Реестр оверлеев — единственный источник правды для источников, слоёв,
# порядка и кнопок. Одна запись может дать несколько слоёв MapLibre (вода —
# озёра и реки), но одну кнопку. Всё, что произведено отдельно (климат и
# прочие карты), добавляется записью в maps/overlays.json без правки страницы.
#
# Поля записи:
#   id          — имя источника, слоёв и кнопки;
#   group       — группа в панели (surface/shading/hydro/graticule/spin/…);
#   order       — глобальный порядок снизу вверх (полосы: 100 поверхность,
#                 200 рельеф, 300 климат, 500 вода, 600 сетка, 700 спин);
#   source      — kind=file|inline|generated; file — имя файла в maps/;
#   layers      — слои MapLibre, source подставляется из source.id;
#   button      — kind=none|toggle|checkbox, default, viewerKey;
#   properties  — карта «смысл → имя поля фичи» (для produced-слоёв);
#   hideInPolar — прятать в полярном виде (сетка под шапкой);
#   embed       — встраивать GeoJSON в страницу для file://.
# ---------------------------------------------------------------------------

BASE_STYLE = {
    "version": 8,
    "name": "Riftfall planet",
    "projection": {"type": "vertical-perspective"},
    "sources": {},
    "layers": [
        {"id": "space", "type": "background",
         "paint": {"background-color": "#05080d"}},
        {"id": "ocean", "type": "background",
         "paint": {"background-color": "#0b2743"}},
    ],
}

OVERLAY_REGISTRY = [
    {
        "id": "relief",
        "group": "surface",
        "label": "Рельеф",
        "order": 100,
        "source": {"id": "relief", "kind": "file", "file": "relief.geojson"},
        "properties": {"color": "color", "level": "levelM"},
        "layers": [
            {"id": "relief", "type": "fill",
             # Единый источник relief.geojson содержит и глобус, и полярные
             # фичи (polar: true). MapLibre не рисует за ±85°, поэтому polar
             # отфильтровываем: их рисует кастомный слой капа из ТОГО ЖЕ файла.
             "filter": ["!=", ["get", "polar"], True],
             "layout": {"fill-sort-key": ["get", "levelM"]},
             "paint": {"fill-color": ["get", "color"],
                       "fill-antialias": False}},
        ],
        "button": {"kind": "none", "default": True},
        "embed": True,
    },
    {
        "id": "plates",
        "group": "surface",
        "label": "Плиты",
        "order": 110,
        "source": {"id": "plates", "kind": "file", "file": "plates.geojson"},
        "properties": {"color": "crust"},
        "layers": [
            {"id": "plates", "type": "fill",
             "layout": {"visibility": "none"},
             "paint": {
                 "fill-color": ["match", ["get", "crust"],
                                "continental", _wp.CRUST_COLORS["continental"],
                                "oceanic", _wp.CRUST_COLORS["oceanic"],
                                _wp.CRUST_COLORS["mixed"]],
                 "fill-opacity": 0.85,
                 "fill-outline-color": "#0d141c",
             }},
        ],
        "button": {"kind": "toggle", "default": False,
                   "viewerKey": "showPlates"},
        "embed": True,
    },
    {
        "id": "hillshade",
        "group": "shading",
        "label": "Рельефный шейдинг",
        "order": 200,
        "source": {"id": "hillshade", "kind": "file",
                   "file": "relief-hillshade.geojson"},
        "properties": {"color": "color", "level": "level"},
        "layers": [
            {"id": "hillshade", "type": "fill",
             "filter": ["!=", ["get", "polar"], True],
             # Дефолт ON [А]: одна кнопка включает тень и на сфере, и на капе.
             "layout": {"visibility": "visible"},
             "paint": {"fill-color": "#0b1220", "fill-opacity": 0.05}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "hillshade"},
        "embed": True,
    },
    {
        "id": "water",
        "group": "hydro",
        "label": "Вода",
        "order": 500,
        "source": {"id": "water", "kind": "file", "file": "water.geojson"},
        "properties": {"color": "color", "level": "level"},
        "layers": [
            {"id": "lakes", "type": "circle",
             "filter": ["==", ["get", "kind"], "lake"],
             "paint": {"circle-color": _wp.TOPO_WATER, "circle-opacity": 0.9,
                       "circle-radius": ["interpolate", ["linear"], ["zoom"],
                                         0, 1.5, 4, 4, 8, 10]}},
            {"id": "rivers", "type": "line",
             "filter": ["==", ["get", "kind"], "river"],
             "layout": {"line-cap": "round", "line-join": "round"},
             "paint": {"line-color": _wp.TOPO_WATER,
                       "line-width": ["interpolate", ["linear"], ["zoom"],
                                      0, 0.6, 4, 1.6, 8, 3.0]}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "showWater"},
        "embed": True,
    },
    {
        "id": "coast",
        "group": "hydro",
        "label": "Контур земли",
        "order": 510,
        "source": {"id": "coast", "kind": "file", "file": "coast.geojson"},
        "properties": {"color": "color"},
        "layers": [
            {"id": "coast", "type": "line",
             "filter": ["!=", ["get", "polar"], True],
             "layout": {"line-cap": "round", "line-join": "round"},
             "paint": {"line-color": _wp.TOPO_WATER, "line-width": 1.0}},
        ],
        "button": {"kind": "checkbox", "default": True,
                   "viewerKey": "showCoast"},
        "embed": True,
    },
    {
        "id": "meridians",
        "group": "graticule",
        "label": "Меридианы",
        "order": 600,
        "source": {
            "id": "meridians",
            "kind": "inline",
            "data": {
                "type": "FeatureCollection",
                "features": [_meridian_feature(lon)
                             for lon in range(-180, 180, 15)],
            },
        },
        "properties": {},
        "layers": [
            {"id": "meridians", "type": "line",
             "layout": {"visibility": "visible"},
             "paint": {"line-color": "#9fb3c8", "line-width": 0.8,
                       "line-dasharray": [3, 2], "line-opacity": 0.45}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "showMeridians"},
        "hideInPolar": True,
    },
    {
        "id": "parallels",
        "group": "graticule",
        "label": "Параллели",
        "order": 610,
        "source": {
            "id": "parallels",
            "kind": "inline",
            "data": {
                "type": "FeatureCollection",
                "features": [_parallel_feature(lat)
                             for lat in range(-75, 76, 15)],
            },
        },
        "properties": {},
        "layers": [
            {"id": "parallels", "type": "line",
             "layout": {"visibility": "visible"},
             "paint": {"line-color": "#9fb3c8", "line-width": 0.7,
                       "line-dasharray": [3, 2], "line-opacity": 0.4}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "showParallels"},
        "hideInPolar": True,
    },
    {
        "id": "axis",
        "group": "spin",
        "label": "Ось вращения",
        "order": 700,
        "source": {"id": "spin", "kind": "generated", "generator": "spin"},
        "properties": {},
        "layers": [
            {"id": "axis", "type": "line",
             "filter": ["==", ["get", "kind"], "axis"],
             "layout": {"visibility": "visible"},
             "paint": {"line-color": _wp.GLYPH_COLORS["velocity"], "line-width": 1.2,
                       "line-dasharray": [2, 2], "line-opacity": 0.85}},
            {"id": "poles", "type": "circle",
             "filter": ["==", ["get", "kind"], "pole"],
             "layout": {"visibility": "visible"},
             "paint": {"circle-color": _wp.GLYPH_COLORS["velocity"], "circle-radius": 4.0,
                       "circle-stroke-color": "#1a1a1a",
                       "circle-stroke-width": 1.0}},
        ],
        "button": {"kind": "checkbox", "default": True,
                   "viewerKey": "showAxis"},
    },
    {
        "id": "spin",
        "group": "spin",
        "label": "Спин",
        "order": 710,
        "source": {"id": "spin", "kind": "generated", "generator": "spin"},
        "properties": {},
        "layers": [
            {"id": "spin-equator", "type": "line",
             "filter": ["==", ["get", "kind"], "equator"],
             "layout": {"visibility": "visible"},
             "paint": {"line-color": _wp.GLYPH_COLORS["velocity"], "line-width": 0.9,
                       "line-dasharray": [2, 3], "line-opacity": 0.5}},
            {"id": "spin-arrows", "type": "fill",
             "filter": ["==", ["get", "kind"], "arrow"],
             "layout": {"visibility": "visible"},
             "paint": {"fill-color": ["get", "color"],
                       "fill-opacity": 0.95, "fill-antialias": True}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "showSpin"},
    },
    {
        "id": "velocity",
        "group": "spin",
        "label": "Поле скоростей",
        "order": 720,
        "source": {"id": "velocity", "kind": "file",
                   "file": "velocity-arrows.geojson"},
        "properties": {"color": "color", "speed": "speed",
                       "level": "level", "bearing": "bearing"},
        "layers": [
            {"id": "velocity-stems", "type": "line",
             "filter": ["all", ["==", ["get", "kind"], "vstem"],
                        ["!=", ["get", "polar"], True]],
             "layout": {"visibility": "visible", "line-cap": "round"},
             "paint": {"line-color": ["get", "color"],
                       "line-width": 1.0, "line-opacity": 0.9}},
            {"id": "velocity-heads", "type": "circle",
             "filter": ["all", ["==", ["get", "kind"], "vhead"],
                        ["!=", ["get", "polar"], True]],
             "layout": {"visibility": "visible"},
             "paint": {"circle-color": ["get", "color"],
                       "circle-radius": 2.0, "circle-opacity": 0.9}},
        ],
        "button": {"kind": "toggle", "default": True,
                   "viewerKey": "showVelocity"},
        "embed": True,
    },
]

