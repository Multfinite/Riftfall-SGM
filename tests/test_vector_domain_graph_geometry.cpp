#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// Vector-regions geometry/domain-graph port tests (VEC-0/V1a/V1b, header-only,
// no spherely). Goldens were collected from the Python reference
// (planetgen.vector_regions.* with spherely 0.1.1, explicit radius 6371000.0).
// Where this port deliberately differs from spherely it is marked [G] in the
// headers; tolerances below reflect that.

#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/policy.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"
#include "riftfall/sgm/vector_regions/dissolve.hpp"
#include "riftfall/sgm/vector_regions/coverage.hpp"
#include "riftfall/sgm/vector_regions/mesh_adapter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace riftfall::sgm::vector_regions;
using namespace riftfall::sgm::climate;

namespace {

constexpr double kR = EARTH_RADIUS_M;

double relDiff(double a, double b) {
    const double scale = std::max(std::fabs(a), std::fabs(b));
    if (scale == 0.0) return 0.0;
    return std::fabs(a - b) / scale;
}

bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

bool hasError(const ValidationReport& r, const std::string& needle) {
    for (const std::string& e : r.errors) {
        if (e.find(needle) != std::string::npos) return true;
    }
    return false;
}

bool hasError(const CoverageReport& r, const std::string& needle) {
    for (const std::string& e : r.errors) {
        if (e.find(needle) != std::string::npos) return true;
    }
    return false;
}

PolygonPiece quad(double lon0, double lat0, double lon1, double lat1) {
    Ring r;
    r.push_back(LonLat{lon0, lat0});
    r.push_back(LonLat{lon1, lat0});
    r.push_back(LonLat{lon1, lat1});
    r.push_back(LonLat{lon0, lat1});
    r.push_back(LonLat{lon0, lat0});
    return PolygonPiece{r};
}

PolygonPiece q1Piece() { return quad(0.0, 0.0, 1.0, 1.0); }
PolygonPiece q2Piece() { return quad(1.0, 0.0, 2.0, 1.0); }

// Antimeridian-crossing 2x1 degree strip around lon 180 (short geodesic edges).
PolygonPiece crossingPiece() {
    Ring r;
    r.push_back(LonLat{179.0, 0.0});
    r.push_back(LonLat{-179.0, 0.0});
    r.push_back(LonLat{-179.0, 1.0});
    r.push_back(LonLat{179.0, 1.0});
    r.push_back(LonLat{179.0, 0.0});
    return PolygonPiece{r};
}

// One of four 90-degree lunes covering the whole sphere:
// [N, equator(lonA), S, equator(lonB), N] with lonB = lonA + 90.
PolygonPiece lunePiece(int k) {
    static const double eq_lon[4] = {-180.0, -90.0, 0.0, 90.0};
    const double lon_a = eq_lon[k % 4];
    const double lon_b = eq_lon[(k + 1) % 4];
    Ring r;
    r.push_back(LonLat{0.0, 90.0});
    r.push_back(LonLat{lon_a, 0.0});
    r.push_back(LonLat{0.0, -90.0});
    r.push_back(LonLat{lon_b, 0.0});
    r.push_back(LonLat{0.0, 90.0});
    return PolygonPiece{r};
}

bool sameRingPoints(const Ring& ring, const std::vector<LonLat>& pts) {
    if (ring.size() != pts.size()) return false;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (!approx(ring[i].lon, pts[i].lon, 1e-12)) return false;
        if (!approx(ring[i].lat, pts[i].lat, 1e-12)) return false;
    }
    return true;
}

// Valid 4-domain spherical graph from four lunes (area sum = 4*pi*R^2).
DomainGraph makeLuneGraph() {
    DomainGraph g;
    g.radius_m = kR;
    g.strategy = "relief-anchored";
    for (int k = 0; k < 4; ++k) {
        const PolygonPiece piece = lunePiece(k);
        const CentroidResult c = pieceCentroid(piece);
        Domain d;
        d.id = k;
        d.centroid_lon = c.lon_deg;
        d.centroid_lat = c.lat_deg;
        d.area_m2 = pieceAreaM2(piece);
        d.polygon = {piece};
        d.kind = "land";
        d.representative_xyz = c.xyz;
        d.neighbors = {(k + 3) % 4, (k + 1) % 4};
        std::sort(d.neighbors.begin(), d.neighbors.end());
        g.domains.push_back(d);
    }
    const double meridian_len = std::numbers::pi * kR; // N -> equator -> S
    const int pairs[4][2] = {{0, 1}, {1, 2}, {2, 3}, {0, 3}};
    for (const auto& pr : pairs) {
        BoundaryEdge e;
        e.a = pr[0];
        e.b = pr[1];
        e.length_m = meridian_len;
        e.shared_length_m = meridian_len;
        e.normal_azimuth_deg_a_to_b =
            normalAzimuthDegAToB(g.domains[static_cast<std::size_t>(e.a)].centroid_lon,
                                 g.domains[static_cast<std::size_t>(e.a)].centroid_lat,
                                 g.domains[static_cast<std::size_t>(e.b)].centroid_lon,
                                 g.domains[static_cast<std::size_t>(e.b)].centroid_lat);
        e.kind = "internal";
        g.edges.push_back(e);
    }
    return g;
}

} // namespace

