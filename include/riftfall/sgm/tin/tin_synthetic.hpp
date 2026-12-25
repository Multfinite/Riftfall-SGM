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
// 4. Polar caps [W24/F9]: two pole vertices (lon=0, lat=+-pi/2) plus fan
//    triangles to the top/bottom ring close the open lat bands, so the mesh
//    covers the whole cylinder up to the poles (locateFace never returns
//    nullopt near a pole). Counts: V = latBands*lonBands + 2,
//    F = 2*(latBands-1)*lonBands + 2*lonBands = 2*latBands*lonBands,
//    E = 3*latBands*lonBands = 3*V - 6 (closed cylinder/sphere-like Euler
//    V - E + F = 2). Cap seam fan across lon 0/2pi is an ordinary wrap face.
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

// Append north/south pole vertices and fan triangles closing the open
// lat bands of a row-major cylindrical grid (latBands rows x lonBands
// columns, vertex id = j*lonBands+i). Vertices/faces are appended; pole
// ids are the current vertices.size() and vertices.size()+1 (Tin::build
// reassigns sequential ids anyway). Shared by the synthetic builder and
// the adaptive base mesh so both cover the full cylinder [W24/F9].
// North fan order (poleN, ring[i], ring[i+1]) and south fan order
// (poleS, ring[i+1], ring[i]) are CCW/outward-positive in unwrapped
// (lon,lat); the seam last->first edge is an ordinary wrapped face.
template <typename HeightFn>
core::Result<void> appendPolarCaps(std::vector<TinVertex>& vertices,
                                   std::vector<TinFace>& faces,
                                   std::uint32_t latBands,
                                   std::uint32_t lonBands,
                                   HeightFn&& heightFn) {
    if (latBands < 1 || lonBands < 3) {
        return core::Result<void>::failure("appendPolarCaps: bad grid dimensions");
    }
    const double dLat = core::kPi / static_cast<double>(latBands);
    const double topLat = -core::kHalfPi +
                          (static_cast<double>(latBands - 1) + 0.5) * dLat;
    const double bottomLat = -core::kHalfPi + 0.5 * dLat;
    const std::uint32_t topRow = (latBands - 1u) * lonBands;
    const std::uint32_t bottomRow = 0u;

    const std::size_t poleNIdx = vertices.size();
    const std::size_t poleSIdx = poleNIdx + 1;

    auto makePole = [&](double lat, std::size_t idx) -> core::Result<void> {
        core::CylCoord p;
        p.lon = 0.0;
        p.lat = lat;
        p.z = 0.0;
        const double h = static_cast<double>(heightFn(p));
        if (!std::isfinite(h)) {
            return core::Result<void>::failure(
                "appendPolarCaps: non-finite height at pole lat " +
                std::to_string(lat));
        }
        const float hf = static_cast<float>(h);
        if (!std::isfinite(hf)) {
            return core::Result<void>::failure(
                "appendPolarCaps: height out of float range at pole lat " +
                std::to_string(lat));
        }
        TinVertex v;
        v.id = static_cast<std::uint32_t>(idx);
        v.pos = p;
        v.baseElevation = hf;
        v.kind = core::NodeKind::Regular;
        vertices.push_back(v);
        return core::Result<void>::success();
    };

    if (auto r = makePole(core::kHalfPi, poleNIdx); !r.ok()) return r;
    if (auto r = makePole(-core::kHalfPi, poleSIdx); !r.ok()) return r;

    const auto poleN = static_cast<std::uint32_t>(poleNIdx);
    const auto poleS = static_cast<std::uint32_t>(poleSIdx);
    for (std::uint32_t i = 0; i < lonBands; ++i) {
        const std::uint32_t iNext = (i + 1) % lonBands;
        // North cap: outward CCW (pole, top[i], top[i+1]).
        faces.push_back(TinFace{poleN, topRow + i, topRow + iNext});
        // South cap: outward CCW (pole, bottom[i+1], bottom[i]).
        faces.push_back(TinFace{poleS, bottomRow + iNext, bottomRow + i});
    }
    (void)topLat;
    (void)bottomLat;
    return core::Result<void>::success();
}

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
    vertices.reserve(static_cast<std::size_t>(total) + 2u);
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
            static_cast<std::uint64_t>(lonBands) +
        2ULL * static_cast<std::uint64_t>(lonBands);  // polar cap fans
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

    if (auto capRes = appendPolarCaps(vertices, faces, latBands, lonBands,
                                      heightFn);
        !capRes.ok()) {
        return core::Result<Tin>::failure(capRes.error());
    }

    return Tin::build(std::move(vertices), std::move(faces));
}

} // namespace riftfall::sgm::tin
