"""Общие климатические конвенции."""

from __future__ import annotations

import numpy as np


def hemisphere_sign(lat_deg):
    """Знак полушария для сезонной/геофизической конвенции.

    Правило (D0-3, фиксированное): lat == 0 -> +1 (северное полушарие).
    Для lat > 0 -> +1, для lat < 0 -> -1. Возвращает массив той же формы,
    что и вход (или скаляр для скаляра).
    """
    lat = np.asarray(lat_deg, dtype=float)
    sign = np.where(lat >= 0.0, 1.0, -1.0)
    if sign.ndim == 0:
        return float(sign)
    return sign
