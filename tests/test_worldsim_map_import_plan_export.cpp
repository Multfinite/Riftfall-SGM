#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/worldsim/json_lite.hpp"
#include "riftfall/sgm/worldsim/map_import.hpp"
#include "riftfall/sgm/worldsim/plan_export.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace riftfall::sgm::worldsim;

static JsonValue make_state_small() {
    // 2x3 cell grid (ny=2,nx=3) with node grid elev 3x4
    JsonValue st = JsonValue(JsonObject{});
    // meta
    JsonValue meta = JsonValue(JsonObject{});
    meta.set("t", 0);
    meta.set("dtSeconds", 86400);
    JsonValue orbit = JsonValue(JsonObject{});
    orbit.set("schema", "planet.orbit/1");
    orbit.set("eccentricity", 0.0);
    orbit.set("obliquityDeg", 0.0);
    meta.set("orbit", orbit);
    st.set("meta", meta);
    JsonValue grid = JsonValue(JsonObject{});
    grid.set("nx", 3);
    grid.set("ny", 2);
    st.set("grid", grid);

    JsonValue layers = JsonValue(JsonObject{});
    // static
    JsonValue stt = JsonValue(JsonObject{});
    // elevation node grid 3x4
    JsonValue elev = JsonValue(JsonArray{});
    for (int j = 0; j < 3; ++j) {
        JsonValue row = JsonValue(JsonArray{});
        for (int i = 0; i < 4; ++i) row.as_array().push_back(JsonValue(static_cast<double>(j*10 + i)));
        elev.as_array().push_back(row);
    }
    JsonValue elevf = JsonValue(JsonObject{});
    elevf.set("kind", "scalar"); elevf.set("units", "m"); elevf.set("data", elev);
    stt.set("elevation_m", elevf);
    JsonValue ocean = JsonValue(JsonArray{});
    for (int j=0;j<2;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<3;++i) r.as_array().push_back(JsonValue(0)); ocean.as_array().push_back(r);}
    JsonValue oceanf = JsonValue(JsonObject{});
    oceanf.set("kind","mask"); oceanf.set("units","1"); oceanf.set("data", ocean);
    stt.set("ocean_mask", oceanf);
    layers.set("static", stt);
    // initial
    JsonValue ini = JsonValue(JsonObject{});
    JsonValue temp = JsonValue(JsonArray{});
    for (int j=0;j<2;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<3;++i) r.as_array().push_back(JsonValue(10.0)); temp.as_array().push_back(r);}
    JsonValue tempf = JsonValue(JsonObject{});
    tempf.set("kind","scalar"); tempf.set("units","C"); tempf.set("data", temp);
    ini.set("atmosphere.surface_temp_c", tempf);
    layers.set("initial", ini);
    JsonValue diag = JsonValue(JsonObject{});
    layers.set("diagnostic", diag);
    st.set("layers", layers);
    return st;
}

TEST_CASE("node grid averaging 2x2->1x1") {
    JsonValue st = make_state_small();
    // override elev node 2x2
    JsonValue elev = JsonValue(JsonArray{});
    JsonValue r0 = JsonValue(JsonArray{}); r0.as_array().push_back(JsonValue(10.0)); r0.as_array().push_back(JsonValue(20.0)); elev.as_array().push_back(r0);
    JsonValue r1 = JsonValue(JsonArray{}); r1.as_array().push_back(JsonValue(30.0)); r1.as_array().push_back(JsonValue(40.0)); elev.as_array().push_back(r1);
    st.find("layers")->find("static")->find("elevation_m")->set("data", elev);
    // update grid to node 2x2 -> cell 1x1
    JsonValue g = JsonValue(JsonObject{}); g.set("nx", 1); g.set("ny", 1);
    st.set("grid", g);
    JsonValue* elevraw = st.find("layers")->find("static")->find("elevation_m")->find("data");
    auto sh = cell_grid_shape(st, elevraw);
    CHECK(sh.first == 1);
    CHECK(sh.second == 1);
    auto got = elev_cell_grid(st, 1, 1);
    CHECK(got.size() == 1);
    CHECK(got[0].size() == 1);
    CHECK(got[0][0] == doctest::Approx(25.0));
}

