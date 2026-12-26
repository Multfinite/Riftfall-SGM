#pragma once

#include "riftfall/sgm/export/overlays.hpp"
#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/vector_export.hpp"
#include "riftfall/sgm/climate/polygons.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

using JsonValue = riftfall::sgm::worldsim::JsonValue;
using vector_regions::DomainGraph;
using vector_regions::Domain;

// ---- constants ----
inline const std::string WIND_SCHEMA = "planet.wind/1";
inline const std::string WIND_FIELD_FILE = "wind-field.json";
inline const std::string WIND_ARROWS_FILE = "wind-arrows.geojson";
inline const std::string WIND_STAGE = "WIND";

inline const std::string CURRENTS_FILE = "currents-lines.geojson";
inline const std::string CURRENTS_LAYER_ID = "currents.lines";
inline const std::string CURRENTS_STAGE = "OCEAN";
inline constexpr int CURRENTS_ORDER = 380;

inline constexpr int KIND_NONE = 0;
inline constexpr int KIND_WARM = 1;
inline constexpr int KIND_COLD = 2;
inline constexpr int KIND_NEUTRAL = 3;

inline const std::map<int,std::string> KIND_NAME = {
    {KIND_WARM,"warm"},{KIND_COLD,"cold"},{KIND_NEUTRAL,"neutral"}
};
inline const std::map<int,std::string> KIND_COLOR = {
    {KIND_WARM,"#d62728"},{KIND_COLD,"#1f4fd8"},{KIND_NEUTRAL,"#111111"}
};
inline const std::map<int,std::string> KIND_LABEL = {
    {KIND_WARM,"warm current"},{KIND_COLD,"cold current"},{KIND_NEUTRAL,"neutral current"}
};

inline constexpr double SPEED_NONE_MS = 0.02;
inline constexpr double STEP_DEG = 0.75;
inline constexpr int MAX_STEPS_PER_DIR = 60;
inline constexpr double SEED_STEP_DEG = 25.0;
inline constexpr double SEED_LAT_MAX = 75.0;
inline constexpr double LAT_LIMIT_DEG = 85.0;
inline constexpr double MIN_LINE_LENGTH_DEG = 0.75;

inline const std::string VECTOR_WRITERS_VERSION = "v4c-b2a-vector-writers/1";

struct VectorWriterInput {
    const DomainGraph* graph = nullptr;
    std::optional<std::vector<double>> temperature;
    std::optional<std::vector<double>> precip;
    std::optional<std::vector<double>> u_wind;
    std::optional<std::vector<double>> v_wind;
    std::optional<std::vector<double>> ocean_u;
    std::optional<std::vector<double>> ocean_v;
    std::optional<std::vector<double>> is_water;
};

struct VectorWriterResult {
    std::string engine = "vector";
    std::string version = VECTOR_WRITERS_VERSION;
    JsonValue windField = JsonValue(nullptr);
    std::vector<JsonValue> climatePolygons;
    JsonValue currentsLines = JsonValue(nullptr);
    JsonValue overlays = JsonValue(nullptr);
    JsonValue layersJson = JsonValue(nullptr);
    std::vector<std::string> layers;
    JsonValue temperatureField = JsonValue(nullptr);

    JsonValue get(const std::string& key) const {
        if (key == "engine") { JsonValue v; v = engine; return v; }
        if (key == "version") { JsonValue v; v = version; return v; }
        if (key == "windField") return windField;
        if (key == "climatePolygons") {
            JsonValue arr(JsonArray{});
            for (auto& x : climatePolygons) arr.push_back(x);
            return arr;
        }
        if (key == "currentsLines") return currentsLines;
        if (key == "overlays") return overlays;
        if (key == "layersJson") return layersJson;
        if (key == "layers") {
            JsonValue arr(JsonArray{});
            for (auto& s : layers) arr.push_back(JsonValue(s));
            return arr;
        }
        if (key == "temperatureField") return temperatureField;
        return JsonValue(nullptr);
    }
    JsonValue operator[](const std::string& key) const { return get(key); }
};

// ---- helpers ----
inline double validateSeedStepDeg(const auto& value) {
    try {
        double step = static_cast<double>(value);
        if (!std::isfinite(step) || step <= 0.0) throw std::runtime_error("bad");
        return step;
    } catch (...) {
        // try string? 
        throw std::runtime_error("currents_seed_step invalid");
    }
}
// overload for string
inline double validateSeedStepDeg(const std::string& value) {
    try {
        size_t pos=0;
        double step = std::stod(value, &pos);
        if (pos != value.size()) throw std::runtime_error("bad");
        if (!std::isfinite(step) || step <= 0.0) throw std::runtime_error("bad");
        return step;
    } catch (...) {
        throw std::runtime_error("currents_seed_step invalid");
    }
}
inline double validateSeedStepDeg(const char* value) { return validateSeedStepDeg(std::string(value)); }

inline std::map<std::string,int> kindCounts(const JsonValue& collection) {
    std::map<std::string,int> counts = {{"warm",0},{"cold",0},{"neutral",0}};
    if (!collection.is_object() || !collection.contains("features")) return counts;
    JsonValue featuresVal = collection.get("features");
    const JsonArray& features = featuresVal.as_array();
    for (const auto& f : features) {
        if (!f.is_object()) continue;
        JsonValue props = f.get("properties");
        if (!props.is_object()) continue;
        if (!props.contains("kind")) continue;
        std::string kind = props.get("kind").as_string();
        if (counts.count(kind)) counts[kind]++;
    }
    return counts;
}
inline std::map<std::string,int> kindCounts(const std::vector<JsonValue>& features) {
    JsonValue fc(JsonObject{});
    fc.set("type","FeatureCollection");
    JsonArray arr;
    for (auto& f : features) arr.push_back(f);
    fc.set("features",arr);
    return kindCounts(fc);
}

