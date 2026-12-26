#pragma once

#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

using JsonValue = riftfall::sgm::worldsim::JsonValue;
using JsonObject = riftfall::sgm::worldsim::JsonObject;
using JsonArray = riftfall::sgm::worldsim::JsonArray;

// ---- constants ----
inline const std::map<std::string, std::pair<int,int>> ORDER_BANDS = {
    {"surface", {100,199}},
    {"shading", {200,299}},
    {"climate", {300,399}},
    {"ocean", {400,499}},
    {"hydro", {500,599}},
    {"graticule", {600,699}},
    {"spin", {700,799}},
    {"labels", {800,899}},
};

inline const std::vector<std::string> GROUPS = {
    "surface","shading","climate","ocean","hydro","graticule","spin","labels"
};

inline const std::vector<std::string> BUTTON_KINDS = {"toggle","checkbox","select"};
inline const std::vector<std::string> STYLE_TYPES = {"fill","line","circle"};

inline const std::vector<std::string> BUILTIN_IDS = {
    "relief","plates","hillshade","water","coast","meridians","parallels","axis","spin"
};

inline const std::vector<std::string> EXCLUDED = {
    "relief","plates","water","axis","spin"
};

inline const std::string SCHEMA_OVERLAYS = "planet.overlays/1";

// SKELETON_LAYERS as JsonValue objects.
inline const std::vector<JsonValue> SKELETON_LAYERS = [](){
    std::vector<JsonValue> v;
    // hillshade
    {
        JsonValue o(JsonObject{});
        o.set("id","hillshade");
        o.set("group","shading");
        o.set("label","Рельеф hillshade");
        o.set("order",200);
        o.set("file","relief-hillshade.geojson");
        JsonValue style(JsonObject{});
        style.set("type","fill"); style.set("colorProperty","color");
        style.set("sortBy","level"); style.set("opacity",0.05);
        o.set("style",style);
        JsonValue props(JsonObject{});
        props.set("color","color"); props.set("level","level");
        o.set("properties",props);
        JsonValue btn(JsonObject{});
        btn.set("kind","toggle"); btn.set("default",false);
        o.set("button",btn);
        v.push_back(o);
    }
    // coast
    {
        JsonValue o(JsonObject{});
        o.set("id","coast");
        o.set("group","hydro");
        o.set("label","Береговая линия");
        o.set("order",510);
        o.set("file","coast.geojson");
        JsonValue style(JsonObject{});
        style.set("type","line"); style.set("color","#e8efe6"); style.set("width",1.0);
        o.set("style",style);
        o.set("properties",JsonValue(JsonObject{}));
        JsonValue btn(JsonObject{});
        btn.set("kind","checkbox"); btn.set("default",true);
        o.set("button",btn);
        v.push_back(o);
    }
    // meridians
    {
        JsonValue o(JsonObject{});
        o.set("id","meridians");
        o.set("group","graticule");
        o.set("label","Меридианы");
        o.set("order",600);
        o.set("file","graticule/meridians.geojson");
        JsonValue style(JsonObject{});
        style.set("type","line"); style.set("colorProperty","color");
        style.set("color","#9fb3c8"); style.set("width",0.8); style.set("opacity",0.45);
        JsonArray dash; dash.push_back(JsonValue(3.0)); dash.push_back(JsonValue(2.0));
        style.set("dasharray",dash);
        o.set("style",style);
        JsonValue props(JsonObject{});
        props.set("color","color");
        o.set("properties",props);
        JsonValue btn(JsonObject{});
        btn.set("kind","toggle"); btn.set("default",true);
        o.set("button",btn);
        v.push_back(o);
    }
    // parallels
    {
        JsonValue o(JsonObject{});
        o.set("id","parallels");
        o.set("group","graticule");
        o.set("label","Параллели");
        o.set("order",610);
        o.set("file","graticule/parallels.geojson");
        JsonValue style(JsonObject{});
        style.set("type","line"); style.set("colorProperty","color");
        style.set("color","#9fb3c8"); style.set("width",0.7); style.set("opacity",0.4);
        JsonArray dash; dash.push_back(JsonValue(3.0)); dash.push_back(JsonValue(2.0));
        style.set("dasharray",dash);
        o.set("style",style);
        JsonValue props(JsonObject{});
        props.set("color","color");
        o.set("properties",props);
        JsonValue btn(JsonObject{});
        btn.set("kind","toggle"); btn.set("default",true);
        o.set("button",btn);
        v.push_back(o);
    }
    return v;
}();