TEST_CASE("cell_grid_shape priority") {
    // no grid, ocean cell field -> rebuild minimal
    JsonValue st2 = JsonValue(JsonObject{});
    JsonValue layers = JsonValue(JsonObject{});
    JsonValue staticl = JsonValue(JsonObject{});
    JsonValue elev = JsonValue(JsonArray{});
    JsonValue er0 = JsonValue(JsonArray{}); er0.as_array().push_back(JsonValue(1.0)); er0.as_array().push_back(JsonValue(2.0)); elev.as_array().push_back(er0);
    JsonValue er1 = JsonValue(JsonArray{}); er1.as_array().push_back(JsonValue(3.0)); er1.as_array().push_back(JsonValue(4.0)); elev.as_array().push_back(er1);
    JsonValue elevf = JsonValue(JsonObject{}); elevf.set("kind","scalar"); elevf.set("units","m"); elevf.set("data", elev);
    staticl.set("elevation_m", elevf);
    JsonValue ocean = JsonValue(JsonArray{});
    JsonValue or0 = JsonValue(JsonArray{}); or0.as_array().push_back(JsonValue(0)); or0.as_array().push_back(JsonValue(0)); ocean.as_array().push_back(or0);
    JsonValue or1 = JsonValue(JsonArray{}); or1.as_array().push_back(JsonValue(0)); or1.as_array().push_back(JsonValue(0)); ocean.as_array().push_back(or1);
    JsonValue oceanf = JsonValue(JsonObject{}); oceanf.set("kind","mask"); oceanf.set("units","1"); oceanf.set("data", ocean);
    staticl.set("ocean_mask", oceanf);
    layers.set("static", staticl);
    JsonValue ini = JsonValue(JsonObject{});
    layers.set("initial", ini);
    layers.set("diagnostic", JsonValue(JsonObject{}));
    st2.set("layers", layers);
    JsonValue* elevraw = st2.find("layers")->find("static")->find("elevation_m")->find("data");
    auto sh = cell_grid_shape(st2, elevraw);
    CHECK(sh.first == 2);
    CHECK(sh.second == 2);
}

TEST_CASE("terrain classes") {
    std::vector<std::vector<double>> elev = {{-100.0, 400.0},{1600.0, 10.0}};
    auto tc = terrain_classes(elev, 2, 2);
    CHECK(tc[0][0] == -1);
    CHECK(tc[0][1] == 2);
    CHECK(tc[1][0] == 3);
    CHECK(tc[1][1] == 1);
}

TEST_CASE("components sorting") {
    std::vector<std::vector<int>> mask = {{1,1,0},{1,0,1},{0,0,1}};
    auto comps = components(mask, 3, 3);
    // largest first
    CHECK(comps[0].size() == 3);
}

