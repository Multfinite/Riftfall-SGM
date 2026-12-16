"""Разреженный решатель бездивергентной проекции и Пуассона на полигональном меше.

Задача T06 (`docs/plans/polygonal-climate-transition-map.md` §3, §6;
`docs/contracts/climate-mesh-contract.md` §2.2, §5). Решение T01 зафиксировано
контрактом: собственный CG на numpy (`SOLVER_DECISION = "own-cg"`), якоби-
предобусловленный, по разреженным спискам рёбер меша (`edges[].a/b`,
`length_m`, `shared_length_m`), без `scipy.sparse` и без новых зависимостей.

Модуль не знает о физике стадий климата — только линейная алгебра на графе
меша (границы модулей карты §3). Допустимые зависимости — stdlib + numpy.

## Дискретизация (finite volume на графе-двойнике)

Вход — `Mesh` контракта `planet.climate-mesh/1`:

- ячейка `i` имеет площадь `A_i = cells[i].area_m2` (м²);
- ребро `e = (a, b)` (`a < b`, контракт §2.2) имеет длину между центрами
  `L_e = length_m` (м) и длину общей дуальной границы `S_e = shared_length_m`
  (м); проводимость ребра безразмерна: `k_e = S_e / L_e`;
- знак потока по ребру фиксирован: положителен «от `a` к `b`».

Потоковое поле — массив по рёбрам `F` формы `(E,)` в порядке `mesh.edges`
(поток через общую границу, ориентация `a -> b`). Поле по ячейкам — массив
формы `(N,)` (потенциал, дивергенция, правая часть). Формулы:

- матрица инцидентности `B` (`N x E`): `B[i, e] = +1` при `i == b`,
  `-1` при `i == a` (контракт §2.2: входящий поток `+`, выходящий `-`);
- **дивергенция** `divergence(F) = (1 / A_i) * (B F)_i`;
- разность потенциалов на ребре `edge_difference(phi)_e = phi_b - phi_a`;
- физический градиент вдоль ребра `edge_gradient(phi)_e =
  (phi_b - phi_a) / L_e`;
- **градиент в потоковой форме** `gradient(phi)_e = k_e * (phi_b - phi_a)`
  (это поток градиента, `K B^T phi`; `divergence(gradient(phi))` в точности
  равно взвешенному лапласиану);
- **взвешенный лапласиан** (finite-volume, положительно полуопределённый,
  приближает `-Δ_S` на сфере радиуса `R`, единицы 1/м²):
  `weighted_laplacian(phi)_i = (1 / A_i) * Σ_{e~i} k_e * (phi_i - phi_j)`;
- тождества: `div(gradient(phi)) == weighted_laplacian(phi)`,
  `<div F, phi>_A == <F, edge_difference(phi)>` (сопряжённость по
  A-взвешенному скалярному произведению клеток).

## Решатель Пуассона (`poisson_solve`)

Решается `weighted_laplacian(phi) = rhs`, то есть в симметричной форме
`S phi = A * rhs`, где `S = B K B^T` симметрична и положительно
полуопределена. У `S` постоянный нуль-вектор `1` (связный замкнутый граф
сферы); условие разрешимости — `Σ_i A_i * rhs_i = 0`.

Обработка вырожденной моды (константы):

- правая часть всегда приводится к совместимой: из `rhs` вычитается её
  A-взвешенное среднее `c = Σ A rhs / Σ A` (для `rhs = div F` оно равно
  нулю с точностью округления; для произвольного `rhs` это записано в
  результате как `rhs_mean`);
- калибровка потенциала детерминирована: к ответу применяется сдвиг так,
  что `Σ_i A_i * phi_i = 0` (A-взвешенное среднее равно нулю);
- нулевая правая часть (или чисто постоянная после сдвига) даёт ровно
  нулевой потенциал за 0 итераций без обращения к KSP;
- предполагается связный граф (меш `build_mesh` связен); для несвязного
  графа у каждой компоненты своя константа — этот случай не обрабатывается
  и не должен возникать у мешей контракта.

Метод — preconjugate gradient (PCG) с якоби-предобусловливателем
`M = diag(S)` (по умолчанию) или без предобусловливания
(`preconditioner="none"`). Внутренние скалярные произведения считаются
детерминированно (`np.sum` поэлементных произведений, без BLAS-редукций);
порядок операций фиксирован, случайности нет. Критерий остановки — истинная
относительная невязка `||A rhs - S phi||_2 / ||A rhs||_2 <= tol`; у
результата она пересчитывается после выхода из цикла (`rel_residual`).
Значения по умолчанию фиксированы: `DEFAULT_TOL = 1e-10`,
`DEFAULT_MAX_ITER = 2000`.

## Бездивергентная проекция (`project_flux`, `project_velocity`)

Дискретный аналог разложения Гельмгольца в потоковом пространстве:
`F = F' + K B^T phi`, где `div(F') = 0`. Потенциал находится решением
`weighted_laplacian(phi) = divergence(F)` (совместимо автоматически, так как
`Σ_i (B F)_i = 0`), затем `F' = F - gradient(phi)`.
Свойства: `div(F') = 0` с точностью решателя; проекция ортогональна по
`K^{-1}`-взвешенному произведению потоков; идемпотентна; чисто градиентный
поток `gradient(phi)` проецируется в нуль.

Функция тока на графе-двойнике живёт на гранях (треугольниках примальной
триангуляции), которых `Mesh` контракта не хранит; поэтому бездивергентный
поток получается через потенциал Гельмгольца без явных граней. Для ветра
T07 этого достаточно: поток `F'` уже бездивергентен.

## Скорость на центрах ячеек (`velocity_to_flux`, `flux_to_velocity`)

`project_velocity(mesh, velocity)` принимает поле касательных 3D-векторов на
центрах ячеек `(N, 3)` (например, геострофический ветер), переводит его в
потоки на рёбрах усреднением по геодезической (компонента вдоль дуги центра-
центр), проецирует поток бездивергентно и восстанавливает скорость обратно
методом наименьших квадратов по инцидентным рёбрам. Геометрия сферы
используется только в этих вспомогательных преобразованиях; операторы
`divergence/gradient/weighted_laplacian` зависят только от `cells.area_m2` и
`edges.{a,b,length_m,shared_length_m}` (поэтому на синтетической
периодической сетке-тора с равномерными ячейками оператор совпадает с
обычным 5-точечным лапласианом — используется в сверке с FFT).

## Детерминизм и кэш

Результаты двух вызовов с одинаковыми входами побитово совпадают. Геометрия
графа извлекается из `Mesh` один раз и кэшируется по слабой ссылке на объект
меша (`mesh_graph`); предполагается, что геометрия меша после создания не
мутирует. Кэш можно сбросить `clear_cache()`.
"""