inline std::vector<double> domainValues(const DomainGraph& graph, const std::optional<std::vector<double>>& source, double default_value = 0.0) {
    int n = graph.n_domains();
    std::vector<double> out(static_cast<size_t>(n), default_value);
    if (!source.has_value()) return out;
    const auto& src = *source;
    if (src.empty()) return out;
    if (static_cast<int>(src.size()) == n) {
        for (int i=0;i<n;i++) out[i]=src[i];
        return out;
    }
    if (src.size() == 1) {
        for (int i=0;i<n;i++) out[i]=src[0];
        return out;
    }
    // map? not here
    return out;
}
inline std::vector<double> domainValues(const DomainGraph& graph, const std::vector<double>& source, double default_value = 0.0) {
    int n = graph.n_domains();
    std::vector<double> out(static_cast<size_t>(n), default_value);
    if (source.empty()) return out;
    if (static_cast<int>(source.size()) == n) {
        for (int i=0;i<n;i++) out[i]=source[i];
        return out;
    }
    if (source.size() == 1) {
        for (int i=0;i<n;i++) out[i]=source[0];
        return out;
    }
    return out;
}
inline std::vector<double> domainValues(const DomainGraph& graph, const std::map<int,double>& source, double default_value = 0.0) {
    int n = graph.n_domains();
    std::vector<double> out(static_cast<size_t>(n), default_value);
    for (int i=0;i<n;i++) {
        int id = graph.domains[static_cast<size_t>(i)].id;
        auto it = source.find(id);
        if (it == source.end()) it = source.find(-1); // no
        if (it != source.end()) out[i] = it->second;
        else {
            // try string key not in map<int,double>
        }
    }
    return out;
}
inline std::vector<double> domainValues(const DomainGraph& graph, double scalar, double default_value = 0.0) {
    (void)default_value;
    int n = graph.n_domains();
    std::vector<double> out(static_cast<size_t>(n), static_cast<double>(scalar));
    return out;
}

inline std::string tempColor(double t_c) {
    // stops
    struct Stop { double t; int r,g,b; };
    Stop stops[] = {
        {-40.0,40,70,180},
        {-10.0,80,170,220},
        {0.0,120,210,210},
        {10.0,120,200,120},
        {20.0,230,220,90},
        {30.0,240,150,60},
        {40.0,210,60,50},
    };
    if (t_c <= stops[0].t) {
        char buf[16]; std::snprintf(buf,sizeof(buf),"#%02x%02x%02x",stops[0].r,stops[0].g,stops[0].b);
        return buf;
    }
    for (int i=0;i<6;i++) {
        if (t_c <= stops[i+1].t) {
            double t0=stops[i].t,t1=stops[i+1].t;
            double k = (t1==t0)?0.0:(t_c-t0)/(t1-t0);
            int r = (int)std::lround(stops[i].r + (stops[i+1].r-stops[i].r)*k);
            int g = (int)std::lround(stops[i].g + (stops[i+1].g-stops[i].g)*k);
            int b = (int)std::lround(stops[i].b + (stops[i+1].b-stops[i].b)*k);
            char buf[16]; std::snprintf(buf,sizeof(buf),"#%02x%02x%02x",r,g,b);
            return buf;
        }
    }
    char buf[16]; std::snprintf(buf,sizeof(buf),"#%02x%02x%02x",stops[6].r,stops[6].g,stops[6].b);
    return buf;
}

// round coord
inline double roundCoord(double v) {
    return std::round(v * 1000.0) / 1000.0;
}

inline JsonValue currentsLayerEntry(const JsonValue& collection, const std::string& file = CURRENTS_FILE, const std::optional<std::string>& digest = std::nullopt) {
    std::map<std::string,int> counts = kindCounts(collection);
    std::vector<int> present;
    for (int code : {KIND_WARM, KIND_COLD, KIND_NEUTRAL}) {
        std::string name = KIND_NAME.at(code);
        if (counts.count(name) && counts[name] > 0) present.push_back(code);
    }
    std::vector<int> legendCodes = present.empty() ? std::vector<int>{KIND_WARM,KIND_COLD,KIND_NEUTRAL} : present;
    JsonArray legendItems;
    for (int code : legendCodes) {
        JsonValue item(JsonObject{});
        item.set("label", KIND_LABEL.at(code));
        item.set("color", KIND_COLOR.at(code));
        legendItems.push_back(item);
    }
    std::string dg = digest.has_value() ? *digest : "sha256:";
    JsonValue layer(JsonObject{});
    layer.set("id", CURRENTS_LAYER_ID);
    layer.set("label", "currents");
    layer.set("group", "climate");
    layer.set("order", CURRENTS_ORDER);
    layer.set("file", file);
    JsonValue style(JsonObject{});
    style.set("type","line"); style.set("colorProperty","color");
    style.set("width",1.6); style.set("opacity",0.9);
    layer.set("style", style);
    JsonValue props(JsonObject{});
    props.set("color","color"); props.set("level","level"); props.set("kind","kind");
    layer.set("properties", props);
    JsonValue button(JsonObject{});
    button.set("kind","toggle"); button.set("default",false);
    layer.set("button", button);
    JsonValue legend(JsonObject{});
    legend.set("kind","categories");
    legend.set("items", legendItems);
    layer.set("legend", legend);
    JsonValue producer(JsonObject{});
    producer.set("stage", CURRENTS_STAGE);
    producer.set("inputsDigest", dg);
    producer.set("epoch", 0);
    layer.set("producer", producer);
    return layer;
}

// ---- forward decls ----
inline std::pair<JsonValue, std::vector<JsonValue>> exportVectorTemperaturePolygons(
    const DomainGraph& graph, const std::vector<double>& temp_c, const std::vector<double>& is_water);
inline std::pair<JsonValue, std::vector<JsonValue>> exportVectorTemperaturePolygons(
    const DomainGraph& graph, const std::optional<std::vector<double>>& temp_c,
    const std::optional<std::vector<double>>& is_water = std::nullopt);

// ---- write functions ----

