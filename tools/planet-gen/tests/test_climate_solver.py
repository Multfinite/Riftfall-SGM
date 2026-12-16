"""Тесты разреженного решателя T06 (`planetgen/climate/solver.py`).

Проверяют приёмку T06 (`docs/plans/polygonal-climate-transition-plan.md` §3,
`docs/plans/polygonal-climate-transition-map.md` §3, §6,
`docs/contracts/climate-mesh-contract.md` §2.2, §5):

(а) бездивергентная проекция: дивергенция после проекции ≈ 0 на случайном
    потоковом поле и на касательной скорости (порог `1e-8` от исходной
    дивергенции; идемпотентность, зануление градиента, консервативность);
(б) сверка с FFT-решателем на квазирегулярной сетке:
    - синтетическая периодическая 5-точечная сетка-тор (Mesh с равномерными
      ячейками): CG-решение `weighted_laplacian(phi) = rhs` против точного FFT
      того же дискретного оператора; допуск относительной L2-ошибки `1e-8`
      (замер ~1e-11 при tol=1e-10; ошибка ограничена tol*cond);
    - сетка-тор, воспроизводящая широкий оператор FFT-решателя ветра
      (`wind.poisson_eigenvalues`: `sin²(2πm/ny)/dy² + sin²(2πn/nx)/dx²`,
      нечётные nx×ny → одна нуль-мода): CG против FFT-символа `wind`;
      допуск `1e-8` (замер ~1e-15 при tol=1e-12);
(в) сходимость/масштабирование CG на мешах `freq=8,16,32`: невязка ≤ tol,
    число итераций и время растут умеренно (≈√N), печатаются метрики;
    гармоника `Y_20` даёт разумную точность (≤2%) — дискретизация TPFA на
    икосаэдрическом меше имеет геометрическую погрешность ~0.5–1%, поэтому
    здесь проверяется только разумный уровень, а не порядок сходимости;
(г) детерминизм: два независимых прогона на двух одинаково построенных
    мешах дают побитово равные потенциал/поток/скорость и одинаковые
    итерации/невязку (в т.ч. после сброса кэша геометрии);
(д) граничные случаи: малое N (`freq=1`, N=12), нулевая и постоянная правая
    часть (вырожденная мода-константа), сдвиг правой части константой,
    `x0` = точное решение, исчерпание `max_iter`, нулевые поток/скорость,
    ошибки валидации входов (форма, NaN, параметры).

Запуск standalone (cwd tools/planet-gen):
    python tests/test_climate_solver.py
"""

from __future__ import annotations

import math
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh, solver, wind  # noqa: E402

FAILURES = 0
_CACHE: dict = {}


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def _mesh(freq: int):
    key = ("mesh", freq)
    if key not in _CACHE:
        _CACHE[key] = mesh.build_mesh(freq=freq, refine_levels=0)
    return _CACHE[key]


# ── синтетические сетки-торы (квазирегулярная сетка как Mesh) ──────────────
def _torus_mesh(nx: int, ny: int, radius: float, *, kind: str):
    """Тор `nx×ny` как Mesh.

    `kind="5pt"` — обычный 5-точечный граф (соседи ±1 по осям):
    `length_m = dx/dy`, `shared_length_m = dy/dx`, `area = dx*dy`.
    `kind="wide"` — граф рёбер ±2 (широкий шаблон центральных разностей
    `wind.py`): сосед на расстоянии `2dx`/`2dy`, `shared = dy/2`/`dx/2`,
    тот же `area = dx*dy`, так что `k = shared/length = dy/(4dx)` и
    `k_y = dx/(4dy)` — оператор совпадает с `wind.poisson_eigenvalues`.
    """
    dx = 2.0 * math.pi * radius / nx
    dy = math.pi * radius / ny
    area = dx * dy
    n = nx * ny
    cells = [mesh.Cell(id=k, center_lon=0.0, center_lat=0.0,
                       area_m2=area, polygon=[], neighbors=[])
             for k in range(n)]
    seen = set()
    edges: list[mesh.Edge] = []

    def add(a: int, b: int, length: float, shared: float) -> None:
        if a > b:
            a, b = b, a
        if a == b or (a, b) in seen:
            return
        seen.add((a, b))
        edges.append(mesh.Edge(a=a, b=b, length_m=length,
                               shared_length_m=shared))

    step = 1 if kind == "5pt" else 2
    for j in range(ny):
        for i in range(nx):
            k = j * nx + i
            if kind == "5pt":
                add(k, j * nx + ((i + step) % nx), dx, dy)
                add(k, ((j + step) % ny) * nx + i, dy, dx)
            else:
                add(k, j * nx + ((i + step) % nx), 2.0 * dx, 0.5 * dy)
                add(k, ((j + step) % ny) * nx + i, 2.0 * dy, 0.5 * dx)
    edges.sort(key=lambda ed: (ed.a, ed.b))
    m = mesh.Mesh(radius_m=radius, strategy=f"torus_{kind}", params={},
                  cells=cells, edges=edges, centers_xyz=None)
    return m, dx, dy


