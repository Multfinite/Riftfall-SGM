---
id: reviews.vec-f1-fixes
title: "VEC-F1 fixes (блокеры VEC-R1 vector-first docs)"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-20"
executor: "fixer-final (HYAI/Fixer/Executor)"
model: "commandcode/beam-contributor:free"
source: "docs/reviews/VEC-R1-vector-design-review.md; задача task_mxuz0jr8_003v_ay1w8m (VEC-F1, high)"
---

# VEC-F1 fixes — исправление документации vector-first по блокерам VEC-R1

## Объём
Изменены только документы:
- `docs/research/vector-regions-study.md`
- `docs/plans/vector-regions-design.md`
- `docs/plans/vector-regions-journal.md` (append)
- `docs/reviews/VEC-F1-fixes.md`

Код `planetgen` не менялся.

## Что исправлено по блокерам
- File:line якоря приведены к фактическим: `mesh.py` (Cell 61, Edge 86, Mesh 102, build_mesh 1136, validate 325, _build_lookup_index 1404, cell_index 148, nearest_center_index 181); `solver.py` (278-712 + имена функций); `wind.py` (483/587/736/914/984); `regions.py` (217); `polygons.py` (82/138/198/243/267/291); `mesh_pipeline.py` (483); `sampling.py` (545/592/765); `field.py` (565); `isobands.py` (26).
- Несуществующие имена (`edge_geometry`, `edge_flux`, `solve_cg`, `solve_poisson`, `mesh_koppen_regions` и др.) заменены на реальные или помечены предлагаемыми/TO-BE.
- `Domain`/`BoundaryEdge` помечены как TO-BE V1 (в коде есть только совпадающие поля Cell/Edge).
- A1/A2/A4 переписаны по инвариантам `mesh.validate` (AREA_REL_TOL=1e-9, Σarea=4πR², length_m>0/shared_length_m>0) и solver (ΣA_i div_i=0, divergence(gradient(phi))=weighted_laplacian, project_flux→div≈0); parity — по инвариантам, не exact arrays.
- Стратегия согласована с §11 D1: vector — целевой владелец, mesh/grid — debug/reference + read-only baseline до V4; физическое удаление — финальный шаг V4.
- `GRID_STRATEGY` исправлен на `icosahedral_geodesic` (mesh.py:38).
- Числа 12022/155848/10 помечены источником lead-зонд 2026-12-20.
- `phi`/`psi`: контракт не содержит phi/psi; phi — Helmholtz-потенциал в solver/wind, psi на mesh не вычисляется (skip+reason), неточная цитата убрана.

## Проверочные команды
- `grep -n "class Cell\|class Edge\|class Mesh\|def build_mesh\|def validate" tools/planet-gen/planetgen/climate/mesh.py`
- `grep -n "def divergence\|def project_flux\|def weighted_laplacian" tools/planet-gen/planetgen/climate/solver.py`
- `grep -n "thermal_wind_cells\|thermal_wind_mesh\|zonal_mean_cells" tools/planet-gen/planetgen/climate/wind.py`
- Проверка отсутствия фантомных имён: `grep -R "edge_geometry\|edge_flux\|solve_cg\|solve_poisson\|mesh_koppen_regions" docs/` (ожидается только упоминание как исправленные/TO-BE при необходимости).

## Итог
Документация vector-first приведена к фактическим якорям кода и решениям владельца; блокеры VEC-R1 закрыты на уровне docs. Код не менялся, approved не ставился.
PY