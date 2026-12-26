#pragma once
// [G] Simplifications: terrain.class diagnostic fallback; cache key uses raw
// composite string instead of SHA-256 (functionally equivalent); std::round
// (half-away) instead of Python banker's rounding; numbers stored as double.

#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::worldsim {

using Json = JsonValue;

// ---------- helpers ----------

inline const JsonValue* get_data(const JsonValue& state, const std::string& layer, const std::string& field) {
    const JsonValue* layers = state.find("layers");
    if (!layers || !layers->is_object()) return nullptr;
    const JsonValue* l = layers->find(layer);
    if (!l || !l->is_object()) return nullptr;
    const JsonValue* f = l->find(field);
    if (!f || !f->is_object()) return nullptr;
    return f->find("data");
}

inline bool is_grid(const JsonValue* g) {
    return g && g->is_array() && !g->as_array().empty() && g->as_array()[0].is_array();
}

inline std::pair<std::size_t,std::size_t> shape(const JsonValue* g) {
    if (!is_grid(g)) return {0,0};
    return {g->as_array().size(), g->as_array()[0].as_array().size()};
}

inline std::pair<int,int> cell_grid_shape(const JsonValue& state, const JsonValue* elev_raw = nullptr) {
    const JsonValue* g = state.find("grid");
    if (g && g->is_object()) {
        try {
            int nx = static_cast<int>(g->get("nx").as_number());
            int ny = static_cast<int>(g->get("ny").as_number());
            if (nx > 0 && ny > 0) return {ny, nx};
        } catch (...) {}
    }
    const char* layers[] = {"static","static","static","diagnostic","diagnostic"};
    const char* fields[] = {"ocean_mask","land_mask","hydrosphere.river_mask","climate.koppen","climate.biome_id"};
    for (int k = 0; k < 5; ++k) {
        const JsonValue* raw = get_data(state, layers[k], fields[k]);
        if (is_grid(raw)) {
            auto sh = shape(raw);
            if (sh.first > 0 && sh.second > 0) return {static_cast<int>(sh.first), static_cast<int>(sh.second)};
        }
    }
    if (elev_raw && is_grid(elev_raw)) {
        auto sh = shape(elev_raw);
        if (sh.first > 0 && sh.second > 0) return {static_cast<int>(sh.first), static_cast<int>(sh.second)};
    }
    return {0,0};
}

inline std::vector<std::vector<double>> numeric_grid(const JsonValue& state, const std::string& layer,
                                                     const std::string& field, int ny, int nx, double def = 0.0) {
    const JsonValue* g = get_data(state, layer, field);
    if (!is_grid(g)) return std::vector<std::vector<double>>(ny, std::vector<double>(nx, def));
    auto sh = shape(g);
    if (static_cast<int>(sh.first) != ny || static_cast<int>(sh.second) != nx)
        return std::vector<std::vector<double>>(ny, std::vector<double>(nx, def));
    std::vector<std::vector<double>> out(ny, std::vector<double>(nx, def));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const JsonValue& v = g->as_array()[j].as_array()[i];
            if (v.is_number() && !v.is_bool()) out[j][i] = v.as_number();
            else out[j][i] = def;
        }
    return out;
}

inline std::vector<std::vector<int>> numeric_grid_int(const JsonValue& state, const std::string& layer,
                                                      const std::string& field, int ny, int nx, int def = -1) {
    const JsonValue* g = get_data(state, layer, field);
    if (!is_grid(g)) return std::vector<std::vector<int>>(ny, std::vector<int>(nx, def));
    auto sh = shape(g);
    if (static_cast<int>(sh.first) != ny || static_cast<int>(sh.second) != nx)
        return std::vector<std::vector<int>>(ny, std::vector<int>(nx, def));
    std::vector<std::vector<int>> out(ny, std::vector<int>(nx, def));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const JsonValue& v = g->as_array()[j].as_array()[i];
            if (v.is_number() && !v.is_bool()) out[j][i] = static_cast<int>(v.as_number());
            else out[j][i] = def;
        }
    return out;
}

inline std::vector<std::vector<double>> elev_cell_grid(const JsonValue& state, int ny, int nx) {
    const JsonValue* raw = get_data(state, "static", "elevation_m");
    if (!is_grid(raw)) return {};
    auto sh = shape(raw);
    if (static_cast<int>(sh.first) == ny && static_cast<int>(sh.second) == nx) {
        return numeric_grid(state, "static", "elevation_m", ny, nx, 0.0);
    }
    if (static_cast<int>(sh.first) == ny + 1 && static_cast<int>(sh.second) == nx + 1) {
        std::vector<std::vector<double>> out(ny, std::vector<double>(nx, 0.0));
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                double v = raw->as_array()[j].as_array()[i].as_number() +
                           raw->as_array()[j+1].as_array()[i].as_number() +
                           raw->as_array()[j].as_array()[i+1].as_number() +
                           raw->as_array()[j+1].as_array()[i+1].as_number();
                out[j][i] = v / 4.0;
            }
        return out;
    }
    return numeric_grid(state, "static", "elevation_m", ny, nx, 0.0);
}

inline std::vector<std::vector<int>> terrain_classes(const std::vector<std::vector<double>>& elev, int ny, int nx,
                                                     double mountain_m = 1500.0, double hill_m = 300.0,
                                                     double depression_m = -50.0) {
    std::vector<std::vector<int>> cls(ny, std::vector<int>(nx, 1));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            double h = elev[j][i];
            if (h >= mountain_m) cls[j][i] = 3;
            else if (h >= hill_m) cls[j][i] = 2;
            else if (h <= depression_m) cls[j][i] = -1;
            else cls[j][i] = 1;
        }
    return cls;
}

inline std::vector<std::vector<std::pair<int,int>>> components(const std::vector<std::vector<int>>& mask, int ny, int nx) {
    std::vector<std::vector<char>> seen(ny, std::vector<char>(nx, 0));
    std::vector<std::vector<std::pair<int,int>>> comps;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (mask[j][i] && !seen[j][i]) {
                std::deque<std::pair<int,int>> q;
                q.push_back({j,i});
                seen[j][i] = 1;
                std::vector<std::pair<int,int>> cells;
                while (!q.empty()) {
                    auto [cj, ci] = q.front(); q.pop_front();
                    cells.push_back({cj, ci});
                    const int dj[4] = {-1,1,0,0};
                    const int di[4] = {0,0,-1,1};
                    for (int d = 0; d < 4; ++d) {
                        int jj = cj + dj[d], ii = ci + di[d];
                        if (jj >= 0 && jj < ny && ii >= 0 && ii < nx && mask[jj][ii] && !seen[jj][ii]) {
                            seen[jj][ii] = 1;
                            q.push_back({jj,ii});
                        }
                    }
                }
                comps.push_back(cells);
            }
        }
    }
    std::sort(comps.begin(), comps.end(), [](const auto& a, const auto& b) {
        if (a.size() != b.size()) return a.size() > b.size();
        // min cell lexicographic
        auto mina = *std::min_element(a.begin(), a.end());
        auto minb = *std::min_element(b.begin(), b.end());
        return mina < minb;
    });
    return comps;
}

