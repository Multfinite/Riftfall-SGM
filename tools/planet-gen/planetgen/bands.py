"""Пояса высот как точные множества на сетке.

Пояс — `{a ≤ h < b}`. Строится из ячеек: каждая ячейка относится ровно к одному
поясу, поэтому покрытие карты точное по построению, а на шве ничего не рвётся —
тор замкнут в самой сетке.

Почему не изолинии. Изолиния уровня на торе может обойти карту вокруг и не
замкнуться: такая петля не ограничивает площадь, и заливка `evenodd` на ней
не имеет смысла — начинаются двойные попадания. Замкнутые кольца считаются
правильно, но отличить их от незамкнутых заранее нельзя, поэтому заливка
через изолинии отложена до отдельной задачи с отсечением по рамке карты.

Горизонтальные пробеги одной ячейки склеиваются в прямоугольники: соседние
ячейки одного пояса дают один прямоугольник, и файл уменьшается в разы.
"""

from __future__ import annotations


def band_levels(low: float, high: float, step: float) -> list[float]:
    """Границы поясов от `low` до `high` с шагом `step`."""
    if step <= 0:
        raise ValueError("шаг поясов должен быть положительным")
    count = int((high - low) / step)
    return [low + index * step for index in range(count + 1)]


def band_index(value: float, levels: list[float]) -> int | None:
    """Номер пояса для значения: `levels[k] ≤ value < levels[k+1]`."""
    if value < levels[0] or value >= levels[-1]:
        return None
    low, high = 0, len(levels) - 1
    while low + 1 < high:
        middle = (low + high) // 2
        if value < levels[middle]:
            high = middle
        else:
            low = middle
    return low


def bands_from_cells(values: list[list[float]], nx: int, ny: int, levels: list[float]):
    """Возвращает `(пояса, число прямоугольников)`.

    Пояс — список прямоугольников `(x0, y0, x1, y1)` в координатах сетки.
    Значение ячейки берётся по её центру: среднее четырёх узлов.
    """
    per_band: dict[int, list[tuple[float, float, float, float]]] = {}

    for j in range(ny):
        row = values[j]
        below = values[j + 1]
        run_band = None
        run_start = 0
        for i in range(nx):
            center = (row[i] + row[i + 1] + below[i] + below[i + 1]) / 4.0
            band = band_index(center, levels)
            if band != run_band:
                if run_band is not None:
                    per_band.setdefault(run_band, []).append(
                        (float(run_start), float(j), float(i), float(j + 1))
                    )
                run_band = band
                run_start = i
        if run_band is not None:
            per_band.setdefault(run_band, []).append(
                (float(run_start), float(j), float(nx), float(j + 1))
            )

    bands = []
    for band in sorted(per_band):
        bands.append((levels[band], levels[band + 1], per_band[band]))
    return bands, sum(len(rects) for _, _, rects in bands)