inline std::pair<std::vector<JsonValue>, std::vector<JsonValue>> writeVectorClimatePolygons(
    const std::filesystem::path& maps, const DomainGraph& graph, const VectorWriterInput& input) {

    std::filesystem::create_directories(maps / "climate");
    std::vector<double> temp = domainValues(graph, input.temperature, std::numeric_limits<double>::quiet_NaN());
    std::vector<double> precip = domainValues(graph, input.precip, 0.0);
    std::vector<double> waterD = domainValues(graph, input.is_water, 0.0);

    std::vector<JsonValue> layers;
    std::vector<JsonValue> blocks;

    // Temperature
    {
        auto [fc, legend] = exportVectorTemperaturePolygons(graph, temp, waterD);
        // write geojson compact no newline
        std::string text = worldsim::dump(fc, -1);
        std::filesystem::path p = maps / "climate" / "temperature-annual.geojson";
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << text; out.close();
        std::string digest = sha256File(p);
        JsonValue layer(JsonObject{});
        layer.set("id","temperature.annual");
        layer.set("label","Temperature, annual");
        layer.set("group","climate");
        layer.set("order",310);
        layer.set("file","climate/temperature-annual.geojson");
        JsonValue style(JsonObject{});
        style.set("type","fill"); style.set("colorProperty","color"); style.set("sortBy","level");
        style.set("opacity",0.45); style.set("outlineColor","#0d141c");
        layer.set("style",style);
        JsonValue props(JsonObject{});
        props.set("color","color"); props.set("level","level"); props.set("value","tempC");
        props.set("unit","unit"); props.set("label","label");
        layer.set("properties",props);
        JsonValue button(JsonObject{});
        button.set("kind","toggle"); button.set("default",true);
        layer.set("button",button);
        JsonValue leg(JsonObject{});
        leg.set("kind","bands"); leg.set("unit","°C");
        JsonArray items;
        for (auto& l : legend) items.push_back(l);
        leg.set("items",items);
        layer.set("legend",leg);
        JsonValue producer(JsonObject{});
        producer.set("stage","CLIMATE"); producer.set("inputsDigest",digest); producer.set("epoch",0);
        layer.set("producer",producer);
        layers.push_back(layer);

        JsonValue block(JsonObject{});
        block.set("variable","temperature");
        block.set("file","maps/climate/temperature-annual.geojson");
        // features count
        int fcCount = 0;
        if (fc.is_object() && fc.contains("features")) fcCount = (int)fc.get("features").as_array().size();
        block.set("features", fcCount);
        block.set("bytes", (int)text.size());
        block.set("engine","vector");
        blocks.push_back(block);
    }

    // Precipitation
    {
        std::vector<double> waterDouble(waterD.size());
        for (size_t i=0;i<waterD.size();i++) waterDouble[i] = waterD[i] >= 0.5 ? 1.0 : 0.0;
        vector_regions::WaterInput wi = waterDouble;
        vector_regions::DomainInput pi = precip;
        auto cve = vector_regions::exportClimatePolygons(graph, std::map<int,int>{}, wi, pi, true);
        JsonValue fc = cve.featureCollection;
        std::string text = worldsim::dump(fc, -1);
        std::filesystem::path p = maps / "climate" / "precipitation-annual.geojson";
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << text; out.close();
        // legend dedup
        std::set<std::pair<std::string,std::string>> seen;
        JsonArray uniq;
        if (fc.is_object() && fc.contains("features")) {
            JsonValue _fcf = fc.get("features");
            for (auto& f : _fcf.as_array()) {
                JsonValue pp = f.get("properties");
                std::string label = pp.contains("label") ? pp.get("label").as_string() : std::string();
                std::string color = pp.contains("color") ? pp.get("color").as_string() : std::string();
                auto key = std::make_pair(label,color);
                if (seen.count(key)) continue;
                seen.insert(key);
                JsonValue item(JsonObject{});
                item.set("label", label);
                item.set("color", color);
                uniq.push_back(item);
            }
        }
        std::string digest = sha256File(p);
        JsonValue layer(JsonObject{});
        layer.set("id","precipitation.annual");
        layer.set("label","Precipitation, annual");
        layer.set("group","climate");
        layer.set("order",320);
        layer.set("file","climate/precipitation-annual.geojson");
        JsonValue style(JsonObject{});
        style.set("type","fill"); style.set("colorProperty","color"); style.set("sortBy","level");
        style.set("opacity",0.45); style.set("outlineColor","#0d141c");
        layer.set("style",style);
        JsonValue props(JsonObject{});
        props.set("color","color"); props.set("level","level"); props.set("value","level");
        props.set("unit","unit"); props.set("label","label");
        layer.set("properties",props);
        JsonValue button(JsonObject{});
        button.set("kind","toggle"); button.set("default",false);
        layer.set("button",button);
        JsonValue leg(JsonObject{});
        leg.set("kind","bands"); leg.set("unit","mm/year");
        leg.set("items",uniq);
        layer.set("legend",leg);
        JsonValue producer(JsonObject{});
        producer.set("stage","CLIMATE"); producer.set("inputsDigest",digest); producer.set("epoch",0);
        layer.set("producer",producer);
        layers.push_back(layer);

        JsonValue block(JsonObject{});
        block.set("variable","precipitation");
        block.set("file","maps/climate/precipitation-annual.geojson");
        int fcCount = 0;
        if (fc.is_object() && fc.contains("features")) fcCount = (int)fc.get("features").as_array().size();
        block.set("features", fcCount);
        block.set("bytes", (int)text.size());
        block.set("engine","vector");
        blocks.push_back(block);
    }

    return {layers, blocks};
}