inline std::string _ref(const std::string& kind, int n) {
    return "SGM/Topo/" + kind + "/" + std::to_string(n);
}

inline std::vector<std::pair<int,int>> bbox_ring(const std::vector<std::pair<int,int>>& cells, int cell_blocks = 16) {
    int j0 = cells[0].first, j1 = cells[0].first, i0 = cells[0].second, i1 = cells[0].second;
    for (auto& c : cells) {
        j0 = std::min(j0, c.first); j1 = std::max(j1, c.first);
        i0 = std::min(i0, c.second); i1 = std::max(i1, c.second);
    }
    int x0 = i0 * cell_blocks, x1 = (i1 + 1) * cell_blocks;
    int z0 = j0 * cell_blocks, z1 = (j1 + 1) * cell_blocks;
    std::vector<std::pair<int,int>> ring = {{x0,z0},{x1,z0},{x1,z1},{x0,z1}};
    return ring;
}

inline double sample_continuous(const std::vector<std::vector<double>>& grid,
                               const std::vector<std::vector<int>>& tcls,
                               double fj, double fi) {
    int ny = static_cast<int>(grid.size());
    int nx = ny ? static_cast<int>(grid[0].size()) : 0;
    int j0 = static_cast<int>(std::floor(fj));
    int i0 = static_cast<int>(std::floor(fi));
    int j1 = std::min(ny - 1, j0 + 1);
    int i1 = std::min(nx - 1, i0 + 1);
    j0 = std::max(0, std::min(ny - 1, j0));
    i0 = std::max(0, std::min(nx - 1, i0));
    std::set<int> classes = {tcls[j0][i0], tcls[j0][i1], tcls[j1][i0], tcls[j1][i1]};
    if (classes.size() != 1) {
        int jj = std::max(0, std::min(ny - 1, static_cast<int>(std::round(fj))));
        int ii = std::max(0, std::min(nx - 1, static_cast<int>(std::round(fi))));
        return grid[jj][ii];
    }
    double tj = std::min(1.0, std::max(0.0, fj - j0));
    double ti = std::min(1.0, std::max(0.0, fi - i0));
    double top = grid[j0][i0] * (1 - ti) + grid[j0][i1] * ti;
    double bot = grid[j1][i0] * (1 - ti) + grid[j1][i1] * ti;
    return top * (1 - tj) + bot * tj;
}

// ---------- import_state_to_l1 ----------

struct ImportResult {
    JsonValue l1;
    JsonValue l3;
};

