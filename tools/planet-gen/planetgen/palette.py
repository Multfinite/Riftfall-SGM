"""Палитра объёмных глифов полей: базовый оттенок по ТИПУ поля [А].

Решение КВУ-по-умолчанию (OVERLAYS.md §5.1/§5.2): цвет глифа говорит,
ЧТО рисуется — скорость вращения (жёлтый), ветер (бирюзовый), течения
(синий) — а не только какова скорость. Яркость и насыщенность кодируют
величину; направление — ориентацией глифа, retrograde — знаком `sign`.

Базовые оттенки можно переопределить:
- `--set glyph_velocity_color=#ffffff` и т.п. (PlanetParams);
- блок `glyphPalette` в `maps/overlays.json` (манифест).

Старые палитры «бирюза/янтарь = направление» здесь НЕ поддерживаются:
направление вынесено в ориентацию, оттенок закреплён за типом поля.
"""

from __future__ import annotations

# [А] КВУ по умолчанию: жёлтый скорость, бирюза ветер, синий течения.
DEFAULT_GLYPH_PALETTE = {
    "velocity": "#f0d264",
    "wind": "#5ec8d8",
    "current": "#4a90d9",
}

FIELD_TYPES = tuple(DEFAULT_GLYPH_PALETTE)


def normalize_palette(palette: dict | None) -> dict[str, str]:
    """Палитра с проверкой hex; None/неизвестные типы — дефолты [А]."""
    result = dict(DEFAULT_GLYPH_PALETTE)
    for key, value in (palette or {}).items():
        if key not in result:
            continue
        if (not isinstance(value, str) or len(value) != 7
                or not value.startswith("#")
                or any(char not in "0123456789abcdefABCDEF"
                       for char in value[1:])):
            raise ValueError(f"glyphPalette.{key}: ждём #rrggbb, есть {value!r}")
        result[key] = value.lower()
    return result


def _hex_to_rgb(value: str) -> tuple[int, int, int]:
    text = value.lstrip("#")
    return (int(text[0:2], 16), int(text[2:4], 16), int(text[4:6], 16))


def _rgb_to_hex(rgb: tuple[int, int, int]) -> str:
    return "#%02x%02x%02x" % tuple(max(0, min(255, int(round(v)))) for v in rgb)


def field_color(field: str, speed: float, vmax: float,
                palette: dict | None = None) -> str:
    """Цвет глифа: оттенок по типу поля, яркость/насыщенность по скорости.

    `t = speed/vmax` (0..1): от приглушённого (45% базы, нейтральная
    яркость) до полного базового оттенка. Знак скорости НЕ меняет оттенок —
    retrograde кодируется знаком в properties и ориентацией глифа.
    """
    if field not in DEFAULT_GLYPH_PALETTE:
        raise ValueError(f"неизвестный тип поля глифа: {field!r}")
    base = normalize_palette(palette)[field]
    rgb = _hex_to_rgb(base)
    t = 0.0 if vmax <= 0 else min(1.0, max(0.0, float(speed) / float(vmax)))
    # При t=0 — 55% базы, смешанная с нейтральным серым (меньше насыщенность),
    # при t=1 — база. Яркость и насыщенность растут вместе со скоростью.
    muted = tuple(0.55 * channel + 0.45 * 128 for channel in rgb)
    mixed = tuple(low + (high - low) * t for low, high in zip(muted, rgb))
    return _rgb_to_hex(mixed)


def palette_from_params(params) -> dict[str, str]:
    """Палитра из --set-полей PlanetParams (если они есть)."""
    values = {}
    for field in FIELD_TYPES:
        name = f"glyph_{field}_color"
        value = getattr(params, name, None)
        if value:
            values[field] = value
    return normalize_palette(values)
