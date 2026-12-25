#pragma once

// Adaptive TIN over the cylinder (spec v2.0 Stage 2, §4.1, lines 265-274:
// "плотность вершин ∝ кривизне h1_bake"; M2/M3).
//
// HEADER-ONLY / std-only: no .cpp, no flecs, no noise/** dependency. The
// height field is injected as std::function<double(const core::CylCoord&)>
// (e.g. pipeline::H1Field::sampleBake), so this header stays decoupled from
// noise/ and plate/.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Base grid is IDENTICAL to buildSyntheticCylinderTin (tin_synthetic.hpp):
//    baseLatBands rows of equal lat cells (row centres, open band, no vertex
//    at a pole), baseLonBands columns lon_i = 2*pi*i/baseLonBands wrapped into
//    [0, 2*pi) (B5), row-alternating diagonals, CCW faces. Vertex index =
//    j * baseLonBands + i; Tin::build assigns id = index. Base elevation =
//    float(heightFn(vertex)); a non-finite height (or a finite double that
//    does not fit in float) is a failure.
//
// 2. Adaptive refinement (single deterministic scheme [G]): round-based,
//    scanning faces in their current order (index order). A face is a
//    candidate iff depth < maxDepth and the vertex budget allows a split.
//    For a candidate face (a, b, c):
//      - centroid m in seam-aware coordinates:
//          dlonB = wrapDiffSigned(b.lon - a.lon)
//          dlonC = wrapDiffSigned(c.lon - a.lon)
//          m.lon = wrapLon(a.lon + (dlonB + dlonC) / 3)
//          m.lat = clampLat((a.lat + b.lat + c.lat) / 3)
//          m.z   = 0
//        (same unwrap convention as tin::detail::barycentric; faces spanning
//        < pi keep children spanning strictly less than the parent).
//      - h_m = heightFn(m); non-finite / out-of-float-range => failure.
//      - interpolated height at m = mean of the three STORED float vertex
//        elevations (the planar centroid has barycentric weights 1/3, 1/3,
//        1/3); err = |h_m - interp|.
//      - split iff err > curvatureThreshold (strict inequality). The new
//        vertex m is appended (baseElevation = float(h_m)); face (a, b, c) is
//        replaced by three CCW faces (a, b, m), (b, c, m), (c, a, m) with
//        depth + 1.
//    Surviving faces keep their relative order; children of all split faces
//    are appended after them ("new faces at the end"), so the face order and
//    the resulting vertex order are deterministic and independent of any
//    hash/pointer ordering.
//
// 3. Conformity: a centroid split inserts an interior vertex and three
//    interior edges (a-m, b-m, c-m); the boundary edges (a,b), (b,c), (c,a)
//    are unchanged and adjacent faces are untouched, so no hanging nodes are
//    ever created and the triangulation stays conforming.
//
// 4. Budget: maxVertices == 0 disables the vertex cap [G]. Otherwise it is a
//    hard limit on vertices.size(); splits stop as soon as the limit is
//    reached (every split adds exactly one vertex, so final vertices <=
//    maxVertices). maxVertices below the base vertex count is a failure;
//    maxVertices == base vertex count is valid and yields the base TIN.
//
// 5. maxDepth bounds the number of splits on any face (0 = base faces are
//    never split).
//
// 6. Termination: maxDepth is finite, so every face can split at most
//    maxDepth times; with maxVertices != 0 the vertex count is bounded.
//
// 7. Failure modes (core::Result<Tin>): empty height callback; baseLatBands
//    < 2; baseLonBands < 3; curvatureThreshold non-finite or <= 0; base
//    vertex count > uint32 max; maxVertices < base vertex count (when the
//    cap is enabled); non-finite heightFn at a base vertex or at a sampled
//    centroid; Tin::build validation failure.
//    Faces at maxDepth or faces skipped once the budget is exhausted are not
//    sampled (heightFn is not called for their centroids), so a non-finite
//    height confined to such a face is not observable; base vertices are
//    always validated.
//
// 8. Determinism: the same params + height function produce bitwise identical
//    vertices (order, pos, baseElevation) and faces.

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"  // appendPolarCaps [W24/F9]

