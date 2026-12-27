#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/export/state_export.hpp"
#include "riftfall/sgm/export/field_export.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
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

// ── Python golden contract tests (generated from planetgen reference) ───────

using riftfall::sgm::exporters::BudgetClimateInput;
using riftfall::sgm::exporters::buildBudgetReport;
using riftfall::sgm::exporters::fieldIsReady;
using riftfall::sgm::exporters::exportFieldDocuments;
using riftfall::sgm::exporters::serializeField;
using riftfall::sgm::exporters::writeFieldDocument;
using riftfall::sgm::worldsim::parse;

static bool jsonNear(const JsonValue& a, const JsonValue& b, double tol = 1e-12) {
    if (a.is_number() && b.is_number()) {
        const double x = a.as_number();
        const double y = b.as_number();
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        const double diff = std::abs(x - y);
        const double scale = std::max(1.0, std::max(std::abs(x), std::abs(y)));
        return diff <= tol * scale;
    }
    if (a.is_null() || b.is_null()) return a.is_null() && b.is_null();
    if (a.is_bool() || b.is_bool()) return a.is_bool() && b.is_bool() && a.as_bool() == b.as_bool();
    if (a.is_string() || b.is_string()) return a.is_string() && b.is_string() && a.as_string() == b.as_string();
    if (a.is_array() || b.is_array()) {
        if (!(a.is_array() && b.is_array())) return false;
        const auto& x = a.as_array();
        const auto& y = b.as_array();
        if (x.size() != y.size()) return false;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (!jsonNear(x[i], y[i], tol)) return false;
        return true;
    }
    if (a.is_object() || b.is_object()) {
        if (!(a.is_object() && b.is_object())) return false;
        const auto& x = a.as_object();
        const auto& y = b.as_object();
        if (x.size() != y.size()) return false;
        for (const auto& kv : x) {
            const JsonValue* other = b.find(kv.first);
            if (!other) return false;
            if (!jsonNear(kv.second, *other, tol)) return false;
        }
        return true;
    }
    return false;
}

static StateExportInput goldenStateA() {
    StateExportInput in;
    in.nx = 3; in.ny = 2;
    in.field_nested = {
        {0.1, -1.25, 2.0, 3.125},
        {10.0, 11.0, 12.0, 13.0},
        {20.0, 21.0, 22.0, 23.0},
    };
    in.is_water = {1, 1, 0, 0, 1, 0};
    in.t_annual = {10.0, -12.0, 20.0, -15.0, 5.0, -30.0};
    in.cloud = {0.4, 0.5, 0.6, 0.1, 0.2, 0.3};
    in.p_annual = {500.0, 400.0, 300.0, 200.0, 100.0, 50.0};
    in.e_ann = {450.0, 350.0, 250.0, 150.0, 150.0, 10.0};
    in.w_mm = {12.0, 14.0, 16.0, 18.0, 20.0, 22.0};
    in.sst = {9.0, 8.0, 7.0, 6.0, 5.0, 4.0};
    in.sal = {35.0, 34.0, 33.0, 32.0, 31.0, 30.0};
    in.wind_u = {2.0, 3.0, 4.0, -1.0, -2.0, -3.0};
    in.wind_v = {1.0, 0.0, -1.0, 0.5, -0.5, 1.5};
    in.koppen = {33, 68, 105, 180, 0, 33};
    in.biome_id = {1, 2, 3, 4, 5, 6};
    in.seed = 0x5EED;
    in.epoch = "0x5eed@c1";
    in.version = 1;
    return in;
}

static StateExportInput goldenStateB() {
    StateExportInput in;
    in.nx = 2; in.ny = 2;
    in.field_nested = {
        {1.0, 2.0, 3.0},
        {4.0, 5.0, 6.0},
        {7.0, 8.0, 9.0},
    };
    in.is_water = {1, 0, 0, 1};
    in.t_annual = {10.0, 20.0, -20.0, -30.0};
    in.albedo = {0.2, 0.3, 0.4, 0.5};
    in.cloud = {0.4, 0.5, 0.6, 0.7};
    in.p_annual = {500.0, 600.0, 700.0, 800.0};
    in.e_ann = {450.0, 550.0, 650.0, 750.0};
    in.w_mm = {12.0, 13.0, 14.0, 15.0};
    in.sst = {9.0, 8.0, 7.0, 6.0};
    in.sal = {35.0, 34.0, 33.0, 32.0};
    in.wind_u = {2.0, 3.0, 4.0, 5.0};
    in.wind_v = {1.0, 0.0, 1.0, -1.0};
    in.koppen = {33, 68, 105, 180};
    in.biome_id = {1, 2, 3, 4};
    IceSourceInput ice;
    ice.ice_fraction_annual = {-0.2, 0.0, 0.25, 1.2};
    ice.ice_bridge_mask_annual = {0, 1, 2, 0};
    ice.flow_mask_annual = {1, 0, 0, 1};
    in.ice_source = ice;
    in.seed = 0x5EED;
    in.epoch = "0x5eed@c1";
    in.version = 1;
    return in;
}

