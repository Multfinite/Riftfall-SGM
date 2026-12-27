#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/landforms.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace riftfall::sgm::gen::landforms;

static Grid flat(int ny, int nx, double v) {
  return Grid(static_cast<size_t>(ny + 1), std::vector<double>(static_cast<size_t>(nx + 1), v));
}

static std::pair<double,double> statsOf(const Grid& g) {
  double lo = g[0][0], hi = g[0][0];
  for (const auto& row : g) for (double v : row) { if (v < lo) lo = v; if (v > hi) hi = v; }
  return {lo, hi};
}

static bool hasNaN(const Grid& g) {
  for (const auto& row : g) for (double v : row) if (std::isnan(v)) return true;
  return false;
}

TEST_CASE("landforms schema / manifest / masks") {
  CHECK(landformClassValues() == std::vector<int>({0,1,2,3,4,5,6,7,8,9,10,11,12,13,14}));
  CHECK(landformClassNames().size() == 15);
  CHECK(landformClassNames().at(0) == "none");
  CHECK(landformClassNames().at(14) == "shelf");
  CHECK(landformClassByName().at("mountain") == 1);
  CHECK(kClassifierId == std::string("topography.landform_classifier"));
  CHECK(std::string(kClassifierReads) == "relief.height");
  CHECK(std::string(kClassifierWritesClass) == "topography.landform_class");
  CHECK(std::string(kClassifierWritesId) == "topography.landform_id");

  CHECK(isNone(LandformClass::NONE));
  CHECK_FALSE(isNone(LandformClass::HILL));
  CHECK(isMountain(1));
  CHECK_FALSE(isMountain(2));
  CHECK(isShelf(LandformClass::SHELF));
  CHECK(isLandform(LandformClass::MOUNTAIN, "mountain"));
  CHECK_FALSE(isLandform(LandformClass::HILL, "mountain"));
  bool threw = false;
  std::string msg;
  try { (void)isLandform(1, "mountin"); } catch (const std::out_of_range& e) { threw = true; msg = e.what(); }
  CHECK(threw);
  CHECK(msg.find("mountin") != std::string::npos);
  CHECK(msg.find("mountain") != std::string::npos);

  LandformManifest m = defaultManifest("x", {{"a",1}});
  CHECK(m.id == "lithosphere.relief.x");
  CHECK(m.reads == std::vector<std::string>({"relief.height"}));
  CHECK(m.writes == std::vector<std::string>({"relief.height"}));
  LandformManifest cm = classifierManifest();
  CHECK(cm.id == kClassifierId);
  CHECK(cm.reads == std::vector<std::string>({"relief.height"}));
  CHECK(cm.writes == std::vector<std::string>({"topography.landform_class","topography.landform_id"}));
}

TEST_CASE("parseOverrides and loadLandforms builtins") {
  auto ov = parseOverrides({"plugin.volcano.count=3", "plugin.volcano.height_m=1000"});
  CHECK(paramAsInt(ov.at("volcano"), "count", 0) == 3);
  CHECK(paramAsDouble(ov.at("volcano"), "height_m", 0.0) == 1000.0);

  auto landforms = loadLandforms("", {}, true);
  std::vector<std::string> names;
  for (const auto& lf : landforms) names.push_back(lf.name);
  std::vector<std::string> expected = {"abyssal_hills","canyon","depression_basin","dune_field","hills","impact_crater","mid_ocean_ridge","mountain_range","plateau","ridge","rift","shelf","trench","volcano"};
  CHECK(names == expected);
  for (const auto& lf : landforms) {
    CHECK(lf.manifest.id == std::string("lithosphere.relief.") + lf.name);
    CHECK(lf.reads() == std::vector<std::string>({"relief.height"}));
    CHECK(lf.writes() == std::vector<std::string>({"relief.height"}));
  }

  auto tuned = loadLandforms("", ov, true);
  const Landform* volcano = nullptr;
  for (const auto& lf : tuned) if (lf.name == "volcano") volcano = &lf;
  REQUIRE(volcano != nullptr);
  CHECK(paramAsInt(volcano->parameters, "count", 0) == 3);
  CHECK(paramAsDouble(volcano->parameters, "height_m", 0.0) == 1000.0);

  // include_builtin=false
  auto none = loadLandforms("", {}, false);
  CHECK(none.empty());

  // falsy/empty dir means no external plugins; builtins only
  auto fromNull = loadLandforms(nullptr, {}, true);
  CHECK(fromNull.size() == expected.size());
}