// need exportVectorTemperaturePolygons declaration before use; define here.
inline std::pair<JsonValue, std::vector<JsonValue>> exportVectorTemperaturePolygons(
    const DomainGraph& graph,
    const std::vector<double>& temp_c,
    const std::vector<double>& is_water) {

    int n = graph.n_domains();
    std::vector<double> t = temp_c;
    if ((int)t.size() != n) {
        // domainValues-like
        std::vector<double> tmp(n, std::numeric_limits<double>::quiet_NaN());
        if (t.size()==1) for (int i=0;i<n;i++) tmp[i]=t[0];
        else if (t.empty()) {}
        else for (int i=0;i<n && i<(int)t.size();i++) tmp[i]=t[i];
        t = tmp;
    }
    std::vector<char> water(n,0);
    for (int i=0;i<n;i++) {
        double w = (i < (int)is_water.size()) ? is_water[i] : 0.0;
        water[i] = (w >= 0.5) ? 1 : 0;
    }
    // finite land
    bool any=false;
    double mn=0,mx=0;
    for (int i=0;i<n;i++) {
        if (water[i]) continue;
        if (!std::isfinite(t[i])) continue;
        if (!any) { mn=mx=t[i]; any=true; }
        else { mn=std::min(mn,t[i]); mx=std::max(mx,t[i]); }
    }
    if (!any) {
        JsonValue fc(JsonObject{}); fc.set("type","FeatureCollection"); fc.set("features",JsonArray{});
        return {fc, {}};
    }
    double lo = std::floor(mn / 5.0) * 5.0;
    double hi = std::ceil(mx / 5.0) * 5.0;
    if (hi <= lo) hi = lo + 5.0;
    // levels not needed directly
    std::vector<double> shifted(n, 0.0);
    for (int i=0;i<n;i++) {
        if (water[i] || !std::isfinite(t[i])) shifted[i] = 0.0;
        else shifted[i] = (t[i] - lo) * 20.0;
    }
    std::vector<double> waterDouble(n);
    for (int i=0;i<n;i++) waterDouble[i] = water[i] ? 1.0 : 0.0;
    vector_regions::WaterInput wi = waterDouble;
    vector_regions::DomainInput pi = shifted;
    auto cve = vector_regions::exportClimatePolygons(graph, std::map<int,int>{}, wi, pi, true);
    JsonValue fc = cve.featureCollection;

    // relabel
    JsonArray features;
    std::vector<JsonValue> legend;
    if (fc.is_object() && fc.contains("features")) {
        JsonValue fcFeaturesVal = fc.get("features");
        for (auto& feat : fcFeaturesVal.as_array()) {
            JsonValue props = feat.get("properties");
            int band = props.contains("band") ? (int)props.get("band").as_number() : 0;
            double low = lo + band * 5.0;
            double high = low + 5.0;
            std::string color = tempColor((low+high)/2.0);
            JsonValue newProps = worldsim::parse(worldsim::dump(props, -1));
            newProps.set("level", low);
            newProps.set("high", high);
            newProps.set("tempC", (low+high)/2.0);
            newProps.set("unit", "°C");
            newProps.set("label", std::to_string((int)low) + ".." + std::to_string((int)high) + " °C"); // formatting maybe
            // Use formatGeneral? Python f"{low:g}..{high:g} °C". Let's format with g via snprintf
            {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%g..%g °C", low, high);
                newProps.set("label", std::string(buf));
            }
            newProps.set("color", color);
            JsonValue nfeat(JsonObject{});
            nfeat.set("type","Feature");
            nfeat.set("geometry", feat.get("geometry"));
            nfeat.set("properties", newProps);
            features.push_back(nfeat);
            JsonValue litem(JsonObject{});
            litem.set("label", newProps.get("label").as_string());
            litem.set("color", color);
            legend.push_back(litem);
        }
    }
    // de-dup legend
    std::set<std::pair<std::string,std::string>> seen;
    std::vector<JsonValue> uniq;
    for (auto& item : legend) {
        auto key = std::make_pair(item.get("label").as_string(), item.get("color").as_string());
        if (seen.count(key)) continue;
        seen.insert(key);
        uniq.push_back(item);
    }
    JsonValue outFc(JsonObject{});
    outFc.set("type","FeatureCollection");
    outFc.set("features", features);
    return {outFc, uniq};
}

// overload with optional vectors
inline std::pair<JsonValue, std::vector<JsonValue>> exportVectorTemperaturePolygons(
    const DomainGraph& graph,
    const std::optional<std::vector<double>>& temp_c,
    const std::optional<std::vector<double>>& is_water) {
    auto t = temp_c.has_value() ? *temp_c : std::vector<double>{};
    auto w = is_water.has_value() ? *is_water : std::vector<double>{};
    return exportVectorTemperaturePolygons(graph, t, w);
}