def _fft_solve_5pt(rhs: np.ndarray, dx: float, dy: float) -> np.ndarray:
    """Точное FFT-решение 5-точечной задачи `-Δ_5 phi = rhs` на торе."""
    ny, nx = rhs.shape
    ky2 = 4.0 * np.sin(np.pi * np.arange(ny) / ny) ** 2 / dy ** 2
    kx2 = 4.0 * np.sin(np.pi * np.arange(nx) / nx) ** 2 / dx ** 2
    lam = ky2[:, None] + kx2[None, :]
    lam_safe = lam.copy()
    lam_safe[0, 0] = 1.0
    phi_hat = np.fft.fft2(rhs) / lam_safe
    phi_hat[0, 0] = 0.0
    return np.real(np.fft.ifft2(phi_hat))


def _fft_solve_wind(zeta: np.ndarray, dx: float, dy: float) -> np.ndarray:
    """FFT-решение широкого оператора `wind.py` (публичный символ).

    Повторяет `wind._poisson_solve`: `psi_hat = -zeta_hat / lambda` с
    обнулением нуль-мод (`psi_hat[lambda < 1e-15 max] = 0`).
    """
    ny, nx = zeta.shape
    lam = wind.poisson_eigenvalues(ny, nx, dx, dy)
    null = lam < 1.0e-15 * float(lam.max())
    lam_safe = np.where(null, 1.0, lam)
    psi_hat = -np.fft.rfft2(zeta) / lam_safe
    psi_hat[null] = 0.0
    return np.fft.irfft2(psi_hat, s=(ny, nx))


# ── (0) константы и API ─────────────────────────────────────────────────────
def test_constants_and_api():
    check("SOLVER_DECISION == mesh.SOLVER_DECISION == 'own-cg'",
          solver.SOLVER_DECISION == mesh.SOLVER_DECISION == "own-cg",
          f"{solver.SOLVER_DECISION!r} / {mesh.SOLVER_DECISION!r}")
    check("DEFAULT_TOL фиксирован и положителен",
          solver.DEFAULT_TOL == 1e-10 and solver.DEFAULT_MAX_ITER == 2000,
          f"tol={solver.DEFAULT_TOL}, max_iter={solver.DEFAULT_MAX_ITER}")
    for fn in ("mesh_graph", "divergence", "edge_difference", "edge_gradient",
               "gradient", "weighted_laplacian", "laplacian", "poisson_solve",
               "project_flux", "velocity_to_flux", "flux_to_velocity",
               "project_velocity"):
        check(f"API: solver.{fn} есть", callable(getattr(solver, fn, None)))
    # зависимостей кроме stdlib+numpy нет: в модуле нет scipy
    src = (ROOT / "planetgen" / "climate" / "solver.py").read_text(
        encoding="utf-8")
    check("solver.py не импортирует scipy",
          "import scipy" not in src and "from scipy" not in src)