TEST_CASE("golden: state_a matches Python build_t0_state projection") {
    static const std::string golden = R"GOLD({"schema":"planet.state/1","meta":{"seed":"0x5eed","epoch":"0x5eed@c1","t":0,"dtSeconds":86400,"timeUnit":"day","producer":"planetgen","pipelineVersion":"1"},"grid":{"nx":3,"ny":2,"originLon":-180.0,"originLat":90.0,"cellLonDeg":120.0,"cellLatDeg":90.0},"layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","grid":[4,3],"nodeGrid":true,"data":[[0.10000000149011612,-1.25,2.0,3.125],[10.0,11.0,12.0,13.0],[20.0,21.0,22.0,23.0]]},"land_mask":{"kind":"mask","units":"1","data":[[0,0,1],[1,0,1]]},"ocean_mask":{"kind":"mask","units":"1","data":[[1,1,0],[0,1,0]]}},"initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10.0,-12.0,20.0],[-15.0,5.0,-30.0]]},"atmosphere.cloud_fraction":{"kind":"scalar","units":"1","data":[[0.4000000059604645,0.5,0.6000000238418579],[0.10000000149011612,0.20000000298023224,0.30000001192092896]]},"atmosphere.precipitable_water_mm":{"kind":"scalar","units":"mm","data":[[12.0,14.0,16.0],[18.0,20.0,22.0]]},"atmosphere.wind_u_ms":{"kind":"scalar","units":"m/s","data":[[2.0,3.0,4.0],[-1.0,-2.0,-3.0]],"proxy":false},"atmosphere.wind_v_ms":{"kind":"scalar","units":"m/s","data":[[1.0,0.0,-1.0],[0.5,-0.5,1.5]],"proxy":false},"ocean.sst_c":{"kind":"scalar","units":"C","data":[[9.0,8.0,7.0],[6.0,5.0,4.0]]},"ocean.salinity_psu":{"kind":"scalar","units":"psu","data":[[35.0,34.0,33.0],[32.0,31.0,30.0]]},"cryosphere.sea_ice_fraction":{"kind":"scalar","units":"1","data":[[0.0,1.0,0.0],[0.0,0.0,0.0]],"proxy":true},"cryosphere.snow_swe_m":{"kind":"scalar","units":"m","data":[[0.0,0.0,0.0],[0.03750000149011612,0.0,0.05000000074505806]],"proxy":true},"hydrology.soil_moisture_m":{"kind":"scalar","units":"m","data":[[0.055000003427267075,0.055000003427267075,0.055000003427267075],[0.055000003427267075,0.044999998062849045,0.05400000140070915]],"proxy":true}},"diagnostic":{"climate.koppen":{"kind":"mask","units":"code","source":"generated","data":[[33,68,105],[180,0,33]],"legend":{"0":"?","33":"Af","68":"BWh","105":"Cfb","180":"ET"},"proxy":false},"climate.biome_id":{"kind":"mask","units":"code","source":"generated","data":[[1,2,3],[4,5,6]],"proxy":false},"surface.albedo":{"kind":"scalar","units":"1","data":[[0.05999999865889549,0.6000000238418579,0.20000000298023224],[0.20000000298023224,0.05999999865889549,0.20000000298023224]],"proxy":true},"atmosphere.precipitation_mm_year":{"kind":"scalar","units":"mm/year","data":[[500.0,400.0,300.0],[200.0,100.0,50.0]]},"atmosphere.evaporation_mm_year":{"kind":"scalar","units":"mm/year","data":[[450.0,350.0,250.0],[150.0,150.0,10.0]]}}},"provenance":{"generator":"planetgen","epoch":"0x5eed@c1","paramsSchema":"planet.params/3","source":"t0-state-export","plugins":[],"budgets":{},"proxy":{"soilMoisture":"initialized-from-precip-minus-evap-proxy","seaIce":"initialized-from-sst-threshold","oceanMixedLayer":"fixed-depth-proxy","wind":"geostrophic-from-pressure-proxy","albedo":"derived-water-ice-temp-proxy"},"units":{"temperature":"C","precipitation":"mm/year","evaporation":"mm/year","wind":"m/s","salinity":"psu","elevation":"m"}}})GOLD";
    auto st = buildT0State(goldenStateA());
    auto exp = parse(golden);
    CHECK(jsonNear(st, exp));
    // legend sorted by code, codes mapped through classify.koppen_str
    CHECK(st.get("layers").get("diagnostic").get("climate.koppen").get("legend").get("0").as_string() == "?");
    CHECK(st.get("layers").get("diagnostic").get("climate.koppen").get("legend").get("180").as_string() == "ET");
    // serialized form parses back to the same contract (json_lite dump keeps 6
    // decimals, so round-trip compare uses a 1e-5 tolerance; the in-memory
    // check above is bit-tight at 1e-12)
    CHECK(jsonNear(parse(dump(st, -1)), exp, 1e-5));
}

