#pragma once

// [G] Порт planetgen/svgout.py.
// Namespace: riftfall::sgm::gen. C++20.

#include "riftfall/sgm/gen/torus.hpp"
#include "riftfall/sgm/gen/plates.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

constexpr int PRECISION = 3;

inline std::string num(double value) {
    if (std::fabs(value) < 0.5 * std::pow(10.0, -PRECISION)) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", PRECISION, value);
    std::string text = buf;
    if (text.find('.') != std::string::npos) {
        while (!text.empty() && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
    }
    return text;
}

inline std::string path_d(const Polygon& polygon) {
    if (polygon.size() < 3) return "";
    std::vector<std::string> parts;
    parts.push_back("M " + num(polygon[0].first) + "," + num(polygon[0].second));
    for (size_t i = 1; i < polygon.size(); ++i) {
        parts.push_back("L " + num(polygon[i].first) + "," + num(polygon[i].second));
    }
    parts.push_back("Z");
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += " ";
        out += parts[i];
    }
    return out;
}

inline std::string header(double width, double height, const std::string& title, long long seed = 0, const std::string& algorithm = "") {
    std::string origin;
    if (!algorithm.empty()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)seed);
        // Python uses seed:#x (lowercase hex with 0x). Ensure lowercase:
        std::string hex = buf;
        // buf already 0x... lowercase from %llx
        origin = " data-seed=\"" + hex + "\" data-rng=\"" + algorithm + "\"";
    }
    return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n") +
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + num(width) + " " + num(height) + "\" " +
        "width=\"" + num(width) + "\" height=\"" + num(height) + "\"" + origin + ">\n" +
        "  <title>" + title + "</title>\n";
}

// CamelCase alias for header? not needed.

const std::map<std::string, std::string> CRUST_COLORS = {
    {"continental", "#6f9e5a"},
    {"oceanic", "#2f6f9f"},
    {"mixed", "#8a8f7a"},
};

inline std::string plate_group(const Plate& plate, const std::string& indent = "  ") {
    std::string fill = "#999999";
    auto it = CRUST_COLORS.find(plate.crust);
    if (it != CRUST_COLORS.end()) fill = it->second;
    std::string attrs = "data-class=\"plate\" data-plate=\"" + std::to_string(plate.plate_id) + "\" data-crust=\"" + plate.crust + "\" " +
        "data-pole-lat=\"" + num(plate.pole_lat) + "\" data-pole-lon=\"" + num(plate.pole_lon) + "\" " +
        "data-omega-deg-my=\"" + num(plate.omega_deg_my) + "\"";
    std::string out = indent + "<g " + attrs + ">\n";
    const auto& cells = (plate.outline.empty() ? plate.cells : plate.outline);
    for (const auto& cell : cells) {
        std::string d = path_d(cell);
        if (!d.empty()) {
            out += indent + "  <path fill=\"" + fill + "\" stroke=\"#101820\" stroke-width=\"0.6\" d=\"" + d + "\"/>\n";
        }
    }
    out += indent + "</g>";
    // Python joins lines with \n and no trailing newline per group? It returns "\n".join(lines). We'll match: lines joined by \n. Our out has \n after each line except last? Let's rebuild cleanly.
    std::vector<std::string> lines;
    lines.push_back(indent + "<g " + attrs + ">");
    for (const auto& cell : cells) {
        std::string d = path_d(cell);
        if (!d.empty()) {
            lines.push_back(indent + "  <path fill=\"" + fill + "\" stroke=\"#101820\" stroke-width=\"0.6\" d=\"" + d + "\"/>");
        }
    }
    lines.push_back(indent + "</g>");
    std::string res;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) res += "\n";
        res += lines[i];
    }
    return res;
}

// PALETTE
struct PaletteEntry { double height; std::string color; };
inline const std::vector<PaletteEntry>& PALETTE() {
    static std::vector<PaletteEntry> p = {
        {-11000.0, "#04101f"}, {-6000.0, "#071d36"}, {-4500.0, "#0b2743"}, {-3000.0, "#123a5e"},
        {-1800.0, "#1a527c"}, {-900.0, "#256b95"}, {-300.0, "#3a8aad"}, {-60.0, "#63b0c6"},
        {0.0, "#6fae55"}, {300.0, "#8cbb4e"}, {700.0, "#b9c247"}, {1100.0, "#dfdf3f"},
        {1600.0, "#f5c63a"}, {2100.0, "#f7a233"}, {2700.0, "#f2792c"}, {3300.0, "#ec5226"},
        {4000.0, "#e2331f"}, {4700.0, "#d92318"}, {5200.0, "#cf1a14"},
    };
    return p;
}