// ===========================================================================
// spherical_ops
// ===========================================================================
TEST_CASE("spherical_ops: quad area, analytic difference, centroid, perimeter") {
    const PolygonPiece q1 = q1Piece();
    const PolygonPiece q2 = q2Piece();

    const double area1 = pieceAreaM2(q1);
    const double area2 = pieceAreaM2(q2);
    // spherely golden (rel diff ~3e-16).
    CHECK(relDiff(area1, 12363997753.679913) < 1e-9);
    CHECK(relDiff(area2, 12363997753.679913) < 1e-9);

    // Analytic lat-lon rectangle on the sphere: R^2 * dlon * (sin(lat2)-sin(lat1)).
    const double analytic =
        kR * kR * (1.0 * std::numbers::pi / 180.0) *
        (std::sin(1.0 * std::numbers::pi / 180.0) - 0.0);
    CHECK(relDiff(analytic, 12363683990.261118) < 1e-9);
    // Geodesic polygon vs lat-lon rectangle differs by the geodesic bulge.
    CHECK(relDiff(area1, analytic) < 5e-5);

    const CentroidResult c1 = pieceCentroid(q1);
    CHECK(approx(c1.lon_deg, 0.5, 1e-5));
    CHECK(approx(c1.lat_deg, 0.5000063423218223, 1e-5));
    CHECK(approx(detail::vnorm(c1.xyz), 1.0, 1e-12));
    CHECK(approx(c1.xyz.x, std::cos(c1.lat_deg * std::numbers::pi / 180.0) *
                              std::cos(c1.lon_deg * std::numbers::pi / 180.0),
               1e-12));

    // Perimeter (haversine great-circle edges), golden = spherely perimeter.
    CHECK(relDiff(piecePerimeterM(q1), 444762.77062250266) < 1e-9);
    CHECK(approx(ringPerimeterM(q1[0]), piecePerimeterM(q1), 1e-12));
    CHECK(piecePerimeterM(q1) > 0.0);

    // 1 degree of latitude at the equator.
    CHECK(relDiff(arcLengthM(LonLat{0.0, 0.0}, LonLat{0.0, 1.0}), 111194.92664455874) < 1e-9);

    // Lune and tetrahedron-face exact areas (pi*R^2 and 4*pi*R^2 total).
    const double piR2 = std::numbers::pi * kR * kR;
    for (int k = 0; k < 4; ++k) {
        CHECK(relDiff(pieceAreaM2(lunePiece(k)), piR2) < 1e-9);
    }
    // One face of the regular tetrahedron (3 vertices) = 1/4 of the sphere.
    Ring tetra_ring;
    tetra_ring.push_back(LonLat{45.0, 35.264389682754654});
    tetra_ring.push_back(LonLat{-45.0, -35.264389682754654});
    tetra_ring.push_back(LonLat{135.0, -35.264389682754654});
    tetra_ring.push_back(LonLat{45.0, 35.264389682754654});
    CHECK(relDiff(pieceAreaM2(PolygonPiece{tetra_ring}), piR2) < 1e-9);

    // Concave U-shape: golden from spherely.
    Ring u;
    u.push_back(LonLat{0.0, 0.0});
    u.push_back(LonLat{3.0, 0.0});
    u.push_back(LonLat{3.0, 3.0});
    u.push_back(LonLat{2.0, 3.0});
    u.push_back(LonLat{2.0, 1.0});
    u.push_back(LonLat{1.0, 1.0});
    u.push_back(LonLat{1.0, 3.0});
    u.push_back(LonLat{0.0, 3.0});
    u.push_back(LonLat{0.0, 0.0});
    CHECK(relDiff(pieceAreaM2(PolygonPiece{u}), 86517852439.46806) < 1e-9);

    // Hole subtraction: outer quad 0..2 x 0..2 with inner hole quad 0.5..1.5 x 0.5..1.5.
    const PolygonPiece outer = quad(0.0, 0.0, 2.0, 2.0);
    const PolygonPiece inner = quad(0.5, 0.5, 1.5, 1.5);
    PolygonPiece with_hole = outer;
    with_hole.push_back(inner[0]);
    const double expected = pieceAreaM2(outer) - pieceAreaM2(inner);
    CHECK(relDiff(pieceAreaM2(with_hole), expected) < 1e-9);
    CHECK(pieceAreaM2(with_hole) < pieceAreaM2(outer));
    CHECK(pieceAreaM2(with_hole) > 0.0);
}

TEST_CASE("spherical_ops: antimeridian crossing area/centroid and safe pieces") {
    const PolygonPiece cross = crossingPiece();
    CHECK(ringHasLonJump(cross[0]));
    CHECK(!antimeridianSafe(cross));
    CHECK(!ringHasLonJump(q1Piece()[0]));
    CHECK(antimeridianSafe(q1Piece()));

    // Direct spherical area/centroid of the 2x1 deg strip across lon 180.
    CHECK(relDiff(pieceAreaM2(cross), 24729878317.18273) < 1e-9);
    const CentroidResult cc = pieceCentroid(cross);
    CHECK(approx(std::fabs(cc.lon_deg), 180.0, 1e-9));
    CHECK(approx(cc.lat_deg, 0.5000634550643837, 1e-5));

    // Split at the 0-deg meridian, exactly like planetgen.climate.polygons.
    const auto pieces = antimeridianSafePieces(cross);
    REQUIRE(pieces.size() == 2);
    CHECK(sameRingPoints(pieces[0][0], {{0.0, 0.0}, {-179.0, 0.0}, {-179.0, 1.0},
                                        {0.0, 1.0}, {0.0, 0.0}}));
    CHECK(sameRingPoints(pieces[1][0], {{179.0, 0.0}, {0.0, 0.0}, {0.0, 1.0},
                                        {179.0, 1.0}, {179.0, 0.0}}));
    for (const PolygonPiece& p : pieces) {
        // Each clipped half lies within +/-180 deg longitude (no jumps).
        CHECK(antimeridianSafe(p));
        CHECK(p.size() == 1);
        CHECK(p[0].front().lon == p[0].back().lon);
        CHECK(p[0].front().lat == p[0].back().lat);
        // Golden spherely areas of the two clipped halves (they are large
        // spherical regions because the clipped top edge is a 179-deg geodesic).
        CHECK(relDiff(pieceAreaM2(p), 89875065027519.0) < 1e-9);
    }
    // A piece without a longitude jump is returned unchanged as one piece.
    const auto same = antimeridianSafePieces(q1Piece());
    REQUIRE(same.size() == 1);
    CHECK(same[0].size() == 1);
    CHECK(sameRingPoints(same[0][0], q1Piece()[0]));

    // Ring with an equator wrap: centroid lon uses atan2 -> (-180,180].
    const LonLat roundtrip = lonLatFromXyz(lonLatToXyz(-135.0, 42.0));
    CHECK(approx(roundtrip.lon, -135.0, 1e-9));
    CHECK(approx(roundtrip.lat, 42.0, 1e-9));
}