inline ImportResult import_state_to_l1(const JsonValue& state, const std::string& world_id = "earth-0",
                                      const std::string& world_name = "Imported Planet",
                                      int source_data_version = 1, int seed = 0) {
    const JsonValue* elev_g = get_data(state, "static", "elevation_m");
    if (!is_grid(elev_g)) throw std::runtime_error("state has no static.elevation_m grid");
    int ny, nx;
    auto sh = cell_grid_shape(state, elev_g);
    ny = sh.first; nx = sh.second;
    if (ny == 0 || nx == 0) {
        auto s = shape(elev_g);
        ny = static_cast<int>(s.first); nx = static_cast<int>(s.second);
    }
    auto elev = elev_cell_grid(state, ny, nx);
    if (elev.empty()) throw std::runtime_error("state has no static.elevation_m grid");

    // ocean
    const JsonValue* ocean_raw = get_data(state, "static", "ocean_mask");
    std::vector<std::vector<double>> ocean_g;
    bool ocean_shape_ok = is_grid(ocean_raw) && shape(ocean_raw).first == static_cast<size_t>(ny) && shape(ocean_raw).second == static_cast<size_t>(nx);
    if (ocean_shape_ok) ocean_g = numeric_grid(state, "static", "ocean_mask", ny, nx, 0.0);
    std::vector<std::vector<char>> ocean(ny, std::vector<char>(nx, 0));
    std::vector<std::vector<char>> land(ny, std::vector<char>(nx, 0));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            bool o = ocean_g.empty() ? (elev[j][i] < 0.0) : (ocean_g[j][i] > 0.5);
            ocean[j][i] = o ? 1 : 0;
            land[j][i] = o ? 0 : 1;
        }

    // terrain classes
    const JsonValue* diag_cls = get_data(state, "diagnostic", "terrain.class");
    std::vector<std::vector<int>> tcls;
    if (is_grid(diag_cls) && shape(diag_cls).first == static_cast<size_t>(ny) && shape(diag_cls).second == static_cast<size_t>(nx)) {
        tcls = numeric_grid_int(state, "diagnostic", "terrain.class", ny, nx, 1);
    } else {
        tcls = terrain_classes(elev, ny, nx);
    }

    // components helpers mask conversion
    auto to_int_mask = [&](const std::vector<std::vector<char>>& m) {
        std::vector<std::vector<int>> r(ny, std::vector<int>(nx, 0));
        for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) r[j][i]=m[j][i]?1:0;
        return r;
    };

    JsonValue nodes = JsonValue(JsonArray{});
    JsonValue polygons = JsonValue(JsonArray{});
    JsonValue corridors = JsonValue(JsonArray{});
    JsonValue edges = JsonValue(JsonArray{});
    std::vector<int> counter(6, 0);

    auto add_node = [&](int level, const std::string& parent_ref, const std::string& kind,
                        const std::string& name, const std::string& medium,
                        const std::vector<std::pair<int,int>>* cells, int priority) -> std::string {
        counter[level] += 1;
        std::string ref = _ref(kind, counter[level]);
        int cx = 0, cz = 0;
        if (cells && !cells->empty()) {
            long long sx = 0, sz = 0;
            for (auto& c : *cells) { sx += c.second; sz += c.first; }
            cx = static_cast<int>(sx / static_cast<long long>(cells->size())) * 16;
            cz = static_cast<int>(sz / static_cast<long long>(cells->size())) * 16;
        }
        JsonValue n = JsonValue(JsonObject{});
        n.set("ref", ref);
        n.set("shortRef", ref);
        n.set("parentRef", parent_ref);
        n.set("level", level);
        n.set("kind", kind);
        n.set("name", name);
        n.set("medium", medium);
        n.set("yMin", -64);
        n.set("yMax", 320);
        n.set("priority", priority);
        n.set("cityStyle", "wilderness");
        n.set("centerX", cx);
        n.set("centerZ", cz);
        nodes.as_array().push_back(n);
        return ref;
    };

    std::string world_ref = add_node(1, "", "WORLD", world_name, "LAND", nullptr, 0);

    // Level 2
    std::map<std::pair<int,int>, std::string> parents2;
    std::vector<std::string> ocean_refs;
    auto ocean_mask_int = to_int_mask(ocean);
    auto ocean_comps = components(ocean_mask_int, ny, nx);
    for (std::size_t n = 0; n < ocean_comps.size(); ++n) {
        const auto& cells = ocean_comps[n];
        std::string ref = add_node(2, world_ref, "OCEAN_BASIN", "Ocean " + std::to_string(n+1), "WATER_SURFACE", &cells, 1);
        ocean_refs.push_back(ref);
        for (auto& c : cells) parents2[c] = ref;
        // polygon
        auto ring = bbox_ring(cells);
        JsonValue poly = JsonValue(JsonObject{});
        poly.set("ref", ref);
        poly.set("name", "Ocean " + std::to_string(n+1));
        poly.set("kind", "OCEAN_BASIN");
        poly.set("medium", "WATER_SURFACE");
        poly.set("priority", 1);
        poly.set("yMin", -64);
        poly.set("yMax", 320);
        poly.set("blendThickness", 4);
        poly.set("cityStyle", "wilderness");
        poly.set("crossesSeam", false);
        // vertices array of [x,z]
        JsonValue verts = JsonValue(JsonArray{});
        for (auto& p : ring) {
            JsonValue pt = JsonValue(JsonArray{});
            pt.as_array().push_back(JsonValue(p.first));
            pt.as_array().push_back(JsonValue(p.second));
            verts.as_array().push_back(pt);
        }
        poly.set("vertices", verts);
        polygons.as_array().push_back(poly);
    }

    std::map<std::pair<int,int>, std::string> continent_of;
    auto land_mask_int = to_int_mask(land);
    auto land_comps = components(land_mask_int, ny, nx);
    for (std::size_t n = 0; n < land_comps.size(); ++n) {
        const auto& cells = land_comps[n];
        std::string ref = add_node(2, world_ref, "CONTINENT", "Continent " + std::to_string(n+1), "LAND", &cells, 2);
        for (auto& c : cells) { parents2[c] = ref; continent_of[c] = ref; }
        auto ring = bbox_ring(cells);
        JsonValue poly = JsonValue(JsonObject{});
        poly.set("ref", ref);
        poly.set("name", "Continent " + std::to_string(n+1));
        poly.set("kind", "CONTINENT");
        poly.set("medium", "LAND");
        poly.set("priority", 2);
        poly.set("yMin", -64);
        poly.set("yMax", 320);
        poly.set("blendThickness", 4);
        poly.set("cityStyle", "wilderness");
        poly.set("crossesSeam", false);
        JsonValue verts = JsonValue(JsonArray{});
        for (auto& p : ring) {
            JsonValue pt = JsonValue(JsonArray{});
            pt.as_array().push_back(JsonValue(p.first));
            pt.as_array().push_back(JsonValue(p.second));
            verts.as_array().push_back(pt);
        }
        poly.set("vertices", verts);
        polygons.as_array().push_back(poly);
    }

    // edges
    std::set<std::pair<std::string,std::string>> seen_edges;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            auto it = parents2.find({j,i});
            if (it == parents2.end()) continue;
            std::string a = it->second;
            // neighbors (0,1),(1,0)
            int dns[2][2] = {{0,1},{1,0}};
            for (int d = 0; d < 2; ++d) {
                int jj = j + dns[d][0], ii = i + dns[d][1];
                if (jj >= ny || ii >= nx) continue;
                auto it2 = parents2.find({jj,ii});
                if (it2 == parents2.end()) continue;
                std::string b = it2->second;
                if (b == a) continue;
                std::string x = a, y = b;
                if (x > y) std::swap(x,y);
                if (seen_edges.count({x,y})) continue;
                seen_edges.insert({x,y});
                JsonValue e = JsonValue(JsonObject{});
                e.set("fromRef", x);
                e.set("toRef", y);
                e.set("medium", "WATER_SURFACE");
                e.set("travelCost", 1.0);
                e.set("bidirectional", true);
                e.set("antipodalPole", false);
                e.set("label", "adjacent");
                edges.as_array().push_back(e);
            }
        }
    }

    auto parent_for = [&](const std::vector<std::pair<int,int>>& cells) -> std::string {
        std::map<std::string,int> votes;
        for (auto& c : cells) {
            auto it = parents2.find(c);
            if (it != parents2.end()) votes[it->second]++;
        }
        if (votes.empty()) return world_ref;
        // max by count then ref string
        std::string best; int bestv = -1;
        for (auto& kv : votes) {
            if (kv.second > bestv || (kv.second == bestv && kv.first < best)) {
                bestv = kv.second; best = kv.first;
            }
        }
        return best;
    };

    // Level 3: mountain ranges
    std::vector<std::vector<char>> mountain_mask(ny, std::vector<char>(nx,0));
    for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) mountain_mask[j][i] = (tcls[j][i]==3)?1:0;
    auto mm_int = to_int_mask(mountain_mask);
    // components expects int mask; reuse by converting
    std::vector<std::vector<int>> mmask(ny, std::vector<int>(nx,0));
    for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) mmask[j][i]=mountain_mask[j][i];
    auto mountain_comps = components(mmask, ny, nx);
    for (std::size_t n = 0; n < mountain_comps.size(); ++n) {
        const auto& cells = mountain_comps[n];
        std::string par = parent_for(cells);
        std::string ref = add_node(3, par, "MOUNTAIN_RANGE", "Mountains " + std::to_string(n+1), "LAND", &cells, 10);
        auto ring = bbox_ring(cells);
        JsonValue poly = JsonValue(JsonObject{});
        poly.set("ref", ref);
        poly.set("name", "Mountains " + std::to_string(n+1));
        poly.set("kind", "MOUNTAIN_RANGE");
        poly.set("medium", "LAND");
        poly.set("priority", 10);
        poly.set("yMin", 0);
        poly.set("yMax", 320);
        poly.set("blendThickness", 4);
        poly.set("cityStyle", "wilderness");
        poly.set("crossesSeam", false);
        JsonValue verts = JsonValue(JsonArray{});
        for (auto& p : ring) {
            JsonValue pt = JsonValue(JsonArray{});
            pt.as_array().push_back(JsonValue(p.first));
            pt.as_array().push_back(JsonValue(p.second));
            verts.as_array().push_back(pt);
        }
        poly.set("vertices", verts);
        polygons.as_array().push_back(poly);
    }

    // Lakes
    const JsonValue* lake_mask_g = get_data(state, "static", "lake_mask");
    if (!lake_mask_g) lake_mask_g = get_data(state, "static", "hydrosphere.lake_id");
    if (lake_mask_g && is_grid(lake_mask_g)) {
        auto sh = shape(lake_mask_g);
        if (static_cast<int>(sh.first) == ny && static_cast<int>(sh.second) == nx) {
            std::vector<std::vector<int>> lm(ny, std::vector<int>(nx,0));
            for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) {
                const JsonValue& v = lake_mask_g->as_array()[j].as_array()[i];
                lm[j][i] = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number() != 0.0 ? 1 : 0));
                // Python: bool(lake_mask_g[j][i]) -> truthy; for numbers non-zero truthy. Keep as above.
            }
            // Actually Python uses bool(value); for int 0 -> False, nonzero -> True. Good.
            auto lake_comps = components(lm, ny, nx);
            for (std::size_t n = 0; n < lake_comps.size(); ++n) {
                const auto& cells = lake_comps[n];
                std::string par = parent_for(cells);
                std::string ref = add_node(3, par, "LAKE", "Lake " + std::to_string(n+1), "WATER_SURFACE", &cells, 5);
                auto ring = bbox_ring(cells);
                JsonValue poly = JsonValue(JsonObject{});
                poly.set("ref", ref);
                poly.set("name", "Lake " + std::to_string(n+1));
                poly.set("kind", "ANOMALY_ZONE");
                poly.set("medium", "WATER_SURFACE");
                poly.set("priority", 5);
                poly.set("yMin", -64);
                poly.set("yMax", 320);
                poly.set("blendThickness", 4);
                poly.set("cityStyle", "wilderness");
                poly.set("crossesSeam", false);
                JsonValue verts = JsonValue(JsonArray{});
                for (auto& p : ring) {
                    JsonValue pt = JsonValue(JsonArray{});
                    pt.as_array().push_back(JsonValue(p.first));
                    pt.as_array().push_back(JsonValue(p.second));
                    verts.as_array().push_back(pt);
                }
                poly.set("vertices", verts);
                polygons.as_array().push_back(poly);
            }
        }
    }

    // Rivers
    const JsonValue* reaches_data = get_data(state, "diagnostic", "hydrosphere.river_reaches");
    std::vector<JsonValue> reach_list;
    if (reaches_data && reaches_data->is_array()) reach_list = reaches_data->as_array();
    if (!reach_list.empty()) {
        for (auto& r : reach_list) {
            if (!r.is_object()) continue;
            // path
            const JsonValue* pathv = r.find("path_cells_ij");
            if (!pathv) pathv = r.find("path_ij");
            std::vector<std::pair<int,int>> path;
            if (pathv && pathv->is_array()) {
                for (auto& p : pathv->as_array()) {
                    if (p.is_array() && p.as_array().size() >= 2) {
                        int a = static_cast<int>(p.as_array()[0].as_number());
                        int b = static_cast<int>(p.as_array()[1].as_number());
                        path.push_back({a,b});
                    }
                }
            }
            // pts: [[int(p[0])*16+8, int(p[1])*16+8] ...]  (Python: pts = [[int(p[0])*BLOCKS+8, int(p[1])*BLOCKS+8] ...])
            // Wait Python: pts = [[int(p[0]) * BLOCKS_PER_CELL + 8, int(p[1]) * BLOCKS_PER_CELL + 8] for p in path]
            // p is [j? i?]. Python path_cells_ij means [i,j]? Let's check: path_cells_ij = [[2,3],[3,3],...]. pts = [[p[0]*16+8, p[1]*16+8]].
            // So first index -> x, second -> z? Actually ring uses x for i, z for j. But Python pts first = p[0]*16+8. We'll follow exactly.
            std::vector<std::pair<int,int>> pts;
            for (auto& p : path) {
                pts.push_back({p.first * 16 + 8, p.second * 16 + 8});
            }
            if (pts.size() < 2) continue;
            // src_cells
            std::vector<std::pair<int,int>> src_cells;
            try {
                int sj = static_cast<int>(r.get("source_j").as_number());
                int si = static_cast<int>(r.get("source_i").as_number());
                src_cells.push_back({sj, si});
            } catch (...) {}
            // parent
            std::string par = world_ref;
            if (!src_cells.empty()) {
                // parent_for expects cells (j,i). src_cells has (source_j, source_i) = (j,i). Good.
                // compute votes
                std::map<std::string,int> votes;
                for (auto& c : src_cells) {
                    auto it = parents2.find(c);
                    if (it != parents2.end()) votes[it->second]++;
                }
                if (!votes.empty()) {
                    std::string best; int bestv=-1;
                    for (auto& kv : votes) {
                        if (kv.second > bestv || (kv.second==bestv && kv.first < best)) { bestv=kv.second; best=kv.first; }
                    }
                    par = best;
                }
            }
            counter[3] += 1;
            std::string node_ref = _ref("RIVER_CHAIN", counter[3]);
            // node
            JsonValue node = JsonValue(JsonObject{});
            node.set("ref", node_ref);
            node.set("shortRef", node_ref);
            node.set("parentRef", par);
            node.set("level", 3);
            node.set("kind", "RIVER_CHAIN");
            std::string name = r.contains("reach_id") ? r.get("reach_id").as_string() : node_ref;
            if (name.empty()) name = node_ref;
            node.set("name", name);
            node.set("medium", "WATER_SURFACE");
            node.set("yMin", -64);
            node.set("yMax", 320);
            node.set("priority", 5);
            node.set("cityStyle", "wilderness");
            node.set("centerX", pts[0].first);
            node.set("centerZ", pts[0].second);
            nodes.as_array().push_back(node);

            // halfWidth
            int hw = 1;
            if (r.contains("width_m")) {
                double w = r.get("width_m").as_number();
                hw = std::max(1, static_cast<int>(std::round(w / 2.0)));
            }
            // corridor points: pts as [x,z] pairs (already)
            JsonValue ptsArr = JsonValue(JsonArray{});
            for (auto& p : pts) {
                JsonValue pt = JsonValue(JsonArray{});
                pt.as_array().push_back(JsonValue(p.first));
                pt.as_array().push_back(JsonValue(p.second));
                ptsArr.as_array().push_back(pt);
            }
            JsonValue corr = JsonValue(JsonObject{});
            corr.set("ref", node_ref);
            corr.set("name", name);
            corr.set("kind", "RIVER");
            corr.set("medium", "WATER_SURFACE");
            corr.set("halfWidth", hw);
            corr.set("deckY", 64);
            corr.set("points", ptsArr);
            corridors.as_array().push_back(corr);

            // leaf segment level 5
            counter[5] += 1;
            std::string leaf_ref = _ref("WATER_SEGMENT", counter[5]);
            JsonValue leaf = JsonValue(JsonObject{});
            leaf.set("ref", leaf_ref);
            leaf.set("shortRef", leaf_ref);
            leaf.set("parentRef", node_ref);
            leaf.set("level", 5);
            leaf.set("kind", "WATER_SEGMENT");
            leaf.set("name", node_ref);
            leaf.set("medium", "WATER_SURFACE");
            leaf.set("yMin", -64);
            leaf.set("yMax", 320);
            leaf.set("priority", 5);
            leaf.set("cityStyle", "wilderness");
            leaf.set("centerX", pts.back().first);
            leaf.set("centerZ", pts.back().second);
            nodes.as_array().push_back(leaf);
        }
    } else {
        const JsonValue* river_g = get_data(state, "static", "hydrosphere.river_mask");
        if (river_g && is_grid(river_g)) {
            auto sh = shape(river_g);
            if (static_cast<int>(sh.first) == ny && static_cast<int>(sh.second) == nx) {
                std::vector<std::vector<int>> rm(ny, std::vector<int>(nx,0));
                for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) {
                    const JsonValue& v = river_g->as_array()[j].as_array()[i];
                    rm[j][i] = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number()!=0.0 ? 1 : 0));
                }
                auto river_comps = components(rm, ny, nx);
                for (std::size_t n = 0; n < river_comps.size(); ++n) {
                    const auto& cells = river_comps[n];
                    if (cells.size() < 2) continue;
                    std::string par = parent_for(cells);
                    std::string ref = add_node(3, par, "RIVER_CHAIN", "River " + std::to_string(n+1), "WATER_SURFACE", &cells, 5);
                    // pts sorted cells: [[i*16+8, j*16+8] for j,i in sorted(cells)]
                    std::vector<std::pair<int,int>> sorted_cells = cells;
                    std::sort(sorted_cells.begin(), sorted_cells.end());
                    JsonValue ptsArr = JsonValue(JsonArray{});
                    for (auto& c : sorted_cells) {
                        JsonValue pt = JsonValue(JsonArray{});
                        pt.as_array().push_back(JsonValue(c.second * 16 + 8));
                        pt.as_array().push_back(JsonValue(c.first * 16 + 8));
                        ptsArr.as_array().push_back(pt);
                    }
                    JsonValue corr = JsonValue(JsonObject{});
                    corr.set("ref", ref);
                    corr.set("name", "River " + std::to_string(n+1));
                    corr.set("kind", "RIVER");
                    corr.set("medium", "WATER_SURFACE");
                    corr.set("halfWidth", 1);
                    corr.set("deckY", 64);
                    corr.set("points", ptsArr);
                    corridors.as_array().push_back(corr);
                }
            }
        }
    }

    int width_blocks = nx * 16;
    int radius = 0;
    if (width_blocks) radius = static_cast<int>(std::round(width_blocks / (2.0 * 3.14159265358979323846)));

    // Build l1 object
    JsonValue l1 = JsonValue(JsonObject{});
    l1.set("schema", "planet.topology-l1/1");
    l1.set("abiVersion", 1);
    l1.set("worldId", world_id);
    l1.set("worldRef", world_ref);
    l1.set("sourceDataVersion", source_data_version);
    l1.set("seed", seed);
    l1.set("nodes", nodes);
    l1.set("edges", edges);
    l1.set("polygons", polygons);
    l1.set("corridors", corridors);
    l1.set("proxy", false);
    l1.set("source", "imported");

    JsonValue l3 = JsonValue(JsonObject{});
    l3.set("schema", "planet.projection-l3/1");
    l3.set("abiVersion", 1);
    l3.set("world", world_id);
    l3.set("projectionVersion", 1);
    l3.set("planetRadiusBlocks", radius);
    l3.set("widthChunks", nx);
    l3.set("heightChunks", ny);
    l3.set("profile", "FLAT_TORUS");
    // seams
    JsonValue seams = JsonValue(JsonArray{});
    {
        JsonValue s0 = JsonValue(JsonObject{});
        s0.set("seamId", "seam-u0");
        s0.set("kind", "Meridian");
        s0.set("axis", "U");
        s0.set("at", 0);
        s0.set("shiftU", nx);
        s0.set("shiftV", 0);
        s0.set("yaw", 0);
        s0.set("targetWorld", world_id);
        seams.as_array().push_back(s0);
        JsonValue s1 = JsonValue(JsonObject{});
        s1.set("seamId", "seam-u1");
        s1.set("kind", "Meridian");
        s1.set("axis", "U");
        s1.set("at", nx);
        s1.set("shiftU", -nx);
        s1.set("shiftV", 0);
        s1.set("yaw", 180);
        s1.set("targetWorld", world_id);
        seams.as_array().push_back(s1);
    }
    l3.set("seams", seams);
    l3.set("caps", JsonValue(JsonArray{}));

    ImportResult res{std::move(l1), std::move(l3)};
    return res;
}