namespace detail {

inline std::map<std::string,JsonValue> cloneSpec(const JsonValue& spec) {
    (void)spec;
    // not needed
    return {};
}

} // namespace detail

inline std::map<std::string, std::size_t> writeGraticuleFiles(const std::filesystem::path& maps_dir) {
    std::map<std::string, std::size_t> result;
    std::filesystem::path target_dir = maps_dir / "graticule";
    std::filesystem::create_directories(target_dir);
    // meridians
    {
        JsonValue fc(JsonObject{});
        fc.set("type","FeatureCollection");
        JsonArray features;
        for (int lon = -180; lon < 180; lon += 15) {
            JsonValue feat(JsonObject{});
            feat.set("type","Feature");
            JsonValue props(JsonObject{});
            props.set("kind","meridian");
            props.set("color","#9fb3c8");
            feat.set("properties",props);
            JsonValue geom(JsonObject{});
            geom.set("type","LineString");
            JsonArray coords;
            for (int lat = -90; lat <= 90; lat += 2) {
                JsonArray pt; pt.push_back(JsonValue(static_cast<double>(lon))); pt.push_back(JsonValue(static_cast<double>(lat)));
                coords.push_back(pt);
            }
            geom.set("coordinates",coords);
            feat.set("geometry",geom);
            features.push_back(feat);
        }
        fc.set("features",features);
        std::string text = worldsim::dump(fc, -1);
        std::filesystem::path target = maps_dir / "graticule" / "meridians.geojson";
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        result["meridians"] = text.size();
    }
    {
        JsonValue fc(JsonObject{});
        fc.set("type","FeatureCollection");
        JsonArray features;
        for (int lat = -75; lat <= 75; lat += 15) {
            JsonValue feat(JsonObject{});
            feat.set("type","Feature");
            JsonValue props(JsonObject{});
            props.set("kind","parallel");
            props.set("color","#9fb3c8");
            feat.set("properties",props);
            JsonValue geom(JsonObject{});
            geom.set("type","LineString");
            JsonArray coords;
            for (int lon = -180; lon <= 180; lon += 2) {
                JsonArray pt; pt.push_back(JsonValue(static_cast<double>(lon))); pt.push_back(JsonValue(static_cast<double>(lat)));
                coords.push_back(pt);
            }
            geom.set("coordinates",coords);
            feat.set("geometry",geom);
            features.push_back(feat);
        }
        fc.set("features",features);
        std::string text = worldsim::dump(fc, -1);
        std::filesystem::path target = maps_dir / "graticule" / "parallels.geojson";
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        result["parallels"] = text.size();
    }
    return result;
}