from __future__ import annotations

import math
import weakref
from dataclasses import dataclass
from typing import Any

import numpy as np

# ── константы (контракт T01 / решение T06) ─────────────────────────────────
SOLVER_DECISION = "own-cg"      # дублирует mesh.SOLVER_DECISION (контракт §5)
DEFAULT_TOL = 1e-10             # относительная невязка PCG по умолчанию
DEFAULT_MAX_ITER = 2000         # предел итераций PCG по умолчанию
DEFAULT_PRECONDITIONER = "jacobi"
PRECONDITIONERS = ("jacobi", "none")

_EPS_SIN = 1e-12                # порог sin(theta) для геометрии ребра
_MIN_DIAG = 0.0                 # нижняя граница диагонали для якоби


# ── геометрия графа ────────────────────────────────────────────────────────
@dataclass(frozen=True)
class GraphOperators:
    """Кэш геометрии графа меша для finite-volume операторов.

    Поля — массивы numpy, извлечённые из `Mesh` (contract `planet.climate-
    mesh/1`). Порядок рёбер совпадает с `mesh.edges`; ориентация `a -> b`
    задаёт знак потока (контракт §2.2).

    - `n_cells`, `n_edges`: `N`, `E`;
    - `edge_a`, `edge_b`: `int64 (E,)`, концы рёбер (`a`, `b`);
    - `area`: `float64 (N,)`, площади ячеек, м²;
    - `length_m`: `float64 (E,)`, расстояние между центрами, м;
    - `shared_length_m`: `float64 (E,)`, длина общей границы, м;
    - `conductance`: `float64 (E,)`, `k_e = shared_length_m / length_m`;
    - `inv_area`: `float64 (N,)`, `1 / area`;
    - `diag`: `float64 (N,)`, диагональ `S = B K B^T`: `Σ_{e~i} k_e`.
    """

    n_cells: int
    n_edges: int
    edge_a: np.ndarray
    edge_b: np.ndarray
    area: np.ndarray
    length_m: np.ndarray
    shared_length_m: np.ndarray
    conductance: np.ndarray
    inv_area: np.ndarray
    diag: np.ndarray


