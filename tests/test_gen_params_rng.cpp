#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/rng.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <string>

TEST_CASE("rng splitmix64/stream_seed golden") {
    using namespace riftfall::sgm::gen;
    CHECK(splitmix64(1ULL) == 10451216379200822465ULL);
    CHECK(stream_seed(12345ULL, "stage") == 16876072360390078169ULL);
}

TEST_CASE("rng Pcg32 sequence golden") {
    using namespace riftfall::sgm::gen;
    auto s = create(12345ULL, "stage", "pcg32");
    CHECK(s->next_u32() == 1361083421U);
    CHECK(s->next_u32() == 2061239766U);
    CHECK(s->next_u32() == 1768131549U);
    CHECK(s->next_u32() == 3040840959U);
    CHECK(s->next_u32() == 4021205356U);
}

TEST_CASE("rng SplitMix64Stream sequence golden") {
    using namespace riftfall::sgm::gen;
    auto s = create(999ULL, "abc", "splitmix64");
    CHECK(s->next_u32() == 3422455970U);
    CHECK(s->next_u32() == 1881058278U);
    CHECK(s->next_u32() == 460861U);
    CHECK(s->next_u32() == 2572196217U);
    CHECK(s->next_u32() == 541225779U);
}

TEST_CASE("rng uniform/randint/shuffled golden") {
    using namespace riftfall::sgm::gen;
    auto s = create(7ULL, "x", "pcg32");
    CHECK(s->uniform() >= 0.0);
    CHECK(s->uniform() < 1.0);
    // fresh
    auto s2 = create(7ULL, "x", "pcg32");
    CHECK(s2->uniform_range(2.0, 5.0) > 3.0);
    auto s3 = create(7ULL, "x", "pcg32");
    CHECK(s3->randint(1, 6) >= 1);
    auto s4 = create(7ULL, "x", "pcg32");
    auto sh = s4->shuffled(std::vector<int>{1,2,3,4,5});
    CHECK(sh.size() == 5);
    auto s5 = create(7ULL, "x", "pcg32");
    CHECK(s5->choice(std::vector<int>{10,20,30}) != 0);
}

TEST_CASE("rng algorithms/create") {
    using namespace riftfall::sgm::gen;
    auto a = algorithms();
    CHECK(a.size() == 2);
    CHECK(a[0] == "pcg32");
    CHECK(a[1] == "splitmix64");
    CHECK_THROWS_AS(create(1ULL, "s", "nope"), std::invalid_argument);
}

TEST_CASE("params defaults validate") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    p.validate();
    CHECK(p.plates_min == 67);
    CHECK(p.plates_max == 123);
    CHECK(p.orbit_eccentricity == 0.0);
    CHECK(p.sea_ice_enabled == true);
}