TEST_CASE("spherical_ops: shared boundary length and pieces perimeter/centroid") {
    const PolygonPiece q1 = q1Piece();
    const PolygonPiece q2 = q2Piece();
    const PolygonPiece far_piece = quad(100.0, 0.0, 101.0, 1.0);

    // Adjacent quads share exactly the 1-deg meridian edge (counted once [G]).
    const double shared = sharedBoundaryLengthM(q1, q2);
    CHECK(relDiff(shared, 111194.92664455874) < 1e-9);
    CHECK(relDiff(shared_boundary_length_m(q1, q2), shared) <= 1e-12);
    CHECK(sharedBoundaryLengthM(q1, far_piece) == 0.0);
    CHECK(sharedBoundaryLengthM(q1, q1) > 2.0 * shared); // closed quad boundary

    const std::vector<PolygonPiece> both{q1, q2};
    CHECK(relDiff(sharedBoundaryLengthM(std::vector<PolygonPiece>{q1},
                                        std::vector<PolygonPiece>{q2}),
                  shared) <= 1e-12);

    CHECK(relDiff(piecesPerimeterM(both), 2.0 * piecePerimeterM(q1)) <= 1e-12);
    CHECK(relDiff(piecesAreaM2(both), 2.0 * pieceAreaM2(q1)) <= 1e-12);

    // Pieces centroid: area-weighted unit-xyz centroid of q1+q2.
    const CentroidResult union_c = piecesCentroid(both);
    CHECK(approx(union_c.lon_deg, 1.0, 1e-5));
    CHECK(approx(union_c.lat_deg, 0.5000253807895172, 1e-5));
}

// ===========================================================================
// domain_graph
// ===========================================================================
TEST_CASE("domain_graph: valid four-lune spherical graph validates and converts") {
    DomainGraph g = makeLuneGraph();
    REQUIRE(g.n_domains() == 4);
    REQUIRE(g.n_edges() == 4);

    const ValidationReport rep = g.validate();
    CHECK(rep.ok);
    CHECK(rep.errors.empty());
    CHECK(rep.n_domains == 4);
    CHECK(rep.n_edges == 4);
    CHECK(rep.ids_ok);
    CHECK(rep.coords_ok);
    CHECK(rep.neighbors_symmetric);
    CHECK(rep.edge_orientation_ok);
    CHECK(rep.edges_match_cells);
    CHECK(rep.lengths_ok);
    CHECK(rep.area_rel_error <= AREA_REL_TOL);
    CHECK(relDiff(rep.sphere_area_m2, 4.0 * std::numbers::pi * kR * kR) < 1e-12);

    // Domain 0 neighbors are {1, 3} after sorting.
    REQUIRE(g.domains[0].neighbors.size() == 2);
    CHECK(g.domains[0].neighbors[0] == 1);
    CHECK(g.domains[0].neighbors[1] == 3);

    // toCellGraph copies areas, centers, neighbors and edges.
    const CellGraph cg = toCellGraph(g);
    CHECK(cg.radius_m == g.radius_m);
    CHECK(cg.nCells() == 4);
    CHECK(cg.nEdges() == 4);
    REQUIRE(cg.area_m2.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(cg.area_m2[i] == g.domains[i].area_m2);
        CHECK(cg.center_lon_deg[i] == g.domains[i].centroid_lon);
        CHECK(cg.center_lat_deg[i] == g.domains[i].centroid_lat);
        CHECK(cg.neighbors[i] == g.domains[i].neighbors);
        CHECK(cg.edge_a[i] == g.edges[i].a);
        CHECK(cg.edge_b[i] == g.edges[i].b);
        CHECK(cg.edge_length_m[i] == g.edges[i].length_m);
        CHECK(cg.edge_shared_m[i] == g.edges[i].shared_length_m);
    }
}