_GRAPH_CACHE: dict[int, tuple[weakref.ref, GraphOperators]] = {}


def clear_cache() -> None:
    """Сбросить кэш геометрии графов (для тестов/освобождения памяти)."""
    _GRAPH_CACHE.clear()


def _build_graph(mesh: Any) -> GraphOperators:
    cells = list(mesh.cells)
    edges = list(mesh.edges)
    n = len(cells)
    e = len(edges)
    if n <= 0:
        raise ValueError("mesh_graph: пустой меш (N = 0)")
    area = np.fromiter((float(c.area_m2) for c in cells),
                       dtype=np.float64, count=n)
    if not np.all(np.isfinite(area)):
        raise ValueError("mesh_graph: площадь содержит NaN/inf")
    if np.any(area <= 0.0):
        bad = int(np.argmax(area <= 0.0))
        raise ValueError(f"mesh_graph: площадь ячейки {bad} <= 0")
    edge_a = np.fromiter((int(ed.a) for ed in edges),
                         dtype=np.int64, count=e)
    edge_b = np.fromiter((int(ed.b) for ed in edges),
                         dtype=np.int64, count=e)
    length_m = np.fromiter((float(ed.length_m) for ed in edges),
                           dtype=np.float64, count=e)
    shared_m = np.fromiter((float(ed.shared_length_m) for ed in edges),
                           dtype=np.float64, count=e)
    if e:
        if edge_a.min() < 0 or edge_b.min() < 0 \
                or edge_a.max() >= n or edge_b.max() >= n:
            raise ValueError("mesh_graph: индекс ребра вне [0, N)")
        if np.any(edge_a == edge_b):
            raise ValueError("mesh_graph: петля (a == b) в рёбрах")
    if not np.all(np.isfinite(length_m)) or not np.all(np.isfinite(shared_m)):
        raise ValueError("mesh_graph: длина ребра содержит NaN/inf")
    if e and (np.any(length_m <= 0.0) or np.any(shared_m <= 0.0)):
        raise ValueError("mesh_graph: length_m и shared_length_m должны быть > 0")
    conductance = shared_m / length_m if e else np.zeros(0, dtype=np.float64)
    inv_area = 1.0 / area
    if e:
        diag = (np.bincount(edge_a, weights=conductance, minlength=n)
                + np.bincount(edge_b, weights=conductance, minlength=n))
    else:
        diag = np.zeros(n, dtype=np.float64)
    return GraphOperators(
        n_cells=n, n_edges=e,
        edge_a=edge_a, edge_b=edge_b,
        area=area, length_m=length_m, shared_length_m=shared_m,
        conductance=conductance, inv_area=inv_area, diag=diag,
    )


def mesh_graph(mesh: Any) -> GraphOperators:
    """Вернуть (и закэшировать) геометрию графа для `Mesh` или `GraphOperators`.

    Если передан уже `GraphOperators`, он возвращается как есть. Кэш хранит
    слабую ссылку на меш; при изменении числа ячеек/рёбер пересчитывается.
    """
    if isinstance(mesh, GraphOperators):
        return mesh
    key = id(mesh)
    entry = _GRAPH_CACHE.get(key)
    if entry is not None:
        ref, ops = entry
        if ref() is mesh and len(mesh.cells) == ops.n_cells \
                and len(mesh.edges) == ops.n_edges:
            return ops
    ops = _build_graph(mesh)
    try:
        def _drop(ref: weakref.ref, _key: int = key) -> None:
            cur = _GRAPH_CACHE.get(_key)
            if cur is not None and cur[0] is ref:
                _GRAPH_CACHE.pop(_key, None)
        _GRAPH_CACHE[key] = (weakref.ref(mesh, _drop), ops)
    except TypeError:
        # объект не поддерживает слабые ссылки — просто не кэшируем
        pass
    return ops


def _as_ops(mesh_or_ops: Any) -> GraphOperators:
    if isinstance(mesh_or_ops, GraphOperators):
        return mesh_or_ops
    return mesh_graph(mesh_or_ops)