TEST_CASE("params to_dict golden") {
    using namespace riftfall::sgm::gen;
    using namespace riftfall::sgm::worldsim;
    PlanetParams p{};
    std::string golden = R"json({"plates": {"min": 67, "max": 123, "northPoleCap": false, "southPoleCap": false}, "platePoints": {"min": 7, "max": 37}, "plateAreaSpread": {"min": 0.1, "max": 10.0}, "omegaDegMy": {"min": 0.05, "max": 0.6, "explicit": []}, "landFraction": 0.3, "rotation": {"periodSeconds": 86400.0, "axisTiltDeg": 0.0, "axisAzimuthDeg": 0.0, "retrograde": false, "tidalLock": false, "orbitEccentricity": 0.0, "orbitPerihelionLongitudeDeg": 0.0, "orbitPeriodDays": 365.25}, "star": {"distanceAU": 2.5, "bondAlbedo": 0.85, "spectralClass": "A0V", "luminosityLSun": 40.0, "teffK": 9600.0, "s0Scale": 1.0}, "climate": {"gravityMS2": 9.80665, "oceanAlbedo": 0.35, "landAlbedo": 0.4, "iceAlbedo": 0.45, "cloudinessDefault": 0.5, "transportDWm2K": 3.0, "transportBWm2K": 2.09, "p0HPa": 1013.25, "greenhouseForcingWm2": -750.0, "heatCapacityOceanJM2K": 200000000.0, "heatCapacityLandJM2K": 5000000.0, "seaIceEnabled": true, "seaIceFreezeTempC": -1.9, "seaIceGrowthMPerDayK": 0.003, "seaIceMeltMPerDayK": 0.01, "seaIceMaxThicknessM": 3.0, "seaIceFullFractionThicknessM": 0.5, "iceBridgeEnabled": true, "iceBridgeFractionThreshold": 0.9, "iceBridgeThicknessThresholdM": 0.5, "iceAlbedoPasses": 2, "iceOceanPasses": 2}, "shelfWidthDeg": 1.2, "crustBlendDeg": 2.0, "boundaryBlendMmYr": 40.0, "boundaryNoiseDeg": 1.4, "coastDetailM": 220.0, "mountains": {"upliftPerMmYr": 60.0, "maxUpliftM": null, "beltWidthDeg": 5.0}, "ocean": {"depthM": [3800.0, 5600.0], "thermalDepthM": 2600.0, "thermalScaleDeg": 40.0, "roughnessM": 260.0, "hillsM": 620.0}, "lakes": {"depthMinM": null, "depthMaxM": null}, "warp": {"amplitudeDeg": 14.0, "cellDeg": 40.0}, "coast": {"wiggleDeg": 5.0, "polarTaperDeg": 25.0, "roughnessM": 700.0, "windowM": 500.0}, "land": {"elevationM": [600.0, 1600.0], "reliefM": 1400.0, "roughnessM": 350.0, "plateau": [1200.0, 18.0], "basin": [900.0, 12.0], "fault": [500.0, 9.0, 6.0], "mound": [600.0, 4.0], "plainFlatness": 0.6}, "platesShape": {"radiusDeg": [6.0, 24.0], "radiusWeight": 1.0, "grid": [720, 360], "capCrust": ["land", "land"], "capRadiusDeg": 6.0}, "noiseM": 900.0, "landReliefM": 1400.0, "landformsEnabled": true, "pluginDir": "plugins", "terrainFlow": {"enabled": true, "classBinding": true, "blockHeightM": 3000.0, "dragCoeff": 0.35, "slopeCoeff": 0.15, "channelCoeff": 0.1, "stabilityN": 0.012, "gwdCoeff": 0.015, "blockingCoeff": 0.8, "maxDragFraction": 0.6}, "grid": [1440, 720], "bandStepM": 250.0, "bandGeometry": "isobands", "bandToleranceDeg": 0.08, "bandGridStep": 1, "vectorLatClampDeg": 90.0, "poleCapTexture": 1024, "poleCapOverlapDeg": 0.5, "hillshadeAzimuthDeg": 315.0, "hillshadeZenithDeg": 45.0, "hillshadeLevels": 12, "hillshadeVectorGridStep": 3, "hillshadeVectorSmoothingCells": 1, "crustBaseM": {"continental": 300.0, "oceanic": -4500.0, "mixed": -1200.0, "shelf": -250.0, "transformRidge": 250.0, "convergenceScale": 3.0}, "fineGrid": [360, 180], "noiseCells": {"broad": 6, "hills": 24, "detail": 80, "warp": 4, "boundary": 12, "wiggle": 96, "coast": 128, "octaves": 3, "gain": 0.55, "maxCells": 128}, "plateLayout": {"dartGap": 0.7, "minGapDivisor": 6.0, "capMinPlates": 2}, "seaLevelFit": {"bandM": 2000.0, "flips": 12, "crustBonus": 0.1}, "hydro": {"planetRadiusKm": 9556.5, "minRiverAreaKm2": 60000.0, "widthCoeff": 2.0, "depthCoeff": 0.05, "maxRiverNodes": 4000, "minWidthM": 8.0, "minDepthM": 0.4, "depthExponent": 0.6, "maxRivers": 200, "lakeMinAreaDivisor": 4000, "maxLakes": 120}, "vectors": {"coastSimplifyDeg": 0.06, "riverSimplifyDeg": 0.03, "outlineToleranceDeg": 0.05}, "textures": {"relief": [4096, 2048], "plates": [1024, 512]}, "viewer": {"distance": 3.0, "minRadius": 1.25, "fov": 1.6, "zoomMin": 0.7, "zoomMax": 4.5, "zoomSensitivity": 0.0012, "haloDeg": 0.055, "autoRotate": 0.21, "rimPower": 2.4, "shadeMin": 0.42, "shadeGain": 0.72, "light": [-0.55, 0.62, 0.86]}})json";
    auto g = parse(golden);
    auto c = p.to_dict();
    CHECK(dump(g) == dump(c));
}

TEST_CASE("params validate errors") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    p.orbit_eccentricity = 0.96;
    CHECK_THROWS_AS(p.validate(), std::invalid_argument);
    PlanetParams p2{};
    p2.orbit_eccentricity = -0.1;
    CHECK_THROWS_AS(p2.validate(), std::invalid_argument);
    PlanetParams p3{};
    p3.ice_albedo_passes = 0;
    CHECK_THROWS_AS(p3.validate(), std::invalid_argument);
}

TEST_CASE("params omegas") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    CHECK(p.omegas().empty());
    p.plates_min = 2;
    p.plates_max = 2;
    p.omega_explicit = std::vector<double>{1.0, -2.0};
    auto o = p.omegas();
    CHECK(o.size() == 2);
    CHECK(o[0] == 1.0);
    CHECK(o[1] == 2.0);
}

TEST_CASE("params set_field") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    p.set_field("orbit_eccentricity", "0.0167");
    CHECK(std::fabs(p.orbit_eccentricity - 0.0167) < 1e-12);
    p.set_field("ice_albedo_passes", "3");
    CHECK(p.ice_albedo_passes == 3);
    p.set_field("sea_ice_enabled", "false");
    CHECK(p.sea_ice_enabled == false);
    p.set_field("heat_capacity_ocean_j_m2_k", "1e7");
    CHECK(std::fabs(p.heat_capacity_ocean_j_m2_k - 1e7) < 1e-6);
    CHECK_THROWS_AS(p.set_field("nope", "1"), std::invalid_argument);
}

TEST_CASE("params pole_cap_limit_deg") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    CHECK(p.pole_cap_limit_deg() == doctest::Approx(89.5));
}

TEST_CASE("params orbit ice fields") {
    using namespace riftfall::sgm::gen;
    PlanetParams p{};
    CHECK(p.sea_ice_freeze_temp_c == -1.9);
    CHECK(p.ice_albedo_passes == 2);
    CHECK(p.ice_ocean_passes == 2);
}