# ── операторные тождества ───────────────────────────────────────────────────
def test_operator_identities():
    m = _mesh(16)
    ops = solver.mesh_graph(m)
    x = m.centers_xyz
    phi = 0.5 * (3.0 * x[:, 2] ** 2 - 1.0)
    rng = np.random.default_rng(20261216)
    flux = rng.standard_normal(m.n_edges)

    # div(grad phi) == weighted_laplacian(phi)
    a = solver.divergence(m, solver.gradient(m, phi))
    b = solver.weighted_laplacian(m, phi)
    check("div(gradient(phi)) == weighted_laplacian(phi)",
          np.array_equal(a, b) or np.max(np.abs(a - b)) <= 1e-18 * max(
              1.0, float(np.max(np.abs(b)))),
          f"max diff={np.max(np.abs(a - b)):.3e}")

    # лапласиан константы == 0 (нуль-мода)
    const = np.full(m.n_cells, 3.25)
    lap_c = solver.weighted_laplacian(m, const)
    check("weighted_laplacian(const) == 0", float(np.max(np.abs(lap_c))) == 0.0,
          f"max={np.max(np.abs(lap_c)):.3e}")

    # edge_difference / edge_gradient
    diff = solver.edge_difference(m, phi)
    grad_phys = solver.edge_gradient(m, phi)
    check("edge_gradient == edge_difference / length_m",
          np.max(np.abs(grad_phys - diff / ops.length_m)) <= 1e-15
          * max(1.0, float(np.max(np.abs(grad_phys)))))
    check("gradient == conductance * edge_difference",
          np.max(np.abs(solver.gradient(m, phi) - ops.conductance * diff))
          <= 1e-15 * max(1.0, float(np.max(np.abs(solver.gradient(m, phi))))))

    # сопряжённость: <div F, phi>_A == <F, edge_difference(phi)>
    lhs = float(np.sum(ops.area * solver.divergence(m, flux) * phi))
    rhs = float(np.sum(flux * diff))
    scale = max(abs(lhs), abs(rhs), 1.0)
    check("сопряжённость <div F, phi>_A == <F, B^T phi>",
          abs(lhs - rhs) <= 1e-11 * scale,
          f"lhs={lhs:.6e} rhs={rhs:.6e} diff={lhs - rhs:.3e}")

    # консервативность: sum A div F == 0 (в пределах машинной точности
    # относительно L1-масштаба потока sum|F|)
    div = solver.divergence(m, flux)
    cons = abs(float(np.sum(ops.area * div)))
    scale_d = float(np.sum(np.abs(flux)))
    check("Σ A_i div(F)_i == 0 (консервативность)",
          cons <= 1e-12 * max(scale_d, 1e-300),
          f"|sum|={cons:.3e} sum|F|={scale_d:.3e}")

    # геометрия графа: E = 3N - 6 для замкнутой сферы
    check("граф сферы E == 3N - 6",
          m.n_edges == 3 * m.n_cells - 6,
          f"N={m.n_cells} E={m.n_edges}")
    check("conductance = shared_length / length",
          np.max(np.abs(ops.conductance - ops.shared_length_m
                        / ops.length_m)) <= 1e-15)
    print(f"  graph freq=16: N={m.n_cells} E={m.n_edges} "
          f"k range [{ops.conductance.min():.4f}, {ops.conductance.max():.4f}]")


# ── (а) бездивергентная проекция ───────────────────────────────────────────
def test_projection_divergence_free():
    m = _mesh(16)
    ops = solver.mesh_graph(m)
    rng = np.random.default_rng(12345)
    flux = rng.standard_normal(m.n_edges) * 1.0e6  # масштаб потока, м²/с

    t0 = time.perf_counter()
    res = solver.project_flux(m, flux)
    elapsed = time.perf_counter() - t0
    div0 = solver.divergence(m, flux)
    div1 = solver.divergence(m, res["flux"])
    max0 = float(np.max(np.abs(div0)))
    max1 = float(np.max(np.abs(div1)))
    ratio = max1 / max0 if max0 > 0.0 else 0.0
    check("(а) проекция сошлась", bool(res["converged"]),
          f"iter={res['iterations']} rel={res['rel_residual']:.3e}")
    check("(а) max|div F'| / max|div F| <= 1e-8 (случайный поток)",
          ratio <= 1e-8, f"ratio={ratio:.3e} max0={max0:.3e} max1={max1:.3e}")
    check("(а) поток после проекции конечен и нужной формы",
          res["flux"].shape == (m.n_edges,)
          and bool(np.all(np.isfinite(res["flux"]))))
    # потенциал откалиброван: A-взвешенное среднее ≈ 0
    mean_phi = float(np.sum(ops.area * res["phi"]) / np.sum(ops.area))
    check("потенциал: A-взвешенное среднее ≈ 0",
          abs(mean_phi) <= 1e-12 * float(np.max(np.abs(res["phi"]))),
          f"mean={mean_phi:.3e}")
    # консервативность после проекции: Σ A div = 0; у спроецированного поля
    # дивергенция сама мала, поэтому ошибку суммы сравниваем с L1-масштабом
    # потока Σ|F'| (машинная точность), а не с Σ A|div|
    cons = abs(float(np.sum(ops.area * div1)))
    scale_d1 = float(np.sum(np.abs(res["flux"])))
    check("консервативность после проекции",
          cons <= 1e-12 * max(scale_d1, 1e-300),
          f"|sum A div|={cons:.3e} sum|F|={scale_d1:.3e}")

    # идемпотентность: повторная проекция почти не меняет поток
    res2 = solver.project_flux(m, res["flux"])
    diff2 = float(np.max(np.abs(res2["flux"] - res["flux"])))
    scale_f = max(1.0, float(np.max(np.abs(res["flux"]))))
    check("проекция идемпотентна (повторная поправка ≤ 1e-8 масштаба)",
          diff2 <= 1e-8 * scale_f,
          f"diff={diff2:.3e} scale={scale_f:.3e} it2={res2['iterations']}")

    # чисто градиентный поток проецируется в нуль
    x = m.centers_xyz
    phi = 0.5 * (3.0 * x[:, 2] ** 2 - 1.0)
    g = solver.gradient(m, phi)
    pg = solver.project_flux(m, g)
    rel_g = float(np.max(np.abs(pg["flux"]))) / float(np.max(np.abs(g)))
    check("(а) gradient(phi) проецируется в ~0 (≤ 1e-8)",
          rel_g <= 1e-8 and bool(pg["converged"]),
          f"rel={rel_g:.3e} it={pg['iterations']}")

    # нулевой поток
    pz = solver.project_flux(m, np.zeros(m.n_edges))
    check("нулевой поток -> нулевой поток, 0 итераций",
          pz["iterations"] == 0 and bool(pz["converged"])
          and np.max(np.abs(pz["flux"])) == 0.0
          and np.max(np.abs(pz["phi"])) == 0.0)
    print(f"  project_flux random freq=16: it={res['iterations']} "
          f"rel={res['rel_residual']:.3e} ratio_div={ratio:.3e} "
          f"time={elapsed:.4f}s")