inline std::tuple<int,int,int> _rgb(const std::string& hex_color) {
    std::string v = hex_color;
    if (!v.empty() && v[0] == '#') v.erase(v.begin());
    int r = std::stoi(v.substr(0,2), nullptr, 16);
    int g = std::stoi(v.substr(2,2), nullptr, 16);
    int b = std::stoi(v.substr(4,2), nullptr, 16);
    return {r,g,b};
}

inline std::string _color_at(double height) {
    const auto& P = PALETTE();
    if (height <= P.front().height) return P.front().color;
    if (height >= P.back().height) return P.back().color;
    for (size_t i = 0; i + 1 < P.size(); ++i) {
        double low = P[i].height;
        std::string low_color = P[i].color;
        double high = P[i+1].height;
        std::string high_color = P[i+1].color;
        if (low <= height && height <= high) {
            double t = (high > low) ? (height - low) / (high - low) : 0.0;
            auto a = _rgb(low_color);
            auto b = _rgb(high_color);
            int r = (int)std::round(std::get<0>(a) + (std::get<0>(b) - std::get<0>(a)) * t);
            int g = (int)std::round(std::get<1>(a) + (std::get<1>(b) - std::get<1>(a)) * t);
            int bl = (int)std::round(std::get<2>(a) + (std::get<2>(b) - std::get<2>(a)) * t);
            char buf[16];
            std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, bl);
            return buf;
        }
    }
    return P.back().color;
}

inline std::string band_color(double low) { return _color_at(low); }
inline std::string band_color_exact(double height) { return _color_at(height); }

inline std::string band_group(double low, double high, const std::vector<std::tuple<double,double,double,double>>& rects, double scale_x, double scale_y, const std::string& indent = "  ") {
    // rects as vector of tuple x0,y0,x1,y1
    std::vector<std::string> parts;
    for (const auto& r : rects) {
        double x0 = std::get<0>(r), y0 = std::get<1>(r), x1 = std::get<2>(r), y1 = std::get<3>(r);
        parts.push_back(
            "M " + num(x0*scale_x) + "," + num(y0*scale_y) + " " +
            "L " + num(x1*scale_x) + "," + num(y0*scale_y) + " " +
            "L " + num(x1*scale_x) + "," + num(y1*scale_y) + " " +
            "L " + num(x0*scale_x) + "," + num(y1*scale_y) + " Z");
    }
    // But Python builds parts as separate strings then " ".join(parts). We'll join with space.
    std::string joined;
    for (size_t i=0;i<parts.size();++i){ if(i) joined+=" "; joined+=parts[i]; }
    if (parts.empty()) return "";
    std::string attrs = "data-class=\"elevation-band\" data-min-m=\"" + num(low) + "\" data-max-m=\"" + num(high) + "\"";
    return indent + "<g " + attrs + ">\n" +
           indent + "  <path fill=\"" + band_color(low) + "\" stroke=\"none\" d=\"" + joined + "\"/>\n" +
           indent + "</g>";
}

// Overload: rects as vector<array<double,4>> or vector<vector<double>>? We'll also provide a generic? Tests will use one. Let's provide vector<vector<double>>.
inline std::string band_group(double low, double high, const std::vector<std::vector<double>>& rects, double scale_x, double scale_y, const std::string& indent = "  ") {
    std::vector<std::tuple<double,double,double,double>> r2;
    for (const auto& r : rects) {
        if (r.size() >= 4) r2.push_back({r[0],r[1],r[2],r[3]});
    }
    return band_group(low, high, r2, scale_x, scale_y, indent);
}