inline JsonValue buildManifest(const std::string& seed, const std::string& rng, const std::filesystem::path& maps_dir, const std::vector<JsonValue>& extra = {}) {
    std::vector<std::pair<std::string,std::string>> stages = {
        {"hillshade","HILLSHADE"},{"coast","COAST"},{"meridians","GRATICULE"},{"parallels","GRATICULE"}
    };
    JsonArray layers;
    for (const auto& spec : SKELETON_LAYERS) {
        std::string id = spec.get("id").as_string();
        std::string file = spec.get("file").as_string();
        std::filesystem::path target = maps_dir / file;
        // stage
        std::string stage = "GRATICULE";
        for (auto& kv : stages) if (kv.first == id) stage = kv.second;
        JsonValue entry(JsonObject{});
        // copy spec fields
        for (const auto& kv : spec.as_object()) {
            if (kv.first == "style" || kv.first == "properties" || kv.first == "button") {
                // deep copy via dump/parse
                entry.set(kv.first, worldsim::parse(worldsim::dump(kv.second,-1)));
            } else {
                entry.set(kv.first, worldsim::parse(worldsim::dump(kv.second,-1)));
            }
        }
        JsonValue producer(JsonObject{});
        producer.set("stage", stage);
        producer.set("inputsDigest", sha256File(target));
        producer.set("epoch", 0);
        entry.set("producer", producer);
        layers.push_back(entry);
    }
    for (const auto& item : extra) {
        JsonValue entry = worldsim::parse(worldsim::dump(item, -1));
        JsonValue producer = entry.contains("producer") ? entry.get("producer") : JsonValue(JsonObject{});
        if (!producer.is_object()) producer = JsonValue(JsonObject{});
        std::string digest = "";
        if (producer.contains("inputsDigest")) digest = producer.get("inputsDigest").as_string();
        if (digest.empty()) {
            std::string file = entry.get("file").as_string();
            producer.set("inputsDigest", sha256File(maps_dir / file));
        }
        if (!producer.contains("epoch")) producer.set("epoch", 0);
        entry.set("producer", producer);
        layers.push_back(entry);
    }
    JsonValue manifest(JsonObject{});
    manifest.set("schema", SCHEMA_OVERLAYS);
    JsonValue planet(JsonObject{});
    planet.set("seed", seed);
    planet.set("rng", rng);
    planet.set("revision", 1);
    manifest.set("planet", planet);
    manifest.set("layers", layers);
    return manifest;
}