# ── finite-volume операторы ────────────────────────────────────────────────
def _validate_cell_field(ops: GraphOperators, values: Any, name: str) -> np.ndarray:
    arr = np.asarray(values, dtype=np.float64)
    if arr.shape != (ops.n_cells,):
        raise ValueError(
            f"{name}: форма {arr.shape}, ожидается ({ops.n_cells},)")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _validate_edge_field(ops: GraphOperators, values: Any, name: str) -> np.ndarray:
    arr = np.asarray(values, dtype=np.float64)
    if arr.shape != (ops.n_edges,):
        raise ValueError(
            f"{name}: форма {arr.shape}, ожидается ({ops.n_edges},)")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _incidence_apply(ops: GraphOperators, flux: np.ndarray) -> np.ndarray:
    """`B F`: сумма входящих (+) минус выходящих (-) потоков по ячейкам."""
    if ops.n_edges == 0:
        return np.zeros(ops.n_cells, dtype=np.float64)
    return (np.bincount(ops.edge_b, weights=flux, minlength=ops.n_cells)
            - np.bincount(ops.edge_a, weights=flux, minlength=ops.n_cells))


def divergence(mesh_or_ops: Any, flux: Any) -> np.ndarray:
    """Дивергенция потокового поля `F` (поток на ребро, знак `a -> b`).

    `divergence(F)_i = (1 / A_i) * (B F)_i`; `F` — массив `(E,)` в порядке
    `mesh.edges`. Возвращает `(N,)`. Сумма `Σ A_i * div_i = 0` (замкнутый
    граф, консервативность).
    """
    ops = _as_ops(mesh_or_ops)
    f = _validate_edge_field(ops, flux, "flux")
    return _incidence_apply(ops, f) * ops.inv_area


def edge_difference(mesh_or_ops: Any, phi: Any) -> np.ndarray:
    """Разности потенциала на рёбрах `(E,)`: `phi[b] - phi[a]` (`B^T phi`)."""
    ops = _as_ops(mesh_or_ops)
    p = _validate_cell_field(ops, phi, "phi")
    if ops.n_edges == 0:
        return np.zeros(0, dtype=np.float64)
    return p[ops.edge_b] - p[ops.edge_a]


def edge_gradient(mesh_or_ops: Any, phi: Any) -> np.ndarray:
    """Разностный градиент вдоль ребра `(E,)`: `(phi[b] - phi[a]) / L_e`."""
    ops = _as_ops(mesh_or_ops)
    diff = edge_difference(ops, phi)
    if ops.n_edges == 0:
        return diff
    return diff / ops.length_m


def gradient(mesh_or_ops: Any, phi: Any) -> np.ndarray:
    """Градиент потенциала в потоковой форме `(E,)`: `K B^T phi`.

    `gradient(phi)_e = k_e * (phi_b - phi_a)` — поток градиента через ребро
    (ориентация `a -> b`). Тогда `divergence(gradient(phi))` в точности
    совпадает с `weighted_laplacian(phi)`.
    """
    ops = _as_ops(mesh_or_ops)
    diff = edge_difference(ops, phi)
    if ops.n_edges == 0:
        return diff
    return ops.conductance * diff


def weighted_laplacian(mesh_or_ops: Any, phi: Any) -> np.ndarray:
    """Взвешенный графовый лапласиан finite-volume («−Δ_S»), `(N,)`.

    `L phi_i = (1 / A_i) * Σ_{e~i} k_e * (phi_i - phi_j)`, симметричен по
    A-взвешенному произведению, положительно полуопределён; константа — нуль-
    мода (`L * const = 0`). Аппроксимирует `-Δ_S` на сфере радиуса `R`
    (единицы 1/м²).
    """
    ops = _as_ops(mesh_or_ops)
    p = _validate_cell_field(ops, phi, "phi")
    if ops.n_edges == 0:
        return np.zeros(ops.n_cells, dtype=np.float64)
    diff = p[ops.edge_b] - p[ops.edge_a]
    w = ops.conductance * diff
    raw = (np.bincount(ops.edge_b, weights=w, minlength=ops.n_cells)
           - np.bincount(ops.edge_a, weights=w, minlength=ops.n_cells))
    return raw * ops.inv_area


# псевдоним для читаемости вызовов
laplacian = weighted_laplacian


# ── решатель Пуассона (собственный PCG на numpy) ───────────────────────────
def _dot(a: np.ndarray, b: np.ndarray) -> float:
    """Детерминированное скалярное произведение (без BLAS-редукций)."""
    return float(np.sum(a * b))


