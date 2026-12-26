#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/export/state_export.hpp"
#include "riftfall/sgm/export/field_export.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using riftfall::sgm::exporters::StateExportInput;
using riftfall::sgm::exporters::IceSourceInput;
using riftfall::sgm::exporters::buildT0State;
using riftfall::sgm::exporters::writeT0State;
using riftfall::sgm::exporters::FieldContextInput;
using riftfall::sgm::exporters::buildFieldDocument;
using riftfall::sgm::exporters::fieldJsonText;
using riftfall::sgm::exporters::fieldFilename;
using riftfall::sgm::exporters::isUnavailable;
using riftfall::sgm::exporters::unavailableFields;
using riftfall::sgm::exporters::selectFieldIds;
using riftfall::sgm::exporters::registryEntry;
using riftfall::sgm::exporters::canonicalFieldId;
using riftfall::sgm::exporters::exportReadyFields;
using riftfall::sgm::worldsim::JsonValue;
using riftfall::sgm::worldsim::dump;

static std::vector<double> filled(int ny, int nx, double v) {
    return std::vector<double>(static_cast<std::size_t>(ny) * nx, v);
}
static std::vector<int> filledI(int ny, int nx, int v) {
    return std::vector<int>(static_cast<std::size_t>(ny) * nx, v);
}
static std::vector<std::uint8_t> filledU8(int ny, int nx, std::uint8_t v) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(ny) * nx, v);
}

static StateExportInput baseState(int ny=4, int nx=8) {
    StateExportInput in;
    in.nx = nx; in.ny = ny;
    in.field_nested.assign(static_cast<std::size_t>(ny+1), std::vector<double>(static_cast<std::size_t>(nx+1), 0.0));
    // water mask like python test
    std::vector<std::uint8_t> water = {
        1,1,1,0,0,1,1,1,
        1,1,0,0,0,0,1,1,
        1,0,0,0,0,0,0,1,
        1,1,1,0,0,1,1,1
    };
    in.is_water = water;
    in.t_annual = filled(ny,nx,10.0);
    in.cloud = filled(ny,nx,0.4);
    in.p_annual = filled(ny,nx,500.0);
    in.e_ann = filled(ny,nx,450.0);
    in.w_mm = filled(ny,nx,12.0);
    in.sst = filled(ny,nx,9.0);
    in.sal = filled(ny,nx,35.0);
    in.wind_u = filled(ny,nx,0.0);
    in.wind_v = filled(ny,nx,0.0);
    in.koppen = filledI(ny,nx,0);
    in.biome_id = filledI(ny,nx,0);
    in.albedo = filled(ny,nx,0.2);
    in.seed = 0x5EED;
    in.epoch = "0x5eed@c1";
    in.version = 1;
    return in;
}

TEST_CASE("state_export basic schema and fields") {
    auto in = baseState();
    auto st = buildT0State(in);
    CHECK(st.get("schema").as_string() == "planet.state/1");
    CHECK(st.get("meta").get("t").as_number() == 0.0);
    CHECK(st.get("meta").get("epoch").as_string() == "0x5eed@c1");
    CHECK(st.get("meta").get("seed").as_string() == "0x5eed");
    auto layers = st.get("layers");
    CHECK(layers.get("static").contains("elevation_m"));
    CHECK(layers.get("static").contains("land_mask"));
    CHECK(layers.get("static").contains("ocean_mask"));
    CHECK(layers.get("initial").contains("atmosphere.surface_temp_c"));
    CHECK(layers.get("initial").contains("atmosphere.wind_u_ms"));
    CHECK(layers.get("initial").contains("atmosphere.wind_v_ms"));
    CHECK(layers.get("initial").get("cryosphere.sea_ice_fraction").get("proxy").as_bool() == true);
    // diagnostic
    CHECK(layers.get("diagnostic").contains("climate.koppen"));
    CHECK(layers.get("diagnostic").contains("climate.biome_id"));
    CHECK(layers.get("diagnostic").contains("surface.albedo"));
}

