#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/velocity.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {

using riftfall::sgm::gen::SpinData;
using riftfall::sgm::gen::Velocity;
using riftfall::sgm::gen::VelocityPoint;
using riftfall::sgm::worldsim::JsonValue;
using riftfall::sgm::worldsim::parse;

JsonValue spin_pro() {
  return parse("{\"axisTiltDeg\":23.4,\"axisAzimuthDeg\":17.0,\"periodSeconds\":86400,\"retrograde\":false}");
}
JsonValue spin_retro() {
  return parse("{\"axisTiltDeg\":23.4,\"axisAzimuthDeg\":17.0,\"periodSeconds\":86400,\"retrograde\":true}");
}

std::string read_file(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  REQUIRE(in.good());
  std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  return s;
}

} // namespace

TEST_CASE("velocity: spin_axis/unit_vector/east_north golden") {
  const JsonValue spin = spin_pro();
  const auto axis = riftfall::sgm::gen::spin_axis(spin);
  CHECK(axis.x == doctest::Approx(0.3797944166347281));
  CHECK(axis.y == doctest::Approx(0.11611480581192982));
  CHECK(axis.z == doctest::Approx(0.9177546256839811));

  const auto uv = riftfall::sgm::gen::unit_vector(10.0, 20.0);
  CHECK(uv.x == doctest::Approx(0.9254165783983234));
  CHECK(uv.y == doctest::Approx(0.16317591116653482));
  CHECK(uv.z == doctest::Approx(0.3420201433256687));

  const auto en = riftfall::sgm::gen::east_north(10.0, 20.0);
  CHECK(en.first.x == doctest::Approx(-0.17364817766693033));
  CHECK(en.first.y == doctest::Approx(0.984807753012208));
  CHECK(en.first.z == doctest::Approx(0.0));
  CHECK(en.second.x == doctest::Approx(-0.33682408883346515));
  CHECK(en.second.y == doctest::Approx(-0.0593911746138847));
  CHECK(en.second.z == doctest::Approx(0.9396926207859084));
}

TEST_CASE("velocity: velocity_at golden prograde/retrograde/period0-default/negative-error") {
  const JsonValue spin = spin_pro();
  const JsonValue spin_r = spin_retro();

  const Velocity a = riftfall::sgm::gen::velocity_at(0.0, 0.0, spin, 6371.0);
  CHECK(a.u == doctest::Approx(425.2069095026447));
  CHECK(a.v == doctest::Approx(-53.79740547751966));
  CHECK(a.speed == doctest::Approx(428.59663639009455));

  const Velocity b = riftfall::sgm::gen::velocity_at(45.0, 30.0, spin, 6371.0);
  CHECK(b.u == doctest::Approx(287.0072791459284));
  CHECK(b.v == doctest::Approx(86.38439224927258));
  CHECK(b.speed == doctest::Approx(299.7256103622529));

  const Velocity c = riftfall::sgm::gen::velocity_at(-120.0, -45.0, spin, 6371.0);
  CHECK(c.u == doctest::Approx(205.51018965397716));
  CHECK(c.v == doctest::Approx(-125.49005843804025));
  CHECK(c.speed == doctest::Approx(240.79491858923524));

  const Velocity d = riftfall::sgm::gen::velocity_at(175.0, 85.0, spin, 6371.0);
  CHECK(d.u == doctest::Approx(207.0150582811209));
  CHECK(d.v == doctest::Approx(68.92890958671812));
  CHECK(d.speed == doctest::Approx(218.18897527590582));

  const Velocity e = riftfall::sgm::gen::velocity_at(10.0, 0.0, spin, 6371.0);
  CHECK(e.u == doctest::Approx(425.2069095026447));
  CHECK(e.v == doctest::Approx(-22.424380938857492));
  CHECK(e.speed == doctest::Approx(425.797802659057));

  const Velocity rr = riftfall::sgm::gen::velocity_at(45.0, 30.0, spin_r, 6371.0);
  CHECK(rr.u == doctest::Approx(-287.0072791459284));
  CHECK(rr.v == doctest::Approx(-86.38439224927258));
  CHECK(rr.speed == doctest::Approx(299.7256103622529));

  // periodSeconds=0 => Python or 86400 fallback (no error)
  const JsonValue spin0 = parse("{\"axisTiltDeg\":23.4,\"axisAzimuthDeg\":17.0,\"periodSeconds\":0,\"retrograde\":false}");
  const Velocity z = riftfall::sgm::gen::velocity_at(0.0, 0.0, spin0, 6371.0);
  CHECK(z.speed == doctest::Approx(a.speed));

  // negative period => error
  const JsonValue bad = parse("{\"periodSeconds\":-1}");
  CHECK_THROWS_AS((void)riftfall::sgm::gen::velocity_at(0.0, 0.0, bad, 6371.0), std::invalid_argument);
}