inline std::vector<std::string> validate_l1(const JsonValue& l1) {
    std::vector<std::string> errors;
    std::map<std::string, const JsonValue*> by_ref;
    const JsonValue* nodes = l1.find("nodes");
    if (nodes && nodes->is_array()) {
        for (auto& n : nodes->as_array()) {
            std::string ref = n.get("ref").as_string();
            if (ref.empty() || by_ref.count(ref)) errors.push_back("duplicate/missing ref " + ref);
            by_ref[ref] = &n;
        }
    }
    // need non-const access for level; store indices instead. Rebuild map to JsonValue copies? We'll just use pointers into array (stable).
    // Actually by_ref points to elements of nodes array; fine.
    if (nodes && nodes->is_array()) {
        for (auto& n : nodes->as_array()) {
            std::string ref = n.get("ref").as_string();
            std::string par = n.get("parentRef").as_string();
            if (!par.empty()) {
                auto it = by_ref.find(par);
                if (it == by_ref.end()) errors.push_back("missing parent " + par + " for " + ref);
                else {
                    int pl = it->second->get("level").as_number();
                    int nl = n.get("level").as_number();
                    if (!(pl < nl)) errors.push_back("level does not rise " + par + " -> " + ref);
                }
            }
            int lvl = static_cast<int>(n.get("level").as_number());
            // LEVEL_NAMES 1..5
            if (lvl < 1 || lvl > 5) errors.push_back("bad level " + std::to_string(lvl) + " for " + ref);
        }
    }
    const JsonValue* edges = l1.find("edges");
    if (edges && edges->is_array()) {
        for (auto& e : edges->as_array()) {
            for (const char* k : {"fromRef","toRef"}) {
                std::string r = e.get(k).as_string();
                if (by_ref.find(r) == by_ref.end()) errors.push_back(std::string("edge missing node ") + r);
            }
        }
    }
    // cycle check
    for (auto& kv : by_ref) {
        std::set<std::string> seen;
        std::string cur = kv.first;
        while (!cur.empty() && by_ref.count(cur)) {
            if (seen.count(cur)) { errors.push_back("CONTAINS cycle at " + cur); break; }
            seen.insert(cur);
            // find node
            std::string par;
            for (auto& n : nodes->as_array()) if (n.get("ref").as_string() == cur) { par = n.get("parentRef").as_string(); break; }
            cur = par;
        }
    }
    return errors;
}