TEST_CASE("golden: state_b matches Python build_t0_state projection (real ice)") {
    static const std::string golden = R"GOLD({"schema":"planet.state/1","meta":{"seed":"0x5eed","epoch":"0x5eed@c1","t":0,"dtSeconds":86400,"timeUnit":"day","producer":"planetgen","pipelineVersion":"1"},"grid":{"nx":2,"ny":2,"originLon":-180.0,"originLat":90.0,"cellLonDeg":180.0,"cellLatDeg":90.0},"layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","grid":[3,3],"nodeGrid":true,"data":[[1.0,2.0,3.0],[4.0,5.0,6.0],[7.0,8.0,9.0]]},"land_mask":{"kind":"mask","units":"1","data":[[0,1],[1,0]]},"ocean_mask":{"kind":"mask","units":"1","data":[[1,0],[0,1]]}},"initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10.0,20.0],[-20.0,-30.0]]},"atmosphere.cloud_fraction":{"kind":"scalar","units":"1","data":[[0.4000000059604645,0.5],[0.6000000238418579,0.699999988079071]]},"atmosphere.precipitable_water_mm":{"kind":"scalar","units":"mm","data":[[12.0,13.0],[14.0,15.0]]},"atmosphere.wind_u_ms":{"kind":"scalar","units":"m/s","data":[[2.0,3.0],[4.0,5.0]],"proxy":false},"atmosphere.wind_v_ms":{"kind":"scalar","units":"m/s","data":[[1.0,0.0],[1.0,-1.0]],"proxy":false},"ocean.sst_c":{"kind":"scalar","units":"C","data":[[9.0,8.0],[7.0,6.0]]},"ocean.salinity_psu":{"kind":"scalar","units":"psu","data":[[35.0,34.0],[33.0,32.0]]},"cryosphere.sea_ice_fraction":{"kind":"scalar","units":"1","data":[[0.0,0.0],[0.25,1.0]],"proxy":false},"cryosphere.ice_bridge_mask":{"kind":"mask","units":"1","data":[[0,1],[1,0]],"proxy":false,"source":"generated"},"cryosphere.flow_mask":{"kind":"mask","units":"1","data":[[1,0],[0,1]],"proxy":false,"source":"generated"},"cryosphere.snow_swe_m":{"kind":"scalar","units":"m","data":[[0.0,0.0],[0.05000000074505806,0.0]],"proxy":true},"hydrology.soil_moisture_m":{"kind":"scalar","units":"m","data":[[0.055000003427267075,0.055000003427267075],[0.055000003427267075,0.055000003427267075]],"proxy":true}},"diagnostic":{"climate.koppen":{"kind":"mask","units":"code","source":"generated","data":[[33,68],[105,180]],"legend":{"33":"Af","68":"BWh","105":"Cfb","180":"ET"},"proxy":false},"climate.biome_id":{"kind":"mask","units":"code","source":"generated","data":[[1,2],[3,4]],"proxy":false},"surface.albedo":{"kind":"scalar","units":"1","data":[[0.20000000298023224,0.30000001192092896],[0.4000000059604645,0.5]],"proxy":false},"atmosphere.precipitation_mm_year":{"kind":"scalar","units":"mm/year","data":[[500.0,600.0],[700.0,800.0]]},"atmosphere.evaporation_mm_year":{"kind":"scalar","units":"mm/year","data":[[450.0,550.0],[650.0,750.0]]}}},"provenance":{"generator":"planetgen","epoch":"0x5eed@c1","paramsSchema":"planet.params/3","source":"t0-state-export","plugins":[],"budgets":{},"proxy":{"soilMoisture":"initialized-from-precip-minus-evap-proxy","seaIce":"initialized-from-sst-threshold","oceanMixedLayer":"fixed-depth-proxy","wind":"geostrophic-from-pressure-proxy","albedo":"from-climate"},"units":{"temperature":"C","precipitation":"mm/year","evaporation":"mm/year","wind":"m/s","salinity":"psu","elevation":"m"}}})GOLD";
    auto st = buildT0State(goldenStateB());
    auto exp = parse(golden);
    CHECK(jsonNear(st, exp));
    const auto& init = st.get("layers").get("initial");
    CHECK(init.get("cryosphere.sea_ice_fraction").get("proxy").as_bool() == false);
    CHECK(init.get("cryosphere.ice_bridge_mask").get("source").as_string() == "generated");
    CHECK(st.get("provenance").get("proxy").get("albedo").as_string() == "from-climate");
}