TEST_CASE("domain_graph: validate error paths mirror Python") {
    // ids-not-sequential
    {
        DomainGraph g = makeLuneGraph();
        g.domains[1].id = 5;
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.ids_ok);
        CHECK(hasError(r, "ids-not-sequential"));
    }
    // centroid-nonfinite / centroid-out-of-range
    {
        DomainGraph g = makeLuneGraph();
        g.domains[1].centroid_lon = std::numeric_limits<double>::quiet_NaN();
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.coords_ok);
        CHECK(hasError(r, "centroid-nonfinite:1"));
    }
    {
        DomainGraph g = makeLuneGraph();
        g.domains[1].centroid_lat = 95.0;
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.coords_ok);
        CHECK(hasError(r, "centroid-out-of-range:1"));
    }
    // representative-xyz-invalid
    {
        DomainGraph g = makeLuneGraph();
        g.domains[2].representative_xyz =
            Vec3{0.0, std::numeric_limits<double>::infinity(), 0.0};
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.coords_ok);
        CHECK(hasError(r, "representative-xyz-invalid:2"));
    }
    // area-invalid (+ area-sum-mismatch)
    {
        DomainGraph g = makeLuneGraph();
        g.domains[0].area_m2 = 0.0;
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(hasError(r, "area-invalid:0"));
        CHECK(hasError(r, "area-sum-mismatch"));
        CHECK(r.area_rel_error > AREA_REL_TOL);
    }
    // neighbor-range
    {
        DomainGraph g = makeLuneGraph();
        g.domains[0].neighbors = {1, 99};
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(hasError(r, "neighbor-range:0"));
    }
    // neighbors-not-sorted-unique
    {
        DomainGraph g = makeLuneGraph();
        g.domains[0].neighbors = {3, 1};
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(hasError(r, "neighbors-not-sorted-unique:0"));
        CHECK(r.neighbors_symmetric); // 3 and 1 both list 0
    }
    // neighbor-asym (sorted, valid range, but 2 does not list 0)
    {
        DomainGraph g = makeLuneGraph();
        g.domains[0].neighbors = {1, 2, 3};
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.neighbors_symmetric);
        CHECK(hasError(r, "neighbor-asym:0-2"));
        CHECK(hasError(r, "edges-do-not-match-neighbors"));
    }
    // area-sum-mismatch alone
    {
        DomainGraph g = makeLuneGraph();
        g.domains[0].area_m2 *= 1.1;
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(hasError(r, "area-sum-mismatch"));
        CHECK(r.area_rel_error > 1e-9);
    }
    // edge-range (swapped a/b)
    {
        DomainGraph g = makeLuneGraph();
        std::swap(g.edges[0].a, g.edges[0].b);
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.edge_orientation_ok);
        CHECK(hasError(r, "edge-range:(1, 0)"));
    }
    // edge-dup
    {
        DomainGraph g = makeLuneGraph();
        g.edges.push_back(g.edges[0]);
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.edges_match_cells);
        CHECK(hasError(r, "edge-dup:(0, 1)"));
    }
    // edge-length / edge-shared-length
    {
        DomainGraph g = makeLuneGraph();
        g.edges[0].length_m = 0.0;
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.lengths_ok);
        CHECK(hasError(r, "edge-length:(0, 1)"));
    }
    {
        DomainGraph g = makeLuneGraph();
        g.edges[0].shared_length_m = std::numeric_limits<double>::quiet_NaN();
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.lengths_ok);
        CHECK(hasError(r, "edge-shared-length:(0, 1)"));
    }
    // edges-do-not-match-neighbors (missing edge)
    {
        DomainGraph g = makeLuneGraph();
        g.edges.pop_back(); // drops (0, 3)
        const ValidationReport r = g.validate();
        CHECK(!r.ok);
        CHECK(!r.edges_match_cells);
        CHECK(hasError(r, "edges-do-not-match-neighbors"));
    }
}

// ===========================================================================
// policy
// ===========================================================================
TEST_CASE("policy: alias normalization matches Python __post_init__") {
    CoveragePolicy a;
    a.min_area = 5.0;
    const CoveragePolicy an = a.normalized();
    CHECK(an.min_area == 5.0);
    CHECK(an.min_area_m2 == 5.0);

    CoveragePolicy b;
    b.min_area_m2 = 12.0;
    CHECK(b.normalized().min_area == 12.0);

    CoveragePolicy c;
    c.snap_tolerance = 0.25;
    CHECK(c.normalized().snap_tolerance_deg == 0.25);

    CoveragePolicy d;
    d.snap_tolerance_deg = 1e-4;
    CHECK(d.normalized().snap_tolerance == 1e-4);

    CoveragePolicy e;
    e.overlap_tolerance_m2 = 3.0;
    CHECK(e.normalized().overlap_tolerance == 3.0);

    CoveragePolicy f;
    f.overlap_tolerance = 2.0;
    CHECK(f.normalized().overlap_tolerance_m2 == 2.0);

    // Defaults untouched.
    const CoveragePolicy def = CoveragePolicy().normalized();
    CHECK(def.min_area == 0.0);
    CHECK(def.min_area_m2 == 0.0);
    CHECK(def.snap_tolerance == 1e-9);
    CHECK(def.snap_tolerance_deg == 1e-9);
    CHECK(def.overlap_tolerance == 1.0);
    CHECK(def.overlap_tolerance_m2 == 1.0);
    CHECK(!def.oriented);
    CHECK(!def.check_overlaps);
    CHECK(def.antimeridian_safe);

    // DissolvePolicy derives CoveragePolicy.
    DissolvePolicy dp;
    dp.min_area_m2 = 9.0;
    dp.snap_tolerance_deg = 1e-6;
    dp.overlap_tolerance_m2 = 4.0;
    const CoveragePolicy dpn = dp.normalized();
    CHECK(dpn.min_area == 9.0);
    CHECK(dpn.min_area_m2 == 9.0);
    CHECK(dpn.snap_tolerance == 1e-6);
    CHECK(dpn.snap_tolerance_deg == 1e-6);
    CHECK(dpn.overlap_tolerance == 4.0);
    CHECK(dpn.overlap_tolerance_m2 == 4.0);
}

