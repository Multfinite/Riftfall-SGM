// riftfall_sgm_gen: C++ planet generator CLI (vector-first, std-only, no raster).
// Usage: riftfall_sgm_gen --seed 0x5eed --out out --grid 1440 720 ...
// Writes maps/*.svg, maps/*.geojson, maps/*.json, state/budget/fields/report.

#include "riftfall/sgm/gen/generate.hpp"
#include "riftfall/sgm/gen/maps.hpp"
#include "riftfall/sgm/gen/preset.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

void printHelp() {
    std::cout
        << "riftfall_sgm_gen: векторный генератор карт планеты (SVG/GeoJSON/JSON, без растра)\n"
        << "Использование:\n"
        << "  riftfall_sgm_gen --seed 0x5eed --out <dir> [--grid NX NY] [--rng pcg32]\n"
        << "                   [--export-fields annual|all|full|none] [--field-format json]\n"
        << "                   [--plates N] [--land-fraction F] [--band-step M]\n"
        << "                   [--preset FILE.json] [--set NAME=VALUE]... [--dump-params]\n"
        << "  --preset загружает тестовый пресет (schema planet.preset/1);\n"
        << "  последующие флаги CLI переопределяют значения пресета.\n";
}

[[noreturn]] void fail(const std::string& msg) {
    std::cerr << "riftfall_sgm_gen: " << msg << "\n";
    std::exit(2);
}

} // namespace

int main(int argc, char** argv) {
    using namespace riftfall::sgm;

    gen::GenerateOptions opt;
    gen::PlanetParams params;
    std::string out_dir = "out";
    bool dump_params = false;

    // Pre-scan: --preset is applied first so explicit CLI flags always override it.
    std::string preset_path;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--preset") {
            if (i + 1 >= argc) fail("missing value for --preset");
            preset_path = argv[++i];
        }
    }
    if (!preset_path.empty()) {
        try {
            const auto lp = gen::load_preset(preset_path);
            opt = lp.options;
            params = lp.params;
        } catch (const std::exception& e) {
            fail(std::string("--preset: ") + e.what());
        }
    }

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* flag) -> std::string {
            if (i + 1 >= argc) fail(std::string("missing value for ") + flag);
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h") {
            printHelp();
            return 0;
        } else if (arg == "--seed") {
            try {
                opt.seed = gen::parse_seed(next("--seed"));
            } catch (const std::exception& e) {
                fail(std::string("--seed: ") + e.what());
            }
        } else if (arg == "--out") {
            out_dir = next("--out");
        } else if (arg == "--grid") {
            const int nx = std::stoi(next("--grid"));
            const int ny = std::stoi(next("--grid"));
            params.grid = {nx, ny};
        } else if (arg == "--rng") {
            opt.algorithm = next("--rng");
        } else if (arg == "--export-fields") {
            opt.export_fields = next("--export-fields");
        } else if (arg == "--field-format") {
            opt.field_format = next("--field-format");
        } else if (arg == "--plates") {
            const int n = std::stoi(next("--plates"));
            params.plates_min = n;
            params.plates_max = n;
        } else if (arg == "--land-fraction") {
            params.land_fraction = std::stod(next("--land-fraction"));
        } else if (arg == "--band-step") {
            params.band_step_m = std::stod(next("--band-step"));
        } else if (arg == "--dump-params") {
            dump_params = true;
        } else if (arg == "--preset") {
            (void)next("--preset"); // already applied in pre-scan
        } else if (arg == "--set") {
            const std::string kv = next("--set");
            const std::size_t eq = kv.find('=');
            if (eq == std::string::npos) fail("--set: ожидается ИМЯ=ЗНАЧЕНИЕ, получено " + kv);
            const std::string name = kv.substr(0, eq);
            const std::string raw = kv.substr(eq + 1);
            if (name.rfind("plugin.", 0) == 0) {
                params.plugin_overrides.push_back(kv);
            } else {
                try {
                    params.set_field(name, raw);
                } catch (const std::exception& e) {
                    fail(std::string("--set: ") + e.what());
                }
            }
        } else {
            std::cerr << "riftfall_sgm_gen: неизвестный аргумент: " << arg << "\n";
            printHelp();
            return 2;
        }
    }

    if (dump_params) {
        std::cout << worldsim::dump(params.to_dict(), 2) << "\n";
        return 0;
    }

    try {
        const auto res = gen::generate(std::filesystem::path(out_dir), params, opt);
        std::cout << "готово: " << (std::filesystem::path(out_dir) / "report.json").string() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "riftfall_sgm_gen: ошибка: " << e.what() << "\n";
        return 1;
    }
}