static FieldContextInput goldenFieldCtx() {
    FieldContextInput c;
    const int nx = 3, ny = 2;
    const std::size_t n = static_cast<std::size_t>(nx) * ny;
    c.nx = nx; c.ny = ny;
    c.height_m = {100.0, 200.0, 300.0, -50.0, -100.0, -150.0};
    c.water = {0, 0, 1, 1, 1, 0};
    c.lat = {45.0, -45.0};
    c.insolation_annual = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    c.temperature_c = {10.0, 11.0, 12.0, 13.0, 14.0, 15.0};
    c.t_sfc = {7.5, 8.5, 9.5, 10.5, 11.5, 12.5};
    c.precip_mm_year = {500.0, 600.0, 700.0, 800.0, 900.0, 1000.0};
    c.evap_mm_year = {300.0, 310.0, 320.0, 330.0, 340.0, 350.0};
    c.moisture_w = {12.0, 14.0, 16.0, 18.0, 20.0, 22.0};
    c.cloudiness = {0.4, 0.5, 0.6, 0.1, 0.2, 0.3};
    c.p_ls_mm_year = {100.0, 110.0, 120.0, 130.0, 140.0, 150.0};
    c.p_conv_mm_year = {200.0, 210.0, 220.0, 230.0, 240.0, 250.0};
    c.p_oro_mm_year = {50.0, 55.0, 60.0, 65.0, 70.0, 75.0};
    c.rh = {0.5, 0.6, 0.7, 0.8, 0.9, 0.4};
    c.q_sat = {0.01, 0.02, 0.03, 0.04, 0.05, 0.06};
    c.w_sat = {20.0, 21.0, 22.0, 23.0, 24.0, 25.0};
    c.e_s = {1000.0, 1100.0, 1200.0, 1300.0, 1400.0, 1500.0};
    c.wind_u = {2.0, 3.0, 4.0, -1.0, -2.0, -3.0};
    c.wind_v = {1.0, 0.0, -1.0, 0.5, -0.5, 1.5};
    c.wind_psi = {0.5, 1.5, 2.5, 3.5, 4.5, 5.5};
    c.geopotential_m = {100.0, 200.0, 300.0, 400.0, 500.0, 600.0};
    c.t_anomaly = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6};
    c.wind_kind = {1.0, 1.0, 2.0, 2.0, 0.0, 1.0};
    c.ocean_u = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6};
    c.ocean_v = {-0.1, -0.2, -0.3, -0.4, -0.5, -0.6};
    c.ocean_u_wind = {1.1, 1.2, 1.3, 1.4, 1.5, 1.6};
    c.ocean_v_wind = {-1.1, -1.2, -1.3, -1.4, -1.5, -1.6};
    c.ocean_u_th = {2.1, 2.2, 2.3, 2.4, 2.5, 2.6};
    c.ocean_v_th = {-2.1, -2.2, -2.3, -2.4, -2.5, -2.6};
    c.ocean_psi = {10.0, 11.0, 12.0, 13.0, 14.0, 15.0};
    c.zeta_tau = {0.01, 0.02, 0.03, 0.04, 0.05, 0.06};
    c.t_ocean = {9.0, 8.0, 7.0, 6.0, 5.0, 4.0};
    c.ocean_t_anomaly = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6};
    c.salinity_ppt = {35.0, 34.0, 33.0, 32.0, 31.0, 30.0};
    c.current_kind = {1.0, 2.0, 0.0, 0.0, 1.0, 2.0};
    c.koppen = {33, 68, 105, 180, 0, 33};
    c.biome_id = {1, 2, 3, 4, 5, 6};
    c.aridity = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6};
    c.p_th = {10.0, 20.0, 30.0, 40.0, 50.0, 60.0};
    c.mat = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    c.t_max = {11.0, 12.0, 13.0, 14.0, 15.0, 16.0};
    c.t_min = {-11.0, -12.0, -13.0, -14.0, -15.0, -16.0};
    c.p_ann = {100.0, 200.0, 300.0, 400.0, 500.0, 600.0};
    c.insolation_monthly.assign(12 * n, 0.0);
    c.t_month.assign(12 * n, 0.0);
    c.wind_u_month.assign(12 * n, 0.0);
    c.wind_v_month.assign(12 * n, 0.0);
    c.precip_month.assign(12 * n, 0.0);
    for (int m = 0; m < 12; ++m) {
        const std::size_t off = static_cast<std::size_t>(m) * n;
        for (std::size_t k = 0; k < n; ++k) {
            c.insolation_monthly[off + k] = static_cast<double>(m + 1);
            c.wind_u_month[off + k] = static_cast<double>(m + 1);
            c.wind_v_month[off + k] = -static_cast<double>(m + 1);
            c.precip_month[off + k] = 10.0 + m;
        }
        c.t_month[off + 0] = 7.0 + m * 0.5;
        c.t_month[off + 1] = 8.0 + m * 0.5;
        c.t_month[off + 2] = 9.0 + m * 0.5;
        c.t_month[off + 3] = 10.0 + m * 0.5;
        c.t_month[off + 4] = 11.0 + m * 0.5;
        c.t_month[off + 5] = 12.0 + m * 0.5;
    }
    c.has_ice = true;
    c.ice_fraction_annual = {0.25, 0.5, 0.75, 0.0, 1.0, 0.5};
    c.ice_thickness_annual = {0.5, 1.5, 2.5, 3.5, 4.5, 5.5};
    c.ice_bridge_mask_annual = {0, 1, 0, 1, 1, 0};
    c.ice_flow_mask_annual = {1, 0, 1, 0, 1, 1};
    c.ice_fraction_month.assign(12 * n, 0.0);
    c.ice_thickness_month.assign(12 * n, 0.0);
    c.ice_bridge_mask_month.assign(12 * n, 0);
    c.ice_flow_mask_month.assign(12 * n, 0);
    for (int m = 0; m < 12; ++m) {
        const std::size_t off = static_cast<std::size_t>(m) * n;
        for (std::size_t k = 0; k < n; ++k) {
            c.ice_fraction_month[off + k] = (m + 1) * 0.05;
            c.ice_thickness_month[off + k] = static_cast<double>(m + 1);
            const std::uint8_t mask = (m % 2 == 0) ? 1 : 0;
            c.ice_bridge_mask_month[off + k] = mask;
            c.ice_flow_mask_month[off + k] = mask;
        }
    }
    c.seed = 0x5EED;
    c.rng = "pcg32";
    c.climateVersion = 1;
    c.vector_lat_clamp_deg = 90.0;
    c.epoch = "0x5eed@c1";
    return c;
}