inline std::pair<JsonValue, std::vector<JsonValue>> writeVectorWind(
    const std::filesystem::path& maps, const DomainGraph& graph, const VectorWriterInput& input) {

    std::vector<double> u = domainValues(graph, input.u_wind, std::numeric_limits<double>::quiet_NaN());
    std::vector<double> v = domainValues(graph, input.v_wind, std::numeric_limits<double>::quiet_NaN());
    int n = graph.n_domains();
    // valid
    std::vector<char> valid(n,0);
    bool any=false;
    for (int i=0;i<n;i++) {
        if (std::isfinite(u[i]) && std::isfinite(v[i])) { valid[i]=1; any=true; }
    }
    if (!any) {
        return {JsonValue(nullptr), {}};
    }
    std::vector<double> speeds;
    JsonArray points;
    for (int i=0;i<n;i++) {
        if (!valid[i]) continue;
        double uu=u[i], vv=v[i];
        double sp = std::hypot(uu,vv);
        speeds.push_back(sp);
        const Domain& d = graph.domains[static_cast<size_t>(i)];
        JsonValue p(JsonObject{});
        p.set("lon", std::round(d.centroid_lon*1000.0)/1000.0);
        p.set("lat", std::round(d.centroid_lat*1000.0)/1000.0);
        p.set("u", std::round(uu*10000.0)/10000.0);
        p.set("v", std::round(vv*10000.0)/10000.0);
        p.set("speed", std::round(sp*10000.0)/10000.0);
        points.push_back(p);
    }
    double vmax = 0;
    for (double s : speeds) if (s > vmax) vmax = s;
    if (speeds.empty()) vmax = 0.0;

    JsonValue data(JsonObject{});
    data.set("schema", WIND_SCHEMA);
    JsonValue grid(JsonObject{});
    grid.set("type","vector-domains");
    grid.set("count", (int)points.size());
    data.set("grid", grid);
    JsonValue units(JsonObject{});
    units.set("lon","deg"); units.set("lat","deg"); units.set("u","m/s"); units.set("v","m/s"); units.set("speed","m/s");
    data.set("units", units);
    JsonValue source(JsonObject{});
    source.set("model","vector-pipeline"); source.set("stage",WIND_STAGE); source.set("engine","vector");
    data.set("source", source);
    data.set("points", points);

    // write wind-field.json compact + newline
    std::string fieldText = worldsim::dump(data, -1) + "\n";
    std::filesystem::path fieldPath = maps / WIND_FIELD_FILE;
    {
        std::ofstream out(fieldPath, std::ios::binary | std::ios::trunc);
        out << fieldText; out.close();
    }
    int fieldBytes = (int)fieldText.size();

    // arrows
    JsonArray features;
    // need iterate points in same order; reconstruct from points array
    // We'll iterate again over domains valid
    size_t pi = 0;
    for (int i=0;i<n;i++) {
        if (!valid[i]) continue;
        JsonValue p = points[pi++];
        double lon = p.get("lon").as_number();
        double lat = p.get("lat").as_number();
        double uu = p.get("u").as_number();
        double vv = p.get("v").as_number();
        double speed = p.get("speed").as_number();
        double bearing = 90.0;
        double length = 0.0;
        if (speed > 1e-9 && vmax > 1e-9) {
            bearing = std::fmod((std::atan2(uu, vv) * 180.0 / std::numbers::pi), 360.0);
            if (bearing < 0) bearing += 360.0;
            length = 1.5 * (speed / vmax) * std::max(0.25, std::cos(lat * std::numbers::pi / 180.0));
        }
        double lon2 = std::fmod(lon + length * std::sin(bearing * std::numbers::pi / 180.0) + 180.0, 360.0) - 180.0;
        if (lon2 < -180.0) lon2 += 360.0;
        double lat2 = std::max(-90.0, std::min(90.0, lat + length * std::cos(bearing * std::numbers::pi / 180.0)));
        std::string color = (speed < vmax * 0.5) ? "#4aa3df" : "#f28e2b";
        std::string bearingRounded;
        // props
        JsonValue props(JsonObject{});
        props.set("color", color);
        props.set("field", "wind");
        props.set("speed", speed);
        props.set("level", speed);
        props.set("bearing", std::round(bearing*100.0)/100.0);
        props.set("sign", uu >= 0 ? 1 : -1);
        props.set("lon", lon);
        props.set("lat", lat);

        // wstem feature
        {
            JsonValue feat(JsonObject{});
            feat.set("type","Feature");
            JsonValue pcopy = worldsim::parse(worldsim::dump(props,-1));
            JsonValue p2(JsonObject{});
            // add kind wstem
            // copy props + kind
            // rebuild
            JsonValue props2(JsonObject{});
            props2.set("kind","wstem");
            for (auto& kv : props.as_object()) props2.set(kv.first, worldsim::parse(worldsim::dump(kv.second,-1)));
            feat.set("properties", props2);
            JsonValue geom(JsonObject{});
            geom.set("type","LineString");
            JsonArray coords;
            JsonArray a; a.push_back(JsonValue(lon)); a.push_back(JsonValue(lat)); coords.push_back(a);
            JsonArray b; b.push_back(JsonValue(std::round(lon2*10000.0)/10000.0)); b.push_back(JsonValue(std::round(lat2*10000.0)/10000.0)); coords.push_back(b);
            geom.set("coordinates", coords);
            feat.set("geometry", geom);
            features.push_back(feat);
        }
        // whead
        {
            JsonValue feat(JsonObject{});
            feat.set("type","Feature");
            JsonValue props2(JsonObject{});
            props2.set("kind","whead");
            for (auto& kv : props.as_object()) props2.set(kv.first, worldsim::parse(worldsim::dump(kv.second,-1)));
            feat.set("properties", props2);
            JsonValue geom(JsonObject{});
            geom.set("type","Point");
            JsonArray coord;
            coord.push_back(JsonValue(std::round(lon2*10000.0)/10000.0));
            coord.push_back(JsonValue(std::round(lat2*10000.0)/10000.0));
            geom.set("coordinates", coord);
            feat.set("geometry", geom);
            features.push_back(feat);
        }
    }

    JsonValue arrows(JsonObject{});
    arrows.set("type","FeatureCollection");
    arrows.set("features", features);
    std::string arrowsText = worldsim::dump(arrows, -1);
    std::filesystem::path arrowsPath = maps / WIND_ARROWS_FILE;
    {
        std::ofstream out(arrowsPath, std::ios::binary | std::ios::trunc);
        out << arrowsText; out.close();
    }
    int arrowsBytes = (int)arrowsText.size();
    std::string digest = sha256File(arrowsPath);

    JsonValue block(JsonObject{});
    block.set("schema", WIND_SCHEMA);
    block.set("file", "maps/" + WIND_FIELD_FILE);
    block.set("points", (int)points.size());
    block.set("stepDeg", JsonValue(nullptr));
    block.set("units", units);
    block.set("source", source);
    block.set("maxSpeedMS", std::round(vmax*1000.0)/1000.0);
    block.set("bytes", fieldBytes);
    JsonValue arrowsInfo(JsonObject{});
    arrowsInfo.set("file", "maps/" + WIND_ARROWS_FILE);
    arrowsInfo.set("features", (int)features.size());
    arrowsInfo.set("pairs", (int)features.size()/2);
    arrowsInfo.set("bytes", arrowsBytes);
    block.set("arrows", arrowsInfo);
    block.set("engine", "vector");

    std::vector<JsonValue> layers;
    // wind.stems
    {
        JsonValue l(JsonObject{});
        l.set("id","wind.stems");
        l.set("label","Wind (stems)");
        l.set("group","climate");
        l.set("order",340);
        l.set("file", WIND_ARROWS_FILE);
        JsonValue style(JsonObject{});
        style.set("type","line"); style.set("colorProperty","color");
        style.set("width",1.1); style.set("opacity",0.8);
        l.set("style", style);
        JsonValue props(JsonObject{});
        props.set("color","color"); props.set("level","level"); props.set("kind","kind");
        l.set("properties", props);
        JsonValue filt(JsonObject{}); filt.set("kind","wstem");
        l.set("filter", filt);
        JsonValue button(JsonObject{}); button.set("kind","toggle"); button.set("default",false);
        l.set("button", button);
        JsonValue legend(JsonObject{}); legend.set("kind","gradient"); legend.set("field","wind"); legend.set("unit","m/s");
        l.set("legend", legend);
        JsonValue producer(JsonObject{}); producer.set("stage",WIND_STAGE); producer.set("inputsDigest",digest); producer.set("epoch",0);
        l.set("producer", producer);
        layers.push_back(l);
    }
    {
        JsonValue l(JsonObject{});
        l.set("id","wind.heads");
        l.set("label","Wind (heads)");
        l.set("group","climate");
        l.set("order",341);
        l.set("file", WIND_ARROWS_FILE);
        JsonValue style(JsonObject{});
        style.set("type","circle"); style.set("colorProperty","color");
        style.set("radius",2.0); style.set("opacity",0.85);
        l.set("style", style);
        JsonValue props(JsonObject{});
        props.set("color","color"); props.set("level","level"); props.set("kind","kind");
        l.set("properties", props);
        JsonValue filt(JsonObject{}); filt.set("kind","whead");
        l.set("filter", filt);
        JsonValue button(JsonObject{}); button.set("kind","toggle"); button.set("default",false);
        l.set("button", button);
        JsonValue legend(JsonObject{}); legend.set("kind","gradient"); legend.set("field","wind"); legend.set("unit","m/s");
        l.set("legend", legend);
        JsonValue producer(JsonObject{}); producer.set("stage",WIND_STAGE); producer.set("inputsDigest",digest); producer.set("epoch",0);
        l.set("producer", producer);
        layers.push_back(l);
    }

    return {block, layers};
}