TEST_CASE("applyLandforms provenance and enabled override") {
  Grid field = flat(2, 4, 100.0);
  LandformContext ctx;
  ctx.field = &field; ctx.nx = 4; ctx.ny = 2; ctx.width = 360.0; ctx.height = 180.0;
  // override volcano count=3 (enabled true) and check provenance
  auto ov = parseOverrides({"plugin.volcano.count=3", "plugin.volcano.height_m=1000"});
  auto landforms = loadLandforms("", ov, true);
  auto prov = applyLandforms(landforms, ctx);
  CHECK(prov.size() == landforms.size());
  bool anyApplied = false;
  for (const auto& r : prov) { if (r.status == "applied") anyApplied = true; CHECK(!r.id.empty()); CHECK(!r.name.empty()); }
  CHECK(anyApplied);

  // disabled landform skipped
  Grid field2 = flat(2,4,100.0);
  LandformContext ctx2; ctx2.field=&field2; ctx2.nx=4; ctx2.ny=2; ctx2.width=360.0; ctx2.height=180.0;
  auto ov2 = parseOverrides({"plugin.volcano.enabled=false"});
  auto lfs = loadLandforms("", ov2, true);
  std::vector<Landform> onlyVolc;
  for (auto& lf : lfs) if (lf.name == "volcano") onlyVolc.push_back(lf);
  auto prov2 = applyLandforms(onlyVolc, ctx2);
  REQUIRE(prov2.size() == 1);
  CHECK(prov2[0].status == "skipped");
  CHECK(prov2[0].detail == "disabled");
}

TEST_CASE("LandformContext lat/lon") {
  Grid field = flat(2, 4, 0.0);
  LandformContext ctx; ctx.field=&field; ctx.nx=4; ctx.ny=2; ctx.width=360.0; ctx.height=180.0;
  auto lats = ctx.latitudes();
  auto lons = ctx.longitudes();
  REQUIRE(lats.size() == 3);
  REQUIRE(lons.size() == 5);
  CHECK(lats[0] == doctest::Approx(90.0));
  CHECK(lats[2] == doctest::Approx(-90.0));
  CHECK(lons[0] == doctest::Approx(-180.0));
  CHECK(lons[4] == doctest::Approx(180.0));
}