// ===========================================================================
// dissolve
// ===========================================================================
TEST_CASE("dissolve: adjacent quads merge, conserve area, centroid and aliases") {
    const PolygonPiece q1 = q1Piece();
    const PolygonPiece q2 = q2Piece();
    const std::vector<PolygonPiece> input{q1, q2};

    const double q_area = pieceAreaM2(q1);
    const double union_golden = 24727995507.359818;

    const Geography merged = dissolvePieces(input);
    REQUIRE(merged.size() == 1);
    CHECK(relDiff(piecesAreaM2(input), union_golden) < 1e-9);
    CHECK(relDiff(piecesAreaM2(merged), union_golden) < 1e-9);
    CHECK(relDiff(piecesAreaM2(merged), piecesAreaM2(input)) < 1e-9);
    CHECK(relDiff(piecesAreaM2(merged), 2.0 * q_area) < 1e-9);

    const AreaConservationReport cons = areaConservation(input);
    CHECK(cons.ok);
    CHECK(cons.rel_error <= 1e-5);
    CHECK(relDiff(cons.input_area_m2, union_golden) < 1e-9);
    CHECK(relDiff(cons.merged_area_m2, union_golden) < 1e-9);

    const CentroidResult dc = dissolveCentroid(input);
    CHECK(approx(dc.lon_deg, 1.0, 1e-5));
    CHECK(approx(dc.lat_deg, 0.5000253807895172, 1e-5));
    CHECK(approx(detail::vnorm(dc.xyz), 1.0, 1e-12));
    // xyz is consistent with returned lon/lat.
    const Vec3 from_ll = lonLatToXyz(dc.lon_deg, dc.lat_deg);
    CHECK(approx(dc.xyz.x, from_ll.x, 1e-12));
    CHECK(approx(dc.xyz.y, from_ll.y, 1e-12));
    CHECK(approx(dc.xyz.z, from_ll.z, 1e-12));

    // Snake_case alias.
    const CentroidResult dc2 = dissolve_centroid(input);
    CHECK(dc2.lon_deg == dc.lon_deg);
    CHECK(dc2.lat_deg == dc.lat_deg);

    // build_dissolved_domain
    const Domain dd = buildDissolvedDomain(input, 7, kR, "land");
    CHECK(dd.id == 7);
    CHECK(dd.kind == "land");
    CHECK(approx(dd.centroid_lon, dc.lon_deg, 1e-12));
    CHECK(approx(dd.centroid_lat, dc.lat_deg, 1e-12));
    CHECK(relDiff(dd.area_m2, piecesAreaM2(merged)) < 1e-12);
    CHECK(!dd.polygon.empty());
    REQUIRE(dd.representative_xyz.has_value());
    CHECK(approx(detail::vnorm(*dd.representative_xyz), 1.0, 1e-12));
    CHECK(dd.neighbors.empty());

    // Aliases all behave as dissolve_pieces.
    CHECK(dissolve(input).size() == 1);
    CHECK(dissolveRegion(input).size() == 1);
    CHECK(dissolveCells(input).size() == 1);
    CHECK(unionPieces(input).size() == 1);
    CHECK(mergePieces(input).size() == 1);
    CHECK(dissolvePolygons(input).size() == 1);
    CHECK(geographyToPieces(merged).size() == 1);
    CHECK(polygonCount(merged) == 1);
    CHECK(polygon_count(geography_to_pieces(merged)) == 1);
}

TEST_CASE("dissolve: non-adjacent pieces stay separate; crossing; snap; min_area") {
    const PolygonPiece q1 = q1Piece();
    const PolygonPiece far_piece = quad(100.0, 0.0, 101.0, 1.0);

    // Disjoint pieces -> two outer pieces, area conserved.
    const Geography apart = dissolvePieces({q1, far_piece});
    REQUIRE(apart.size() == 2);
    CHECK(relDiff(piecesAreaM2(apart), pieceAreaM2(q1) + pieceAreaM2(far_piece)) < 1e-9);

    // Crossing piece without splitting: single piece, golden area.
    const Geography raw_cross = dissolvePieces({crossingPiece()}, CoveragePolicy(), false, false);
    REQUIRE(raw_cross.size() == 1);
    CHECK(relDiff(piecesAreaM2(raw_cross), 24729878317.18273) < 1e-9);

    // Split halves share the lon=0 meridian edge -> re-merge into one piece;
    // area conserved relative to the two split pieces.
    const Geography split = antimeridianSafePieces(crossingPiece());
    REQUIRE(split.size() == 2);
    const AreaConservationReport cross_cons = areaConservation(split);
    CHECK(cross_cons.ok);
    CHECK(cross_cons.rel_error <= 1e-5);
    const Geography rejoined = dissolvePieces(split);
    REQUIRE(rejoined.size() == 1);
    CHECK(relDiff(cross_cons.input_area_m2, 2.0 * 89875065027519.0) < 1e-9);

    // Snap tolerance: q2 perturbed by 1e-6 deg is not merged by default
    // (vertex keys differ), but snap_tolerance_deg = 1e-5 restores the
    // shared edges and merges the two pieces.
    PolygonPiece q2p = q2Piece();
    for (LonLat& p : q2p[0]) {
        p.lon += 1e-6;
        p.lat += 1e-6;
    }
    const Geography unsnapped = dissolvePieces({q1, q2p});
    CHECK(unsnapped.size() == 2);
    const Geography snapped = dissolvePieces({q1, q2p}, CoveragePolicy(), false, true,
                                             std::optional<double>{1e-5});
    CHECK(snapped.size() == 1);
    CHECK(relDiff(piecesAreaM2(snapped), 24727995507.359818) < 1e-5);

    // min_area policy: if everything is filtered out, keep originals (safe).
    CoveragePolicy p;
    p.min_area_m2 = 1e30;
    const Geography kept = dissolvePieces({q1, q2Piece()}, p);
    CHECK(kept.size() == 1);
    CHECK(relDiff(piecesAreaM2(kept), 24727995507.359818) < 1e-9);

    // Determinism: two runs produce identical coordinates.
    const Geography r1 = dissolvePieces({q1, q2Piece()});
    const Geography r2 = dissolvePieces({q1, q2Piece()});
    REQUIRE(r1.size() == r2.size());
    for (std::size_t pi = 0; pi < r1.size(); ++pi) {
        REQUIRE(r1[pi].size() == r2[pi].size());
        for (std::size_t ri = 0; ri < r1[pi].size(); ++ri) {
            REQUIRE(r1[pi][ri].size() == r2[pi][ri].size());
            for (std::size_t k = 0; k < r1[pi][ri].size(); ++k) {
                CHECK(r1[pi][ri][k].lon == r2[pi][ri][k].lon);
                CHECK(r1[pi][ri][k].lat == r2[pi][ri][k].lat);
            }
        }
    }
}