inline std::pair<JsonValue, JsonValue> writeVectorCurrentsLines(
    const std::filesystem::path& maps, const DomainGraph& graph, const VectorWriterInput& input,
    const std::optional<double>& currents_seed_step = std::nullopt) {

    std::vector<double> u = domainValues(graph, input.ocean_u, 0.0);
    std::vector<double> v = domainValues(graph, input.ocean_v, 0.0);
    std::vector<double> waterD = domainValues(graph, input.is_water, 0.0);
    int n = graph.n_domains();

    JsonArray features;
    for (int i=0;i<n;i++) {
        if (!(waterD[i] >= 0.5)) continue;
        double uu = u[i], vv = v[i];
        double lat = graph.domains[static_cast<size_t>(i)].centroid_lat;
        double lon = graph.domains[static_cast<size_t>(i)].centroid_lon;
        double speed = std::hypot(uu,vv);
        // classify
        int kind_code = KIND_NONE;
        if (speed >= SPEED_NONE_MS) {
            bool northward = vv > 0.03;
            bool southward = vv < -0.03;
            if (lat >= 0) {
                if (northward) kind_code = KIND_WARM;
                else if (southward) kind_code = KIND_COLD;
                else kind_code = KIND_NEUTRAL;
            } else {
                if (southward) kind_code = KIND_WARM;
                else if (northward) kind_code = KIND_COLD;
                else kind_code = KIND_NEUTRAL;
            }
        }
        if (KIND_NAME.find(kind_code) == KIND_NAME.end()) continue;
        if (speed < SPEED_NONE_MS) continue;
        double length = std::min(2.0, std::max(0.2, speed * 8.0));
        double bearing = std::fmod((std::atan2(uu, vv) * 180.0 / std::numbers::pi), 360.0);
        if (bearing < 0) bearing += 360.0;
        double rad = bearing * std::numbers::pi / 180.0;
        double lon2 = std::fmod(lon + length * std::sin(rad) + 180.0, 360.0) - 180.0;
        if (lon2 < -180.0) lon2 += 360.0;
        double lat2 = std::max(-89.5, std::min(89.5, lat + length * std::cos(rad)));

        JsonValue feat(JsonObject{});
        feat.set("type","Feature");
        JsonValue geom(JsonObject{});
        geom.set("type","LineString");
        JsonArray coords;
        JsonArray a; a.push_back(JsonValue(roundCoord(lon))); a.push_back(JsonValue(roundCoord(lat))); coords.push_back(a);
        JsonArray b; b.push_back(JsonValue(roundCoord(lon2))); b.push_back(JsonValue(roundCoord(lat2))); coords.push_back(b);
        geom.set("coordinates", coords);
        feat.set("geometry", geom);
        JsonValue props(JsonObject{});
        props.set("kind", KIND_NAME.at(kind_code));
        props.set("code", kind_code);
        props.set("color", KIND_COLOR.at(kind_code));
        props.set("level", kind_code);
        props.set("speed_ms", std::round(speed*1000.0)/1000.0);
        props.set("length_deg", std::round(length*1000.0)/1000.0);
        props.set("domain_id", graph.domains[static_cast<size_t>(i)].id);
        feat.set("properties", props);
        features.push_back(feat);
    }

    JsonValue collection(JsonObject{});
    collection.set("type","FeatureCollection");
    collection.set("features", features);

    std::filesystem::create_directories(maps);
    std::string text = worldsim::dump(collection, -1) + "\n";
    std::filesystem::path target = maps / CURRENTS_FILE;
    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out << text; out.close();
    }
    std::map<std::string,int> counts = kindCounts(collection);
    JsonValue block(JsonObject{});
    block.set("file", "maps/" + CURRENTS_FILE);
    block.set("features", (int)features.size());
    block.set("bytes", (int)text.size());
    block.set("counts", [&](){
        JsonValue o(JsonObject{});
        for (auto& kv : counts) o.set(kv.first, kv.second);
        return o;
    }());
    block.set("annual", true);
    block.set("overlay", CURRENTS_LAYER_ID);
    block.set("engine", "vector");
    // params
    double step = currents_seed_step.has_value() ? validateSeedStepDeg(*currents_seed_step) : SEED_STEP_DEG;
    // validate returns; if invalid throws
    JsonValue params(JsonObject{});
    params.set("source", "vector-domain-centroids");
    params.set("stepDeg", STEP_DEG);
    params.set("maxStepsPerDirection", MAX_STEPS_PER_DIR);
    JsonArray seedSpacing; seedSpacing.push_back(JsonValue(step)); seedSpacing.push_back(JsonValue(step));
    params.set("seedSpacingDeg", seedSpacing);
    params.set("seedStepDeg", step);
    params.set("seedLatMaxDeg", SEED_LAT_MAX);
    params.set("latLimitDeg", LAT_LIMIT_DEG);
    params.set("minLengthDeg", MIN_LINE_LENGTH_DEG);
    params.set("minSpeedMS", SPEED_NONE_MS);
    JsonValue colorByKind(JsonObject{});
    for (int code : {KIND_WARM, KIND_COLD, KIND_NEUTRAL}) {
        JsonValue info(JsonObject{});
        info.set("kind", KIND_NAME.at(code));
        info.set("color", KIND_COLOR.at(code));
        colorByKind.set(std::to_string(code), info);
    }
    params.set("colorByKind", colorByKind);
    block.set("params", params);

    std::string digest = sha256File(target);
    JsonValue layer = currentsLayerEntry(collection, CURRENTS_FILE, digest);
    return {block, layer};
}