TEST_CASE("import l1 valid") {
    // build state like test_map_l1_l3 _state but smaller? Use provided elev
    JsonValue st = JsonValue(JsonObject{});
    JsonValue meta = JsonValue(JsonObject{});
    meta.set("t",0); meta.set("dtSeconds",86400);
    JsonValue orbit = JsonValue(JsonObject{}); orbit.set("schema","planet.orbit/1"); orbit.set("eccentricity",0.0167); orbit.set("obliquityDeg",23.44);
    meta.set("orbit", orbit);
    st.set("meta", meta);
    JsonValue grid = JsonValue(JsonObject{}); grid.set("nx",6); grid.set("ny",4); st.set("grid", grid);
    JsonValue layers = JsonValue(JsonObject{});
    JsonValue staticl = JsonValue(JsonObject{});
    // elev 4x6
    std::vector<std::vector<double>> elev = {
        {-100.,-50.,10.,40.,1600.,1700.},
        {-90.,-40.,20.,60.,1800.,1500.},
        {-80.,-30.,30.,80.,1650.,1550.},
        {-70.,-20.,25.,70.,1600.,1450.}
    };
    JsonValue elevArr = JsonValue(JsonArray{});
    for (auto& row : elev) { JsonValue r=JsonValue(JsonArray{}); for(double v:row) r.as_array().push_back(JsonValue(v)); elevArr.as_array().push_back(r);}
    JsonValue elevf = JsonValue(JsonObject{}); elevf.set("kind","scalar"); elevf.set("units","m"); elevf.set("data", elevArr);
    staticl.set("elevation_m", elevf);
    // ocean
    JsonValue oceanArr = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(elev[j][i]<0?1:0)); oceanArr.as_array().push_back(r);}
    JsonValue oceanf = JsonValue(JsonObject{}); oceanf.set("kind","mask"); oceanf.set("units","1"); oceanf.set("data", oceanArr);
    staticl.set("ocean_mask", oceanf);
    // river
    JsonValue riverArr = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(0)); riverArr.as_array().push_back(r);}
    for (int i=2;i<6;++i) riverArr.as_array()[3].as_array()[i] = JsonValue(1);
    JsonValue riverf = JsonValue(JsonObject{}); riverf.set("kind","mask"); riverf.set("units","1"); riverf.set("data", riverArr);
    staticl.set("hydrosphere.river_mask", riverf);
    layers.set("static", staticl);
    // initial
    JsonValue ini = JsonValue(JsonObject{});
    JsonValue temp = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(15.0)); temp.as_array().push_back(r);}
    JsonValue tempf = JsonValue(JsonObject{}); tempf.set("kind","scalar"); tempf.set("units","C"); tempf.set("data", temp);
    ini.set("atmosphere.surface_temp_c", tempf);
    layers.set("initial", ini);
    // diagnostic
    JsonValue diag = JsonValue(JsonObject{});
    // koppen
    JsonValue koppen = JsonValue(JsonArray{});
    std::vector<std::vector<int>> kdata = {
        {5<<5|20,5<<5|21,2<<5|4,1<<5|1,1<<5|1,1<<5|1},
        {5<<5|20,2<<5|4,2<<5|6,1<<5|1,1<<5|1,1<<5|1},
        {2<<5|4,2<<5|4,2<<5|6,1<<5|3,1<<5|1,1<<5|1},
        {1<<5|3,1<<5|3,1<<5|1,1<<5|1,1<<5|1,1<<5|1}
    };
    for (auto& row : kdata) { JsonValue r=JsonValue(JsonArray{}); for(int v:row) r.as_array().push_back(JsonValue(v)); koppen.as_array().push_back(r);}
    JsonValue koppenf = JsonValue(JsonObject{}); koppenf.set("kind","mask"); koppenf.set("units","code"); koppenf.set("data", koppen);
    diag.set("climate.koppen", koppenf);
    JsonValue biome = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(i+1)); biome.as_array().push_back(r);}
    JsonValue biomef = JsonValue(JsonObject{}); biomef.set("kind","mask"); biomef.set("units","code"); biomef.set("data", biome);
    diag.set("climate.biome_id", biomef);
    // reaches
    JsonValue reaches = JsonValue(JsonArray{});
    JsonValue reach = JsonValue(JsonObject{});
    reach.set("type","river_reach");
    reach.set("reach_id","seg-1");
    reach.set("source_i",2);
    reach.set("source_j",3);
    JsonValue path = JsonValue(JsonArray{});
    std::vector<std::pair<int,int>> pts = {{2,3},{3,3},{4,3},{5,3}};
    for (auto& p : pts) { JsonValue pp=JsonValue(JsonArray{}); pp.as_array().push_back(JsonValue(p.first)); pp.as_array().push_back(JsonValue(p.second)); path.as_array().push_back(pp);}
    reach.set("path_cells_ij", path);
    reach.set("width_m",4.0);
    reaches.as_array().push_back(reach);
    JsonValue reachesf = JsonValue(JsonObject{}); reachesf.set("kind","table"); reachesf.set("units","1"); reachesf.set("data", reaches);
    diag.set("hydrosphere.river_reaches", reachesf);
    layers.set("diagnostic", diag);
    st.set("layers", layers);

    auto imp = import_state_to_l1(st, "test-world");
    CHECK(validate_l1(imp.l1).empty());
    // kinds
    std::vector<std::string> kinds;
    for (auto& n : imp.l1.find("nodes")->as_array()) kinds.push_back(n.get("kind").as_string());
    auto has = [&](const std::string& k){ for(auto&s:kinds) if(s==k) return true; return false;};
    CHECK(has("WORLD"));
    CHECK(has("CONTINENT"));
    CHECK(has("OCEAN_BASIN"));
    CHECK(has("MOUNTAIN_RANGE"));
    CHECK(has("RIVER_CHAIN"));
    CHECK(has("WATER_SEGMENT"));
    for (auto& k : kinds) { CHECK(k.find("SETTLEMENT")==std::string::npos); CHECK(k.find("DISTRICT")==std::string::npos); }
    CHECK(imp.l3.get("profile").as_string() == "FLAT_TORUS");
    CHECK(imp.l3.get("widthChunks").as_number() == 6);
    CHECK(imp.l3.get("heightChunks").as_number() == 4);
    // corridors river
    bool hasRiverCorr = false;
    for (auto& c : imp.l1.find("corridors")->as_array()) if (c.get("kind").as_string()=="RIVER") hasRiverCorr=true;
    CHECK(hasRiverCorr);
}

