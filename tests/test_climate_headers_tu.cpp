#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// Single-TU integration guard: every shared-climate header must coexist in one
// translation unit (no ODR/redefinition conflicts between constants/helpers).
#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/climate/moisture.hpp"
#include "riftfall/sgm/climate/ebalance.hpp"
#include "riftfall/sgm/climate/wind.hpp"
#include "riftfall/sgm/climate/ocean.hpp"
#include "riftfall/sgm/climate/ice.hpp"
#include "riftfall/sgm/climate/classify.hpp"
#include "riftfall/sgm/climate/insolation.hpp"
#include "riftfall/sgm/climate/albedo.hpp"
#include "riftfall/sgm/climate/terrain_flow.hpp"
#include "riftfall/sgm/climate/polygons.hpp"
#include "riftfall/sgm/climate/surface.hpp"
#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/climate/regions.hpp"
#include "riftfall/sgm/climate/point.hpp"
#include "riftfall/sgm/climate/orbit.hpp"
#include "riftfall/sgm/climate/insolation_orbit.hpp"
#include "riftfall/sgm/climate/weather.hpp"

TEST_CASE("climate headers single-TU integration") {
    namespace clim = riftfall::sgm::climate;
    CHECK(clim::kEarthRadiusM > 6.0e6);
    CHECK(clim::MONTH_COUNT == 12);
    CHECK(clim::MONTH0_NORTH == 4.0);
    CHECK(clim::MONTH0_SOUTH == 10.0);
    CHECK(clim::SURFACE_MONTH0_NORTH == 4.0);
    CHECK(clim::WEATHER_MESH_MONTHS == 12);
}