namespace riftfall::sgm::tin {

struct AdaptiveTinParams {
    std::uint32_t baseLatBands = 6;        // >= 2
    std::uint32_t baseLonBands = 8;        // >= 3
    double curvatureThreshold = 0.05;      // finite, > 0
    std::uint32_t maxDepth = 4;            // >= 0; 0 disables refinement
    std::uint32_t maxVertices = 0;         // 0 = unlimited [G]
};

using AdaptiveHeightFn = std::function<double(const core::CylCoord&)>;

inline core::Result<Tin> buildAdaptiveTin(const AdaptiveTinParams& params,
                                          const AdaptiveHeightFn& heightFn) {
    using Res = core::Result<Tin>;

    if (!heightFn) {
        return Res::failure("tin_adaptive: height callback is empty");
    }
    if (params.baseLatBands < 2) {
        return Res::failure("tin_adaptive: baseLatBands must be >= 2");
    }
    if (params.baseLonBands < 3) {
        return Res::failure("tin_adaptive: baseLonBands must be >= 3");
    }
    if (!std::isfinite(params.curvatureThreshold) || !(params.curvatureThreshold > 0.0)) {
        return Res::failure("tin_adaptive: curvatureThreshold must be finite and > 0");
    }
    const std::uint64_t baseCount =
        static_cast<std::uint64_t>(params.baseLatBands) *
        static_cast<std::uint64_t>(params.baseLonBands);
    if (baseCount > static_cast<std::uint64_t>(0xFFFFFFFFu)) {
        return Res::failure("tin_adaptive: base grid too large");
    }
    if (params.maxVertices != 0 && params.maxVertices < baseCount) {
        return Res::failure("tin_adaptive: maxVertices (" +
                            std::to_string(params.maxVertices) +
                            ") is below base vertex count (" +
                            std::to_string(baseCount) + ")");
    }

    const std::uint32_t latBands = params.baseLatBands;
    const std::uint32_t lonBands = params.baseLonBands;
    const double dLon = core::kTwoPi / static_cast<double>(lonBands);
    const double dLat = core::kPi / static_cast<double>(latBands);

    // --- Base vertices (same layout as buildSyntheticCylinderTin) ----------
    std::vector<TinVertex> vertices;
    vertices.reserve(static_cast<std::size_t>(baseCount));
    for (std::uint32_t j = 0; j < latBands; ++j) {
        const double lat = -core::kHalfPi + (static_cast<double>(j) + 0.5) * dLat;
        for (std::uint32_t i = 0; i < lonBands; ++i) {
            core::CylCoord p;
            p.lon = core::wrapLon(static_cast<double>(i) * dLon);
            p.lat = lat;
            p.z = 0.0;
            const double h = static_cast<double>(heightFn(p));
            if (!std::isfinite(h)) {
                return Res::failure("tin_adaptive: non-finite height at base vertex (" +
                                    std::to_string(j) + "," + std::to_string(i) + ")");
            }
            const float hf = static_cast<float>(h);
            if (!std::isfinite(hf)) {
                return Res::failure("tin_adaptive: height out of float range at base vertex (" +
                                    std::to_string(j) + "," + std::to_string(i) + ")");
            }
            TinVertex v;
            v.id = static_cast<std::uint32_t>(j * lonBands + i);
            v.pos = p;
            v.baseElevation = hf;
            v.kind = core::NodeKind::Regular;
            vertices.push_back(v);
        }
    }

    // --- Base faces (row-alternating diagonals, CCW) ------------------------
    struct WorkFace {
        std::uint32_t a = 0;
        std::uint32_t b = 0;
        std::uint32_t c = 0;
        std::uint32_t depth = 0;
    };
    std::vector<WorkFace> faces;
    faces.reserve(static_cast<std::size_t>(
        2ULL * static_cast<std::uint64_t>(latBands - 1) *
        static_cast<std::uint64_t>(lonBands)));
    for (std::uint32_t j = 0; j + 1 < latBands; ++j) {
        for (std::uint32_t i = 0; i < lonBands; ++i) {
            const std::uint32_t iNext = (i + 1) % lonBands;
            const std::uint32_t v00 = j * lonBands + i;
            const std::uint32_t v01 = j * lonBands + iNext;
            const std::uint32_t v10 = (j + 1) * lonBands + i;
            const std::uint32_t v11 = (j + 1) * lonBands + iNext;
            if ((j % 2u) == 0u) {
                faces.push_back(WorkFace{v00, v01, v11, 0});
                faces.push_back(WorkFace{v00, v11, v10, 0});
            } else {
                faces.push_back(WorkFace{v00, v01, v10, 0});
                faces.push_back(WorkFace{v01, v11, v10, 0});
            }
        }
    }

    // --- Adaptive centroid refinement rounds --------------------------------
    const std::size_t kMaxVerticesU32 =
        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max());
    for (;;) {
        std::vector<WorkFace> kept;
        std::vector<WorkFace> children;
        kept.reserve(faces.size());
        children.reserve(faces.size());
        bool anySplit = false;

        for (const WorkFace& f : faces) {
            if (f.depth >= params.maxDepth) {
                kept.push_back(f);
                continue;
            }
            if (params.maxVertices != 0 &&
                vertices.size() >= static_cast<std::size_t>(params.maxVertices)) {
                kept.push_back(f);
                continue;
            }
            const core::CylCoord& pa = vertices[f.a].pos;
            const core::CylCoord& pb = vertices[f.b].pos;
            const core::CylCoord& pc = vertices[f.c].pos;

            // Seam-aware planar centroid (unwrapped around vertex a).
            const double dlonB = detail::wrapDiffSigned(pb.lon - pa.lon);
            const double dlonC = detail::wrapDiffSigned(pc.lon - pa.lon);
            core::CylCoord m;
            m.lon = core::wrapLon(pa.lon + (dlonB + dlonC) / 3.0);
            m.lat = core::clampLat((pa.lat + pb.lat + pc.lat) / 3.0);
            m.z = 0.0;

            const double hm = static_cast<double>(heightFn(m));
            if (!std::isfinite(hm)) {
                return Res::failure("tin_adaptive: non-finite height at centroid (" +
                                    std::to_string(f.a) + "," + std::to_string(f.b) +
                                    "," + std::to_string(f.c) + ")");
            }
            const float hmf = static_cast<float>(hm);
            if (!std::isfinite(hmf)) {
                return Res::failure("tin_adaptive: height out of float range at centroid (" +
                                    std::to_string(f.a) + "," + std::to_string(f.b) +
                                    "," + std::to_string(f.c) + ")");
            }

            // Barycentric weights at the planar centroid are exactly 1/3 each.
            const double interp =
                (static_cast<double>(vertices[f.a].baseElevation) +
                 static_cast<double>(vertices[f.b].baseElevation) +
                 static_cast<double>(vertices[f.c].baseElevation)) / 3.0;
            const double err = std::fabs(hm - interp);
            if (!(err > params.curvatureThreshold)) {
                kept.push_back(f);
                continue;
            }

            if (vertices.size() >= kMaxVerticesU32) {
                return Res::failure("tin_adaptive: too many vertices");
            }
            const std::uint32_t mid = static_cast<std::uint32_t>(vertices.size());
            TinVertex v;
            v.id = mid;
            v.pos = m;
            v.baseElevation = hmf;
            v.kind = core::NodeKind::Regular;
            vertices.push_back(v);

            const std::uint32_t nd = f.depth + 1;
            children.push_back(WorkFace{f.a, f.b, mid, nd});
            children.push_back(WorkFace{f.b, f.c, mid, nd});
            children.push_back(WorkFace{f.c, f.a, mid, nd});
            anySplit = true;
        }

        if (!anySplit) {
            faces.swap(kept);
            break;
        }
        kept.insert(kept.end(), children.begin(), children.end());
        faces.swap(kept);
    }

    std::vector<TinFace> outFaces;
    outFaces.reserve(faces.size() + 2ULL * lonBands);
    for (const WorkFace& f : faces) {
        outFaces.push_back(TinFace{f.a, f.b, f.c});
    }

    // [W24/F9] Polar caps close the open lat bands so locateFace covers the
    // whole cylinder up to +-pi/2. Cap fans are NOT centroid-refined (they are
    // appended after refinement); shared ring edges are unchanged, so the
    // mesh stays conforming. Pole heights use the same injected height field.
    if (auto capRes = appendPolarCaps(vertices, outFaces, latBands, lonBands,
                                      heightFn);
        !capRes.ok()) {
        return Res::failure(capRes.error());
    }

    return Tin::build(std::move(vertices), std::move(outFaces));
}

} // namespace riftfall::sgm::tin