TEST_CASE("classifier synthetic golden (Python parity)") {
  const int ny=9, nx=12;
  Grid field(static_cast<size_t>(ny), std::vector<double>(static_cast<size_t>(nx), -3500.0));
  for (int j=0;j<ny;++j) for (int i=0;i<2;++i) field[static_cast<size_t>(j)][static_cast<size_t>(i)] = -100.0;
  for (int j=2;j<7;++j) field[static_cast<size_t>(j)][5] = -6500.0;
  for (int j=1;j<8;++j) { field[static_cast<size_t>(j)][8] = -1800.0; field[static_cast<size_t>(j)][7] = -2600.0; field[static_cast<size_t>(j)][9] = -2600.0; }
  for (int j=1;j<4;++j) for (int i=2;i<4;++i) field[static_cast<size_t>(j)][static_cast<size_t>(i)] = 500.0;
  for (int j=6;j<9;++j) for (int i=1;i<4;++i) field[static_cast<size_t>(j)][static_cast<size_t>(i)] = 2200.0;
  for (int j=4;j<7;++j) for (int i=9;i<12;++i) field[static_cast<size_t>(j)][static_cast<size_t>(i)] = 1200.0;
  field[2][3] = -120.0; field[2][2] = 200.0; field[1][3] = 200.0; field[3][3] = 200.0; field[2][4] = 200.0;

  auto r1 = classifyLandforms(field, 12.0, 9.0, 10000.0);
  auto r2 = classifyLandforms(field, 12.0, 9.0, 10000.0);
  CHECK(r1.landformClass.size() == 9);
  CHECK(r1.landformClass[0].size() == 12);
  CHECK(r1.landformId.size() == 9);
  CHECK(r1.landformClass == r2.landformClass);
  CHECK(r1.landformId == r2.landformId);
  CHECK(r1.stats == r2.stats);

  // golden spot checks from Python
  CHECK(r1.landformClass[0][0] == LandformClass::SHELF);
  CHECK(r1.landformClass[4][5] == LandformClass::TRENCH);
  CHECK(r1.landformClass[4][8] == LandformClass::RIFT);
  CHECK(r1.landformClass[7][2] == LandformClass::PLATEAU);
  CHECK(r1.landformClass[5][10] == LandformClass::PLATEAU);
  CHECK(r1.landformClass[2][3] == LandformClass::SHELF);

  // golden full grid from Python
  const IntGrid expectedClass = {
    {14,14,13,13,8,0,8,13,13,13,8,13},
    {14,14,5,2,13,8,8,8,11,8,13,13},
    {14,14,2,14,2,12,8,8,11,8,13,13},
    {14,14,5,2,8,12,11,8,8,13,13,13},
    {14,14,13,13,11,12,11,8,13,5,5,5},
    {14,14,13,13,8,12,11,8,13,5,3,5},
    {14,5,5,5,13,12,8,8,13,5,5,5},
    {14,5,3,5,13,8,8,8,11,13,13,13},
    {14,5,3,5,13,0,8,13,13,13,8,13},
  };
  const IntGrid expectedId = {
    {1,1,2,2,3,0,4,5,5,5,6,7},
    {1,1,8,9,10,4,4,4,11,12,7,7},
    {1,1,13,14,15,16,4,4,11,12,7,7},
    {1,1,17,18,19,16,20,4,4,7,7,7},
    {1,1,21,21,22,16,20,4,23,24,24,24},
    {1,1,21,21,25,16,20,4,23,24,26,24},
    {1,27,27,27,28,16,4,4,23,24,24,24},
    {1,27,29,27,28,4,4,4,30,31,31,31},
    {1,27,29,27,28,0,4,31,31,31,32,31},
  };
  CHECK(r1.landformClass == expectedClass);
  CHECK(r1.landformId == expectedId);
  CHECK(r1.stats.at("14") == 16);
  CHECK(r1.stats.at("12") == 5);
  CHECK(r1.stats.at("3") == 3);

  // extras wiring
  LandformExtras extras;
  auto out = applyClassifierToExtras(field, &extras, 12.0, 9.0, 10000.0);
  CHECK(extras.hasLandformClass);
  CHECK(extras.hasLandformClassifier);
  CHECK(extras.landformClass == out.landformClass);
  CHECK(extras.landformId == out.landformId);
  CHECK(extras.landformClassifierManifest.id == std::string(kClassifierId));
  CHECK(extras.landformClassifierStats == out.stats);

  // node->cell
  Grid smallNode = {{0.0,10.0,20.0},{10.0,20.0,30.0},{20.0,30.0,40.0}};
  Grid smallCell = nodeGridToCell(smallNode);
  REQUIRE(smallCell.size() == 2);
  REQUIRE(smallCell[0].size() == 2);
  CHECK(smallCell[0][0] == doctest::Approx(10.0));
  CHECK(smallCell[1][1] == doctest::Approx(30.0));

  Grid nodeField(static_cast<size_t>(13), std::vector<double>(static_cast<size_t>(25), -1000.0));
  auto rn = classifyLandforms(nodeField, 360.0, 180.0, 6371000.0, LandformThresholds{}, true);
  CHECK(rn.landformClass.size() == 12);
  CHECK(rn.landformClass[0].size() == 24);
  CHECK(rn.landformId.size() == 12);
  auto preCell = nodeGridToCell(nodeField);
  auto rc = classifyLandforms(preCell, 360.0, 180.0, 6371000.0);
  CHECK(rn.landformClass == rc.landformClass);
  CHECK(rn.landformId == rc.landformId);
}