def _norm(a: np.ndarray) -> float:
    return math.sqrt(max(0.0, _dot(a, a)))


def _apply_s(ops: GraphOperators, x: np.ndarray) -> np.ndarray:
    """`S x = B K B^T x` — симметричный лапласиан без деления на площадь."""
    if ops.n_edges == 0:
        return np.zeros(ops.n_cells, dtype=np.float64)
    diff = x[ops.edge_b] - x[ops.edge_a]
    w = ops.conductance * diff
    return (np.bincount(ops.edge_b, weights=w, minlength=ops.n_cells)
            - np.bincount(ops.edge_a, weights=w, minlength=ops.n_cells))


def _validate_solver_params(tol: float, max_iter: int,
                            preconditioner: str) -> tuple[float, int, str]:
    tol_f = float(tol)
    if not math.isfinite(tol_f) or tol_f <= 0.0:
        raise ValueError(f"tol должен быть > 0 и конечным: {tol}")
    if int(max_iter) != max_iter or int(max_iter) < 0:
        raise ValueError(f"max_iter должен быть целым >= 0: {max_iter}")
    max_iter_i = int(max_iter)
    prec = str(preconditioner)
    if prec not in PRECONDITIONERS:
        raise ValueError(
            f"preconditioner {preconditioner!r}: ожидается одно из "
            f"{PRECONDITIONERS}")
    return tol_f, max_iter_i, prec


def poisson_solve(mesh_or_ops: Any, rhs: Any, *,
                  tol: float = DEFAULT_TOL,
                  max_iter: int = DEFAULT_MAX_ITER,
                  preconditioner: str = DEFAULT_PRECONDITIONER,
                  x0: Any = None) -> dict:
    """Решить `weighted_laplacian(phi) = rhs` собственным PCG (якоби).

    Входы:
    - `mesh_or_ops` — `Mesh` (или заранее построенный `GraphOperators`);
    - `rhs` — массив `(N,)`, правая часть; конечный;
    - `tol` — относительная невязка остановки (по умолчанию `1e-10`);
    - `max_iter` — максимум итераций (по умолчанию `2000`);
    - `preconditioner` — `"jacobi"` (по умолчанию) или `"none"`;
    - `x0` — необязательное начальное приближение `(N,)` (по умолчанию 0).

    Вырожденная мода (константа) обрабатывается детерминированно: `rhs`
    сдвигается на своё A-взвешенное среднее `c = Σ A rhs / Σ A` до
    совместимой правой части (внутри решается `S phi = A (rhs - c)`), а
    ответ калибруется так, что его A-взвешенное среднее равно нулю. При
    `rhs = 0` (или постоянном `rhs`) возвращается ровно нулевой потенциал за
    0 итераций.

    Возвращает словарь:
    - `phi` — `(N,)` потенциал (A-взвешенное среднее 0);
    - `iterations` — число выполненных итераций PCG;
    - `rel_residual` — истинная относительная невязка `||f - S phi|| / ||f||`
      (`f = A (rhs - c)`), пересчитанная после выхода из цикла;
    - `converged` — `rel_residual <= tol`;
    - `rhs_mean` — `c`, снятая несовместимая A-взвешенная средняя часть;
    - `residual_norm`, `rhs_norm` — абсолютные нормы (евклидовы);
    - `method` — `"cg-jacobi"` / `"cg"`; `tol`, `max_iter` — параметры.
    """
    ops = _as_ops(mesh_or_ops)
    rhs_arr = _validate_cell_field(ops, rhs, "rhs")
    tol_f, max_iter_i, prec = _validate_solver_params(
        tol, max_iter, preconditioner)
    n = ops.n_cells
    if x0 is not None:
        x = _validate_cell_field(ops, x0, "x0").copy()
    else:
        x = np.zeros(n, dtype=np.float64)

    area_sum = float(np.sum(ops.area))
    rhs_mean = float(np.sum(ops.area * rhs_arr) / area_sum)
    # совместимая правая часть: A-взвешенное среднее вычтено
    rhs_eff = rhs_arr - rhs_mean
    # чисто постоянная правая часть (в пределах округления) — вырожденная
    # нуль-мода: после снятия среднего остаётся только шум ~eps, который
    # нельзя усиливать делением на малые собственные числа
    scale_rhs = max(float(np.max(np.abs(rhs_arr))), abs(rhs_mean), 1e-300)
    if float(np.max(np.abs(rhs_eff))) <= (64.0 * np.finfo(np.float64).eps
                                          * scale_rhs):
        rhs_eff = np.zeros_like(rhs_eff)
    f = ops.area * rhs_eff
    bnorm = _norm(f)
    method = "cg-jacobi" if prec == "jacobi" else "cg"

    if bnorm == 0.0:
        phi = np.zeros(n, dtype=np.float64)
        return {
            "phi": phi,
            "iterations": 0,
            "rel_residual": 0.0,
            "converged": True,
            "rhs_mean": rhs_mean,
            "residual_norm": 0.0,
            "rhs_norm": 0.0,
            "method": method,
            "tol": tol_f,
            "max_iter": max_iter_i,
        }

    if prec == "jacobi":
        inv_diag = np.where(ops.diag > _MIN_DIAG, 1.0 / ops.diag, 0.0)
    else:
        inv_diag = None

    def apply_precond(v: np.ndarray) -> np.ndarray:
        if inv_diag is None:
            return v.copy()
        return v * inv_diag

    r = f - _apply_s(ops, x)
    rnorm = _norm(r)
    it = 0
    converged_early = False
    if rnorm <= tol_f * bnorm:
        converged_early = True
    else:
        z = apply_precond(r)
        p = z.copy()
        rz = _dot(r, z)
        while it < max_iter_i:
            ap = _apply_s(ops, p)
            pap = _dot(p, ap)
            if pap <= 0.0:
                # обрыв PCG (не должен случаться для положительно
                # полуопределённого S на совместимой правой части)
                break
            alpha = rz / pap
            x = x + alpha * p
            r = r - alpha * ap
            it += 1
            if _norm(r) <= tol_f * bnorm:
                break
            z = apply_precond(r)
            rz_new = _dot(r, z)
            if rz == 0.0:
                break
            beta = rz_new / rz
            p = z + beta * p
            rz = rz_new

    # калибровка нуль-моды: A-взвешенное среднее потенциала равно нулю
    shift = float(np.sum(ops.area * x) / area_sum)
    phi = x - shift
    # истинная невязка (S * const = 0, сдвиг не меняет S phi)
    residual = f - _apply_s(ops, phi)
    residual_norm = _norm(residual)
    rel_residual = residual_norm / bnorm if bnorm > 0.0 else 0.0
    converged = bool(converged_early or rel_residual <= tol_f)
    return {
        "phi": phi,
        "iterations": int(it),
        "rel_residual": float(rel_residual),
        "converged": converged,
        "rhs_mean": rhs_mean,
        "residual_norm": float(residual_norm),
        "rhs_norm": float(bnorm),
        "method": method,
        "tol": tol_f,
        "max_iter": max_iter_i,
    }