# ── проекция касательной скорости ───────────────────────────────────────────
def test_velocity_projection():
    m = _mesh(16)
    ops = solver.mesh_graph(m)
    x = m.centers_xyz
    ez = np.array([0.0, 0.0, 1.0])

    # 1) гладкое поле с ненулевой дивергенцией: ∇Y (касательная проекция)
    grad_y = 3.0 * x[:, 2:3] * ez[None, :]
    vel = grad_y - np.sum(grad_y * x, axis=1)[:, None] * x
    flux0 = solver.velocity_to_flux(m, vel)
    div0 = solver.divergence(m, flux0)
    pv = solver.project_velocity(m, vel)
    div1 = solver.divergence(m, pv["flux"])
    ratio = float(np.max(np.abs(div1))) / float(np.max(np.abs(div0)))
    check("(а) velocity_to_flux: исходная дивергенция ненулевая",
          float(np.max(np.abs(div0))) > 0.0)
    check("(а) project_velocity: max|div| / max|div0| <= 1e-8",
          ratio <= 1e-8 and bool(pv["converged"]),
          f"ratio={ratio:.3e} it={pv['iterations']}")
    # градиентное поле (безвихревое) должно почти исчезнуть
    keep = float(np.max(np.abs(pv["velocity"]))) / float(
        np.max(np.abs(vel)))
    check("(а) градиентная скорость гасится проекцией (≤ 1e-2)",
          keep <= 1e-2, f"keep={keep:.3e}")

    # 2) бездивергентное вращение вокруг оси z сохраняется проекцией
    rot = np.cross(ez[None, :], x)
    prot = solver.project_velocity(m, rot)
    err_rms = math.sqrt(float(np.mean((prot["velocity"] - rot) ** 2)))
    ref_rms = math.sqrt(float(np.mean(rot ** 2)))
    rel_rms = err_rms / max(ref_rms, 1e-30)
    div_r = solver.divergence(m, prot["flux"])
    check("(а) вращение: проекция сохраняет бездивергентную моду (RMS ≤ 5%)",
          rel_rms <= 0.05,
          f"rel_rms={rel_rms:.3e} max={np.max(np.abs(prot['velocity'] - rot)):.3e}")
    check("(а) вращение: дивергенция потока после проекции мала",
          float(np.max(np.abs(div_r))) <= 1e-8 * max(
              float(np.max(np.abs(solver.divergence(
                  m, solver.velocity_to_flux(m, rot))))), 1e-30),
          f"max|div|={np.max(np.abs(div_r)):.3e}")

    # 3) восстановление скорости из потока: касательность и roundtrip
    radial = np.abs(np.sum(prot["velocity"] * x, axis=1))
    check("flux_to_velocity: скорость касательна (V·x = 0)",
          float(np.max(radial)) <= 1e-12 * max(
              1.0, float(np.max(np.abs(prot["velocity"])))),
          f"max|V·x|={np.max(radial):.3e}")
    # гладкое линейное поле вращения восстанавливается из своих потоков
    # точно (это не произвольный поток, а линейное поле на центрах)
    flux_rot = solver.velocity_to_flux(m, rot)
    vel_rt = solver.flux_to_velocity(m, flux_rot)
    rel_vel_rt = float(np.linalg.norm(vel_rt - rot)) / float(
        np.linalg.norm(rot))
    check("velocity -> flux -> velocity roundtrip на вращении (≤ 1e-10)",
          rel_vel_rt <= 1e-10, f"rel={rel_vel_rt:.3e}")
    # для произвольного бездивергентного потока LS-восстановление
    # приближённое (потоковое пространство шире пространства скоростей)
    flux_back = solver.velocity_to_flux(m, prot["velocity"])
    rel_rt = float(np.linalg.norm(flux_back - prot["flux"])) / max(
        float(np.linalg.norm(prot["flux"])), 1e-30)
    check("velocity -> flux roundtrip для спроецированного вращения (≤ 5%)",
          rel_rt <= 0.05, f"rel={rel_rt:.3e}")

    # 4) нулевая скорость
    pz = solver.project_velocity(m, np.zeros((m.n_cells, 3)))
    check("project_velocity(0) -> 0",
          pz["iterations"] == 0
          and np.max(np.abs(pz["velocity"])) == 0.0
          and np.max(np.abs(pz["flux"])) == 0.0)