// ---------- build_chunk_plan ----------

struct ChunkPlanCache {
    std::map<std::string, JsonValue> store;
    int hits = 0;
    int misses = 0;
    static std::string key(const std::string& world_id, int cx, int cz, int sdv, int pv, int epoch, int dw) {
        std::string raw = world_id + "|" + std::to_string(cx) + "|" + std::to_string(cz) + "|" +
                          std::to_string(sdv) + "|" + std::to_string(pv) + "|" +
                          std::to_string(epoch) + "|" + std::to_string(dw);
        // sha256? Python uses hashlib.sha256. For cache key identity only; use raw string is fine for correctness.
        return raw;
    }
    const JsonValue* get(const std::string& k) {
        auto it = store.find(k);
        if (it == store.end()) { misses++; return nullptr; }
        hits++;
        return &it->second;
    }
    void put(const std::string& k, const JsonValue& v) { store[k] = v; }
    void invalidate_world(const std::string& /*world_id*/) { store.clear(); }
};

inline std::optional<JsonValue> build_chunk_plan(const JsonValue& state, const JsonValue& l1,
                                                const std::string& world_id, int cx, int cz,
                                                int source_data_version = 1, int projection_version = 1,
                                                int epoch = 0, int delta_watermark = 0,
                                                ChunkPlanCache* cache = nullptr, int abi_version = 1) {
    const JsonValue* elev_g = get_data(state, "static", "elevation_m");
    if (!is_grid(elev_g)) throw std::runtime_error("state has no static.elevation_m grid");
    auto sh = cell_grid_shape(state, elev_g);
    int ny = sh.first, nx = sh.second;
    if (ny == 0 || nx == 0) {
        auto s = shape(elev_g);
        ny = static_cast<int>(s.first); nx = static_cast<int>(s.second);
    }
    if (!(cx >= 0 && cx < nx && cz >= 0 && cz < ny)) return std::nullopt;

    std::string key;
    if (cache) {
        key = ChunkPlanCache::key(world_id, cx, cz, source_data_version, projection_version, epoch, delta_watermark);
        const JsonValue* hit = cache->get(key);
        if (hit) return *hit;
    }

    auto elev = elev_cell_grid(state, ny, nx);
    if (elev.empty()) throw std::runtime_error("state has no static.elevation_m grid");

    // terrain classes
    const JsonValue* diag_cls = get_data(state, "diagnostic", "terrain.class");
    std::vector<std::vector<int>> tcls;
    if (is_grid(diag_cls) && (int)shape(diag_cls).first == ny && (int)shape(diag_cls).second == nx) {
        tcls = numeric_grid_int(state, "diagnostic", "terrain.class", ny, nx, 1);
    } else {
        tcls = terrain_classes(elev, ny, nx);
    }

    // temp
    const JsonValue* raw_temp = get_data(state, "initial", "atmosphere.surface_temp_c");
    (void)0;
    std::vector<std::vector<double>> temp_g;
    bool has_temp = is_grid(raw_temp) && (int)shape(raw_temp).first == ny && (int)shape(raw_temp).second == nx;
    if (has_temp) temp_g = numeric_grid(state, "initial", "atmosphere.surface_temp_c", ny, nx, 15.0);

    const JsonValue* raw_ocean = get_data(state, "static", "ocean_mask");
    bool has_ocean = is_grid(raw_ocean) && (int)shape(raw_ocean).first == ny && (int)shape(raw_ocean).second == nx;

    const JsonValue* raw_river = get_data(state, "static", "hydrosphere.river_mask");
    bool has_river = is_grid(raw_river) && (int)shape(raw_river).first == ny && (int)shape(raw_river).second == nx;

    auto koppen_g = numeric_grid_int(state, "diagnostic", "climate.koppen", ny, nx, -1);
    auto biome_g = numeric_grid_int(state, "diagnostic", "climate.biome_id", ny, nx, -1);

    const JsonValue* raw_ice = get_data(state, "initial", "cryosphere.sea_ice_fraction");
    bool has_ice = is_grid(raw_ice) && (int)shape(raw_ice).first == ny && (int)shape(raw_ice).second == nx;
    std::vector<std::vector<double>> ice_g;
    if (has_ice) ice_g = numeric_grid(state, "initial", "cryosphere.sea_ice_fraction", ny, nx, 0.0);

    const JsonValue* raw_bridge = get_data(state, "initial", "cryosphere.ice_bridge_mask");
    bool has_bridge = is_grid(raw_bridge) && (int)shape(raw_bridge).first == ny && (int)shape(raw_bridge).second == nx;

    const JsonValue* raw_flow = get_data(state, "initial", "cryosphere.flow_mask");
    bool has_flow = is_grid(raw_flow) && (int)shape(raw_flow).first == ny && (int)shape(raw_flow).second == nx;

    const JsonValue* meta = state.find("meta");
    const JsonValue* orbit_meta = nullptr;
    if (meta && meta->is_object()) {
        const JsonValue* o = meta->find("orbit");
        if (o) orbit_meta = o;
    }

    // river cells set: (cx? python uses (int(p[1]), int(p[0]))? Wait python: river_cells.add((int(p[1]), int(p[0]))) and checks (cz, cx) in river_cells.
    // build_chunk_plan checks `if ((cz, cx) in river_cells or ...)`. So stores (cz_cell, cx_cell) = (p[1], p[0])? Actually p from path_cells_ij = [i,j]? Let's follow Python exactly: river_cells.add((int(p[1]), int(p[0]))). Then later `if ((cz, cx) in river_cells...)` where cz,cx are chunk coords (cell indices). So yes.
    std::set<std::pair<int,int>> river_cells;
    const JsonValue* reaches_arr = nullptr;
    if (get_data(state,"diagnostic","hydrosphere.river_reaches")) reaches_arr = get_data(state,"diagnostic","hydrosphere.river_reaches");
    if (reaches_arr && reaches_arr->is_array()) {
        for (auto& r : reaches_arr->as_array()) {
            if (!r.is_object()) continue;
            const JsonValue* pv = r.find("path_cells_ij");
            if (!pv) pv = r.find("path_ij");
            if (pv && pv->is_array()) {
                for (auto& p : pv->as_array()) {
                    if (p.is_array() && p.as_array().size() >= 2) {
                        int a = static_cast<int>(p.as_array()[0].as_number());
                        int b = static_cast<int>(p.as_array()[1].as_number());
                        river_cells.insert({b, a}); // (p[1], p[0])
                    }
                }
            }
        }
    }

    std::vector<std::vector<double>> elev_blocks, temp_blocks, ice_blocks;
    std::vector<std::vector<int>> ocean_blocks, river_blocks, surface_blocks, bridge_blocks, flow_blocks;

    for (int bz = 0; bz < 16; ++bz) {
        double gz = cz + (bz + 0.5) / 16.0 - 0.5;
        std::vector<double> row_e, row_t, row_i;
        std::vector<int> row_o, row_r, row_s, row_b, row_f;
        for (int bx = 0; bx < 16; ++bx) {
            double gx = cx + (bx + 0.5) / 16.0 - 0.5;
            double height_raw = sample_continuous(elev, tcls, gz, gx);
            double height = std::round(height_raw * 10000.0) / 10000.0;
            double temp = 0; bool has_temp_val = has_temp;
            if (has_temp) {
                double t = sample_continuous(temp_g, tcls, gz, gx);
                temp = std::round(t * 10000.0) / 10000.0;
            }
            // ocean
            int ocean = 0;
            if (has_ocean) {
                // sample nearest from raw ocean grid (int)
                int nyg = ny, nxg = nx;
                int jj = std::max(0, std::min(nyg-1, static_cast<int>(std::round(gz))));
                int ii = std::max(0, std::min(nxg-1, static_cast<int>(std::round(gx))));
                // raw_ocean grid values
                const JsonValue& v = raw_ocean->as_array()[jj].as_array()[ii];
                int ov = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number()!=0.0 ? 1 : 0));
                ocean = ov ? 1 : 0;
            } else {
                ocean = (height < 0) ? 1 : 0;
            }
            // river
            int is_river = 0;
            if (river_cells.count({cz, cx})) is_river = 1;
            else if (has_river) {
                int jj = std::max(0, std::min(ny-1, static_cast<int>(std::round(gz))));
                int ii = std::max(0, std::min(nx-1, static_cast<int>(std::round(gx))));
                const JsonValue& v = raw_river->as_array()[jj].as_array()[ii];
                int rv = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number()!=0.0 ? 1 : 0));
                if (rv) is_river = 1;
            }
            // ice
            double ice_frac = 0;
            if (has_ice) {
                double ic = sample_continuous(ice_g, tcls, gz, gx);
                ice_frac = std::round(ic * 10000.0) / 10000.0;
            }
            // bridge
            int is_bridge = 0;
            if (has_bridge) {
                int jj = std::max(0, std::min(ny-1, static_cast<int>(std::round(gz))));
                int ii = std::max(0, std::min(nx-1, static_cast<int>(std::round(gx))));
                const JsonValue& v = raw_bridge->as_array()[jj].as_array()[ii];
                is_bridge = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number()!=0.0 ? 1 : 0));
            }
            // flow
            int is_flow = 0;
            if (has_flow) {
                int jj = std::max(0, std::min(ny-1, static_cast<int>(std::round(gz))));
                int ii = std::max(0, std::min(nx-1, static_cast<int>(std::round(gx))));
                const JsonValue& v = raw_flow->as_array()[jj].as_array()[ii];
                is_flow = (v.is_bool() ? (v.as_bool()?1:0) : (v.is_number() && v.as_number()!=0.0 ? 1 : 0));
            }
            // surface_class
            int koppen = (cz < ny && cx < nx) ? koppen_g[cz][cx] : -1;
            int group = (koppen && koppen > 0) ? (koppen >> 5) : 0;
            int sc;
            if (ocean || is_river || height <= 63) sc = 1;
            else if (group == 5) sc = 4;
            else if (group == 2) sc = 1;
            else if (has_temp_val && temp < -5.0) sc = 4;
            else if (height > 140) sc = 3;
            else sc = 2;

            row_i.push_back(ice_frac);
            row_b.push_back(is_bridge);
            row_f.push_back(is_flow);
            row_e.push_back(height);
            row_t.push_back(temp);
            row_o.push_back(ocean);
            row_r.push_back(is_river);
            row_s.push_back(sc);
        }
        elev_blocks.push_back(row_e);
        // temp_blocks: if no temp, None for whole plan. Python: temp_blocks if temp_g else None. We'll handle by has_temp flag later.
        temp_blocks.push_back(row_t);
        ocean_blocks.push_back(row_o);
        river_blocks.push_back(row_r);
        surface_blocks.push_back(row_s);
        ice_blocks.push_back(row_i);
        bridge_blocks.push_back(row_b);
        flow_blocks.push_back(row_f);
    }

    int x0 = cx * 16, z0 = cz * 16;
    int x1 = x0 + 16, z1 = z0 + 16;

    // districts from l1 polygons
    JsonValue districts = JsonValue(JsonArray{});
    const JsonValue* polys = l1.find("polygons");
    if (polys && polys->is_array()) {
        for (auto& poly : polys->as_array()) {
            const JsonValue* verts = poly.find("vertices");
            if (!verts || !verts->is_array() || verts->as_array().empty()) continue;
            int px0=verts->as_array()[0].as_array()[0].as_number(), pz0=verts->as_array()[0].as_array()[1].as_number();
            int px1=px0, pz1=pz0;
            for (auto& pt : verts->as_array()) {
                int x = static_cast<int>(pt.as_array()[0].as_number());
                int z = static_cast<int>(pt.as_array()[1].as_number());
                px0 = std::min(px0,x); px1 = std::max(px1,x);
                pz0 = std::min(pz0,z); pz1 = std::max(pz1,z);
            }
            if (px1 >= x0 && px0 < x1 && pz1 >= z0 && pz0 < z1) {
                JsonValue d = JsonValue(JsonObject{});
                d.set("ref", poly.get("ref").as_string());
                d.set("kind", poly.get("kind").as_string());
                d.set("name", poly.get("name").as_string());
                d.set("priority", static_cast<int>(poly.get("priority").as_number()));
                d.set("yMin", static_cast<int>(poly.get("yMin").as_number()));
                d.set("yMax", static_cast<int>(poly.get("yMax").as_number()));
                districts.as_array().push_back(d);
            }
        }
    }
    std::sort(districts.as_array().begin(), districts.as_array().end(), [](const JsonValue& a, const JsonValue& b) {
        int pa = static_cast<int>(a.get("priority").as_number());
        int pb = static_cast<int>(b.get("priority").as_number());
        if (pa != pb) return pa > pb;
        return a.get("ref").as_string() < b.get("ref").as_string();
    });

    // corridors
    JsonValue corridors = JsonValue(JsonArray{});
    const JsonValue* cors = l1.find("corridors");
    if (cors && cors->is_array()) {
        for (auto& cor : cors->as_array()) {
            const JsonValue* pts = cor.find("points");
            if (!pts || !pts->is_array() || pts->as_array().empty()) continue;
            int hw = static_cast<int>(cor.get("halfWidth").as_number());
            bool hit = false;
            for (auto& pt : pts->as_array()) {
                int px = static_cast<int>(pt.as_array()[0].as_number());
                int pz = static_cast<int>(pt.as_array()[1].as_number());
                if (x0 - hw <= px && px < x1 + hw && z0 - hw <= pz && pz < z1 + hw) { hit = true; break; }
            }
            if (hit) {
                JsonValue c = JsonValue(JsonObject{});
                c.set("ref", cor.get("ref").as_string());
                c.set("kind", cor.get("kind").as_string());
                c.set("medium", cor.get("medium").as_string());
                c.set("halfWidth", hw);
                c.set("deckY", static_cast<int>(cor.get("deckY").as_number()));
                corridors.as_array().push_back(c);
            }
        }
    }
    std::sort(corridors.as_array().begin(), corridors.as_array().end(), [](const JsonValue& a, const JsonValue& b) {
        return a.get("ref").as_string() < b.get("ref").as_string();
    });

    // koppen/biome 16x16 constant
    JsonValue koppen_arr = JsonValue(JsonArray{});
    JsonValue biome_arr = JsonValue(JsonArray{});
    for (int r = 0; r < 16; ++r) {
        JsonValue kr = JsonValue(JsonArray{});
        JsonValue br = JsonValue(JsonArray{});
        for (int c = 0; c < 16; ++c) {
            kr.as_array().push_back(JsonValue(koppen_g[cz][cx]));
            br.as_array().push_back(JsonValue(biome_g[cz][cx]));
        }
        koppen_arr.as_array().push_back(kr);
        biome_arr.as_array().push_back(br);
    }

    // sea_ice_fraction etc null handling
    JsonValue temp_field = has_temp ? JsonValue(JsonArray{}) : JsonValue(nullptr);
    if (has_temp) {
        for (auto& row : temp_blocks) {
            JsonValue r = JsonValue(JsonArray{});
            for (double v : row) r.as_array().push_back(JsonValue(v));
            temp_field.as_array().push_back(r);
        }
    }
    JsonValue ice_field = has_ice ? JsonValue(JsonArray{}) : JsonValue(nullptr);
    if (has_ice) {
        for (auto& row : ice_blocks) {
            JsonValue r = JsonValue(JsonArray{});
            for (double v : row) r.as_array().push_back(JsonValue(v));
            ice_field.as_array().push_back(r);
        }
    }
    JsonValue bridge_field = has_bridge ? JsonValue(JsonArray{}) : JsonValue(nullptr);
    if (has_bridge) {
        for (auto& row : bridge_blocks) {
            JsonValue r = JsonValue(JsonArray{});
            for (int v : row) r.as_array().push_back(JsonValue(v));
            bridge_field.as_array().push_back(r);
        }
    }
    JsonValue flow_field = has_flow ? JsonValue(JsonArray{}) : JsonValue(nullptr);
    if (has_flow) {
        for (auto& row : flow_blocks) {
            JsonValue r = JsonValue(JsonArray{});
            for (int v : row) r.as_array().push_back(JsonValue(v));
            flow_field.as_array().push_back(r);
        }
    }

    // elevation/ocean/river/surface to Json
    auto to_json_int2 = [&](const std::vector<std::vector<int>>& g) {
        JsonValue out = JsonValue(JsonArray{});
        for (auto& row : g) {
            JsonValue r = JsonValue(JsonArray{});
            for (int v : row) r.as_array().push_back(JsonValue(v));
            out.as_array().push_back(r);
        }
        return out;
    };
    auto to_json_double2 = [&](const std::vector<std::vector<double>>& g) {
        JsonValue out = JsonValue(JsonArray{});
        for (auto& row : g) {
            JsonValue r = JsonValue(JsonArray{});
            for (double v : row) r.as_array().push_back(JsonValue(v));
            out.as_array().push_back(r);
        }
        return out;
    };

    JsonValue fields = JsonValue(JsonObject{});
    fields.set("elevation_m", to_json_double2(elev_blocks));
    fields.set("surface_temp_c", temp_field);
    fields.set("ocean_mask", to_json_int2(ocean_blocks));
    fields.set("river_mask", to_json_int2(river_blocks));
    fields.set("surface_class", to_json_int2(surface_blocks));
    fields.set("koppen", koppen_arr);
    fields.set("biome_id", biome_arr);
    fields.set("sea_ice_fraction", ice_field);
    fields.set("ice_bridge_mask", bridge_field);
    fields.set("flow_mask", flow_field);
    fields.set("sampling", "mixed-feature-aware");

    JsonValue plan = JsonValue(JsonObject{});
    plan.set("schema", "planet.map-plan-l2/1");
    plan.set("abiVersion", abi_version);
    plan.set("worldId", world_id);
    // worldRef from l1
    plan.set("worldRef", l1.get("worldRef").as_string());
    plan.set("cx", cx);
    plan.set("cz", cz);
    plan.set("foldedCx", cx);
    plan.set("topologyProfile", "CYLINDER_ANTIPODAL_1B");
    plan.set("baseSurfaceY", 68);
    plan.set("cityStyle", "wilderness");
    plan.set("sourceDataVersion", source_data_version);
    plan.set("projectionVersion", projection_version);
    plan.set("epoch", epoch);
    plan.set("deltaWatermark", delta_watermark);
    if (orbit_meta) plan.set("orbit", *orbit_meta);
    else plan.set("orbit", JsonValue(nullptr));
    plan.set("fields", fields);
    plan.set("districts", districts);
    plan.set("corridors", corridors);
    plan.set("excessMarkers", JsonValue(JsonArray{}));
    plan.set("networkAnchors", JsonValue(JsonArray{}));

    if (cache) cache->put(key, plan);
    return plan;
}

} // namespace worldsim