#pragma once

// Elevation bands on a height field (port of planetgen/bands.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Band = {a <= h < b}. Cell center is average of 4 corners.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

struct BandRect {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
};

struct Band {
    double low = 0.0;
    double high = 0.0;
    std::vector<BandRect> rects;
};

struct BandsResult {
    std::vector<Band> bands;
    std::size_t rect_count = 0;
};

inline std::vector<double> band_levels(double low, double high, double step) {
    if (step <= 0.0) {
        throw std::runtime_error("band step must be positive");
    }
    const int count = static_cast<int>((high - low) / step);
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(count) + 1);
    for (int index = 0; index < count + 1; ++index) {
        out.push_back(low + static_cast<double>(index) * step);
    }
    return out;
}

inline std::vector<double> bandLevels(double low, double high, double step) {
    return band_levels(low, high, step);
}

inline std::optional<int> band_index(double value, const std::vector<double>& levels) {
    if (levels.size() < 2) return std::nullopt;
    if (value < levels.front() || value >= levels.back()) {
        return std::nullopt;
    }
    int lo = 0;
    int hi = static_cast<int>(levels.size()) - 1;
    while (lo + 1 < hi) {
        const int middle = (lo + hi) / 2;
        if (value < levels[static_cast<std::size_t>(middle)]) {
            hi = middle;
        } else {
            lo = middle;
        }
    }
    return lo;
}

inline std::optional<int> bandIndex(double value, const std::vector<double>& levels) {
    return band_index(value, levels);
}

inline BandsResult bands_from_cells(const std::vector<std::vector<double>>& values,
                                    int nx, int ny,
                                    const std::vector<double>& levels) {
    std::map<int, std::vector<BandRect>> per_band;

    for (int j = 0; j < ny; ++j) {
        const std::vector<double>& row = values[static_cast<std::size_t>(j)];
        const std::vector<double>& below = values[static_cast<std::size_t>(j + 1)];
        std::optional<int> run_band = std::nullopt;
        int run_start = 0;
        for (int i = 0; i < nx; ++i) {
            const double center = (row[static_cast<std::size_t>(i)] +
                                   row[static_cast<std::size_t>(i + 1)] +
                                   below[static_cast<std::size_t>(i)] +
                                   below[static_cast<std::size_t>(i + 1)]) / 4.0;
            const std::optional<int> band = band_index(center, levels);
            const bool same = (band.has_value() == run_band.has_value()) &&
                              (!band.has_value() || band.value() == run_band.value());
            if (!same) {
                if (run_band.has_value()) {
                    per_band[run_band.value()].push_back(BandRect{
                        static_cast<double>(run_start), static_cast<double>(j),
                        static_cast<double>(i), static_cast<double>(j + 1)});
                }
                run_band = band;
                run_start = i;
            }
        }
        if (run_band.has_value()) {
            per_band[run_band.value()].push_back(BandRect{
                static_cast<double>(run_start), static_cast<double>(j),
                static_cast<double>(nx), static_cast<double>(j + 1)});
        }
    }

    BandsResult result;
    std::size_t total = 0;
    for (const auto& kv : per_band) {
        const int band = kv.first;
        const std::vector<BandRect>& rects = kv.second;
        Band b;
        b.low = levels[static_cast<std::size_t>(band)];
        b.high = levels[static_cast<std::size_t>(band + 1)];
        b.rects = rects;
        total += rects.size();
        result.bands.push_back(std::move(b));
    }
    result.rect_count = total;
    return result;
}

inline BandsResult bandsFromCells(const std::vector<std::vector<double>>& values,
                                  int nx, int ny,
                                  const std::vector<double>& levels) {
    return bands_from_cells(values, nx, ny, levels);
}

} // namespace riftfall::sgm::gen