# ── бездивергентная проекция потока ────────────────────────────────────────
def project_flux(mesh_or_ops: Any, flux: Any, *,
                 tol: float = DEFAULT_TOL,
                 max_iter: int = DEFAULT_MAX_ITER,
                 preconditioner: str = DEFAULT_PRECONDITIONER) -> dict:
    """Бездивергентная проекция потокового поля на графе (Гельмгольц).

    `F' = F - gradient(phi)`, где `weighted_laplacian(phi) =
    divergence(F)`. Возвращает словарь:
    - `flux` — `(E,)` спроецированный поток (бездивергентный: `div ≈ 0`);
    - `phi` — `(N,)` потенциал Гельмгольца (A-взвешенное среднее 0);
    - `iterations`, `rel_residual`, `converged`, `rhs_mean`, `method`,
      `tol`, `max_iter` — диагностика решателя (см. `poisson_solve`).
    """
    ops = _as_ops(mesh_or_ops)
    f = _validate_edge_field(ops, flux, "flux")
    div_before = divergence(ops, f)
    res = poisson_solve(ops, div_before, tol=tol, max_iter=max_iter,
                        preconditioner=preconditioner)
    grad = gradient(ops, res["phi"])
    projected = f - grad
    out = {
        "flux": projected,
        "phi": res["phi"],
        "iterations": res["iterations"],
        "rel_residual": res["rel_residual"],
        "converged": res["converged"],
        "rhs_mean": res["rhs_mean"],
        "method": res["method"],
        "tol": res["tol"],
        "max_iter": res["max_iter"],
    }
    return out