// ===========================================================================
// coverage
// ===========================================================================
TEST_CASE("coverage: remove_duplicate_edges / clean_edges") {
    DomainGraph g;
    g.radius_m = kR;
    BoundaryEdge e0;
    e0.a = 1;
    e0.b = 0;
    e0.length_m = 5.0;
    e0.shared_length_m = 4.0;
    e0.normal_azimuth_deg_a_to_b = 33.0;
    e0.kind = "internal";
    BoundaryEdge self;
    self.a = 2;
    self.b = 2;
    self.length_m = 1.0;
    self.shared_length_m = 1.0;
    BoundaryEdge dup;
    dup.a = 0;
    dup.b = 1;
    dup.length_m = 9.0;
    dup.shared_length_m = 9.0;
    BoundaryEdge other;
    other.a = 0;
    other.b = 2;
    other.length_m = 6.0;
    other.shared_length_m = 3.0;
    g.edges = {e0, self, dup, other};

    DomainGraph& cleaned = removeDuplicateEdges(g);
    REQUIRE(cleaned.edges.size() == 2);
    // (1,0) canonicalized to (0,1) keeping its own payload.
    CHECK(cleaned.edges[0].a == 0);
    CHECK(cleaned.edges[0].b == 1);
    CHECK(cleaned.edges[0].length_m == 5.0);
    CHECK(cleaned.edges[0].shared_length_m == 4.0);
    REQUIRE(cleaned.edges[0].normal_azimuth_deg_a_to_b.has_value());
    CHECK(*cleaned.edges[0].normal_azimuth_deg_a_to_b == 33.0);
    CHECK(cleaned.edges[0].kind == "internal");
    CHECK(cleaned.edges[1].a == 0);
    CHECK(cleaned.edges[1].b == 2);
    CHECK(cleaned.edges[1].length_m == 6.0);

    // clean_edges is the same operation.
    DomainGraph g2;
    g2.edges = {e0, self, dup};
    DomainGraph& c2 = cleanEdges(g2);
    REQUIRE(c2.edges.size() == 1);
    CHECK(c2.edges[0].a == 0);
    CHECK(c2.edges[0].b == 1);
}