# ── (б) сверка с FFT-решателем ──────────────────────────────────────────────
def test_fft_cross_check():
    radius = 1.0e6
    rng = np.random.default_rng(777)

    # 1) 5-точечная периодическая сетка-тор (квазирегулярная сетка как Mesh)
    nx, ny = 36, 18
    mt, dx, dy = _torus_mesh(nx, ny, radius, kind="5pt")
    jj, ii = np.mgrid[0:ny, 0:nx]
    xs = ii / nx
    ys = jj / ny
    rhs = (np.sin(2.0 * np.pi * xs + 0.1) * np.cos(2.0 * np.pi * 2.0 * ys)
           + 0.7 * np.cos(2.0 * np.pi * 3.0 * ys - 0.4))
    # локализованные гауссовы горбы (много мод, нетривиальные итерации CG)
    for cx, cy in ((0.3, 0.4), (0.8, 0.7)):
        ddx = np.minimum(np.abs(xs - cx), 1.0 - np.abs(xs - cx))
        ddy = np.minimum(np.abs(ys - cy), 1.0 - np.abs(ys - cy))
        rhs += 1.5 * np.exp(-(ddx ** 2 + ddy ** 2) / (2.0 * 0.08 ** 2))
    rhs -= float(rhs.mean())
    res = solver.poisson_solve(mt, rhs.ravel(), tol=1e-10, max_iter=2000)
    phi_fft = _fft_solve_5pt(rhs, dx, dy)
    phi_cg = res["phi"].reshape(ny, nx)
    err5 = float(np.linalg.norm(phi_cg - phi_fft)) / float(
        np.linalg.norm(phi_fft))
    check("(б) 5pt-тор: CG сошёлся", bool(res["converged"]),
          f"it={res['iterations']} rel={res['rel_residual']:.3e}")
    check("(б) 5pt-тор: относительная L2-ошибка vs FFT ≤ 1e-8",
          err5 <= 1e-8, f"err={err5:.3e} it={res['iterations']}")
    check("(б) 5pt-тор: задача нетривиальна (итераций > 5)",
          res["iterations"] > 5, f"it={res['iterations']}")

    # 2) сетка-тор под широкий оператор FFT ветра (нечётные nx, ny —
    #    единственная нуль-мода (0,0), как у wind.poisson_eigenvalues)
    nxw, nyw = 35, 17
    mw, dxw, dyw = _torus_mesh(nxw, nyw, radius, kind="wide")
    jjw, iiw = np.mgrid[0:nyw, 0:nxw]
    xw = iiw / nxw
    yw = jjw / nyw
    zeta = (np.sin(2.0 * np.pi * 3.0 * xw + 0.4)
            * np.cos(2.0 * np.pi * 2.0 * yw)
            + 0.6 * np.cos(2.0 * np.pi * 5.0 * xw - 2.0 * np.pi * 4.0 * yw))
    ddxx = np.minimum(np.abs(xw - 0.35), 1.0 - np.abs(xw - 0.35))
    ddyy = np.minimum(np.abs(yw - 0.45), 1.0 - np.abs(yw - 0.45))
    zeta += 2.0 * np.exp(-(ddxx ** 2 + ddyy ** 2) / (2.0 * 0.10 ** 2))
    zeta -= float(zeta.mean())
    resw = solver.poisson_solve(mw, -zeta.ravel(), tol=1e-12, max_iter=5000)
    psi_fft = _fft_solve_wind(zeta, dxw, dyw)
    phi_w = resw["phi"].reshape(nyw, nxw)
    errw = float(np.linalg.norm(phi_w - psi_fft)) / float(
        np.linalg.norm(psi_fft))
    check("(б) wide-тор (символ wind FFT): CG сошёлся",
          bool(resw["converged"]),
          f"it={resw['iterations']} rel={resw['rel_residual']:.3e}")
    check("(б) wide-тор: относительная L2-ошибка vs FFT ≤ 1e-8",
          errw <= 1e-8, f"err={errw:.3e} it={resw['iterations']}")
    # символ ветра: λ = sin²(2πm/ny)/dy² + sin²(2πn/nx)/dx²
    lam = wind.poisson_eigenvalues(nyw, nxw, dxw, dyw)
    check("(б) wind.poisson_eigenvalues: единственная нуль-мода (0,0)",
          int(np.count_nonzero(lam < 1e-15 * float(lam.max()))) == 1)
    print(f"  FFT cross-check: 5pt rel={err5:.3e} (it={res['iterations']}); "
          f"wide/wind rel={errw:.3e} (it={resw['iterations']})")