TEST_CASE("sample continuous preserves ridge") {
    std::vector<std::vector<double>> elev = {{10.0, 1600.0}};
    auto tc = terrain_classes(elev, 1, 2);
    double v = sample_continuous(elev, tc, 0.0, 0.75);
    CHECK(v == 1600.0);
    std::vector<std::vector<double>> elev2 = {{10.0, 20.0, 1600.0}};
    auto t2 = terrain_classes(elev2, 1, 3);
    double v2 = sample_continuous(elev2, t2, 0.0, 0.5);
    CHECK(v2 >= 10.0);
    CHECK(v2 <= 20.0);
}

TEST_CASE("chunk plan fields cache determinism") {
    // reuse state builder from import test? Rebuild minimal with ice etc.
    JsonValue st = JsonValue(JsonObject{});
    // minimal state with grid 6x4
    JsonValue meta = JsonValue(JsonObject{});
    meta.set("t",0); meta.set("dtSeconds",86400);
    JsonValue orbit = JsonValue(JsonObject{}); orbit.set("schema","planet.orbit/1"); orbit.set("eccentricity",0.0167); orbit.set("obliquityDeg",23.44);
    meta.set("orbit", orbit);
    st.set("meta", meta);
    JsonValue grid = JsonValue(JsonObject{}); grid.set("nx",6); grid.set("ny",4); st.set("grid", grid);
    JsonValue layers = JsonValue(JsonObject{});
    JsonValue staticl = JsonValue(JsonObject{});
    std::vector<std::vector<double>> elev = {
        {-100.,-50.,10.,40.,1600.,1700.},
        {-90.,-40.,20.,60.,1800.,1500.},
        {-80.,-30.,30.,80.,1650.,1550.},
        {-70.,-20.,25.,70.,1600.,1450.}
    };
    JsonValue elevArr = JsonValue(JsonArray{});
    for (auto& row : elev) { JsonValue r=JsonValue(JsonArray{}); for(double v:row) r.as_array().push_back(JsonValue(v)); elevArr.as_array().push_back(r);}
    JsonValue elevf = JsonValue(JsonObject{}); elevf.set("kind","scalar"); elevf.set("units","m"); elevf.set("data", elevArr);
    staticl.set("elevation_m", elevf);
    JsonValue oceanArr = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(elev[j][i]<0?1:0)); oceanArr.as_array().push_back(r);}
    JsonValue oceanf = JsonValue(JsonObject{}); oceanf.set("kind","mask"); oceanf.set("units","1"); oceanf.set("data", oceanArr);
    staticl.set("ocean_mask", oceanf);
    JsonValue riverArr = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(0)); riverArr.as_array().push_back(r);}
    for (int i=2;i<6;++i) riverArr.as_array()[3].as_array()[i] = JsonValue(1);
    JsonValue riverf = JsonValue(JsonObject{}); riverf.set("kind","mask"); riverf.set("units","1"); riverf.set("data", riverArr);
    staticl.set("hydrosphere.river_mask", riverf);
    layers.set("static", staticl);
    JsonValue ini = JsonValue(JsonObject{});
    JsonValue temp = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(15.0)); temp.as_array().push_back(r);}
    JsonValue tempf = JsonValue(JsonObject{}); tempf.set("kind","scalar"); tempf.set("units","C"); tempf.set("data", temp);
    ini.set("atmosphere.surface_temp_c", tempf);
    // ice
    JsonValue ice = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(elev[j][i]<0?0.9:0.0)); ice.as_array().push_back(r);}
    JsonValue icef = JsonValue(JsonObject{}); icef.set("kind","scalar"); icef.set("units","1"); icef.set("data", ice);
    ini.set("cryosphere.sea_ice_fraction", icef);
    JsonValue bridge = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(j==0&&i==0?1:0)); bridge.as_array().push_back(r);}
    JsonValue bridgef = JsonValue(JsonObject{}); bridgef.set("kind","mask"); bridgef.set("units","1"); bridgef.set("data", bridge);
    ini.set("cryosphere.ice_bridge_mask", bridgef);
    JsonValue flow = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(0)); flow.as_array().push_back(r);}
    JsonValue flowf = JsonValue(JsonObject{}); flowf.set("kind","mask"); flowf.set("units","1"); flowf.set("data", flow);
    ini.set("cryosphere.flow_mask", flowf);
    layers.set("initial", ini);
    JsonValue diag = JsonValue(JsonObject{});
    JsonValue koppen = JsonValue(JsonArray{});
    std::vector<std::vector<int>> kdata = {
        {5<<5|20,5<<5|21,2<<5|4,1<<5|1,1<<5|1,1<<5|1},
        {5<<5|20,2<<5|4,2<<5|6,1<<5|1,1<<5|1,1<<5|1},
        {2<<5|4,2<<5|4,2<<5|6,1<<5|3,1<<5|1,1<<5|1},
        {1<<5|3,1<<5|3,1<<5|1,1<<5|1,1<<5|1,1<<5|1}
    };
    for (auto& row : kdata) { JsonValue r=JsonValue(JsonArray{}); for(int v:row) r.as_array().push_back(JsonValue(v)); koppen.as_array().push_back(r);}
    JsonValue koppenf = JsonValue(JsonObject{}); koppenf.set("kind","mask"); koppenf.set("units","code"); koppenf.set("data", koppen);
    diag.set("climate.koppen", koppenf);
    JsonValue biome = JsonValue(JsonArray{});
    for (int j=0;j<4;++j){ JsonValue r=JsonValue(JsonArray{}); for(int i=0;i<6;++i) r.as_array().push_back(JsonValue(i+1)); biome.as_array().push_back(r);}
    JsonValue biomef = JsonValue(JsonObject{}); biomef.set("kind","mask"); biomef.set("units","code"); biomef.set("data", biome);
    diag.set("climate.biome_id", biomef);
    layers.set("diagnostic", diag);
    st.set("layers", layers);

    auto imp = import_state_to_l1(st, "test-world");
    JsonValue l1 = imp.l1;

    ChunkPlanCache cache;
    auto p1 = build_chunk_plan(st, l1, "test-world", 4, 1, 1, 1, 0, 0, &cache);
    CHECK(p1.has_value());
    CHECK(p1->get("schema").as_string() == "planet.map-plan-l2/1");
    // fields handle below via get
    // access fields
    JsonValue f = p1->get("fields");
    CHECK(f.get("elevation_m").as_array().size() == 16);
    CHECK(f.get("elevation_m").as_array()[0].as_array().size() == 16);
    CHECK(f.get("sampling").as_string() == "mixed-feature-aware");
    CHECK(!f.get("sea_ice_fraction").is_null());
    CHECK(f.get("sea_ice_fraction").as_array().size() == 16);
    CHECK(!f.get("ice_bridge_mask").is_null());
    CHECK(!f.get("flow_mask").is_null());
    CHECK(p1->get("orbit").get("obliquityDeg").as_number() == doctest::Approx(23.44));
    // districts mountain
    bool hasMtn = false;
    JsonValue districts = p1->get("districts");
    for (auto& d : districts.as_array()) if (d.get("kind").as_string()=="MOUNTAIN_RANGE") hasMtn=true;
    CHECK(hasMtn);
    CHECK(f.get("koppen").as_array().size() == 16);
    CHECK(f.get("koppen").as_array()[0].as_array().size() == 16);
    CHECK(f.get("biome_id").as_array()[0].as_array().size() == 16);

    // cache hit
    auto p2 = build_chunk_plan(st, l1, "test-world", 4, 1, 1, 1, 0, 0, &cache);
    CHECK(p2.has_value());
    CHECK(cache.hits == 1);
    CHECK(cache.misses == 1);

    // new delta watermark -> miss new object equal fields
    auto p3 = build_chunk_plan(st, l1, "test-world", 4, 1, 1, 1, 0, 1, &cache);
    CHECK(p3.has_value());
    CHECK(dump(*p3) != dump(*p1)); // different cache key -> new object/content may differ only meta? fields equal
    CHECK(dump(p3->get("fields")) == dump(p1->get("fields")));

    // determinism without cache
    auto pa = build_chunk_plan(st, l1, "test-world", 4, 1);
    auto pb = build_chunk_plan(st, l1, "test-world", 4, 1);
    CHECK(pa.has_value());
    CHECK(pb.has_value());
    CHECK(dump(*pa, -1) == dump(*pb, -1));

    // out of bounds
    auto oob = build_chunk_plan(st, l1, "test-world", 99, 0);
    CHECK(!oob.has_value());
}