TEST_CASE("velocity: velocity_grid golden") {
  const auto grid = riftfall::sgm::gen::velocity_grid(spin_pro(), 6371.0);
  REQUIRE(grid.size() == 2664);

  CHECK(grid[0].lon == doctest::Approx(-180.0));
  CHECK(grid[0].lat == doctest::Approx(-90.0));
  CHECK(grid[0].u == doctest::Approx(-175.963));
  CHECK(grid[0].v == doctest::Approx(53.797));
  CHECK(grid[0].speed == doctest::Approx(184.003));

  const auto& last = grid.back();
  CHECK(last.lon == doctest::Approx(175.0));
  CHECK(last.lat == doctest::Approx(90.0));
  CHECK(last.u == doctest::Approx(170.605));
  CHECK(last.v == doctest::Approx(68.929));
  CHECK(last.speed == doctest::Approx(184.003));

  CHECK(grid[100].lon == doctest::Approx(-40.0));
  CHECK(grid[100].lat == doctest::Approx(-85.0));
  CHECK(grid[100].u == doctest::Approx(136.893));
  CHECK(grid[100].v == doctest::Approx(-154.318));
  CHECK(grid[100].speed == doctest::Approx(206.286));

  double max_speed = 0.0;
  for (const auto& p : grid) {
    if (p.speed > max_speed) max_speed = p.speed;
  }
  CHECK(max_speed == doctest::Approx(463.312));
}

TEST_CASE("velocity: write_velocity_field compact JSON round-trip and block") {
  const auto dir = std::filesystem::temp_directory_path() / "riftfall_sgm_velocity_field";
  std::filesystem::create_directories(dir);
  const auto path = dir / "velocity-field.json";

  const auto block = riftfall::sgm::gen::write_velocity_field(path.string(), spin_pro(), 6371.0);
  const std::string text = read_file(path);

  CHECK(block.file == "maps/velocity-field.json");
  CHECK(block.points == 2664);
  CHECK(block.step_deg == doctest::Approx(5.0));
  CHECK(block.max_speed_ms == doctest::Approx(463.312));
  CHECK(block.bytes == text.size());
  CHECK(text.size() == 173677);

  // compact: no spaces after ':' or ',' at top level, ends with newline
  REQUIRE(text.empty() == false);
  CHECK(text.back() == '\n');
  CHECK(text.find("\"schema\":\"planet.velocity/1\"") != std::string::npos);
  CHECK(text.find("\": ") == std::string::npos);

  // round-trip
  const JsonValue data = parse(text);
  CHECK(data.get("schema").as_string() == "planet.velocity/1");
  const JsonValue grid = data.get("grid");
  CHECK(grid.get("lonMin").as_number() == doctest::Approx(-180.0));
  CHECK(grid.get("lonStep").as_number() == doctest::Approx(5.0));
  CHECK(static_cast<int>(grid.get("lonCount").as_number()) == 72);
  CHECK(grid.get("latMin").as_number() == doctest::Approx(-90.0));
  CHECK(grid.get("latStep").as_number() == doctest::Approx(5.0));
  CHECK(static_cast<int>(grid.get("latCount").as_number()) == 37);

  const JsonValue units = data.get("units");
  CHECK(units.get("lon").as_string() == "deg");
  CHECK(units.get("u").as_string() == "m/s");
  CHECK(units.get("speed").as_string() == "m/s");

  const JsonValue source = data.get("source");
  CHECK(source.get("spin").as_string() == "maps/spin.json");
  CHECK(source.get("planetRadiusKm").as_number() == doctest::Approx(6371.0));
  CHECK(source.get("periodSeconds").as_number() == doctest::Approx(86400.0));
  CHECK(source.get("retrograde").as_bool() == false);

  const JsonValue pts_v = data.get("points");
  const auto& pts = pts_v.as_array();
  CHECK(pts.size() == 2664);
  CHECK(pts.front().get("lon").as_number() == doctest::Approx(-180.0));
  CHECK(pts.front().get("lat").as_number() == doctest::Approx(-90.0));
  CHECK(pts.front().get("speed").as_number() == doctest::Approx(184.003));
  CHECK(pts.back().get("lon").as_number() == doctest::Approx(175.0));
  CHECK(pts.back().get("lat").as_number() == doctest::Approx(90.0));

  // block json matches
  CHECK(block.json.get("schema").as_string() == "planet.velocity/1");
  CHECK(block.units.get("u").as_string() == "m/s");
  CHECK(block.source.get("retrograde").as_bool() == false);

  std::filesystem::remove(path);
  std::filesystem::remove(dir);
}

