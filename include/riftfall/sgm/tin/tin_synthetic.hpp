#pragma once

// Synthetic cylindrical TIN builder (M2-prep for tests and W11).
//
// HEADER-ONLY / std-only. Used to exercise TIN/flow-graph logic against an
// analytic height function h(p) (later this can be wrapped around W6
// NoiseStackEvaluator::evaluate_bake without coupling this header to noise/).
//
// ---------------------------------------------------------------------------
// Decisions [G] (layout, documented)
// ---------------------------------------------------------------------------
//
// 1. Grid: latBands rows x lonBands columns (latBands >= 2, lonBands >= 3).
//    lon_i = 2*pi*i / lonBands, i = 0..lonBands-1 (wrapped into [0, 2*pi), B5).
//    lat_j = -pi/2 + (j + 0.5) * pi / latBands, j = 0..latBands-1: row centres
//    of equal lat cells, so no vertex sits on a degenerate pole (open cylinder
//    with lat span (-pi/2, pi/2)). The seam closes purely through the wrap of
//    column lonBands-1 to column 0 (faces across the seam are ordinary).
//
// 2. Vertex index = j * lonBands + i; Tin::build assigns id = index. Vertex
//    height baseElevation = float(heightFn(pos with z = 0)); pos.z is kept 0
//    (elevation lives in baseElevation, not in the auxiliary z).
//
// 3. Quads -> 2 triangles each with a deterministic row-alternating diagonal:
//    for quad (j, i), with v00=(j,i), v01=(j,i+1), v10=(j+1,i), v11=(j+1,i+1):
//      j even: (v00, v01, v11), (v00, v11, v10)   [diagonal v00-v11]
//      j odd : (v00, v01, v10), (v01, v11, v10)   [diagonal v01-v10]
//    Both triangles are CCW in (lon, lat). Alternating by row removes a global
//    diagonal bias and keeps every interior vertex at degree 6.
//
// 4. Counts: V = latBands * lonBands, F = 2 * (latBands - 1) * lonBands,
//    E = 3*V - 2*lonBands (V - E + F = 0, open cylinder Euler characteristic).
//
// 5. A non-finite heightFn result surfaces as Tin::build validation failure.

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::tin {

// Build a regular cylindrical TIN sampled from heightFn(CylCoord) -> double.
template <typename HeightFn>
core::Result<Tin> buildSyntheticCylinderTin(std::uint32_t latBands,
                                            std::uint32_t lonBands,
                                            HeightFn&& heightFn) {
    if (latBands < 2) {
        return core::Result<Tin>::failure("tin_synthetic: latBands must be >= 2");
    }
    if (lonBands < 3) {
        return core::Result<Tin>::failure("tin_synthetic: lonBands must be >= 3");
    }
    const std::uint64_t total =
        static_cast<std::uint64_t>(latBands) * static_cast<std::uint64_t>(lonBands);
    if (total > static_cast<std::uint64_t>(0xFFFFFFFFu)) {
        return core::Result<Tin>::failure("tin_synthetic: grid too large");
    }

    const double dLon = core::kTwoPi / static_cast<double>(lonBands);
    const double dLat = core::kPi / static_cast<double>(latBands);

    std::vector<TinVertex> vertices;
    vertices.reserve(static_cast<std::size_t>(total));
    for (std::uint32_t j = 0; j < latBands; ++j) {
        const double lat = -core::kHalfPi + (static_cast<double>(j) + 0.5) * dLat;
        for (std::uint32_t i = 0; i < lonBands; ++i) {
            core::CylCoord p;
            p.lon = core::wrapLon(static_cast<double>(i) * dLon);
            p.lat = lat;
            p.z = 0.0;
            const double h = static_cast<double>(heightFn(p));
            TinVertex v;
            v.id = static_cast<std::uint32_t>(j * lonBands + i);
            v.pos = p;
            v.baseElevation = static_cast<float>(h);
            v.kind = core::NodeKind::Regular;
            vertices.push_back(v);
        }
    }

    std::vector<TinFace> faces;
    const std::uint64_t faceCount =
        2ULL * (static_cast<std::uint64_t>(latBands) - 1ULL) *
        static_cast<std::uint64_t>(lonBands);
    faces.reserve(static_cast<std::size_t>(faceCount));
    for (std::uint32_t j = 0; j + 1 < latBands; ++j) {
        for (std::uint32_t i = 0; i < lonBands; ++i) {
            const std::uint32_t iNext = (i + 1) % lonBands;
            const std::uint32_t v00 = j * lonBands + i;
            const std::uint32_t v01 = j * lonBands + iNext;
            const std::uint32_t v10 = (j + 1) * lonBands + i;
            const std::uint32_t v11 = (j + 1) * lonBands + iNext;
            if ((j % 2u) == 0u) {
                faces.push_back(TinFace{v00, v01, v11});
                faces.push_back(TinFace{v00, v11, v10});
            } else {
                faces.push_back(TinFace{v00, v01, v10});
                faces.push_back(TinFace{v01, v11, v10});
            }
        }
    }

    return Tin::build(std::move(vertices), std::move(faces));
}

} // namespace riftfall::sgm::tin