TEST_CASE("golden: field documents match Python build_field_document") {
    static const std::string golden = R"GOLD({"temperature.annual":{"schema":"planet.field/1","fieldId":"temperature.annual","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"degC","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[7.5,8.5,9.5],[10.5,11.5,12.5]]}},"wind.annual":{"schema":"planet.field/1","fieldId":"wind.annual","kind":"vector","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"m/s","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"u":[[2.0,3.0,4.0],[-1.0,-2.0,-3.0]],"v":[[1.0,0.0,-1.0],[0.5,-0.5,1.5]]}},"classify.koppen":{"schema":"planet.field/1","fieldId":"classify.koppen","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"code","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[33.0,68.0,105.0],[180.0,0.0,33.0]]}},"moisture.rh_annual":{"schema":"planet.field/1","fieldId":"moisture.rh_annual","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"1","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[0.5,0.6000000238418579,0.699999988079071],[0.800000011920929,0.8999999761581421,0.4000000059604645]]}},"ice.sea_ice_fraction":{"schema":"planet.field/1","fieldId":"ice.sea_ice_fraction","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"1","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[0.25,0.5,0.75],[0.0,1.0,0.5]]}},"ice.sea_ice_fraction.month.1":{"schema":"planet.field/1","fieldId":"ice.sea_ice_fraction.month.1","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"1","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[0.05000000074505806,0.05000000074505806,0.05000000074505806],[0.05000000074505806,0.05000000074505806,0.05000000074505806]]}},"precipitation.month.3":{"schema":"planet.field/1","fieldId":"precipitation.month.3","kind":"scalar","grid":{"nx":3,"ny":2,"spacingDeg":120.0,"originLon":-180.0,"originLat":90.0,"coverage":"sphere"},"units":"mm","dtype":"float32","precision":"repr","provenance":{"seed":"0x5eed","rng":"pcg32","climateVersion":1,"producer":"planetgen.cli","inputsDigest":"sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7","epoch":"0x5eed@c1"},"data":{"v":[[12.0,12.0,12.0],[12.0,12.0,12.0]]}}})GOLD";
    auto g = parse(golden);
    auto ctx = goldenFieldCtx();
    const std::vector<std::string> ids = {
        "temperature.annual", "wind.annual", "classify.koppen", "moisture.rh_annual",
        "ice.sea_ice_fraction", "ice.sea_ice_fraction.month.1", "precipitation.month.3",
    };
    for (const auto& id : ids) {
        CAPTURE(id);
        auto doc = buildFieldDocument(ctx, id);
        CHECK(doc.get("fieldId").as_string() == id);
        CHECK(jsonNear(doc, g.get(id)));
        auto text = fieldJsonText(doc);
        CHECK(!text.empty());
        CHECK(text.back() == '\n');
        // dump() keeps 6 decimals, so the text round-trip is compared at 1e-5;
        // doc-vs-golden above is compared at 1e-12
        CHECK(jsonNear(parse(text), g.get(id), 1e-5));
        CHECK(doc.get("provenance").get("inputsDigest").as_string() ==
              "sha256:138cf13bfbea2c66643215695ad4bc618569661c549ee4ed28aa0548d7c02fb7");
        CHECK(doc.get("grid").get("spacingDeg").as_number() == 120.0);
        CHECK(doc.get("grid").get("coverage").as_string() == "sphere");
    }
    // the golden docs were built from a fully populated context: none unavailable
    for (const auto& id : ids) CHECK_FALSE(isUnavailable(ctx, id));
    CHECK(fieldFilename("temperature.annual", "0x5eed@c1", "json") == "temperature.annual@0x5eed@c1.json");
    CHECK(fieldFilename("temperature.annual", "0x5eed@c1", "yaml") == "temperature.annual@0x5eed@c1.yaml");
}