# ── скорость на центрах ячеек (3D-касательные векторы) ─────────────────────
def _mesh_centers_xyz(mesh: Any, n: int) -> np.ndarray:
    """Единичные центры ячеек `(N, 3)` из `mesh.centers_xyz` или lon/lat."""
    if hasattr(mesh, "centers_xyz") and mesh.centers_xyz is not None:
        x = np.asarray(mesh.centers_xyz, dtype=np.float64)
    else:
        cells = list(mesh.cells)
        lon = np.fromiter((float(c.center_lon) for c in cells),
                          dtype=np.float64, count=n)
        lat = np.fromiter((float(c.center_lat) for c in cells),
                          dtype=np.float64, count=n)
        lon_r = np.radians(lon)
        lat_r = np.radians(lat)
        cl = np.cos(lat_r)
        x = np.column_stack([cl * np.cos(lon_r), cl * np.sin(lon_r),
                             np.sin(lat_r)])
    if x.shape != (n, 3):
        raise ValueError(
            f"centers_xyz: форма {x.shape}, ожидается ({n}, 3)")
    if not np.all(np.isfinite(x)):
        raise ValueError("centers_xyz: содержит NaN/inf")
    norms = np.sqrt(np.sum(x * x, axis=1))
    if np.any(norms <= 0.0):
        raise ValueError("centers_xyz: нулевой вектор центра")
    return x / norms[:, None]


def _edge_geometry(mesh: Any, ops: GraphOperators):
    """Геометрия дуг рёбер: `(xa, xb, c, s, t_ab, t_ba)`.

    `t_ab` — единичный касательный вектор в центре `a` вдоль геодезической
    к `b`; `t_ba` — единичный касательный вектор в центре `b` к `a`.
    """
    x = _mesh_centers_xyz(mesh, ops.n_cells)
    if ops.n_edges == 0:
        empty3 = np.zeros((0, 3), dtype=np.float64)
        empty1 = np.zeros(0, dtype=np.float64)
        return x, None, None, empty1, empty1, empty3, empty3
    xa = x[ops.edge_a]
    xb = x[ops.edge_b]
    c = np.sum(xa * xb, axis=1)
    s = np.sqrt(np.maximum(0.0, 1.0 - c * c))
    if np.any(s < _EPS_SIN):
        bad = int(np.argmax(s < _EPS_SIN))
        raise ValueError(
            f"_edge_geometry: вырожденное ребро {bad} (sin(theta)={s[bad]:.3e})")
    t_ab = (xb - c[:, None] * xa) / s[:, None]
    t_ba = (xa - c[:, None] * xb) / s[:, None]
    return x, xa, xb, c, s, t_ab, t_ba


def velocity_to_flux(mesh: Any, velocity: Any) -> np.ndarray:
    """Потоки на рёбрах `(E,)` из касательной скорости на центрах `(N, 3)`.

    Скорость `velocity[i]` — 3D-вектор в центре ячейки `i` (радиальная
    компонента отбрасывается проекцией на касательную плоскость). Поток по
    ребру `e = (a, b)` — длина общей границы `S_e`, умноженная на среднюю
    вдоль дуги нормальную компоненту скорости (усреднение компонент вдоль
    геодезической в центрах `a` и `b`):

    ```text
    v_n = (V_a · x_b - V_b · x_a) / (2 * sin(theta_ab))
    F_e = shared_length_m * v_n
    ```

    Знак `F_e` положителен «от a к b». Компоненты скорости, поперечные дуге,
    в поток не входят; радиальная составляющая игнорируется.
    """
    ops = mesh_graph(mesh)
    vel = np.asarray(velocity, dtype=np.float64)
    if vel.shape != (ops.n_cells, 3):
        raise ValueError(
            f"velocity: форма {vel.shape}, ожидается ({ops.n_cells}, 3)")
    if not np.all(np.isfinite(vel)):
        raise ValueError("velocity: содержит NaN/inf")
    if ops.n_edges == 0:
        return np.zeros(0, dtype=np.float64)
    x, _xa, _xb, _c, _s, t_ab, t_ba = _edge_geometry(mesh, ops)
    # проекция на касательную плоскость в центре каждой ячейки
    radial = np.sum(vel * x, axis=1)
    vt = vel - radial[:, None] * x
    va = np.sum(vt[ops.edge_a] * t_ab, axis=1)
    vb = np.sum(vt[ops.edge_b] * t_ba, axis=1)
    v_n = 0.5 * (va - vb)
    return ops.shared_length_m * v_n