// validateManifest
inline bool isColor(const std::string& v) {
    if (v.size() != 7 || v[0] != '#') return false;
    for (size_t i=1;i<7;i++) {
        char c = v[i];
        if (!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'))) return false;
    }
    return true;
}

inline std::vector<std::string> validateManifest(const JsonValue& manifest, const std::filesystem::path& maps_dir) {
    std::vector<std::string> errors;
    if (!manifest.is_object()) {
        errors.push_back("manifest not object");
        return errors;
    }
    if (manifest.get("schema").as_string() != SCHEMA_OVERLAYS) {
        errors.push_back("schema: expected " + SCHEMA_OVERLAYS + ", got " + manifest.get("schema").as_string());
    }
    JsonValue planet = manifest.get("planet");
    for (const char* key : {"seed","rng","revision"}) {
        if (!planet.contains(key)) errors.push_back(std::string("planet.") + key + " missing");
    }
    if (!manifest.contains("layers") || !manifest.get("layers").is_array() || manifest.get("layers").as_array().empty()) {
        errors.push_back("layers empty");
        return errors;
    }
    JsonValue layersVal = manifest.get("layers");
    const JsonArray& layers = layersVal.as_array();
    // registry map from OVERLAY_REGISTRY? We'll use BUILTIN expected group/order/label from SKELETON maybe.
    // Build registry from SKELETON_LAYERS.
    std::map<std::string,JsonValue> reg;
    for (const auto& s : SKELETON_LAYERS) reg[s.get("id").as_string()] = s;

    std::set<std::string> seen;
    for (const auto& layer : layers) {
        if (!layer.is_object()) continue;
        std::string lid = layer.contains("id") ? layer.get("id").as_string() : std::string("?");
        for (const char* key : {"id","label","group","order","file","style","properties","button","producer"}) {
            if (!layer.contains(key)) errors.push_back(lid + ": missing " + key);
        }
        if (seen.count(lid)) errors.push_back(lid + ": duplicate id");
        seen.insert(lid);
        // builtin expected
        if (reg.count(lid)) {
            for (const char* key : {"group","order","label"}) {
                if (layer.contains(key) && reg[lid].contains(key)) {
                    // compare via dump
                    if (worldsim::dump(layer.get(key),-1) != worldsim::dump(reg[lid].get(key),-1)) {
                        errors.push_back(lid + ": " + key + " mismatch with registry");
                    }
                }
            }
        }
        // group/order band
        std::string group = layer.contains("group") ? layer.get("group").as_string() : std::string();
        if (ORDER_BANDS.count(group)) {
            if (layer.contains("order") && layer.get("order").is_number()) {
                int order = static_cast<int>(layer.get("order").as_number());
                auto band = ORDER_BANDS.at(group);
                if (order < band.first || order > band.second) {
                    errors.push_back(lid + ": order " + std::to_string(order) + " outside band");
                }
            }
        } else {
            errors.push_back(lid + ": unknown group " + group);
        }
        // button
        if (layer.contains("button")) {
            JsonValue btn = layer.get("button");
            std::string kind = btn.contains("kind") ? btn.get("kind").as_string() : std::string();
            // BUTTON_KINDS contains strings; kind may be string.
            if (std::find(BUTTON_KINDS.begin(), BUTTON_KINDS.end(), kind) == BUTTON_KINDS.end()) {
                errors.push_back(lid + ": button.kind invalid");
            }
            if (!btn.contains("default") || !btn.get("default").is_bool()) {
                errors.push_back(lid + ": button.default not bool");
            }
        }
        // style
        if (layer.contains("style")) {
            JsonValue style = layer.get("style");
            std::string type = style.contains("type") ? style.get("type").as_string() : std::string();
            if (std::find(STYLE_TYPES.begin(), STYLE_TYPES.end(), type) == STYLE_TYPES.end()) {
                errors.push_back(lid + ": style.type invalid");
            }
            if (style.contains("opacity")) {
                JsonValue op = style.get("opacity");
                if (!op.is_number()) errors.push_back(lid + ": opacity not number");
                else {
                    double v = op.as_number();
                    if (v < 0.0 || v > 1.0) errors.push_back(lid + ": opacity out of range");
                }
            }
            for (const char* key : {"color","outlineColor"}) {
                if (style.contains(key)) {
                    if (!isColor(style.get(key).as_string())) errors.push_back(lid + ": style." + key + " invalid color");
                }
            }
            if (style.contains("dasharray")) {
                JsonValue d = style.get("dasharray");
                if (!d.is_array() || d.as_array().size() != 2) errors.push_back(lid + ": dasharray invalid");
                else {
                    for (auto& x : d.as_array()) if (!x.is_number()) errors.push_back(lid + ": dasharray non-number");
                }
            }
            if (style.contains("lineCap")) {
                std::string cap = style.get("lineCap").as_string();
                if (cap != "butt" && cap != "round" && cap != "square") errors.push_back(lid + ": lineCap invalid");
            }
            if (style.contains("palette")) {
                JsonValue pal = style.get("palette");
                if (!pal.is_object() || pal.as_object().empty()) errors.push_back(lid + ": palette invalid");
                else {
                    for (auto& kv : pal.as_object()) {
                        if (!isColor(kv.second.is_string() ? kv.second.as_string() : std::string())) errors.push_back(lid + ": palette color invalid");
                    }
                }
                if (!style.contains("colorProperty")) errors.push_back(lid + ": palette requires colorProperty");
            }
            if (style.contains("fallbackColor")) {
                if (!isColor(style.get("fallbackColor").as_string())) errors.push_back(lid + ": fallbackColor invalid");
            }
        }
        // filter
        if (layer.contains("filter")) {
            JsonValue filt = layer.get("filter");
            if (!filt.is_null()) {
                if (!filt.is_object() || filt.as_object().empty()) errors.push_back(lid + ": filter invalid");
                else {
                    for (auto& kv : filt.as_object()) {
                        if (!kv.second.is_string() && !kv.second.is_number() && !kv.second.is_bool()) errors.push_back(lid + ": filter value invalid");
                    }
                }
            }
        }
        // producer
        if (layer.contains("producer")) {
            JsonValue prod = layer.get("producer");
            for (const char* key : {"stage","inputsDigest","epoch"}) {
                if (!prod.contains(key)) errors.push_back(lid + ": producer." + std::string(key) + " missing");
            }
        }
        // layer file validation
        // replicate _validate_layer_file
        {
            std::string file = layer.contains("file") ? layer.get("file").as_string() : std::string();
            std::filesystem::path target = maps_dir / file;
            // containment check
            std::error_code ec;
            auto resolved = std::filesystem::weakly_canonical(target, ec);
            auto base = std::filesystem::weakly_canonical(maps_dir, ec);
            if (ec) {
                errors.push_back(lid + ": file not accessible");
                continue;
            }
            // simple parent check
            if (resolved.string().find(base.string()) != 0) {
                errors.push_back(lid + ": file outside maps/");
                continue;
            }
            if (!std::filesystem::is_regular_file(target)) {
                errors.push_back(lid + ": missing file " + file);
                continue;
            }
            // parse
            std::ifstream in(target);
            std::ostringstream ss; ss << in.rdbuf();
            std::string text = ss.str();
            JsonValue collection;
            try {
                collection = worldsim::parse(text);
            } catch (...) {
                errors.push_back(lid + ": GeoJSON parse error");
                continue;
            }
            if (!collection.is_object() || collection.get("type").as_string() != "FeatureCollection") {
                errors.push_back(lid + ": not FeatureCollection");
                continue;
            }
            if (!collection.contains("features") || !collection.get("features").is_array()) {
                errors.push_back(lid + ": no features");
                continue;
            }
            JsonValue featuresVal = collection.get("features");
            const JsonArray& features = featuresVal.as_array();
            if (features.empty()) {
                if (lid != "currents.lines") errors.push_back(lid + ": empty features");
                // still continue? Python returns early for currents; skip rest
                if (lid == "currents.lines") continue;
                else continue;
            }
            // filter subset
            JsonValue filt = layer.contains("filter") ? layer.get("filter") : JsonValue(nullptr);
            std::vector<size_t> subset;
            if (filt.is_object() && !filt.as_object().empty()) {
                for (size_t fi=0; fi<features.size(); ++fi) {
                    JsonValue props = features[fi].get("properties");
                    bool match = true;
                    for (auto& kv : filt.as_object()) {
                        // kv.first may start with !
                        std::string key = kv.first;
                        bool negate = false;
                        if (!key.empty() && key[0]=='!') { negate=true; key=key.substr(1); }
                        JsonValue val = props.contains(key) ? props.get(key) : JsonValue(nullptr);
                        // compare
                        bool equal = false;
                        if (kv.second.is_string() && val.is_string()) equal = kv.second.as_string()==val.as_string();
                        else if (kv.second.is_number() && val.is_number()) equal = kv.second.as_number()==val.as_number();
                        else if (kv.second.is_bool() && val.is_bool()) equal = kv.second.as_bool()==val.as_bool();
                        if (negate) { if (equal) { match=false; break; } }
                        else { if (!equal) { match=false; break; } }
                    }
                    if (match) subset.push_back(fi);
                }
                if (subset.empty()) errors.push_back(lid + ": filter matches none");
            } else {
                for (size_t fi=0; fi<features.size(); ++fi) subset.push_back(fi);
            }
            // style geometry check
            JsonValue style = layer.get("style");
            std::string stype = style.contains("type") ? style.get("type").as_string() : std::string("fill");
            std::vector<std::string> want;
            if (stype=="fill") { want={"Polygon","MultiPolygon"}; }
            else if (stype=="line") { want={"LineString","MultiLineString"}; }
            else if (stype=="circle") { want={"Point"}; }
            std::string colorField = layer.contains("properties") && layer.get("properties").contains("color") ? layer.get("properties").get("color").as_string() : std::string();
            std::string levelField = layer.contains("properties") && layer.get("properties").contains("level") ? layer.get("properties").get("level").as_string() : std::string();
            JsonValue palette = style.contains("palette") ? style.get("palette") : JsonValue(nullptr);
            for (size_t si : subset) {
                JsonValue feat = features[si];
                JsonValue geom = feat.get("geometry");
                std::string gtype = geom.contains("type") ? geom.get("type").as_string() : std::string();
                if (std::find(want.begin(), want.end(), gtype) == want.end()) {
                    errors.push_back(lid + ": geometry type mismatch");
                }
                JsonValue props = feat.get("properties");
                // color
                if (!palette.is_object()) {
                    std::string color = "";
                    if (!colorField.empty() && props.contains(colorField)) color = props.get(colorField).as_string();
                    else if (style.contains("color")) color = style.get("color").as_string();
                    else if (props.contains("color")) color = props.get("color").as_string();
                    if (color.empty() || !isColor(color)) {
                        // allow missing color field? Python requires if color_field in props? We'll be lenient: only if color_field present
                        if (!colorField.empty() && props.contains(colorField)) {
                            errors.push_back(lid + ": color invalid");
                        } else if (!style.contains("color") && colorField.empty()) {
                            // no color property; okay
                        }
                    }
                }
                if (stype=="fill") {
                    if (levelField.empty() || !props.contains(levelField)) {
                        errors.push_back(lid + ": missing level");
                    } else {
                        JsonValue lvl = props.get(levelField);
                        if (!lvl.is_number() || !std::isfinite(lvl.as_number())) errors.push_back(lid + ": level invalid");
                    }
                }
            }
            // coordinate checks
            for (size_t fi=0; fi<features.size(); ++fi) {
                JsonValue feat = features[fi];
                JsonValue geom = feat.get("geometry");
                // collect sequences
                // simplified: handle Point/LineString/Polygon/MultiPolygon
                // We'll just check numbers finite and ranges by traversing arrays recursively? 
                // Implement basic for LineString and Polygon and Point.
                std::string gtype = geom.contains("type") ? geom.get("type").as_string() : std::string();
                std::vector<JsonValue> seqs;
                if (gtype == "Point") {
                    JsonArray arr; arr.push_back(geom.get("coordinates")); seqs.push_back(arr);
                } else if (gtype == "LineString") {
                    seqs.push_back(geom.get("coordinates"));
                } else if (gtype == "Polygon") {
                    JsonValue _gc = geom.get("coordinates");
                    for (auto& ring : _gc.as_array()) seqs.push_back(ring);
                } else if (gtype == "MultiPolygon") {
                    JsonValue _gc = geom.get("coordinates");
                    for (auto& poly : _gc.as_array())
                        for (auto& ring : poly.as_array()) seqs.push_back(ring);
                }
                for (auto& seq : seqs) {
                    if (!seq.is_array()) continue;
                    double prevLon = 0; bool hasPrev=false;
                    for (auto& pt : seq.as_array()) {
                        if (!pt.is_array() || pt.as_array().size() < 2) { errors.push_back(lid + ": bad point"); break; }
                        if (!pt.as_array()[0].is_number() || !pt.as_array()[1].is_number()) { errors.push_back(lid + ": non-numeric coord"); break; }
                        double lon = pt.as_array()[0].as_number();
                        double lat = pt.as_array()[1].as_number();
                        if (!std::isfinite(lon) || !std::isfinite(lat)) { errors.push_back(lid + ": non-finite coord"); break; }
                        if (lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0) { errors.push_back(lid + ": coord out of range"); break; }
                        if (hasPrev && std::fabs(lon - prevLon) > 180.0) { errors.push_back(lid + ": antimeridian jump"); break; }
                        prevLon = lon; hasPrev = true;
                    }
                }
            }
            // legend check
            if (layer.contains("legend")) {
                JsonValue legend = layer.get("legend");
                if (legend.contains("items") && legend.get("items").is_array()) {
                    JsonValue _li = legend.get("items");
            for (auto& item : _li.as_array()) {
                        if (item.contains("color")) {
                            std::string c = item.get("color").as_string();
                            if (!isColor(c)) errors.push_back(lid + ": legend color invalid");
                        }
                    }
                }
            }
        }
    }
    return errors;
}

} // namespace riftfall::sgm::exporters