TEST_CASE("velocity: velocity_arrows_collection golden and properties") {
  const JsonValue coll = riftfall::sgm::gen::velocity_arrows_collection(spin_pro(), 6371.0, nullptr);
  REQUIRE(coll.is_object());
  CHECK(coll.get("type").as_string() == "FeatureCollection");
  const JsonValue features_v = coll.get("features");
  const auto& features = features_v.as_array();
  CHECK(features.size() == 2664);

  // first pair
  REQUIRE(features.size() >= 4);
  const auto& f0 = features[0];
  const auto& f1 = features[1];
  CHECK(f0.get("properties").get("kind").as_string() == "vstem");
  CHECK(f1.get("properties").get("kind").as_string() == "vhead");
  CHECK(f0.get("properties").get("lon").as_number() == doctest::Approx(-180.0));
  CHECK(f0.get("properties").get("lat").as_number() == doctest::Approx(-85.0));
  CHECK(f0.get("properties").get("speed").as_number() == doctest::Approx(148.334));
  CHECK(f0.get("properties").get("bearing").as_number() == doctest::Approx(291.26));
  CHECK(static_cast<int>(f0.get("properties").get("sign").as_number()) == 1);
  CHECK(f0.get("properties").contains("polar") == false);
  CHECK(f0.get("geometry").get("type").as_string() == "LineString");
  CHECK(f1.get("geometry").get("type").as_string() == "Point");

  // coords golden
  const JsonValue stem_coords_v = f0.get("geometry").get("coordinates");
  const auto& stem_coords = stem_coords_v.as_array();
  REQUIRE(stem_coords.size() == 2);
  CHECK(stem_coords[0].as_array()[0].as_number() == doctest::Approx(-180.0));
  CHECK(stem_coords[0].as_array()[1].as_number() == doctest::Approx(-85.0));
  CHECK(stem_coords[1].as_array()[0].as_number() == doctest::Approx(167.6604));
  CHECK(stem_coords[1].as_array()[1].as_number() == doctest::Approx(-84.4071));

  const JsonValue head_coords_v = f1.get("geometry").get("coordinates");
  const auto& head_coords = head_coords_v.as_array();
  REQUIRE(head_coords.size() == 2);
  CHECK(head_coords[0].as_number() == doctest::Approx(167.6604));
  CHECK(head_coords[1].as_number() == doctest::Approx(-84.4071));

  // polar markers
  std::size_t polar_count = 0;
  bool found_polar_first = false;
  for (const auto& f : features) {
    if (f.get("properties").contains("polar")) {
      polar_count += 1;
      if (!found_polar_first) {
        found_polar_first = true;
        CHECK(f.get("properties").get("polar").as_bool() == true);
        CHECK(f.get("properties").get("kind").as_string() == "vstem");
        CHECK(f.get("properties").get("lat").as_number() == doctest::Approx(-89.5));
      }
    }
  }
  CHECK(polar_count == 1296);

  // retrograde sign
  const JsonValue coll_r = riftfall::sgm::gen::velocity_arrows_collection(spin_retro(), 6371.0, nullptr);
  const JsonValue fr_v = coll_r.get("features");
  const auto& fr = fr_v.as_array();
  REQUIRE(fr.size() > 0);
  CHECK(static_cast<int>(fr[0].get("properties").get("sign").as_number()) == -1);

  // determinism
  const std::string a = riftfall::sgm::gen::dump_geojson(coll);
  const std::string b = riftfall::sgm::gen::dump_geojson(coll);
  CHECK(a == b);
}

TEST_CASE("velocity: write_velocity_artifacts creates both files and is deterministic") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "riftfall_sgm_velocity_art";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);

  const JsonValue block = riftfall::sgm::gen::write_velocity_artifacts(dir.string(), spin_pro(), 6371.0, nullptr);
  CHECK(block.get("schema").as_string() == "planet.velocity/1");
  CHECK(block.get("points").as_number() == doctest::Approx(2664.0));
  CHECK(block.get("file").as_string() == "maps/velocity-field.json");

  const auto field_path = dir / "velocity-field.json";
  const auto arrows_path = dir / "velocity-arrows.geojson";
  CHECK(fs::exists(field_path));
  CHECK(fs::exists(arrows_path));

  const JsonValue arrows = block.get("arrows");
  CHECK(arrows.get("file").as_string() == "maps/velocity-arrows.geojson");
  CHECK(static_cast<int>(arrows.get("features").as_number()) == 2664);
  CHECK(static_cast<int>(arrows.get("pairs").as_number()) == 1332);
  CHECK(static_cast<std::size_t>(arrows.get("bytes").as_number()) == fs::file_size(arrows_path));

  const std::string f1 = read_file(field_path);
  const std::string a1 = read_file(arrows_path);

  // repeat
  const JsonValue block2 = riftfall::sgm::gen::write_velocity_artifacts(dir.string(), spin_pro(), 6371.0, nullptr);
  const std::string f2 = read_file(field_path);
  const std::string a2 = read_file(arrows_path);
  CHECK(f1 == f2);
  CHECK(a1 == a2);
  CHECK(static_cast<int>(block2.get("arrows").get("features").as_number()) == 2664);

  std::filesystem::remove_all(dir);
}