# ── (в) сходимость/масштабирование freq=8..16..32 ───────────────────────────
def test_scaling_and_cg_convergence():
    rows = []
    for freq in (8, 16, 32):
        t_build0 = time.perf_counter()
        m = _mesh(freq)
        t_build = time.perf_counter() - t_build0
        ops = solver.mesh_graph(m)
        x = m.centers_xyz
        y20 = 0.5 * (3.0 * x[:, 2] ** 2 - 1.0)   # Y_20, −Δ_S Y = 6/R² Y
        t0 = time.perf_counter()
        res = solver.poisson_solve(m, y20, tol=solver.DEFAULT_TOL,
                                   max_iter=solver.DEFAULT_MAX_ITER)
        dt = time.perf_counter() - t0
        exact = y20 * (m.radius_m ** 2) / 6.0
        rel_err = math.sqrt(float(
            np.sum(ops.area * (res["phi"] - exact) ** 2)
            / np.sum(ops.area * exact ** 2)))
        # независимая проверка невязки по оператору
        r = y20 - solver.weighted_laplacian(m, res["phi"])
        r_mean = float(np.sum(ops.area * r) / np.sum(ops.area))
        r -= r_mean
        rel_check = float(np.sqrt(np.sum(ops.area * r ** 2))
                          / np.sqrt(np.sum(ops.area * y20 ** 2)))
        rows.append((freq, m.n_cells, m.n_edges, res["iterations"], dt,
                     res["rel_residual"], rel_err, res["converged"],
                     rel_check, t_build))
        check(f"(в) freq={freq}: PCG сошёлся за итерации ≤ max_iter",
              bool(res["converged"])
              and res["iterations"] <= solver.DEFAULT_MAX_ITER)
        check(f"(в) freq={freq}: невязка ≤ tol ({solver.DEFAULT_TOL:.0e})",
              res["rel_residual"] <= solver.DEFAULT_TOL,
              f"rel={res['rel_residual']:.3e}")
        check(f"(в) freq={freq}: независимая невязка ≤ 1e-8",
              rel_check <= 1e-8, f"rel_check={rel_check:.3e}")
        check(f"(в) freq={freq}: Y_20 точность ≤ 2%",
              rel_err <= 0.02, f"rel_L2={rel_err:.3e}")
    table = " | ".join(
        f"freq={r[0]}: N={r[1]} E={r[2]} it={r[3]} t={r[4]:.4f}s "
        f"rel={r[5]:.2e} Y20_err={r[6]:.3e}" for r in rows)
    print("  scaling: " + table)
    # масштабирование: N растёт ×4 на шаг; итерации растут умеренно (≈√N),
    # т.е. it(freq=32)/it(freq=8) ~ 4 при квадратичном росте N (порог 8)
    check("(в) масштабирование: итерации растут умеренно (< 8× на ×16 N)",
          rows[2][3] <= 8 * max(rows[0][3], 1),
          f"it8={rows[0][3]} it32={rows[2][3]}")
    check("(в) масштабирование: итерации не убывают с ростом N",
          rows[0][3] <= rows[1][3] <= rows[2][3])
    check("(в) Y_20: ошибка на freq=32 не хуже freq=8",
          rows[2][6] <= rows[0][6] * 1.05,
          f"err8={rows[0][6]:.3e} err32={rows[2][6]:.3e}")
    check("(в) время решения freq=32 < 5 с (мягкий порог)",
          rows[2][4] < 5.0, f"t={rows[2][4]:.3f}s")