TEST_CASE("form manifests and registry contract") {
  auto landforms = loadLandforms("", {}, true);
  std::map<std::string, Landform> byName;
  for (const auto& lf : landforms) byName[lf.name] = lf;
  for (const std::string n : {"hills","mountain_range","depression_basin","abyssal_hills","mid_ocean_ridge","trench","rift","shelf","ridge","canyon","impact_crater","dune_field","plateau","volcano"}) {
    REQUIRE(byName.count(n) == 1);
    CHECK(byName.at(n).id() == std::string("lithosphere.relief.") + n);
    CHECK(byName.at(n).reads() == std::vector<std::string>({"relief.height"}));
    CHECK(byName.at(n).writes() == std::vector<std::string>({"relief.height"}));
  }
}

static Grid runForm(const std::string& name, const Grid& base, const Params& params = {}) {
  Grid out = base;
  LandformContext ctx; ctx.field=&out; ctx.nx = static_cast<int>(base[0].size()) - 1; ctx.ny = static_cast<int>(base.size()) - 1; ctx.width=360.0; ctx.height=180.0;
  Landform lf = makeBuiltinByName(name, params);
  // merge defaults with params for apply (activate uses ctx.params? no - our activate reads ctx.params; but applyLandforms sets ctx.params = landform.parameters)
  ctx.params = lf.parameters;
  lf.apply(ctx);
  return out;
}

TEST_CASE("form smoke/determinism (Python test_landforms_forms parity)") {
  Grid base = flat(18, 36, 200.0);
  // hills
  { auto out = runForm("hills", base); CHECK(out != base); auto [lo1,hi1]=statsOf(out); auto [lo0,hi0]=statsOf(base); CHECK(hi1 > hi0); CHECK_FALSE(hasNaN(out)); }
  // mountain_range
  { auto out = runForm("mountain_range", base); auto [lo1,hi1]=statsOf(out); CHECK(out != base); CHECK(hi1 > 1000.0); CHECK_FALSE(hasNaN(out)); }
  // depression_basin
  { Grid land = flat(18,36,500.0); auto out = runForm("depression_basin", land); auto [lo1,hi1]=statsOf(out); CHECK(out != land); CHECK(lo1 < 500.0); CHECK_FALSE(hasNaN(out)); }
  // abyssal_hills
  { Grid ocean = flat(18,36,-4000.0); auto out = runForm("abyssal_hills", ocean); auto [lo1,hi1]=statsOf(out); CHECK(out != ocean); CHECK(lo1 < -3000.0); CHECK(hi1 < -2000.0); CHECK_FALSE(hasNaN(out)); }
  // mid_ocean_ridge
  { Grid ocean = flat(18,36,-4000.0); auto out = runForm("mid_ocean_ridge", ocean); auto [lo1,hi1]=statsOf(out); CHECK(out != ocean); CHECK(hi1 > -4000.0); CHECK_FALSE(hasNaN(out)); }
  // trench
  { Grid ocean = flat(18,36,-4000.0); auto out = runForm("trench", ocean); auto [lo1,hi1]=statsOf(out); CHECK(out != ocean); CHECK(lo1 < -4000.0); CHECK_FALSE(hasNaN(out)); }
  // rift
  { Grid mixed = flat(18,36,100.0); auto out = runForm("rift", mixed); auto [lo1,hi1]=statsOf(out); CHECK(out != mixed); CHECK(lo1 < 100.0); CHECK_FALSE(hasNaN(out)); }
  // shelf
  { Grid coast = flat(18,36,-800.0); for(int j=7;j<12;++j) for(int i=0;i<static_cast<int>(coast[static_cast<size_t>(j)].size());++i) coast[static_cast<size_t>(j)][static_cast<size_t>(i)] = 300.0;
    auto out = runForm("shelf", coast); int changed=0; for(size_t j=0;j<coast.size();++j) for(size_t i=0;i<coast[j].size();++i) if(coast[j][i] < 0 && out[j][i] != coast[j][i]) changed++; CHECK(changed > 0);
    bool shallower=false; for(size_t j=0;j<coast.size();++j) for(size_t i=0;i<coast[j].size();++i) if(-1500 <= coast[j][i] && coast[j][i] <= 0 && out[j][i] > coast[j][i]) shallower=true; CHECK(shallower); CHECK_FALSE(hasNaN(out)); }

  // determinism
  for (const std::string name : {"hills","mountain_range","depression_basin","abyssal_hills","mid_ocean_ridge","trench","rift","shelf","ridge","canyon","impact_crater","dune_field","plateau","volcano"}) {
    Grid b = (name=="abyssal_hills" || name=="mid_ocean_ridge" || name=="trench") ? flat(18,36,-4000.0) : flat(18,36,300.0);
    auto a = runForm(name, b);
    auto c = runForm(name, b);
    CHECK(a == c);
  }
}