TEST_CASE("export plans directory") {
    // build state minimal 2x? use make_state_small? need elev. Use simple state with grid 2x3 node? Let's use make_state_small (ny=2,nx=3 cell).
    JsonValue st = make_state_small();
    // temp dir
    std::filesystem::path td = std::filesystem::temp_directory_path() / "w31b_test_export";
    std::filesystem::remove_all(td);
    auto meta = export_plans(st, td.string(), "test-world");
    CHECK(meta.widthChunks == 3);
    CHECK(meta.heightChunks == 2);
    CHECK(meta.planCount == 6);
    CHECK(std::filesystem::exists(td / "world.json"));
    // c0_0 exists
    CHECK(std::filesystem::exists(td / "c0_0.json"));
    // read plan
    std::ifstream f(td / "c0_0.json");
    std::stringstream ss; ss << f.rdbuf();
    auto plan = parse(ss.str());
    CHECK(plan.get("schema").as_string() == "planet.map-plan-l2/1");
    auto fld = plan.get("fields");
    CHECK(fld.get("elevation_m").as_array().size() == 16);
    // compact check: no spaces? just ensure parse ok
    f.close(); // Windows: open handle blocks remove_all
    std::filesystem::remove_all(td);
}

TEST_CASE("wrong shape elevation fallback") {
    int ny=2, nx=3;
    JsonValue st = JsonValue(JsonObject{});
    JsonValue grid = JsonValue(JsonObject{}); grid.set("nx", nx); grid.set("ny", ny); st.set("grid", grid);
    JsonValue layers = JsonValue(JsonObject{});
    JsonValue staticl = JsonValue(JsonObject{});
    // bad elev 1x4
    JsonValue bad = JsonValue(JsonArray{});
    JsonValue r = JsonValue(JsonArray{}); for(int i=0;i<4;++i) r.as_array().push_back(JsonValue(1.0+i)); bad.as_array().push_back(r);
    JsonValue badf = JsonValue(JsonObject{}); badf.set("kind","scalar"); badf.set("units","m"); badf.set("data", bad);
    staticl.set("elevation_m", badf);
    JsonValue ocean = JsonValue(JsonArray{}); for(int j=0;j<ny;++j){ JsonValue rr=JsonValue(JsonArray{}); for(int i=0;i<nx;++i) rr.as_array().push_back(JsonValue(0)); ocean.as_array().push_back(rr);}
    JsonValue oceanf = JsonValue(JsonObject{}); oceanf.set("kind","mask"); oceanf.set("units","1"); oceanf.set("data", ocean);
    staticl.set("ocean_mask", oceanf);
    layers.set("static", staticl);
    layers.set("initial", JsonValue(JsonObject{}));
    layers.set("diagnostic", JsonValue(JsonObject{}));
    st.set("layers", layers);
    auto got = elev_cell_grid(st, ny, nx);
    for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) CHECK(got[j][i] == doctest::Approx(0.0));
}