TEST_CASE("state_export ice real vs proxy and masks") {
    auto in = baseState();
    IceSourceInput ice;
    ice.ice_fraction_annual = {
        -0.2,0.0,0.25,0.5,1.2,0.75,0.1,0.0,
        0.0,0.1,0.2,0.3,0.4,0.5,0.6,0.7,
        1.0,0.9,0.8,0.7,0.6,0.5,0.4,0.3,
        0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0
    };
    ice.ice_bridge_mask_annual = {
        0,0,1,1,1,0,0,0,
        0,0,0,1,1,0,0,0,
        1,1,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0
    };
    ice.flow_mask_annual = {
        1,1,0,0,0,1,1,1,
        1,0,0,0,0,0,1,1,
        0,0,0,0,0,0,0,1,
        1,1,1,0,0,1,1,1
    };
    in.ice_source = ice;
    auto st = buildT0State(in);
    auto init = st.get("layers").get("initial");
    auto sea = init.get("cryosphere.sea_ice_fraction");
    CHECK(sea.get("proxy").as_bool() == false);
    // clipped values: first row first element -0.2 -> 0.0, 4th 1.2 -> 1.0
    auto data = sea.get("data").as_array();
    CHECK(data.size() == 4);
    auto row0 = data[0].as_array();
    CHECK(std::abs(row0[0].as_number() - 0.0) < 1e-6);
    CHECK(std::abs(row0[4].as_number() - 1.0) < 1e-6);
    CHECK(std::abs(row0[3].as_number() - 0.5) < 1e-6);

    CHECK(init.contains("cryosphere.ice_bridge_mask"));
    auto bridge = init.get("cryosphere.ice_bridge_mask");
    CHECK(bridge.get("kind").as_string() == "mask");
    CHECK(bridge.get("units").as_string() == "1");
    CHECK(bridge.get("proxy").as_bool() == false);
    CHECK(bridge.get("source").as_string() == "generated");
    auto b0 = bridge.get("data").as_array()[0].as_array();
    CHECK(static_cast<int>(b0[2].as_number()) == 1);
    CHECK(static_cast<int>(b0[0].as_number()) == 0);

    CHECK(init.contains("cryosphere.flow_mask"));
    auto flow = init.get("cryosphere.flow_mask");
    CHECK(flow.get("proxy").as_bool() == false);
    auto f0 = flow.get("data").as_array()[0].as_array();
    CHECK(static_cast<int>(f0[0].as_number()) == 1);
    CHECK(static_cast<int>(f0[2].as_number()) == 0);
}

TEST_CASE("state_export fallback proxy when no ice") {
    auto in = baseState();
    in.t_annual = filled(4,8,10.0);
    in.t_annual[0] = -12.0; // water cell (row0 col0 is water)
    in.t_annual[3] = -12.0; // land cell (row0 col3 is land)
    auto st = buildT0State(in);
    auto init = st.get("layers").get("initial");
    CHECK_FALSE(init.contains("cryosphere.ice_bridge_mask"));
    CHECK_FALSE(init.contains("cryosphere.flow_mask"));
    auto sea = init.get("cryosphere.sea_ice_fraction");
    CHECK(sea.get("proxy").as_bool() == true);
    auto row0 = sea.get("data").as_array()[0].as_array();
    CHECK(std::abs(row0[0].as_number() - 1.0) < 1e-5); // cold water -> 1.0
    CHECK(std::abs(row0[3].as_number() - 0.0) < 1e-5); // land -> 0
}

TEST_CASE("state_export ice present but no bridge/flow keys") {
    auto in = baseState();
    IceSourceInput ice;
    ice.ice_fraction_annual = filled(4,8,0.33);
    in.ice_source = ice;
    auto st = buildT0State(in);
    auto init = st.get("layers").get("initial");
    auto sea = init.get("cryosphere.sea_ice_fraction");
    CHECK(sea.get("proxy").as_bool() == false);
    CHECK(std::abs(sea.get("data").as_array()[0].as_array()[0].as_number() - 0.33) < 1e-5);
    CHECK_FALSE(init.contains("cryosphere.ice_bridge_mask"));
    CHECK_FALSE(init.contains("cryosphere.flow_mask"));
}

TEST_CASE("state_export NaN and bad shape errors") {
    auto in = baseState();
    IceSourceInput ice;
    ice.ice_fraction_annual = filled(4,8,0.5);
    ice.ice_fraction_annual[5] = std::nan("");
    in.ice_source = ice;
    CHECK_THROWS_AS(buildT0State(in), std::runtime_error);

    auto in2 = baseState();
    IceSourceInput ice2;
    ice2.ice_fraction_annual = std::vector<double>(4, 0.0); // bad shape
    in2.ice_source = ice2;
    CHECK_THROWS_AS(buildT0State(in2), std::runtime_error);
}