# ── (г) детерминизм ─────────────────────────────────────────────────────────
def test_determinism():
    freq = 8
    m1 = mesh.build_mesh(freq=freq, refine_levels=0)
    m2 = mesh.build_mesh(freq=freq, refine_levels=0)
    rng = np.random.default_rng(424242)
    flux = rng.standard_normal(m1.n_edges)

    solver.clear_cache()
    p1 = solver.project_flux(m1, flux)
    solver.clear_cache()
    p2 = solver.project_flux(m2, flux)
    check("(г) детерминизм: phi побитово равен",
          np.array_equal(p1["phi"], p2["phi"]))
    check("(г) детерминизм: flux побитово равен",
          np.array_equal(p1["flux"], p2["flux"]))
    check("(г) детерминизм: iterations/rel_residual равны",
          p1["iterations"] == p2["iterations"]
          and p1["rel_residual"] == p2["rel_residual"],
          f"{p1['iterations']}/{p2['iterations']} "
          f"{p1['rel_residual']}/{p2['rel_residual']}")

    x1 = m1.centers_xyz
    ez = np.array([0.0, 0.0, 1.0])
    vel = np.cross(ez[None, :], x1)
    v1 = solver.project_velocity(m1, vel)
    v2 = solver.project_velocity(m1, vel)
    check("(г) детерминизм: velocity побитово равна",
          np.array_equal(v1["velocity"], v2["velocity"]))
    check("(г) детерминизм: flux velocity побитово равен",
          np.array_equal(v1["flux"], v2["flux"]))
    # повторный вызов poisson_solve с тем же входом
    y = 0.5 * (3.0 * x1[:, 2] ** 2 - 1.0)
    r1 = solver.poisson_solve(m1, y)
    r2 = solver.poisson_solve(m1, y)
    check("(г) детерминизм: poisson_solve побитово равен",
          np.array_equal(r1["phi"], r2["phi"])
          and r1["iterations"] == r2["iterations"]
          and r1["rel_residual"] == r2["rel_residual"])