TEST_CASE("ridge/canyon/impact_crater/dune_field and TD checks") {
  // ridge raises
  { Grid base = flat(18,36,300.0); auto out = runForm("ridge", base); auto [lo0,hi0]=statsOf(base); auto [lo1,hi1]=statsOf(out); CHECK(out != base); CHECK(hi1 > hi0); CHECK_FALSE(hasNaN(out)); CHECK(lo1 >= lo0 - 1e-6); }
  // canyon lowers
  { Grid base = flat(18,36,800.0); for(int j=0;j<=18;++j) for(int i=0;i<=36;++i) base[static_cast<size_t>(j)][static_cast<size_t>(i)] = 800.0 - j*10.0 + i*2.0; auto out = runForm("canyon", base); auto [lo0,hi0]=statsOf(base); auto [lo1,hi1]=statsOf(out); CHECK(out != base); CHECK(lo1 < lo0); CHECK_FALSE(hasNaN(out)); CHECK(hi1 <= hi0 + 1e-6); }
  // impact crater bowl+rim
  { Grid base = flat(18,36,200.0); Params p; p["count"]=1; p["radius_deg"]=8.0; p["depth_m"]=900.0; p["rim_height_m"]=250.0; auto out = runForm("impact_crater", base, p); auto [lo0,hi0]=statsOf(base); auto [lo1,hi1]=statsOf(out); CHECK(out != base); CHECK(lo1 < lo0); CHECK(hi1 > hi0); CHECK_FALSE(hasNaN(out)); }
  // dune field micro-relief
  { Grid base = flat(18,36,100.0); auto out = runForm("dune_field", base); auto [lo0,hi0]=statsOf(base); auto [lo1,hi1]=statsOf(out); int changed=0; double sum=0; int n=0; for(size_t j=0;j<base.size();++j) for(size_t i=0;i<base[j].size();++i){ if(out[j][i]!=base[j][i]) changed++; sum+=out[j][i]; n++; } CHECK(changed>20); CHECK(hi1>hi0); CHECK(lo1<lo0); CHECK(std::abs((sum/n)-100.0) < 30.0); CHECK_FALSE(hasNaN(out)); }

  // TD/D mountain_range land-only
  { Grid ocean = flat(18,36,-4000.0); Grid out = ocean; LandformContext ctx; ctx.field=&out; ctx.nx=36; ctx.ny=18; ctx.width=360.0; ctx.height=180.0; Landform lf = makeMountainRange({}); ctx.params = lf.parameters; CHECK_FALSE(lf.activate(ctx)); lf.apply(ctx); CHECK(out == ocean); }

  // TD/B pole-row invariant
  for (const std::string name : {"ridge","canyon","impact_crater","dune_field"}) {
    Grid field(static_cast<size_t>(19), std::vector<double>(static_cast<size_t>(37), 500.0));
    for(int i=0;i<=36;++i){ field[0][static_cast<size_t>(i)] = 500.0 + (i%5)*10.0; field[18][static_cast<size_t>(i)] = 500.0 - (i%7)*8.0; }
    for(int j=0;j<=18;++j) for(int i=0;i<=36;++i) field[static_cast<size_t>(j)][static_cast<size_t>(i)] += -j*3.0 + i*0.5;
    Grid out = field;
    LandformContext ctx; ctx.field=&out; ctx.nx=36; ctx.ny=18; ctx.width=360.0; ctx.height=180.0;
    Params ov; if(name=="impact_crater"){ ov["count"]=1; ov["radius_deg"]=8.0; }
    Landform lf = makeBuiltinByName(name, ov); ctx.params = lf.parameters; lf.apply(ctx);
    double p0 = out[0][0], pn = out[18][0];
    bool c0=true, cn=true; for(double v:out[0]) if(std::abs(v-p0)>1e-6) c0=false; for(double v:out[18]) if(std::abs(v-pn)>1e-6) cn=false;
    CHECK(c0);
    CHECK(cn);
  }
}