TEST_CASE("wrong shape ocean fallback") {
    int ny=2, nx=2;
    JsonValue st = JsonValue(JsonObject{});
    JsonValue grid = JsonValue(JsonObject{}); grid.set("nx", nx); grid.set("ny", ny); st.set("grid", grid);
    JsonValue layers = JsonValue(JsonObject{});
    JsonValue staticl = JsonValue(JsonObject{});
    // elev cell grid with negatives
    JsonValue elev = JsonValue(JsonArray{});
    JsonValue e0 = JsonValue(JsonArray{}); e0.as_array().push_back(JsonValue(-10.0)); e0.as_array().push_back(JsonValue(10.0)); elev.as_array().push_back(e0);
    JsonValue e1 = JsonValue(JsonArray{}); e1.as_array().push_back(JsonValue(20.0)); e1.as_array().push_back(JsonValue(-5.0)); elev.as_array().push_back(e1);
    JsonValue elevf = JsonValue(JsonObject{}); elevf.set("kind","scalar"); elevf.set("units","m"); elevf.set("data", elev);
    staticl.set("elevation_m", elevf);
    // bad ocean
    JsonValue badOcean = JsonValue(JsonArray{});
    JsonValue bo = JsonValue(JsonArray{}); bo.as_array().push_back(JsonValue(1)); bo.as_array().push_back(JsonValue(0)); bo.as_array().push_back(JsonValue(0));
    badOcean.as_array().push_back(bo);
    JsonValue badOceanf = JsonValue(JsonObject{}); badOceanf.set("kind","mask"); badOceanf.set("units","1"); badOceanf.set("data", badOcean);
    staticl.set("ocean_mask", badOceanf);
    layers.set("static", staticl);
    layers.set("initial", JsonValue(JsonObject{}));
    layers.set("diagnostic", JsonValue(JsonObject{}));
    st.set("layers", layers);

    auto imp = import_state_to_l1(st, "w");
    CHECK(validate_l1(imp.l1).empty());
    auto plan = build_chunk_plan(st, imp.l1, "w", 0, 0);
    CHECK(plan.has_value());
    auto fld = plan->get("fields");
    auto ocean_blocks = fld.get("ocean_mask");
    // top-left ocean
    CHECK(ocean_blocks.as_array()[0].as_array()[0].as_number() == 1);
    // bottom-left land
    CHECK(ocean_blocks.as_array()[15].as_array()[0].as_number() == 0);
}

TEST_CASE("error without elevation") {
    JsonValue st = JsonValue(JsonObject{});
    JsonValue layers = JsonValue(JsonObject{});
    layers.set("static", JsonValue(JsonObject{}));
    layers.set("initial", JsonValue(JsonObject{}));
    layers.set("diagnostic", JsonValue(JsonObject{}));
    st.set("layers", layers);
    CHECK_THROWS(import_state_to_l1(st, "w"));
    CHECK_THROWS(build_chunk_plan(st, JsonValue(JsonObject{}), "w", 0, 0));
}

TEST_CASE("json parse dump roundtrip") {
    std::string s = "{\"a\":1,\"b\":[true,null,\"x\\n\"]}";
    auto v = parse(s);
    CHECK(v.get("a").as_number() == 1);
    auto d = dump(v);
    auto v2 = parse(d);
    CHECK(v2.get("a").as_number() == 1);
}