# ── (д) граничные случаи ────────────────────────────────────────────────────
def test_edge_cases():
    # малое N: freq=1 -> 12 ячеек, 30 рёбер (икосаэдр)
    m1 = _mesh(1)
    ops1 = solver.mesh_graph(m1)
    check("(д) freq=1: N=12, E=30",
          m1.n_cells == 12 and m1.n_edges == 30,
          f"N={m1.n_cells} E={m1.n_edges}")
    x1 = m1.centers_xyz
    y1 = 0.5 * (3.0 * x1[:, 2] ** 2 - 1.0)
    r1 = solver.poisson_solve(m1, y1)
    check("(д) freq=1: PCG сошёлся, поле конечно",
          bool(r1["converged"]) and bool(np.all(np.isfinite(r1["phi"]))),
          f"it={r1['iterations']} rel={r1['rel_residual']:.3e}")
    p1 = solver.project_flux(m1, np.sin(np.arange(m1.n_edges)))
    check("(д) freq=1: проекция бездивергентна",
          bool(np.all(np.isfinite(p1["flux"])))
          and float(np.max(np.abs(solver.divergence(m1, p1["flux"]))))
          <= 1e-8 * max(float(np.max(np.abs(solver.divergence(
              m1, np.sin(np.arange(m1.n_edges)))))), 1e-30))

    m = _mesh(8)
    ops = solver.mesh_graph(m)
    x = m.centers_xyz
    y = 0.5 * (3.0 * x[:, 2] ** 2 - 1.0)

    # нулевая правая часть
    r0 = solver.poisson_solve(m, np.zeros(m.n_cells))
    check("(д) нулевой rhs -> phi=0, 0 итераций, converged",
          r0["iterations"] == 0 and bool(r0["converged"])
          and r0["rel_residual"] == 0.0
          and np.max(np.abs(r0["phi"])) == 0.0
          and r0["rhs_mean"] == 0.0)

    # постоянная правая часть — чистая нуль-мода
    ones = np.full(m.n_cells, 2.5)
    rc = solver.poisson_solve(m, ones)
    check("(д) постоянный rhs -> phi=0, rhs_mean=2.5, converged",
          rc["iterations"] == 0 and bool(rc["converged"])
          and abs(rc["rhs_mean"] - 2.5) <= 1e-14
          and np.max(np.abs(rc["phi"])) <= 1e-14,
          f"mean={rc['rhs_mean']} maxphi={np.max(np.abs(rc['phi'])):.3e}")

    # сдвиг rhs на константу не меняет потенциал (нуль-мода)
    ra = solver.poisson_solve(m, y)
    rb = solver.poisson_solve(m, y + 7.0)
    check("(д) сдвиг rhs на константу не меняет phi",
          np.allclose(ra["phi"], rb["phi"], rtol=1e-12, atol=1e-12)
          and abs(rb["rhs_mean"] - 7.0) <= 1e-12,
          f"maxdiff={np.max(np.abs(ra['phi'] - rb['phi'])):.3e} "
          f"mean={rb['rhs_mean']}")

    # x0 = дискретное решение предыдущей задачи -> 0 итераций (ранний выход)
    rx = solver.poisson_solve(m, y, x0=ra["phi"])
    check("(д) x0=дискретное решение -> 0 итераций, converged",
          rx["iterations"] == 0 and bool(rx["converged"]),
          f"it={rx['iterations']} rel={rx['rel_residual']:.3e}")

    # исчерпание max_iter: не сходится, но детерминирован и возвращает поле
    rl = solver.poisson_solve(m, y, tol=1e-15, max_iter=1)
    check("(д) max_iter=1: converged=False, iterations=1",
          (not rl["converged"]) and rl["iterations"] == 1
          and bool(np.all(np.isfinite(rl["phi"]))),
          f"conv={rl['converged']} it={rl['iterations']} "
          f"rel={rl['rel_residual']:.3e}")
    # preconditioner="none" тоже работает
    rn = solver.poisson_solve(m, y, preconditioner="none")
    check("(д) preconditioner='none' сходится",
          bool(rn["converged"]) and rn["method"] == "cg",
          f"it={rn['iterations']} rel={rn['rel_residual']:.3e}")

    # “все вода/суша не важно”: маски в решателе нет; постоянные поля
    # (нулевой градиент) и произвольный поток обрабатываются одинаково
    pz = solver.project_flux(m, np.zeros(m.n_edges))
    check("(д) нулевой поток -> нулевой потенциал/поток",
          pz["iterations"] == 0 and bool(pz["converged"])
          and np.max(np.abs(pz["phi"])) == 0.0
          and np.max(np.abs(pz["flux"])) == 0.0)

    # ошибки валидации
    errs = 0

    def expect_value_error(fn, *args, **kwargs):
        nonlocal errs
        try:
            fn(*args, **kwargs)
        except ValueError:
            errs += 1

    expect_value_error(solver.divergence, m, np.zeros(m.n_cells))  # форма
    expect_value_error(solver.poisson_solve, m, np.zeros(m.n_cells - 1))
    bad = np.zeros(m.n_cells)
    bad[0] = np.nan
    expect_value_error(solver.poisson_solve, m, bad)
    expect_value_error(solver.poisson_solve, m, y, tol=0.0)
    expect_value_error(solver.poisson_solve, m, y, max_iter=-1)
    expect_value_error(solver.poisson_solve, m, y, preconditioner="bad")
    expect_value_error(solver.velocity_to_flux, m, np.zeros((m.n_cells, 2)))
    expect_value_error(solver.flux_to_velocity, m, np.zeros(m.n_edges + 1))
    check("(д) валидация входов: ValueError на 8 некорректных вызовах",
          errs == 8, f"errs={errs}")

    # empty mesh -> ValueError
    empty = mesh.Mesh(radius_m=1.0, strategy="empty", params={},
                      cells=[], edges=[], centers_xyz=None)
    try:
        solver.mesh_graph(empty)
        empty_ok = False
    except ValueError:
        empty_ok = True
    check("(д) пустой меш -> ValueError", empty_ok)


def main():
    test_constants_and_api()
    test_operator_identities()
    test_projection_divergence_free()
    test_velocity_projection()
    test_fft_cross_check()
    test_scaling_and_cg_convergence()
    test_determinism()
    test_edge_cases()
    if FAILURES:
        print(f"CLIMATE SOLVER TESTS FAILED: {FAILURES}")
        raise SystemExit(1)
    print("ALL CLIMATE SOLVER TESTS OK")


if __name__ == "__main__":
    main()