inline JsonValue writeVectorOverlays(
    const std::filesystem::path& maps, const std::string& seed, const std::string& rng,
    const std::vector<JsonValue>& layers) {

    writeGraticuleFiles(maps);
    JsonValue manifest = buildManifest(seed, rng, maps, layers);
    std::vector<std::string> errors = validateManifest(manifest, maps);
    // filter empty currents warning
    std::vector<std::string> filtered;
    for (auto& e : errors) {
        if (e.rfind("currents.lines:",0)==0 && e.find("empty features")!=std::string::npos) continue;
        // python checks startswith "currents.lines: ... features" maybe
        if (e.find("currents.lines") != std::string::npos && e.find("features") != std::string::npos && e.find("empty")==std::string::npos) {
            // keep? python filters if startswith "currents.lines: ... features" (any empty features). We'll filter all currents.lines empty features messages.
        }
        filtered.push_back(e);
    }
    // Better: filter messages containing currents.lines and empty features
    filtered.clear();
    for (auto& e : errors) {
        if (e.find("currents.lines") != std::string::npos && e.find("empty features") != std::string::npos) continue;
        filtered.push_back(e);
    }
    if (!filtered.empty()) {
        throw std::runtime_error("overlay manifest validation failed: " + filtered[0]);
    }
    std::string text = worldsim::dump(manifest, 2) + "\n";
    std::filesystem::path target = maps / "overlays.json";
    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out << text; out.close();
    }
    JsonValue result(JsonObject{});
    result.set("file", target.string());
    result.set("bytes", (int)text.size());
    result.set("layers", (int)manifest.get("layers").as_array().size());
    result.set("engine", "vector");
    return result;
}