TEST_CASE("golden: budget reports match Python build_budget_report") {
    static const std::string goldenA = R"GOLD({"schema":"planet.budget-report/1","t":0,"dtSeconds":86400,"status":"ok","checks":[{"id":"numeric.finite.t_annual","status":"ok","value":6,"limit":6},{"id":"numeric.finite.precip","status":"ok","value":6,"limit":6},{"id":"numeric.finite.evap","status":"ok","value":6,"limit":6},{"id":"water.global.balance_ratio","status":"ok","value":1.0,"target":1.0,"limitAbs":0.05}]})GOLD";
    static const std::string goldenB = R"GOLD({"schema":"planet.budget-report/1","t":0,"dtSeconds":86400,"status":"ok","checks":[{"id":"numeric.finite.t_annual","status":"ok","value":4,"limit":4},{"id":"numeric.finite.precip","status":"ok","value":4,"limit":4},{"id":"numeric.finite.evap","status":"ok","value":4,"limit":4},{"id":"range.albedo","status":"ok","min":0.20000000298023224,"max":0.5},{"id":"water.global.balance_ratio","status":"ok","value":0.0,"target":0.0,"limitAbs":0.05}]})GOLD";

    BudgetClimateInput a;
    a.t_annual = std::vector<double>{10.0, -12.0, 20.0, -15.0, 5.0, -30.0};
    a.precip_annual = std::vector<double>{500.0, 400.0, 300.0, 200.0, 100.0, 50.0};
    a.evap_annual = std::vector<double>{450.0, 350.0, 250.0, 150.0, 150.0, 10.0};
    a.legacy_moisture_balance_ratio = 1.0;
    auto ra = buildBudgetReport(a);
    CHECK(jsonNear(ra, parse(goldenA)));
    CHECK(ra.get("status").as_string() == "ok");

    BudgetClimateInput b;
    b.t_annual = std::vector<double>{10.0, 20.0, -20.0, -30.0};
    b.precip_annual = std::vector<double>{500.0, 600.0, 700.0, 800.0};
    b.evap_annual = std::vector<double>{450.0, 550.0, 650.0, 750.0};
    b.albedo = std::vector<double>{
        static_cast<double>(0.2f), static_cast<double>(0.3f),
        static_cast<double>(0.4f), static_cast<double>(0.5f)};
    b.water_balance_ratio = 0.0;
    auto rb = buildBudgetReport(b);
    CHECK(jsonNear(rb, parse(goldenB)));
    CHECK(rb.get("status").as_string() == "ok");
    CHECK(rb.get("checks").as_array().size() == 5);
}

TEST_CASE("budget report statuses: fail/warn and empty input") {
    BudgetClimateInput empty;
    auto re = buildBudgetReport(empty);
    CHECK(re.get("status").as_string() == "ok");
    CHECK(re.get("checks").as_array().size() == 3);
    CHECK(re.get("checks").as_array()[0].get("limit").as_number() == 0.0);

    BudgetClimateInput bad;
    bad.t_annual = std::vector<double>{1.0, std::nan("")};
    bad.albedo = std::vector<double>{0.5, 1.5};
    bad.water_balance_ratio = 0.5;
    auto rb = buildBudgetReport(bad);
    CHECK(rb.get("status").as_string() == "fail");
    CHECK(rb.get("checks").as_array()[0].get("status").as_string() == "fail");
    CHECK(rb.get("checks").as_array()[0].get("value").as_number() == 1.0);
    CHECK(rb.get("checks").as_array()[0].get("limit").as_number() == 2.0);
    CHECK(rb.get("checks").as_array()[3].get("status").as_string() == "fail");
    CHECK(rb.get("checks").as_array()[4].get("status").as_string() == "warn");
}