inline std::string band_polygons_group(double low, double high, const std::vector<std::vector<std::vector<std::pair<double,double>>>>& polygons, const std::string& indent = "  ") {
    // polygons: vector of polygon, each polygon vector of rings, each ring vector of (lon,lat) points
    std::vector<std::string> parts;
    for (const auto& polygon : polygons) {
        for (const auto& ring : polygon) {
            if (ring.size() < 3) continue;
            bool first = true;
            for (const auto& pt : ring) {
                std::string cmd = first ? "M" : "L";
                parts.push_back(cmd + " " + num(pt.first + 180.0) + "," + num(90.0 - pt.second));
                first = false;
            }
            parts.push_back("Z");
        }
    }
    // Python: parts list contains strings like "M x,y" then "L..." then "Z"; joined by space.
    std::string joined;
    for (size_t i=0;i<parts.size();++i){ if(i) joined+=" "; joined+=parts[i]; }
    if (parts.empty()) return "";
    std::string attrs = "data-class=\"elevation-band\" data-min-m=\"" + num(low) + "\" data-max-m=\"" + num(high) + "\"";
    return indent + "<g " + attrs + ">\n" +
           indent + "  <path fill=\"" + band_color(low) + "\" fill-rule=\"evenodd\" stroke=\"none\" " +
           "d=\"" + joined + "\"/>\n" +
           indent + "</g>";
}

// band_polygons_group overload: polygons as vector<vector<Point>>? Python polygons is list of polygons, each polygon list of rings? Actually band_polygons_group(polygons) where polygons likely list of rings? Let's check cli usage.
// We'll also provide overload accepting vector<vector<Point>> (each polygon one ring) 
inline std::string band_polygons_group(double low, double high, const std::vector<std::vector<Point>>& polygons, const std::string& indent = "  ") {
    std::vector<std::vector<std::vector<std::pair<double,double>>>> wrapped;
    for (const auto& poly : polygons) {
        std::vector<std::vector<std::pair<double,double>>> rings;
        rings.push_back(poly);
        wrapped.push_back(rings);
    }
    return band_polygons_group(low, high, wrapped, indent);
}

inline std::string river_path(const std::vector<std::pair<double,double>>& nodes, double width_m, double depth_m, double scale_x, double scale_y, const std::string& indent = "  ") {
    if (nodes.size() < 2) return "";
    std::vector<std::pair<double,double>> coords;
    for (const auto& nd : nodes) coords.push_back({nd.first*scale_x, nd.second*scale_y});
    for (int iter=0; iter<2; ++iter) {
        if (coords.size() < 3) break;
        std::vector<std::pair<double,double>> smoothed;
        smoothed.push_back(coords.front());
        for (size_t i=0;i+1<coords.size();++i) {
            const auto& a = coords[i];
            const auto& b = coords[i+1];
            smoothed.push_back({a.first + (b.first-a.first)*0.25, a.second + (b.second-a.second)*0.25});
            smoothed.push_back({a.first + (b.first-a.first)*0.75, a.second + (b.second-a.second)*0.75});
        }
        smoothed.push_back(coords.back());
        coords = smoothed;
    }
    std::string d = "M ";
    for (size_t i=0;i<coords.size();++i) {
        if (i) d += " L ";
        d += num(coords[i].first) + "," + num(coords[i].second);
    }
    std::vector<std::string> widths, depths;
    for (size_t i=0;i<coords.size();++i) { widths.push_back(num(width_m)); depths.push_back(num(depth_m)); }
    std::string wstr, dstr;
    for (size_t i=0;i<widths.size();++i){ if(i){wstr+=",";dstr+=",";} wstr+=widths[i]; dstr+=depths[i]; }
    return indent + "<path data-class=\"river\" data-flow=\"to-end\" " +
        "data-width-m=\"" + wstr + "\" data-depth-m=\"" + dstr + "\" " +
        "stroke=\"#3f8fc4\" stroke-width=\"1.1\" fill=\"none\" " +
        "stroke-linecap=\"round\" d=\"" + d + "\"/>";
}

inline std::string water_body(const std::string& kind, double cx, double cy, double height_above_ground_m, const std::string& indent = "  ") {
    std::string attrs = "data-class=\"water-body\" data-kind=\"" + kind + "\" " +
        "data-height-above-ground-m=\"" + num(height_above_ground_m) + "\"";
    return indent + "<g " + attrs + ">\n" +
           indent + "  <circle cx=\"" + num(cx) + "\" cy=\"" + num(cy) + "\" r=\"1.5\" " +
           "fill=\"#12457a\" stroke=\"#e8f4ff\" stroke-width=\"0.4\"/>\n" +
           indent + "</g>";
}

inline std::string footer() {
    return "</svg>\n";
}

// camelCase aliases
inline std::string bandColor(double low){ return band_color(low); }
inline std::string bandColorExact(double h){ return band_color_exact(h); }

} // namespace
