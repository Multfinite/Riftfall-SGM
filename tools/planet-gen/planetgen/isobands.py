"""Пояса высот как полигоны изолиний.

Пояс — область `level_k ≤ h < level_k+1`. Рисуется «стопкой»: для каждой нижней
границы берётся область «выше уровня» и заливается цветом пояса, слои идут от
низкого к высокому. Верхний слой перекрывает нижние, поэтому булевы операции над
геометрией не нужны, а дырки (впадины внутри суши) приходят из маршевых
квадратов как внутренние кольца.

Раньше пояса писались прямоугольниками ячеек: файл на 15,5 МБ и ступеньки при
приближении. С изолиниями тот же рельеф занимает единицы мегабайт и остаётся
вектором на любом зуме.
"""

from __future__ import annotations

from . import vector

# Набивка вокруг сетки: значения ниже любого пояса. Сверху и снизу она
# заставляет изолинию у полюса замкнуться, слева и справа — рвёт карту по шву.
# Без неё изолиния, обходящая полюс, начинается и кончается на шве, и замкнуть
# её можно только хордой через всю карту: хорда пересекает саму изолинию, после
# чего заливка врёт на целых континентах.
MOAT = -1.0e9


def _upsample(field, factor: int):
    """Билинейное увеличение узловой сетки (ny+1)x(nx+1) в factor раз.

    Повышает разрешение полигонов изолиний: контур получает в factor раз
    больше точек и перестаёт быть ромбовидным на длинных рёбрах сетки.
    """
    if factor <= 1 or not field:
        return field
    ny = len(field) - 1
    nx = len(field[0]) - 1
    out = []
    for j in range(ny * factor + 1):
        fj = j / factor
        j0 = min(ny - 1, int(fj))
        tj = fj - j0
        row0 = field[j0]
        row1 = field[j0 + 1]
        row = []
        for i in range(nx * factor + 1):
            fi = i / factor
            i0 = min(nx - 1, int(fi))
            ti = fi - i0
            top = row0[i0] * (1 - ti) + row0[i0 + 1] * ti
            bot = row1[i0] * (1 - ti) + row1[i0 + 1] * ti
            row.append(top * (1 - tj) + bot * tj)
        out.append(row)
    return out


def _blur_field(field, passes: int = 2):
    """Box-blur поля высот (3x3) перед контурированием.

    Маршевые квадраты по резкой сетке дают мелкие ступеньки на каждой
    клетке; сглаживание самого поля убирает их в ГЕОМЕТРИИ изолиний
    (координаты точек), а не постфактум в рендере.
    """
    if not field or passes <= 0:
        return field
    ny = len(field)
    nx = len(field[0])
    cur = [list(row) for row in field]
    for _ in range(passes):
        nxt = [[0.0] * nx for _ in range(ny)]
        for j in range(ny):
            jm = max(0, j - 1)
            jp = min(ny - 1, j + 1)
            for i in range(nx):
                im = max(0, i - 1)
                ip = min(nx - 1, i + 1)
                total = 0.0
                for jj in (jm, j, jp):
                    row = cur[jj]
                    total += row[im] + row[i] + row[ip]
                nxt[j][i] = total / 9.0
        cur = nxt
    return cur


def _smooth_ring(ring, passes: int = 2):
    """Сгладить замкнутое кольцо пояса (Чайкин), не выходя за рамку карты.

    Маршевые квадраты дают ступеньки по сетке; угол-срез превращает их в
    плавную изолинию. Координаты зажимаются к [-180,180]x[-90,90], чтобы
    кольцо не оторвалось от края карты.
    """
    if len(ring) < 4:
        return ring
    pts = ring[:-1] if ring[0] == ring[-1] else list(ring)

    def on_frame(pt):
        return (abs(abs(pt[0]) - 180.0) < 1e-9 or abs(abs(pt[1]) - 90.0) < 1e-9)

    for _ in range(passes):
        out = []
        n = len(pts)
        for k in range(n):
            p0, p1 = pts[k], pts[(k + 1) % n]
            q = (p0[0] + (p1[0] - p0[0]) * 0.25, p0[1] + (p1[1] - p0[1]) * 0.25)
            r = (p0[0] + (p1[0] - p0[0]) * 0.75, p0[1] + (p1[1] - p0[1]) * 0.75)
            # Точки на рамке карты не сдвигаем: иначе нижний пояс терял
            # площадь по углам и переставал покрывать карту.
            out.append(p0 if on_frame(p0) else q)
            out.append(p1 if on_frame(p1) else r)
        pts = [(max(-180.0, min(180.0, x)), max(-90.0, min(90.0, y))) for x, y in out]
    return pts + [pts[0]]