TEST_CASE("state_export writeT0State roundtrip compact+newline") {
    auto in = baseState();
    auto st = buildT0State(in);
    auto tmp = std::filesystem::temp_directory_path() / "riftfall_sgm_state_test.json";
    writeT0State(tmp, st);
    std::ifstream f(tmp, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    CHECK(!text.empty());
    CHECK(text.back() == '\n');
    // compact: no pretty indent spaces at line starts except maybe none; should start with {
    CHECK(text.front() == '{');
    auto parsed = riftfall::sgm::worldsim::parse(text);
    CHECK(parsed.get("meta").get("epoch").as_string() == "0x5eed@c1");
    f.close(); // Windows: open handle blocks remove
    std::filesystem::remove(tmp);
}

static FieldContextInput baseFieldCtx(int ny=4, int nx=2) {
    FieldContextInput c;
    c.nx = nx; c.ny = ny;
    c.height_m = filled(ny,nx,0.0);
    c.water = filledU8(ny,nx,1);
    c.lat.assign(ny, 0.0);
    c.insolation_annual = filled(ny,nx,100.0);
    c.insolation_monthly = filled(12*ny,nx,50.0);
    c.temperature_c = filled(ny,nx,5.0);
    c.t_sfc = filled(ny,nx,6.0);
    c.t_month = filled(12*ny,nx,7.0);
    c.precip_mm_year = filled(ny,nx,300.0);
    c.evap_mm_year = filled(ny,nx,200.0);
    c.moisture_w = filled(ny,nx,10.0);
    c.cloudiness = filled(ny,nx,0.3);
    c.wind_u = filled(ny,nx,1.0);
    c.wind_v = filled(ny,nx,-2.0);
    c.wind_u_month = filled(12*ny,nx,1.0);
    c.wind_v_month = filled(12*ny,nx,-2.0);
    c.ocean_u = filled(ny,nx,0.1);
    c.ocean_v = filled(ny,nx,0.2);
    c.ocean_u_wind = filled(ny,nx,0.01);
    c.ocean_v_wind = filled(ny,nx,0.02);
    c.ocean_u_th = filled(ny,nx,0.03);
    c.ocean_v_th = filled(ny,nx,0.04);
    c.t_ocean = filled(ny,nx,4.0);
    c.salinity_ppt = filled(ny,nx,35.0);
    c.koppen = filledI(ny,nx,1);
    c.biome_id = filledI(ny,nx,2);
    c.aridity = filled(ny,nx,0.5);
    c.p_th = filled(ny,nx,100.0);
    c.mat = filled(ny,nx,5.0);
    c.t_max = filled(ny,nx,20.0);
    c.t_min = filled(ny,nx,-5.0);
    c.p_ann = filled(ny,nx,300.0);
    c.precip_month = filled(12*ny,nx,25.0);
    c.seed = 0x5EED;
    c.rng = "pcg32";
    c.climateVersion = 1;
    c.vector_lat_clamp_deg = 90.0;
    c.epoch = "0x5eed@c1";
    return c;
}

TEST_CASE("field_export registry and selection") {
    auto annual = selectFieldIds("annual");
    auto all = selectFieldIds("all");
    auto none = selectFieldIds("none");
    CHECK(none.empty());
    CHECK(std::find(annual.begin(), annual.end(), "ice.sea_ice_fraction") != annual.end());
    CHECK(std::find(annual.begin(), annual.end(), "ice.thickness_m") != annual.end());
    CHECK(std::find(annual.begin(), annual.end(), "ice.bridge_mask") != annual.end());
    CHECK(std::find(all.begin(), all.end(), "ice.sea_ice_fraction.month.1") != all.end());
    CHECK(std::find(all.begin(), all.end(), "temperature.annual") != annual.end());
    CHECK(std::find(all.begin(), all.end(), "wind.annual") != annual.end());
    // registry entry
    auto e = registryEntry("ice.sea_ice_fraction");
    CHECK(e.kind == "scalar");
    CHECK(e.source == "ICE");
    CHECK(e.units == "1");
    CHECK(e.scope == "always");
    auto em = registryEntry("ice.thickness_m.month.3");
    CHECK(em.scope == "months");
    CHECK(em.month == 3);
    CHECK(em.units == "m");
}

TEST_CASE("field_export unavailable semantics (ice missing)") {
    auto ctx = baseFieldCtx();
    ctx.has_ice = false;
    CHECK(isUnavailable(ctx, "ice.sea_ice_fraction"));
    CHECK(isUnavailable(ctx, "ice.thickness_m"));
    CHECK(isUnavailable(ctx, "ice.bridge_mask"));
    CHECK(isUnavailable(ctx, "ice.flow_mask"));
    CHECK(isUnavailable(ctx, "ice.sea_ice_fraction.month.1"));
    CHECK(isUnavailable(ctx, "ice.flow_mask.month.2"));
    auto un = unavailableFields(ctx, "annual");
    CHECK(std::find(un.begin(), un.end(), "ice.sea_ice_fraction") != un.end());
    // build document marks unavailable
    auto doc = buildFieldDocument(ctx, "ice.sea_ice_fraction");
    CHECK(doc.get("provenance").get("unavailable").as_bool() == true);
    CHECK(doc.get("data").get("v").is_null());
}

TEST_CASE("field_export ice annual/monthly values") {
    auto ctx = baseFieldCtx(4,2);
    ctx.has_ice = true;
    ctx.ice_fraction_annual = filled(4,2,0.25);
    ctx.ice_thickness_annual = filled(4,2,0.5);
    ctx.ice_bridge_mask_annual = filledU8(4,2,1);
    ctx.ice_flow_mask_annual = filledU8(4,2,0);
    // monthly 12*ny*nx
    ctx.ice_fraction_month.assign(12*4*2, 0.0);
    ctx.ice_thickness_month.assign(12*4*2, 0.0);
    ctx.ice_bridge_mask_month.assign(12*4*2, 0);
    ctx.ice_flow_mask_month.assign(12*4*2, 0);
    for (int k=0;k<4*2;++k) {
        ctx.ice_fraction_month[0*4*2 + k] = 0.05; // month 1
        ctx.ice_fraction_month[1*4*2 + k] = 0.10; // month 2
        ctx.ice_thickness_month[2*4*2 + k] = 3.0;  // month 3
        ctx.ice_bridge_mask_month[0*4*2 + k] = 1;  // month 1
        ctx.ice_bridge_mask_month[1*4*2 + k] = 0;  // month 2
        ctx.ice_flow_mask_month[0*4*2 + k] = 1;    // month 1
        ctx.ice_flow_mask_month[1*4*2 + k] = 0;    // month 2
    }
    auto d1 = buildFieldDocument(ctx, "ice.sea_ice_fraction");
    CHECK(d1.get("schema").as_string() == "planet.field/1");
    CHECK(d1.get("kind").as_string() == "scalar");
    CHECK(d1.get("units").as_string() == "1");
    auto v = d1.get("data").get("v").as_array();
    CHECK(v.size() == 4);
    CHECK(std::abs(v[0].as_array()[0].as_number() - 0.25) < 1e-6);

    auto dm1 = buildFieldDocument(ctx, "ice.sea_ice_fraction.month.1");
    CHECK(std::abs(dm1.get("data").get("v").as_array()[0].as_array()[0].as_number() - 0.05) < 1e-6);
    auto dm2 = buildFieldDocument(ctx, "ice.sea_ice_fraction.month.2");
    CHECK(std::abs(dm2.get("data").get("v").as_array()[0].as_array()[0].as_number() - 0.10) < 1e-6);
    auto dt3 = buildFieldDocument(ctx, "ice.thickness_m.month.3");
    CHECK(std::abs(dt3.get("data").get("v").as_array()[0].as_array()[0].as_number() - 3.0) < 1e-6);
    auto db1 = buildFieldDocument(ctx, "ice.bridge_mask.month.1");
    CHECK(std::abs(db1.get("data").get("v").as_array()[0].as_array()[0].as_number() - 1.0) < 1e-6);
    auto db2 = buildFieldDocument(ctx, "ice.bridge_mask.month.2");
    CHECK(std::abs(db2.get("data").get("v").as_array()[0].as_array()[0].as_number() - 0.0) < 1e-6);
    auto df1 = buildFieldDocument(ctx, "ice.flow_mask.month.1");
    CHECK(std::abs(df1.get("data").get("v").as_array()[0].as_array()[0].as_number() - 1.0) < 1e-6);
    auto df2 = buildFieldDocument(ctx, "ice.flow_mask.month.2");
    CHECK(std::abs(df2.get("data").get("v").as_array()[0].as_array()[0].as_number() - 0.0) < 1e-6);
}

TEST_CASE("field_export vector-missing fields unavailable (no zeros fabricated)") {
    auto ctx = baseFieldCtx(4,2);
    // vector-like climate: missing decomposition/psi/zetaTau
    ctx.p_ls_mm_year.clear(); ctx.p_conv_mm_year.clear(); ctx.p_oro_mm_year.clear();
    ctx.rh.clear(); ctx.q_sat.clear(); ctx.w_sat.clear(); ctx.e_s.clear();
    ctx.wind_psi.clear(); ctx.geopotential_m.clear(); ctx.t_anomaly.clear();
    ctx.ocean_psi.clear(); ctx.zeta_tau.clear();
    // also these should be unavailable by our rules? moisture.W/evap/cloudiness present in base; keep them present
    const std::vector<std::string> expected = {
        "precipitation.ls_annual","precipitation.conv_annual","precipitation.oro_annual",
        "moisture.rh_annual","moisture.qsat_annual","moisture.wsat_annual","moisture.es_annual",
        "wind.psi_annual","wind.geopotential_annual","wind.tAnomaly_annual",
        "currents.psi_annual","currents.zetaTau_annual"
    };
    for (const auto& id : expected) {
        CHECK(isUnavailable(ctx, id));
        auto doc = buildFieldDocument(ctx, id);
        CHECK(doc.get("provenance").get("unavailable").as_bool() == true);
        // scalar null data
        CHECK(doc.get("data").contains("v"));
        CHECK(doc.get("data").get("v").is_null());
    }
    // available fields still export
    CHECK_FALSE(isUnavailable(ctx, "temperature.annual"));
    CHECK_FALSE(isUnavailable(ctx, "wind.annual"));
    auto wt = buildFieldDocument(ctx, "wind.annual");
    CHECK(wt.get("kind").as_string() == "vector");
    CHECK(wt.get("data").contains("u"));
    CHECK(wt.get("data").contains("v"));
}

TEST_CASE("field_export exportReadyFields skips unavailable and writes files") {
    auto ctx = baseFieldCtx(4,2);
    ctx.p_ls_mm_year.clear(); ctx.rh.clear(); ctx.wind_psi.clear(); ctx.ocean_psi.clear(); ctx.zeta_tau.clear();
    ctx.geopotential_m.clear(); ctx.t_anomaly.clear(); ctx.q_sat.clear(); ctx.w_sat.clear(); ctx.e_s.clear();
    ctx.p_conv_mm_year.clear(); ctx.p_oro_mm_year.clear();
    auto tmp = std::filesystem::temp_directory_path() / "riftfall_sgm_field_export_test";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    auto res = exportReadyFields(ctx, "annual", tmp, "json");
    // no unavailable files written
    for (const auto& w : res.written) {
        CHECK(std::find(res.skipped.begin(), res.skipped.end(), w.fieldId) == res.skipped.end());
        // file exists
        auto p = tmp / "fields" / fieldFilename(w.fieldId, ctx.epoch, "json");
        CHECK(std::filesystem::exists(p));
        CHECK(w.bytes > 0);
        CHECK(w.sha256.rfind("sha256:",0) == 0);
    }
    // ensure a known unavailable not written
    auto pBad = tmp / "fields" / fieldFilename("wind.psi_annual", ctx.epoch, "json");
    CHECK_FALSE(std::filesystem::exists(pBad));
    std::filesystem::remove_all(tmp);
}

TEST_CASE("field_export shape mismatch raises") {
    auto ctx = baseFieldCtx(4,2);
    ctx.wind_u = std::vector<double>(9, 0.0); // wrong shape
    CHECK_THROWS_AS(buildFieldDocument(ctx, "wind.annual"), std::runtime_error);
}

TEST_CASE("field_export determinism") {
    auto ctx = baseFieldCtx(4,2);
    auto a = fieldJsonText(buildFieldDocument(ctx, "wind.annual"));
    auto b = fieldJsonText(buildFieldDocument(ctx, "wind.annual"));
    CHECK(a == b);
    CHECK(fieldFilename("wind.annual", "0x5eed@c1", "json") == "wind.annual@0x5eed@c1.json");
}
