#!/usr/bin/env python3
"""T-LF-06: terrain-flow registry/config + привязка к height/slope/landform_class.

Проверяет W-LF3:
- реестр terrain-flow плагинов (детерминированный порядок, дубликат id — ошибка);
- конфиг с параметрами из PlanetParams/override (--set);
- 5 существующих плагинов читают landform_class опционально: default None
  воспроизводит прежнее поведение побитово;
- класс mountain через registry даёт тот же эффект, что прежний mountain ridge;
- регрессия полного ветрового прохода (test_terrain_wind.py не изменён).
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import terrain_flow, wind
from planetgen.params import PlanetParams

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def _inputs(ny: int = 18, nx: int = 36):
    lat = np.linspace(85, -85, ny)
    t = 15 - 30 * (np.sin(np.radians(lat))[:, None] ** 2)
    t = np.broadcast_to(t, (ny, nx)).copy()
    water = np.zeros((ny, nx), dtype=bool)
    mountains = np.zeros((ny, nx), dtype=float)
    mountains[:, 10:14] = 4000.0  # meridional ridge
    ridge = np.zeros((ny, nx), dtype=bool)
    ridge[:, 10:14] = True
    return lat, t, water, mountains, ridge


def _speed(result) -> np.ndarray:
    return np.hypot(result["u"], result["v"])


def _derivatives(height: np.ndarray, radius: float):
    ny, nx = height.shape
    dx_m = 2.0 * np.pi * radius / nx
    dy_m = np.pi * radius / ny
    dh_dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) / (2.0 * dx_m)
    dh_dy = -((np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) / (2.0 * dy_m))
    return dh_dx, dh_dy, np.hypot(dh_dx, dh_dy)


def main() -> int:
    lat, t, water, mountains, ridge = _inputs()
    ny, nx = t.shape

    # ── 1. Реестр: 5 штатных плагинов, порядок детерминирован ────────────────
    registry = terrain_flow.default_registry()
    ids = registry.ids()
    expected_ids = [
        "terrain.mountain_barrier",
        "terrain.hill_slope_drag",
        "terrain.depression_channeling",
        "terrain.low_level_blocking",
        "terrain.orographic_gwd",
    ]
    check("T-LF-06 registry: 5 штатных плагинов", len(ids) == 5, str(ids))
    check("T-LF-06 registry: порядок фиксирован", ids == expected_ids, str(ids))
    built = terrain_flow.default_terrain_flow_plugins()
    check("T-LF-06 registry build: тот же порядок",
          [plugin.id for plugin in built] == expected_ids,
          str([plugin.id for plugin in built]))
    check("T-LF-06 registry get",
          registry.get("terrain.mountain_barrier") is terrain_flow.MountainBarrierPlugin)

    duplicate_raises = False
    try:
        registry.register(terrain_flow.MountainBarrierPlugin)
    except ValueError:
        duplicate_raises = True
    check("T-LF-06 registry: дубликат id -> ValueError", duplicate_raises)

    subset = terrain_flow.TerrainFlowRegistry()
    subset.register(terrain_flow.OrographicGravityWaveDragPlugin)
    check("T-LF-06 registry: подмножество собирается",
          [p.id for p in subset.build()] == ["terrain.orographic_gwd"])

    # ── 2. Конфиг: дефолты = прежние константы, отключение работает ──────────
    config = terrain_flow.TerrainFlowConfig()
    params = PlanetParams()
    check("T-LF-06 config: from_params(defaults) == defaults",
          terrain_flow.TerrainFlowConfig.from_params(params) == config,
          f"{terrain_flow.TerrainFlowConfig.from_params(params)!r}")
    check("T-LF-06 config: enabled=False -> пустой список плагинов",
          terrain_flow.default_terrain_flow_plugins(
              terrain_flow.TerrainFlowConfig(enabled=False)) == [])

    # Параметры из PlanetParams и override через --set/set_field.
    params.set_field("terrain_drag_coeff", "0.0")
    check("T-LF-06 params override: set_field terrain_drag_coeff",
          terrain_flow.TerrainFlowConfig.from_params(params).drag_coeff == 0.0,
          repr(params.terrain_drag_coeff))
    check("T-LF-06 params: to_dict содержит terrainFlow",
          "terrainFlow" in PlanetParams().to_dict(),
          str(sorted(PlanetParams().to_dict())))
    bad = PlanetParams(terrain_stability_n=-1.0)
    invalid_raises = False
    try:
        bad.validate()
    except ValueError:
        invalid_raises = True
    check("T-LF-06 params: невалидный коэффициент -> ValueError", invalid_raises)

    # ── 3. Backward compatible: landform_class=None = прежнее поведение ─────
    radius = wind.EARTH_RADIUS_M
    dh_dx, dh_dy, slope = _derivatives(mountains, radius)
    for plugin in built:
        u_old = np.full((ny, nx), 5.0)
        v_old = np.zeros((ny, nx))
        u_new = u_old.copy()
        v_new = v_old.copy()
        info_old = plugin.apply(u_old, v_old, height_m=mountains, slope=slope,
                                dh_dx=dh_dx, dh_dy=dh_dy, lat_deg=lat)
        info_new = plugin.apply(u_new, v_new, height_m=mountains, slope=slope,
                                dh_dx=dh_dx, dh_dy=dh_dy, lat_deg=lat,
                                landform_class=None)
        check(f"T-LF-06 {plugin.name}: default None = прежнее поведение",
              np.array_equal(u_old, u_new) and np.array_equal(v_old, v_new)
              and info_old == info_new)

    # ── 4. Класс mountain через registry = прежний mountain ridge ────────────
    base = wind.thermal_wind(t, water, lat, height_m=mountains,
                             terrain_influence=False)
    agnostic = wind.thermal_wind(t, water, lat, height_m=mountains,
                                 terrain_influence=True)
    class_mountain = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=np.where(ridge, terrain_flow.LandformClass.MOUNTAIN,
                                terrain_flow.LandformClass.NONE))
    class_mountain_scalar = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=int(terrain_flow.LandformClass.MOUNTAIN))
    class_mountain_full = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=np.full((ny, nx),
                               int(terrain_flow.LandformClass.MOUNTAIN)))
    class_none = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=np.zeros((ny, nx), dtype=np.int64))

    base_speed = _speed(base)
    agnostic_speed = _speed(agnostic)
    check("T-LF-06 mountain ridge снижает скорость (регрессия)",
          agnostic_speed[ridge].mean() < base_speed[ridge].mean(),
          f"base={base_speed[ridge].mean():.3f} agnostic={agnostic_speed[ridge].mean():.3f}")
    check("T-LF-06 класс mountain: скаляр транслируется",
          np.array_equal(class_mountain_scalar["u"], class_mountain_full["u"])
          and np.array_equal(class_mountain_scalar["v"], class_mountain_full["v"]))
    check("T-LF-06 класс mountain снижает скорость на хребте",
          _speed(class_mountain)[ridge].mean() < base_speed[ridge].mean(),
          f"base={base_speed[ridge].mean():.3f} "
          f"class={_speed(class_mountain)[ridge].mean():.3f}")
    check("T-LF-06 вне класса эффект не применяется",
          np.array_equal(class_mountain["u"][~ridge], base["u"][~ridge])
          and np.array_equal(class_mountain["v"][~ridge], base["v"][~ridge]))
    check("T-LF-06 класс none = без terrain-эффектов",
          np.array_equal(class_none["u"], base["u"])
          and np.array_equal(class_none["v"], base["v"]))
    check("T-LF-06 диагностика: класс применён",
          class_mountain["terrainInfluence"].get("landformClassApplied") is True
          and agnostic["terrainInfluence"].get("landformClassApplied") is False,
          str(class_mountain["terrainInfluence"].get("landformClassApplied")))

    # Плагины, принимающие класс mountain, через registry дают ровно прежний
    # эффект: привязка не меняет их физику, только включается по классу.
    elevated_registry = terrain_flow.TerrainFlowRegistry()
    for factory in (terrain_flow.MountainBarrierPlugin,
                    terrain_flow.HillSlopeDragPlugin,
                    terrain_flow.LowLevelBlockingPlugin,
                    terrain_flow.OrographicGravityWaveDragPlugin):
        elevated_registry.register(factory)
    u_in = np.full((ny, nx), 5.0)
    v_in = np.zeros((ny, nx))
    agn_elev = wind.apply_terrain_flow(u_in, v_in, mountains, lat,
                                      radius=radius, registry=elevated_registry)
    cls_elev = wind.apply_terrain_flow(
        u_in, v_in, mountains, lat, radius=radius, registry=elevated_registry,
        landform_class=np.full((ny, nx),
                               int(terrain_flow.LandformClass.MOUNTAIN)))
    check("T-LF-06 класс mountain = agnostic для принимающих плагинов",
          np.array_equal(agn_elev[0], cls_elev[0])
          and np.array_equal(agn_elev[1], cls_elev[1]))
    depression = next(d for d in class_mountain["terrainInfluence"]["plugins"]
                      if d["id"] == "terrain.depression_channeling")
    check("T-LF-06 depression привязана к низким классам, не к mountain",
          depression["classFraction"] == 0.0
          and depression["maxUphillFactor"] == 0.0, str(depression))

    # Класс hill: срабатывает только HillSlopeDrag -> меньше гашения.
    class_hill = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=np.where(ridge, terrain_flow.LandformClass.HILL,
                                terrain_flow.LandformClass.NONE))
    check("T-LF-06 привязка по классу различает плагины (hill vs mountain)",
          _speed(class_hill)[ridge].mean() >= _speed(class_mountain)[ridge].mean(),
          f"hill={_speed(class_hill)[ridge].mean():.3f} "
          f"mountain={_speed(class_mountain)[ridge].mean():.3f}")

    # ── 5. Конфиг из PlanetParams управляет ветром ──────────────────────────
    no_drag = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        terrain_params={"terrain_drag_coeff": 0.0})
    check("T-LF-06 override drag_coeff=0 ослабляет гашение",
          _speed(no_drag)[ridge].mean() > agnostic_speed[ridge].mean(),
          f"no_drag={_speed(no_drag)[ridge].mean():.3f} "
          f"default={agnostic_speed[ridge].mean():.3f}")
    disabled = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        terrain_params={"terrain_flow_enabled": False})
    check("T-LF-06 terrain_flow_enabled=False = без влияния",
          np.array_equal(disabled["u"], base["u"])
          and np.array_equal(disabled["v"], base["v"]))
    binding_off = wind.thermal_wind(
        t, water, lat, height_m=mountains, terrain_influence=True,
        landform_class=np.zeros((ny, nx), dtype=np.int64),
        terrain_params={"terrain_flow_class_binding": False})
    check("T-LF-06 class_binding=False игнорирует класс",
          np.array_equal(binding_off["u"], agnostic["u"])
          and np.array_equal(binding_off["v"], agnostic["v"]))

    # ── 6. Валидация landform_class ──────────────────────────────────────────
    for name, bad_class in (
            ("форма не совпадает", np.zeros((ny, nx - 1), dtype=np.int64)),
            ("bool", np.zeros((ny, nx), dtype=bool)),
            ("нецелые коды", np.full((ny, nx), 1.5)),
            ("NaN", np.full((ny, nx), np.nan))):
        raises = False
        try:
            wind.apply_terrain_flow(np.zeros((ny, nx)), np.zeros((ny, nx)),
                                    mountains, lat, radius=radius,
                                    landform_class=bad_class)
        except ValueError:
            raises = True
        check(f"T-LF-06 landform_class: {name} -> ValueError", raises)

    # ── 7. Детерминизм и диагностика реестра ────────────────────────────────
    ridge_class = np.where(ridge, terrain_flow.LandformClass.MOUNTAIN,
                           terrain_flow.LandformClass.NONE)
    first = wind.apply_terrain_flow(np.full((ny, nx), 5.0), np.zeros((ny, nx)),
                                    mountains, lat, radius=radius,
                                    landform_class=ridge_class)
    second = wind.apply_terrain_flow(np.full((ny, nx), 5.0), np.zeros((ny, nx)),
                                     mountains, lat, radius=radius,
                                     landform_class=ridge_class)
    check("T-LF-06 детерминизм: два прогона идентичны",
          np.array_equal(first[0], second[0])
          and np.array_equal(first[1], second[1])
          and first[2] == second[2])
    barrier = next(d for d in first[2]["plugins"]
                   if d["id"] == "terrain.mountain_barrier")
    check("T-LF-06 classFraction диагностика",
          abs(barrier["classFraction"] - float(np.mean(ridge))) < 1e-12,
          repr(barrier.get("classFraction")))

    # ── 8. Реестр не меняет прежний результат ────────────────────────────────
    legacy_plugins = [
        terrain_flow.MountainBarrierPlugin(block_height_m=3000.0, drag_coeff=0.35),
        terrain_flow.HillSlopeDragPlugin(slope_coeff=0.15),
        terrain_flow.DepressionBasinChannelPlugin(channel_coeff=0.10),
        terrain_flow.LowLevelBlockingPlugin(stability_n=0.012, coeff=0.8),
        terrain_flow.OrographicGravityWaveDragPlugin(stability_n=0.012,
                                                    coeff=0.015),
    ]
    u_a = np.full((ny, nx), 5.0)
    v_a = np.zeros((ny, nx))
    u_b = u_a.copy()
    v_b = v_a.copy()
    legacy = terrain_flow.apply_terrain_flow_plugins(
        u_a, v_a, height_m=mountains, lat_deg=lat, radius=radius,
        plugins=legacy_plugins)
    registry_out = terrain_flow.apply_terrain_flow_plugins(
        u_b, v_b, height_m=mountains, lat_deg=lat, radius=radius,
        plugins=terrain_flow.default_terrain_flow_plugins())
    check("T-LF-06 registry build = прежний набор плагинов",
          np.array_equal(legacy[0], registry_out[0])
          and np.array_equal(legacy[1], registry_out[1]))

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