def build_bands(field: list[list[float]], nx: int, ny: int, levels,
                width: float = 360.0, height: float = 180.0,
                tolerance_deg: float = 0.06, step: int = 2,
                fine_levels=(0.0,), lat_limit_deg: float = 90.0,
                blur_passes: int = 0, upsample: int = 1,
                base_fallback: bool = True):
    """Возвращает `[(low, high, polygons)]` по возрастанию уровня.

    `step` — прореживание сетки для изолиний: рельеф крупный, шаг в три клетки
    не виден, а работы втрое меньше.

    `fine_levels` считаются по полной сетке: уровень моря задаёт границу суши,
    и на нём прореживание видно сразу — берег в векторе точный, а полоса
    «выше нуля» шла бы по грубой сетке и расходилась с контуром на градусы.
    """
    # Обрезаем область контурирования по широте предела: за ней MapLibre
    # всё равно не рисует, а полигоны, доходящие до полюса, превращаются в
    # вырожденные треугольники — на глобусе это «пирог» из клиньев.
    field, ny, lat_top = _clip_to_latitude(field, nx, ny, lat_limit_deg)
    # Реальное сглаживание поля (по запросу): изолинии получаются плавными
    # кривыми с достаточным числом точек, без ступенек по клеткам.
    if blur_passes:
        field = _blur_field(field, passes=blur_passes)
    if upsample and upsample > 1:
        field = _upsample(field, int(upsample))
        nx *= int(upsample)
        ny *= int(upsample)

    sub, snx, sny = _subsample(field, nx, ny, step)
    coarse = _with_moat(sub, snx, sny)
    segments = vector.segments_for_levels(coarse, snx + 2, sny + 2, levels)

    fine = set(fine_levels or ())
    fine_grid = None
    fine_segments = None
    if fine:
        fine_grid = _with_moat(field, nx, ny)
        fine_segments = vector.segments_for_levels(fine_grid, nx + 2, ny + 2,
                                                   [level for level in levels
                                                    if level in fine])

    bands = []
    for index in range(len(levels) - 1):
        low, high = levels[index], levels[index + 1]
        if low in fine and fine_grid is not None:
            polygons = _polygons(fine_grid, nx, ny, low, fine_segments[low],
                                 width, lat_top, tolerance_deg)
        else:
            polygons = _polygons(coarse, snx, sny, low, segments[low],
                                 width, lat_top, tolerance_deg)
        if not polygons and index == 0 and base_fallback:
            # Ниже минимальной высоты карта «выше уровня» целиком. Всё в
            # градусах, как и остальные полигоны: раньше здесь стояли
            # координаты карты, и в GeoJSON попадала широта 180.
            # Рёбра уплотнены, как у остальных колец: прямоугольник на всю
            # карту на глобусе триангулируется диагональю через диск.
            base = [(-180.0, -lat_top), (180.0, -lat_top),
                    (180.0, lat_top), (-180.0, lat_top),
                    (-180.0, -lat_top)]
            polygons = [[vector.densify_ring(base)]]
        polygons = [[_smooth_ring(ring) for ring in poly] for poly in polygons]
        bands.append((low, high, polygons))
    return bands


def _with_moat(source, nx: int, ny: int):
    """Сетка с полосой `MOAT` по всем четырём краям."""
    row = [MOAT] * (nx + 3)
    return [list(row)] + [[MOAT] + list(values) + [MOAT] for values in source] \
        + [list(row)]


def _polygons(grid, nx: int, ny: int, level, segments, width: float,
              lat_top: float, tolerance_deg: float):
    """Полигоны уровня по сетке с набивкой: шаг считается по самой сетке."""
    step_x = width / nx
    step_y = (lat_top * 2.0) / ny
    return vector.level_polygons(
        grid, nx + 2, ny + 2, level,
        width=step_x * (nx + 2), height=step_y * (ny + 2),
        tolerance_deg=tolerance_deg, segments=segments,
        x_offset=1.0, y_offset=1.0, lat_top=lat_top,
    )


def _clip_to_latitude(field, nx: int, ny: int, limit_deg: float):
    """Оставляет строки между ±limit: за ними рисовать нечего."""
    if limit_deg >= 90.0:
        # Число строк выводим из фактического поля: вызывающий может передать
        # и ny, и ny+1 строк (узлы сетки).
        return field, len(field) - 1, 90.0
    drop = int(round((90.0 - limit_deg) / 180.0 * ny))
    drop = max(0, min(ny // 2, drop))
    clipped = [list(row) for row in field[drop:ny - drop + 1]]
    # Широта верхней строки — та, что вышла после округления до строки:
    # запрошенный предел сдвинул бы всю карту на полстроки.
    return clipped, len(clipped) - 1, 90.0 - drop * 180.0 / ny


def _subsample(field: list[list[float]], nx: int, ny: int, step: int):
    """Прореживание сетки с сохранением последнего узла (полюса и шва)."""
    if step <= 1:
        return [list(row) for row in field], nx, ny
    rows = list(range(0, ny + 1, step))
    cols = list(range(0, nx + 1, step))
    if rows[-1] != ny:
        rows.append(ny)
    if cols[-1] != nx:
        cols.append(nx)
    sub = [[field[j][i] for i in cols] for j in rows]
    return sub, len(cols) - 1, len(rows) - 1