inline std::optional<JsonValue> writeVectorTemperatureAnnualJson(
    const std::filesystem::path& maps, const DomainGraph& graph, const VectorWriterInput& input) {

    std::vector<double> temp = domainValues(graph, input.temperature, std::numeric_limits<double>::quiet_NaN());
    int n = graph.n_domains();
    bool any=false;
    for (int i=0;i<n;i++) if (std::isfinite(temp[i])) { any=true; break; }
    if (!any) return std::nullopt;

    // canonical grid
    const int LON_COUNT=72, LAT_COUNT=37;
    const double LON_MIN=-180.0, LAT_MIN=-90.0, STEP=5.0;
    std::vector<double> lats(LAT_COUNT), lons(LON_COUNT);
    for (int i=0;i<LAT_COUNT;i++) lats[i]=LAT_MIN + i*STEP;
    for (int i=0;i<LON_COUNT;i++) lons[i]=LON_MIN + i*STEP;

    // nearest domain index
    std::vector<std::vector<int>> idx(LAT_COUNT, std::vector<int>(LON_COUNT,0));
    for (int iy=0;iy<LAT_COUNT;iy++) {
        for (int ix=0;ix<LON_COUNT;ix++) {
            double la = lats[iy];
            double lo = lons[ix];
            double best=1e300; int besti=0;
            for (int di=0;di<n;di++) {
                double dlat = (la - graph.domains[di].centroid_lat) * std::numbers::pi/180.0;
                double coslat = std::cos(la * std::numbers::pi/180.0);
                double dlon = (lo - graph.domains[di].centroid_lon) * std::numbers::pi/180.0;
                // wrap
                dlon = std::fmod(dlon + std::numbers::pi, 2*std::numbers::pi) - std::numbers::pi;
                double dist2 = dlat*dlat + (coslat*dlon)*(coslat*dlon);
                if (dist2 < best) { best=dist2; besti=di; }
            }
            idx[iy][ix] = besti;
        }
    }

    JsonArray points;
    std::vector<double> flat;
    for (int iy=0;iy<LAT_COUNT;iy++) {
        for (int ix=0;ix<LON_COUNT;ix++) {
            int di = idx[iy][ix];
            double tc = temp[di];
            JsonValue pt(JsonObject{});
            pt.set("lon", std::round(lons[ix]*100.0)/100.0);
            pt.set("lat", std::round(lats[iy]*100.0)/100.0);
            pt.set("tempC", std::round(tc*1000.0)/1000.0);
            points.push_back(pt);
            if (std::isfinite(tc)) flat.push_back(tc);
        }
    }

    JsonValue data(JsonObject{});
    data.set("schema","planet.temperature/1");
    JsonValue grid(JsonObject{});
    grid.set("lonMin", LON_MIN); grid.set("lonStep", STEP); grid.set("lonCount", LON_COUNT);
    grid.set("latMin", LAT_MIN); grid.set("latStep", STEP); grid.set("latCount", LAT_COUNT);
    data.set("grid", grid);
    JsonValue units(JsonObject{});
    units.set("lon","deg"); units.set("lat","deg"); units.set("tempC","°C");
    data.set("units", units);
    JsonValue source(JsonObject{});
    source.set("model","vector-pipeline"); source.set("stage","CLIMATE"); source.set("engine","vector");
    source.set("sampling","nearest-domain-centroid-to-canonical-grid (contract-compat)");
    data.set("source", source);
    JsonValue months(JsonObject{});
    const char* mnames[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    for (int i=0;i<12;i++) months.set(mnames[i], i);
    data.set("months", months);
    data.set("points", points);

    std::filesystem::create_directories(maps / "climate");
    std::string text = worldsim::dump(data, -1) + "\n";
    std::filesystem::path p = maps / "climate" / "temperature-annual.json";
    {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << text; out.close();
    }
    int nbytes = (int)text.size();
    double globalMean = 0, minC=0, maxC=0;
    if (!flat.empty()) {
        double s=0; minC=flat[0]; maxC=flat[0];
        for (double x : flat) { s+=x; minC=std::min(minC,x); maxC=std::max(maxC,x); }
        globalMean = s/flat.size();
    }
    JsonValue block(JsonObject{});
    block.set("schema","planet.temperature/1");
    block.set("file","maps/climate/temperature-annual.json");
    block.set("points", (int)points.size());
    block.set("stepDeg", STEP);
    block.set("units", units);
    block.set("source", source);
    if (!flat.empty()) {
        block.set("globalMeanC", std::round(globalMean*100.0)/100.0);
        block.set("minC", std::round(minC*100.0)/100.0);
        block.set("maxC", std::round(maxC*100.0)/100.0);
    } else {
        block.set("globalMeanC", JsonValue(nullptr));
        block.set("minC", JsonValue(nullptr));
        block.set("maxC", JsonValue(nullptr));
    }
    block.set("bytes", nbytes);
    block.set("engine","vector");
    return block;
}

inline JsonValue writeLayersJson(const std::filesystem::path& maps, const JsonValue& manifest) {
    JsonArray layers;
    if (manifest.is_object() && manifest.contains("layers")) {
        JsonValue _ml = manifest.get("layers");
        for (auto& item : _ml.as_array()) {
            JsonValue l(JsonObject{});
            l.set("id", item.get("id"));
            l.set("label", item.get("label"));
            std::string file = item.contains("file") ? item.get("file").as_string() : std::string();
            l.set("file", file.empty() ? JsonValue(nullptr) : JsonValue("maps/" + file));
            l.set("group", item.get("group"));
            l.set("order", item.get("order"));
            bool def = false;
            if (item.contains("button") && item.get("button").is_object()) {
                JsonValue btn = item.get("button");
                if (btn.contains("default") && btn.get("default").is_bool()) def = btn.get("default").as_bool();
            }
            l.set("default", def);
            layers.push_back(l);
        }
    }
    JsonValue payload(JsonObject{});
    payload.set("schema","planet.layers/1");
    payload.set("layers", layers);
    std::string text = worldsim::dump(payload, -1) + "\n";
    std::filesystem::path p = maps / "layers.json";
    {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << text; out.close();
    }
    JsonValue result(JsonObject{});
    result.set("file", "maps/layers.json");
    result.set("bytes", (int)text.size());
    result.set("layers", (int)layers.size());
    return result;
}

inline VectorWriterResult writeVectorPipelineArtifacts(
    const std::filesystem::path& maps, const VectorWriterInput& input,
    const std::string& seed, const std::string& rng,
    const std::optional<double>& currents_seed_step = std::nullopt) {

    if (!input.graph) throw std::runtime_error("graph required");
    const DomainGraph& graph = *input.graph;

    auto climate = writeVectorClimatePolygons(maps, graph, input);
    auto wind = writeVectorWind(maps, graph, input);
    auto currents = writeVectorCurrentsLines(maps, graph, input, currents_seed_step);
    auto tempJson = writeVectorTemperatureAnnualJson(maps, graph, input);

    std::vector<JsonValue> extra;
    extra.insert(extra.end(), climate.first.begin(), climate.first.end());
    extra.insert(extra.end(), wind.second.begin(), wind.second.end());
    extra.push_back(currents.second);

    JsonValue overlays = writeVectorOverlays(maps, seed, rng, extra);
    JsonValue manifest = buildManifest(seed, rng, maps, extra);
    JsonValue layersJson = writeLayersJson(maps, manifest);

    VectorWriterResult res;
    res.engine = "vector";
    res.version = VECTOR_WRITERS_VERSION;
    res.windField = wind.first;
    res.climatePolygons = climate.second;
    res.currentsLines = currents.first;
    res.overlays = overlays;
    res.layersJson = layersJson;
    std::vector<std::string> ids;
    for (auto& l : extra) if (l.contains("id")) ids.push_back(l.get("id").as_string());
    res.layers = ids;
    if (tempJson.has_value()) {
        JsonValue tj = *tempJson;
        // attach geojson ref
        for (auto& b : climate.second) {
            if (b.contains("variable") && b.get("variable").as_string() == "temperature") {
                JsonValue geo(JsonObject{});
                geo.set("file", b.get("file"));
                geo.set("features", b.get("features"));
                geo.set("bytes", b.get("bytes"));
                tj.set("geojson", geo);
                break;
            }
        }
        res.temperatureField = tj;
    }
    return res;
}

// overload for positional currents_seed_step double
inline VectorWriterResult writeVectorPipelineArtifacts(
    const std::filesystem::path& maps, const VectorWriterInput& input,
    const std::string& seed, const std::string& rng,
    double currents_seed_step) {
    return writeVectorPipelineArtifacts(maps, input, seed, rng, std::optional<double>(currents_seed_step));
}

} // namespace riftfall::sgm::exporters