TEST_CASE("coverage: validate_coverage defaults, overlap detection, tolerance") {
    DomainGraph g = makeLuneGraph();
    g.domains[0].polygon = {lunePiece(0)};
    g.domains[1].polygon = {lunePiece(1)};
    g.domains[2].polygon = {lunePiece(2)};
    g.domains[3].polygon = {lunePiece(3)};

    // Default: base validation only, overlaps not checked.
    {
        const CoverageReport r = validateCoverage(g);
        CHECK(r.ok);
        CHECK(r.coverage_checked);
        CHECK(!r.overlaps_checked);
        CHECK(r.coverage_ok);
        CHECK(r.overlap_pairs.empty());
        CHECK(r.errors.empty());
        CHECK(r.ids_ok);
        CHECK(r.coords_ok);
        CHECK(r.neighbors_symmetric);
        CHECK(r.edge_orientation_ok);
        CHECK(r.edges_match_cells);
        CHECK(r.lengths_ok);
        CHECK(r.area_rel_error <= AREA_REL_TOL);
    }
    // small_mesh forces the overlap pass; adjacent lunes do not overlap.
    {
        const CoverageReport r = validateCoverage(g, false, true);
        CHECK(r.ok);
        CHECK(r.overlaps_checked);
        CHECK(r.coverage_ok);
        CHECK(r.overlap_pairs.empty());
    }
    // check_overlaps forces it too.
    {
        const CoverageReport r = validateCoverage(g, true, false);
        CHECK(r.ok);
        CHECK(r.overlaps_checked);
        CHECK(r.coverage_ok);
    }
    // policy.check_overlaps forces it too.
    {
        CoveragePolicy pol;
        pol.check_overlaps = true;
        const CoverageReport r = validateCoverage(g, false, false, pol);
        CHECK(r.ok);
        CHECK(r.overlaps_checked);
    }
    // validate_topology is an alias.
    {
        const CoverageReport r = validateTopology(g);
        CHECK(r.ok);
        CHECK(r.coverage_checked);
        CHECK(!r.overlaps_checked);
        CHECK(r.coverage_ok);
    }
    // Overlap areas: adjacent lunes share only the boundary; identical overlap.
    const double piR2 = std::numbers::pi * kR * kR;
    CHECK(overlapAreaM2(g.domains[0], g.domains[1]) < 1.0);
    CHECK(relDiff(overlapAreaM2(g.domains[0], g.domains[0]), piR2) < 1e-9);

    // Duplicate domain polygon -> overlap:0-1.
    {
        DomainGraph dup = g;
        dup.domains[1].polygon = {lunePiece(0)};
        const CoverageReport r = validateCoverage(dup, true);
        CHECK(!r.ok);
        CHECK(!r.coverage_ok);
        CHECK(!r.overlap_pairs.empty());
        REQUIRE(r.overlap_pairs.size() == 1);
        CHECK(std::get<0>(r.overlap_pairs[0]) == 0);
        CHECK(std::get<1>(r.overlap_pairs[0]) == 1);
        CHECK(relDiff(std::get<2>(r.overlap_pairs[0]), piR2) < 1e-9);
        CHECK(hasError(r, "overlap:0-1"));
        // Base validation flags are still clean.
        CHECK(r.ids_ok);
        CHECK(r.coords_ok);
        CHECK(r.neighbors_symmetric);
        CHECK(r.edges_match_cells);
    }
    // min_area raises the overlap tolerance (Python behavior: tol = max of
    // overlap_tolerance_m2, overlap_tolerance, min_area_m2).
    {
        DomainGraph dup = g;
        dup.domains[1].polygon = {lunePiece(0)};
        CoveragePolicy pol;
        pol.min_area_m2 = 1e30;
        const CoverageReport r = validateCoverage(dup, true, false, pol);
        CHECK(r.ok);
        CHECK(r.overlaps_checked);
        CHECK(r.coverage_ok);
        CHECK(r.overlap_pairs.empty());
    }
}

// ===========================================================================
// mesh_adapter
// ===========================================================================
TEST_CASE("mesh_adapter: local azimuth goldens") {
    CHECK(approx(normalAzimuthDegAToB(0.0, 0.0, 1.0, 0.0), 90.0, 1e-9));
    CHECK(approx(normalAzimuthDegAToB(0.0, 0.0, 0.0, 1.0), 0.0, 1e-9));
    CHECK(approx(normalAzimuthDegAToB(-10.0, 20.0, 10.0, 25.0), 71.14613692464081, 1e-9));
    CHECK(approx(normalAzimuthDegAToB(179.0, 0.0, -179.0, 0.0), 90.0, 1e-9));
    CHECK(approx(normal_azimuth_deg_a_to_b(0.0, 0.0, 1.0, 0.0), 90.0, 1e-9));
    CHECK(std::string(MESH_ADAPTER_STRATEGY) == "mesh-adapter");
}