TEST_CASE("field_export wind.kind parity, readiness, exportFieldDocuments, serializeField") {
    auto ctx = baseFieldCtx(4, 2);
    // parity quirk: wind.kind is NOT reported unavailable by isUnavailable, but
    // a missing wind_kind yields an unavailable document with the source error reason.
    ctx.wind_kind.clear();
    CHECK_FALSE(isUnavailable(ctx, "wind.kind"));
    CHECK_FALSE(fieldIsReady(ctx, "wind.kind"));
    auto doc = buildFieldDocument(ctx, "wind.kind");
    CHECK(doc.get("provenance").get("unavailable").as_bool() == true);
    CHECK(doc.get("provenance").get("reason").as_string() ==
          "not produced by current climate source: 'wind_kind'");
    CHECK(doc.get("data").get("v").is_null());
    CHECK(doc.get("grid").size() == 2); // compact unavailable grid: nx, ny only

    // readiness reflects missing optional inputs
    CHECK(fieldIsReady(ctx, "temperature.annual"));
    CHECK_FALSE(fieldIsReady(ctx, "moisture.rh_annual"));
    CHECK_FALSE(fieldIsReady(ctx, "surface.seasonality_a_annual"));

    // exportFieldDocuments skips unavailable fields in registry order; the
    // wind.kind parity quirk (not flagged unavailable, but built as unavailable
    // doc) is preserved exactly as in field_export.py.
    auto docs = exportFieldDocuments(ctx, "annual");
    bool sawUnavailable = false;
    bool sawWindKind = false;
    for (const auto& kv : docs) {
        if (kv.first == "moisture.rh_annual") sawUnavailable = true;
        if (kv.first == "wind.kind") {
            sawWindKind = true;
            CHECK(kv.second.get("provenance").get("unavailable").as_bool() == true);
        } else {
            CHECK(kv.second.get("fieldId").as_string() == kv.first);
            CHECK(kv.second.get("provenance").contains("unavailable") == false);
        }
    }
    CHECK_FALSE(sawUnavailable);
    CHECK(sawWindKind);

    // serializeField: json compact + newline; yaml/unknown formats throw
    auto tdoc = buildFieldDocument(ctx, "temperature.annual");
    CHECK(serializeField(tdoc, "json") == fieldJsonText(tdoc));
    CHECK(serializeField(tdoc, " JSON ").back() == '\n');
    CHECK_THROWS_AS(serializeField(tdoc, "yaml"), std::runtime_error);
    CHECK_THROWS_AS(serializeField(tdoc, "xml"), std::runtime_error);

    // writeFieldDocument returns report entry and writes parent dirs
    auto tmp = std::filesystem::temp_directory_path() / "riftfall_sgm_write_field_test";
    std::filesystem::remove_all(tmp);
    auto target = tmp / "fields" / fieldFilename("temperature.annual", ctx.epoch, "json");
    auto entry = writeFieldDocument(target, tdoc, "json");
    CHECK(entry.fieldId == "temperature.annual");
    CHECK(entry.file == "maps/fields/temperature.annual@0x5eed@c1.json");
    CHECK(entry.bytes > 0);
    CHECK(entry.sha256.rfind("sha256:", 0) == 0);
    CHECK(std::filesystem::exists(target));
    std::filesystem::remove_all(tmp);
}

TEST_CASE("field_export albedo.annual uses ALBEDO stage and surface/spin mappings") {
    auto ctx = goldenFieldCtx();
    CHECK(fieldIsReady(ctx, "albedo.annual"));
    auto doc = buildFieldDocument(ctx, "albedo.annual");
    CHECK(doc.get("units").as_string() == "1");
    const JsonValue albedoData = doc.get("data");
    const JsonValue albedoV = albedoData.get("v");
    const auto& rows = albedoV.as_array();
    CHECK(rows.size() == 2);
    // reflectance values are within [0,1] and finite
    for (const auto& row : rows) {
        for (const auto& cell : row.as_array()) {
            const double x = cell.as_number();
            CHECK(x >= 0.0);
            CHECK(x <= 1.0);
        }
    }
    // surface slices map when supplied; missing slices are unavailable (no zeros)
    CHECK(isUnavailable(ctx, "surface.seasonality_a_annual"));
    ctx.a_season = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    ctx.f_c = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6};
    ctx.d_coast_km = {5.0, 6.0, 7.0, 8.0, 9.0, 10.0};
    CHECK_FALSE(isUnavailable(ctx, "surface.seasonality_a_annual"));
    auto sa = buildFieldDocument(ctx, "surface.seasonality_a_annual");
    CHECK(sa.get("data").get("v").as_array()[1].as_array()[2].as_number() == 6.0);
    CHECK(fieldIsReady(ctx, "spin.velocity"));
    auto spin = buildFieldDocument(ctx, "spin.velocity");
    CHECK(spin.get("kind").as_string() == "vector");
    CHECK(spin.get("data").get("u").as_array().size() == 2);
    CHECK(spin.get("data").get("v").as_array().size() == 2);
    ctx.has_params = false;
    CHECK_FALSE(fieldIsReady(ctx, "spin.velocity"));
}