def flux_to_velocity(mesh: Any, flux: Any) -> np.ndarray:
    """Восстановить касательную скорость на центрах `(N, 3)` из потоков `(E,)`.

    Для каждой ячейки решается локальная задача наименьших квадратов:
    минимизировать `Σ_{e~i} (V_i · t_{i,e} - c_{i,e})^2`, где `t_{i,e}` —
    единичный касательный вектор в центре `i` вдоль геодезической к соседу,
    `c_{i,e} = ±F_e / S_e` — потоковая компонента (плюс, если ячейка `a`,
    минус, если `b`). Решение — касательный вектор в центре ячейки; при
    числе соседей ≥ 3 и невырожденном расположении система 2x2 обратима.
    Преобразование диагностическое/восстановительное: дивергенцию следует
    считать по потоку (`velocity_to_flux` / `project_velocity` возвращают
    бездивергентный поток).
    """
    ops = mesh_graph(mesh)
    f = _validate_edge_field(ops, flux, "flux")
    n = ops.n_cells
    if ops.n_edges == 0:
        return np.zeros((n, 3), dtype=np.float64)
    x, _xa, _xb, _c, _s, t_ab, t_ba = _edge_geometry(mesh, ops)
    speed = f / ops.shared_length_m
    # инцидентные пары: (ячейка, касательный вектор, целевая компонента)
    idx = np.concatenate([ops.edge_a, ops.edge_b])
    tang = np.concatenate([t_ab, t_ba], axis=0)
    target = np.concatenate([speed, -speed])
    rhs = np.empty((n, 3), dtype=np.float64)
    for k in range(3):
        rhs[:, k] = np.bincount(idx, weights=target * tang[:, k], minlength=n)
    # нормальные уравнения 3x3: M = Σ t t^T; добавляем x x^T, чтобы
    # зафиксировать нулевую моду (поперёк касательной плоскости)
    m = np.empty((n, 3, 3), dtype=np.float64)
    for k in range(3):
        for l in range(3):
            m[:, k, l] = np.bincount(
                idx, weights=tang[:, k] * tang[:, l], minlength=n)
    m += x[:, :, None] * x[:, None, :]
    try:
        v = np.linalg.solve(m, rhs[:, :, None])[:, :, 0]
    except np.linalg.LinAlgError as exc:  # pragma: no cover - защитный путь
        raise ValueError(
            "flux_to_velocity: вырожденная локальная система (valence < 2 "
            "или коллинеарные рёбра)") from exc
    if not np.all(np.isfinite(v)):
        raise ValueError("flux_to_velocity: результат содержит NaN/inf")
    # страховка касательности (численный шум)
    radial = np.sum(v * x, axis=1)
    return v - radial[:, None] * x


def project_velocity(mesh: Any, velocity: Any, *,
                     tol: float = DEFAULT_TOL,
                     max_iter: int = DEFAULT_MAX_ITER,
                     preconditioner: str = DEFAULT_PRECONDITIONER) -> dict:
    """Бездивергентная проекция касательной скорости на центрах ячеек `(N, 3)`.

    Шаги: `velocity -> velocity_to_flux -> project_flux -> flux_to_velocity`.
    Возвращает словарь:
    - `velocity` — `(N, 3)` спроецированная касательная скорость;
    - `flux` — `(E,)` бездивергентный поток (по нему проверяется
      дивергенция; `div(flux) ≈ 0`);
    - `phi`, `iterations`, `rel_residual`, `converged`, `rhs_mean`,
      `method`, `tol`, `max_iter` — из `project_flux`/`poisson_solve`.
    """
    ops = mesh_graph(mesh)
    vel = np.asarray(velocity, dtype=np.float64)
    if vel.shape != (ops.n_cells, 3):
        raise ValueError(
            f"velocity: форма {vel.shape}, ожидается ({ops.n_cells}, 3)")
    if not np.all(np.isfinite(vel)):
        raise ValueError("velocity: содержит NaN/inf")
    flux = velocity_to_flux(mesh, vel)
    res = project_flux(mesh, flux, tol=tol, max_iter=max_iter,
                       preconditioner=preconditioner)
    out = dict(res)
    out["velocity"] = flux_to_velocity(mesh, res["flux"])
    return out