TEST_CASE("mesh_adapter: MeshLike and CellGraph adapters") {
    // --- MeshLike ---
    MeshLike mesh;
    mesh.radius_m = kR;
    mesh.strategy = "legacy-mesh";
    mesh.cells.resize(2);
    mesh.cells[0].id = 0;
    mesh.cells[0].center_lon = 0.5;
    mesh.cells[0].center_lat = 0.5;
    mesh.cells[0].area_m2 = pieceAreaM2(q1Piece());
    mesh.cells[0].polygon = {q1Piece()};
    mesh.cells[0].neighbors = {1};
    mesh.cells[1].id = 1;
    mesh.cells[1].center_lon = 1.5;
    mesh.cells[1].center_lat = 0.5;
    mesh.cells[1].area_m2 = pieceAreaM2(q2Piece());
    mesh.cells[1].polygon = {q2Piece()};
    mesh.cells[1].neighbors = {0};
    mesh.edges.push_back(MeshEdge{0, 1, 111194.92664455874, 111194.92664455874});

    const std::vector<bool> water{true, false};
    const std::vector<int> landform{3, 4};
    const std::vector<double> height{10.0, 200.0};
    const DomainGraph dg = meshToDomainGraph(mesh, &water, &landform, &height);
    CHECK(dg.strategy == "mesh-adapter");
    CHECK(dg.radius_m == kR);
    CHECK(dg.n_domains() == 2);
    CHECK(dg.n_edges() == 1);
    CHECK(dg.params.find("source_schema") != dg.params.end());
    CHECK(dg.params.at("source_schema") == "planet.climate-mesh/1");
    CHECK(dg.params.at("source_strategy") == "legacy-mesh");

    CHECK(dg.domains[0].kind == "ocean");
    CHECK(dg.domains[0].is_water.has_value());
    CHECK(*dg.domains[0].is_water == true);
    CHECK(dg.domains[1].kind == "land");
    CHECK(*dg.domains[1].is_water == false);
    CHECK(dg.domains[0].elevation_min_m.has_value());
    CHECK(*dg.domains[0].elevation_min_m == 10.0);
    CHECK(*dg.domains[0].elevation_max_m == 10.0);
    CHECK(*dg.domains[0].elevation_mean_m == 10.0);
    CHECK(*dg.domains[1].elevation_mean_m == 200.0);
    CHECK(*dg.domains[0].landform_class == 3);
    CHECK(*dg.domains[1].landform_class == 4);
    REQUIRE(dg.domains[0].representative_xyz.has_value());
    const Vec3 xyz0 = lonLatToXyz(0.5, 0.5);
    CHECK(approx(dg.domains[0].representative_xyz->x, xyz0.x, 1e-12));
    CHECK(approx(dg.domains[0].representative_xyz->y, xyz0.y, 1e-12));
    CHECK(approx(dg.domains[0].representative_xyz->z, xyz0.z, 1e-12));
    CHECK(dg.edges[0].a == 0);
    CHECK(dg.edges[0].b == 1);
    CHECK(dg.edges[0].kind == "internal");
    REQUIRE(dg.edges[0].normal_azimuth_deg_a_to_b.has_value());
    CHECK(approx(*dg.edges[0].normal_azimuth_deg_a_to_b, 89.99563662149524, 1e-9));
    CHECK(approx(dg.edges[0].length_m, 111194.92664455874, 1e-9));

    // Without is_water/landform/height -> "unknown" + empty optionals.
    const DomainGraph bare = mesh_to_domain_graph(mesh);
    CHECK(bare.domains[0].kind == "unknown");
    CHECK(!bare.domains[0].is_water.has_value());
    CHECK(!bare.domains[0].elevation_min_m.has_value());
    CHECK(!bare.domains[0].landform_class.has_value());
    CHECK(bare.params.at("source_schema") == "planet.climate-mesh/1");

    // Length mismatches throw std::invalid_argument.
    const std::vector<bool> bad_water{true};
    CHECK_THROWS_AS(meshToDomainGraph(mesh, &bad_water), std::invalid_argument);
    const std::vector<int> bad_landform{1};
    CHECK_THROWS_AS(meshToDomainGraph(mesh, nullptr, &bad_landform), std::invalid_argument);
    const std::vector<double> bad_height{1.0};
    CHECK_THROWS_AS(meshToDomainGraph(mesh, nullptr, nullptr, &bad_height),
                    std::invalid_argument);

    // --- climate::CellGraph adapter (derives neighbors from edges) ---
    CellGraph cg;
    cg.radius_m = kR;
    cg.area_m2 = {pieceAreaM2(q1Piece()), pieceAreaM2(q2Piece())};
    cg.center_lon_deg = {0.5, 1.5};
    cg.center_lat_deg = {0.5, 0.5};
    cg.edge_a = {0};
    cg.edge_b = {1};
    cg.edge_length_m = {111194.92664455874};
    cg.edge_shared_m = {111194.92664455874};

    const DomainGraph from_cg = meshToDomainGraph(cg, std::vector<PolygonPiece>{q1Piece(), q2Piece()});
    CHECK(from_cg.strategy == "mesh-adapter");
    CHECK(from_cg.radius_m == kR);
    REQUIRE(from_cg.n_domains() == 2);
    REQUIRE(from_cg.domains[0].neighbors.size() == 1);
    CHECK(from_cg.domains[0].neighbors[0] == 1);
    REQUIRE(from_cg.domains[1].neighbors.size() == 1);
    CHECK(from_cg.domains[1].neighbors[0] == 0);
    CHECK(from_cg.domains[0].kind == "unknown");
    CHECK(from_cg.domains[0].area_m2 == cg.area_m2[0]);
    CHECK(from_cg.domains[0].centroid_lon == 0.5);
    CHECK(from_cg.domains[1].centroid_lat == 0.5);
    REQUIRE(from_cg.edges[0].normal_azimuth_deg_a_to_b.has_value());
    CHECK(approx(*from_cg.edges[0].normal_azimuth_deg_a_to_b, 89.99563662149524, 1e-9));
    const ValidationReport cgv = from_cg.validate();
    CHECK(cgv.neighbors_symmetric);
    CHECK(cgv.edges_match_cells);
    CHECK(cgv.edge_orientation_ok);
    CHECK(cgv.lengths_ok);
    CHECK(cgv.ids_ok);
    CHECK(cgv.coords_ok);

    // Explicit CellGraph neighbors are copied.
    cg.neighbors = {{1}, {0}};
    const DomainGraph with_n = meshToDomainGraph(cg, std::vector<PolygonPiece>{q1Piece(), q2Piece()});
    REQUIRE(with_n.domains[0].neighbors.size() == 1);
    CHECK(with_n.domains[0].neighbors[0] == 1);

    // Wrong polygon count throws.
    CHECK_THROWS_AS(meshToDomainGraph(cg, std::vector<PolygonPiece>{q1Piece()}),
                    std::invalid_argument);

    // Derived neighbors are sorted and unique (3 cells, edges listed unordered).
    CellGraph cg3;
    cg3.radius_m = kR;
    cg3.area_m2 = {1.0e12, 1.0e12, 1.0e12};
    cg3.center_lon_deg = {0.0, 10.0, 20.0};
    cg3.center_lat_deg = {0.0, 0.0, 0.0};
    cg3.edge_a = {0, 0, 1};
    cg3.edge_b = {2, 1, 2};
    cg3.edge_length_m = {1.0e6, 1.0e6, 1.0e6};
    cg3.edge_shared_m = {1.0e5, 1.0e5, 1.0e5};
    const DomainGraph g3 = meshToDomainGraph(cg3,
        std::vector<PolygonPiece>{q1Piece(), q2Piece(), quad(2.0, 0.0, 3.0, 1.0)});
    REQUIRE(g3.domains[0].neighbors.size() == 2);
    CHECK(g3.domains[0].neighbors[0] == 1);
    CHECK(g3.domains[0].neighbors[1] == 2);
    CHECK(g3.domains[2].neighbors == std::vector<int>({0, 1}));
}