TEST_CASE("field_export: NaN/inf yields unavailable doc, shape mismatch throws, broadcasting works") {
    auto ctx = goldenFieldCtx();

    // NaN in a source field -> unavailable document with source reason
    ctx.t_sfc[0] = std::nan("");
    auto nanDoc = buildFieldDocument(ctx, "temperature.annual");
    CHECK(nanDoc.get("provenance").get("unavailable").as_bool() == true);
    const std::string reason = nanDoc.get("provenance").get("reason").as_string();
    CHECK(reason.rfind("not produced by current climate source: ", 0) == 0);
    CHECK(reason.find("NaN/inf") != std::string::npos);
    CHECK(nanDoc.get("data").get("v").is_null());
    CHECK(nanDoc.get("grid").size() == 2); // compact unavailable grid: nx, ny only
    CHECK(nanDoc.get("dtype").as_string() == "float32");
    CHECK(nanDoc.get("precision").as_string() == "repr");

    // inf behaves the same (vector field: both u and v become null)
    auto ctx2 = goldenFieldCtx();
    ctx2.wind_v[2] = std::numeric_limits<double>::infinity();
    auto infDoc = buildFieldDocument(ctx2, "wind.annual");
    CHECK(infDoc.get("provenance").get("unavailable").as_bool() == true);
    CHECK(infDoc.get("data").get("u").is_null());
    CHECK(infDoc.get("data").get("v").is_null());

    // shape mismatch is a contract bug: must throw (not become unavailable)
    auto ctx3 = goldenFieldCtx();
    ctx3.t_sfc = {1.0, 2.0, 3.0, 4.0, 5.0};
    CHECK_THROWS_AS(buildFieldDocument(ctx3, "temperature.annual"), std::runtime_error);

    // zonal (ny,), meridional (nx,) and scalar broadcasting (Python _to_grid)
    auto ctx4 = goldenFieldCtx();
    ctx4.t_sfc = {5.0, 6.0}; // shape (ny,) -> row broadcast across lon
    auto zonal = buildFieldDocument(ctx4, "temperature.annual");
    CHECK(zonal.get("data").get("v").as_array()[0].as_array()[0].as_number() == 5.0);
    CHECK(zonal.get("data").get("v").as_array()[0].as_array()[2].as_number() == 5.0);
    CHECK(zonal.get("data").get("v").as_array()[1].as_array()[0].as_number() == 6.0);
    CHECK(zonal.get("data").get("v").as_array()[1].as_array()[2].as_number() == 6.0);

    ctx4.t_sfc = {1.0, 2.0, 3.0}; // shape (nx,) -> column broadcast across rows
    auto col = buildFieldDocument(ctx4, "temperature.annual");
    CHECK(col.get("data").get("v").as_array()[0].as_array()[2].as_number() == 3.0);
    CHECK(col.get("data").get("v").as_array()[1].as_array()[2].as_number() == 3.0);
    CHECK(col.get("data").get("v").as_array()[1].as_array()[1].as_number() == 2.0);

    ctx4.t_sfc = {4.0}; // scalar -> full grid
    auto scalar = buildFieldDocument(ctx4, "temperature.annual");
    const JsonValue scalarData = scalar.get("data");
    const JsonValue scalarV = scalarData.get("v");
    const auto& srows = scalarV.as_array();
    CHECK(srows.size() == 2);
    for (const auto& row : srows) {
        const auto& cells = row.as_array();
        CHECK(cells.size() == 3);
        for (const auto& cell : cells) CHECK(cell.as_number() == 4.0);
    }

    // exact-tuple broadcasting for masks and integer code fields
    auto ctx5 = goldenFieldCtx();
    ctx5.water = {std::uint8_t{1}, std::uint8_t{0}}; // (ny,) broadcast
    auto waterDoc = buildFieldDocument(ctx5, "water.mask");
    CHECK(waterDoc.get("data").get("v").as_array()[0].as_array()[2].as_number() == 1.0);
    CHECK(waterDoc.get("data").get("v").as_array()[1].as_array()[2].as_number() == 0.0);
    ctx5.koppen = {33}; // scalar broadcast
    auto kop = buildFieldDocument(ctx5, "classify.koppen");
    CHECK(kop.get("data").get("v").as_array()[1].as_array()[1].as_number() == 33.0);
    CHECK(waterDoc.get("provenance").get("unavailable").is_null());

    // field filename uses exact 'yaml' match like the Python source
    CHECK(fieldFilename("temperature.annual", "0x5eed@c1", "JSON") == "temperature.annual@0x5eed@c1.json");
    CHECK(fieldFilename("temperature.annual", "0x5eed@c1", "YAML") == "temperature.annual@0x5eed@c1.json");
}
