#pragma once
// [G] Climate field export (geo state-backed slices marked but not resolved here).
// Adapts planetgen/field_export.py to C++ std-only, header-only, inline.

#include "riftfall/sgm/worldsim/json_lite.hpp"
#include "riftfall/sgm/climate/albedo.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::exporters {

struct FieldRegistryEntry {
    std::string fieldId;
    std::string kind;
    std::string units;
    std::string source;
    std::string scope; // always | months | all
    int month = 0;     // 1..12 for monthly, else 0
    std::string stateLayer;
    std::string stateField;
    bool proxy = false;
    std::string precisionNote;
};

struct FieldContextInput {
    int nx = 0;
    int ny = 0;
    std::vector<double> height_m; // ny*nx
    std::vector<std::uint8_t> water; // ny*nx
    std::vector<double> lat; // ny

    std::vector<double> insolation_annual; // ny*nx
    std::vector<double> insolation_monthly; // 12*ny*nx
    std::vector<double> temperature_c; // ny*nx

    std::vector<double> t_sfc; // ny*nx
    std::vector<double> t_month; // 12*ny*nx

    std::vector<double> precip_mm_year;
    std::vector<double> evap_mm_year;
    std::vector<double> moisture_w;
    std::vector<double> cloudiness;
    std::vector<double> p_ls_mm_year; // optional
    std::vector<double> p_conv_mm_year; // optional
    std::vector<double> p_oro_mm_year; // optional
    std::vector<double> rh; // optional
    std::vector<double> q_sat; // optional
    std::vector<double> w_sat; // optional
    std::vector<double> e_s; // optional

    std::vector<double> wind_u;
    std::vector<double> wind_v;
    std::vector<double> wind_u_month; // 12*ny*nx
    std::vector<double> wind_v_month; // 12*ny*nx
    std::vector<double> geopotential_m; // optional
    std::vector<double> t_anomaly; // optional
    std::vector<double> wind_kind; // optional
    std::vector<double> wind_psi; // optional (grid-only)

    std::vector<double> ocean_u;
    std::vector<double> ocean_v;
    std::vector<double> ocean_u_wind;
    std::vector<double> ocean_v_wind;
    std::vector<double> ocean_u_th;
    std::vector<double> ocean_v_th;
    std::vector<double> t_ocean;
    std::vector<double> salinity_ppt;
    std::vector<double> ocean_t_anomaly; // optional
    std::vector<double> current_kind; // optional
    std::vector<double> ocean_psi; // optional
    std::vector<double> zeta_tau; // optional

    std::vector<int> koppen;
    std::vector<int> biome_id;
    std::vector<double> aridity;
    std::vector<double> p_th;
    std::vector<double> mat;
    std::vector<double> t_max;
    std::vector<double> t_min;
    std::vector<double> p_ann;

    bool has_ice = false;
    std::vector<double> ice_fraction_annual;
    std::vector<double> ice_thickness_annual;
    std::vector<std::uint8_t> ice_bridge_mask_annual;
    std::vector<std::uint8_t> ice_flow_mask_annual;
    std::vector<double> ice_fraction_month; // 12*ny*nx
    std::vector<double> ice_thickness_month; // 12*ny*nx
    std::vector<std::uint8_t> ice_bridge_mask_month; // 12*ny*nx
    std::vector<std::uint8_t> ice_flow_mask_month; // 12*ny*nx

    std::vector<double> precip_month; // 12*ny*nx

    // surface corrections slices (optional)
    std::vector<double> a_season;   // ny*nx
    std::vector<double> f_c;        // ny*nx
    std::vector<double> d_coast_km; // ny*nx

    // spin.velocity parameters (planet rotation; defaults match PlanetParams)
    bool has_params = true;
    double rotation_period_seconds = 86400.0;
    double rotation_axis_tilt_deg = 0.0;
    double rotation_axis_azimuth_deg = 0.0;
    bool rotation_retrograde = false;
    double planet_radius_km = 9556.5;

    std::uint64_t seed = 0;
    std::string rng = "pcg32";
    int climateVersion = 1;
    double vector_lat_clamp_deg = 90.0;
    std::string epoch;

    const worldsim::JsonValue* state = nullptr;
};

namespace detail {
inline std::string hexSeed64(std::uint64_t seed) {
    char buf[64]; std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(seed));
    return std::string("0x") + buf;
}
inline bool finite(const std::vector<double>& v) { for (double x : v) if (!std::isfinite(x)) return false; return true; }
inline std::size_t n2(int ny, int nx) { return static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx); }
inline const char* kFieldNanMessage = "field_export: \xd0\xb8\xd1\x81\xd1\x82\xd0\xbe\xd1\x87\xd0\xbd\xd0\xb8\xd0\xba \xd1\x81\xd0\xbe\xd0\xb4\xd0\xb5\xd1\x80\xd0\xb6\xd0\xb8\xd1\x82 NaN/inf";

struct FieldShapeError : std::runtime_error {
    explicit FieldShapeError(const std::string& what) : std::runtime_error(what) {}
};
struct FieldNanError : std::runtime_error {
    explicit FieldNanError(const std::string& what) : std::runtime_error(what) {}
};

inline std::string shapeLabel(std::size_t size, int ny, int nx) {
    if (size == static_cast<std::size_t>(ny)) return "(" + std::to_string(ny) + ",)";
    if (size == static_cast<std::size_t>(nx)) return "(" + std::to_string(nx) + ",)";
    return "(" + std::to_string(size) + ",)";
}
inline std::string shapeErrorMessage(std::size_t size, int ny, int nx) {
    return "field_export: shape " + shapeLabel(size, ny, nx) +
           " does not match grid (" + std::to_string(ny) + ", " +
           std::to_string(nx) + ") for export";
}

inline std::vector<double> grid2(const std::vector<double>& v, int ny, int nx, const std::string& name) {
    if (v.empty()) throw std::runtime_error("field_export: " + name + " unavailable/empty");
    const std::size_t n = n2(ny, nx);
    if (v.size() == n) {
        if (!finite(v)) throw FieldNanError(kFieldNanMessage);
        return v;
    }
    // Broadcast parity with field_export._to_grid: scalar (ndim 0) -> full
    // grid, zonal (ny,) -> row broadcast across lon, (nx,) -> column broadcast.
    std::vector<double> out;
    if (v.size() == 1 && n != 1) {
        out.assign(n, v[0]);
    } else if (v.size() == static_cast<std::size_t>(ny)) {
        out.resize(n);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                out[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i)] =
                    v[static_cast<std::size_t>(j)];
    } else if (v.size() == static_cast<std::size_t>(nx)) {
        out.resize(n);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                out[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i)] =
                    v[static_cast<std::size_t>(i)];
    } else {
        throw FieldShapeError(shapeErrorMessage(v.size(), ny, nx));
    }
    if (!finite(out)) throw FieldNanError(kFieldNanMessage);
    return out;
}
inline std::vector<double> monthSlice(const std::vector<double>& v, int monthIndex, int ny, int nx, const std::string& name) {
    const std::size_t n = n2(ny,nx);
    if (v.size() != 12*n) throw std::runtime_error("field_export: " + name + " monthly shape mismatch");
    std::vector<double> out(n); std::copy(v.begin() + static_cast<std::ptrdiff_t>(monthIndex*n), v.begin() + static_cast<std::ptrdiff_t>((monthIndex+1)*n), out.begin());
    if (!finite(out)) throw FieldNanError(kFieldNanMessage);
    return out;
}
inline std::vector<std::uint8_t> maskGrid2(const std::vector<std::uint8_t>& v, int ny, int nx, const std::string& name) {
    if (v.empty()) throw std::runtime_error("field_export: " + name + " unavailable/empty");
    const std::size_t n = n2(ny,nx);
    if (v.size() == n) return v;
    std::vector<std::uint8_t> out;
    if (v.size() == 1 && n != 1) {
        out.assign(n, v[0]);
    } else if (v.size() == static_cast<std::size_t>(ny)) {
        out.resize(n);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                out[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i)] =
                    v[static_cast<std::size_t>(j)];
    } else if (v.size() == static_cast<std::size_t>(nx)) {
        out.resize(n);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                out[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i)] =
                    v[static_cast<std::size_t>(i)];
    } else {
        throw FieldShapeError(shapeErrorMessage(v.size(), ny, nx));
    }
    return out;
}
inline std::vector<std::uint8_t> monthMaskSlice(const std::vector<std::uint8_t>& v, int monthIndex, int ny, int nx, const std::string& name) {
    const std::size_t n = n2(ny,nx);
    if (v.size() != 12*n) throw std::runtime_error("field_export: " + name + " monthly shape mismatch");
    std::vector<std::uint8_t> out(n); std::copy(v.begin() + static_cast<std::ptrdiff_t>(monthIndex*n), v.begin() + static_cast<std::ptrdiff_t>((monthIndex+1)*n), out.begin()); return out; }
inline worldsim::JsonValue scalarData(const std::vector<double>& v, int ny, int nx) {
    worldsim::JsonArray rows; rows.reserve(ny);
    for (int j=0;j<ny;++j){ worldsim::JsonArray row; row.reserve(nx);
        for(int i=0;i<nx;++i){ double x=v[static_cast<std::size_t>(j)*nx+i]; row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(x)))); }
        rows.push_back(worldsim::JsonValue(std::move(row))); }
    return worldsim::JsonValue(std::move(rows)); }
inline worldsim::JsonValue scalarDataU8(const std::vector<std::uint8_t>& v, int ny, int nx) {
    worldsim::JsonArray rows; rows.reserve(ny);
    for (int j=0;j<ny;++j){ worldsim::JsonArray row; row.reserve(nx);
        for(int i=0;i<nx;++i){ row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(v[static_cast<std::size_t>(j)*nx+i])))); }
        rows.push_back(worldsim::JsonValue(std::move(row))); }
    return worldsim::JsonValue(std::move(rows)); }
inline worldsim::JsonValue scalarDataInt(const std::vector<int>& v, int ny, int nx) {
    worldsim::JsonArray rows; rows.reserve(ny);
    for (int j=0;j<ny;++j){ worldsim::JsonArray row; row.reserve(nx);
        for(int i=0;i<nx;++i){ row.push_back(worldsim::JsonValue(static_cast<double>(static_cast<float>(v[static_cast<std::size_t>(j)*nx+i])))); }
        rows.push_back(worldsim::JsonValue(std::move(row))); }
    return worldsim::JsonValue(std::move(rows)); }

inline std::string sha256Hex(const std::string& bytes) {
    static const std::uint32_t K[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u };
    auto rotr=[](std::uint32_t x, std::uint32_t n){ return (x>>n) | (x<<(32-n)); };
    std::uint64_t bitlen = static_cast<std::uint64_t>(bytes.size()) * 8ull;
    std::vector<std::uint8_t> msg(bytes.begin(), bytes.end());
    msg.push_back(0x80); while ((msg.size() % 64) != 56) msg.push_back(0x00);
    for(int i=7;i>=0;--i) msg.push_back(static_cast<std::uint8_t>((bitlen >> (i*8)) & 0xff));
    std::uint32_t h0=0x6a09e667u,h1=0xbb67ae85u,h2=0x3c6ef372u,h3=0xa54ff53au,h4=0x510e527fu,h5=0x9b05688cu,h6=0x1f83d9abu,h7=0x5be0cd19u;
    for (std::size_t off=0; off<msg.size(); off+=64) {
        std::uint32_t w[64];
        for(int i=0;i<16;++i){ std::size_t j=off + i*4; w[i] = (static_cast<std::uint32_t>(msg[j])<<24)|(static_cast<std::uint32_t>(msg[j+1])<<16)|(static_cast<std::uint32_t>(msg[j+2])<<8)|(static_cast<std::uint32_t>(msg[j+3])); }
        for(int i=16;i<64;++i){ std::uint32_t s0 = rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3); std::uint32_t s1 = rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10); w[i]=w[i-16]+s0+w[i-7]+s1; }
        std::uint32_t a=h0,b=h1,c=h2,d=h3,e=h4,f=h5,g=h6,hh=h7;
        for(int i=0;i<64;++i){ std::uint32_t S1=rotr(e,6)^rotr(e,11)^rotr(e,25); std::uint32_t ch=(e&f)^(~e&g); std::uint32_t temp1=hh+S1+ch+K[i]+w[i]; std::uint32_t S0=rotr(a,2)^rotr(a,13)^rotr(a,22); std::uint32_t maj=(a&b)^(a&c)^(b&c); std::uint32_t temp2=S0+maj; hh=g; g=f; f=e; e=d+temp1; d=c; c=b; b=a; a=temp1+temp2; }
        h0+=a; h1+=b; h2+=c; h3+=d; h4+=e; h5+=f; h6+=g; h7+=hh;
    }
    std::ostringstream oss; const std::uint32_t hs[8]={h0,h1,h2,h3,h4,h5,h6,h7}; oss.setf(std::ios::hex, std::ios::basefield); oss.fill('0');
    for(int i=0;i<8;++i){ oss.width(8); oss << hs[i]; }
    return oss.str();
}
inline std::string sha256FileHex(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary); if(!in) throw std::runtime_error("field_export: cannot open for sha256: " + p.string());
    std::ostringstream ss; ss << in.rdbuf(); return "sha256:" + sha256Hex(ss.str()); }
} // namespace detail

inline const std::vector<FieldRegistryEntry>& fieldRegistry() {
    static const std::vector<FieldRegistryEntry> R = {
        FieldRegistryEntry{"relief.height","scalar","m","SOURCE","always",0,"","",false,""},
        FieldRegistryEntry{"water.mask","scalar","1","SOURCE","always",0,"","",false,""},
        FieldRegistryEntry{"insolation.annual","scalar","W/m2","INSOLATION","always",0,"","",false,""},
        FieldRegistryEntry{"insolation.month.1","scalar","W/m2","INSOLATION","months",1,"","",false,""},
        FieldRegistryEntry{"insolation.month.2","scalar","W/m2","INSOLATION","months",2,"","",false,""},
        FieldRegistryEntry{"insolation.month.3","scalar","W/m2","INSOLATION","months",3,"","",false,""},
        FieldRegistryEntry{"insolation.month.4","scalar","W/m2","INSOLATION","months",4,"","",false,""},
        FieldRegistryEntry{"insolation.month.5","scalar","W/m2","INSOLATION","months",5,"","",false,""},
        FieldRegistryEntry{"insolation.month.6","scalar","W/m2","INSOLATION","months",6,"","",false,""},
        FieldRegistryEntry{"insolation.month.7","scalar","W/m2","INSOLATION","months",7,"","",false,""},
        FieldRegistryEntry{"insolation.month.8","scalar","W/m2","INSOLATION","months",8,"","",false,""},
        FieldRegistryEntry{"insolation.month.9","scalar","W/m2","INSOLATION","months",9,"","",false,""},
        FieldRegistryEntry{"insolation.month.10","scalar","W/m2","INSOLATION","months",10,"","",false,""},
        FieldRegistryEntry{"insolation.month.11","scalar","W/m2","INSOLATION","months",11,"","",false,""},
        FieldRegistryEntry{"insolation.month.12","scalar","W/m2","INSOLATION","months",12,"","",false,""},
        FieldRegistryEntry{"temperature.ebm_annual","scalar","degC","ENERGY_BALANCE","always",0,"","",false,""},
        FieldRegistryEntry{"temperature.annual","scalar","degC","ENERGY_BALANCE->SURFACE_CORRECTIONS","always",0,"","",false,""},
        FieldRegistryEntry{"temperature.month.1","scalar","degC","SURFACE_CORRECTIONS","months",1,"","",false,""},
        FieldRegistryEntry{"temperature.month.2","scalar","degC","SURFACE_CORRECTIONS","months",2,"","",false,""},
        FieldRegistryEntry{"temperature.month.3","scalar","degC","SURFACE_CORRECTIONS","months",3,"","",false,""},
        FieldRegistryEntry{"temperature.month.4","scalar","degC","SURFACE_CORRECTIONS","months",4,"","",false,""},
        FieldRegistryEntry{"temperature.month.5","scalar","degC","SURFACE_CORRECTIONS","months",5,"","",false,""},
        FieldRegistryEntry{"temperature.month.6","scalar","degC","SURFACE_CORRECTIONS","months",6,"","",false,""},
        FieldRegistryEntry{"temperature.month.7","scalar","degC","SURFACE_CORRECTIONS","months",7,"","",false,""},
        FieldRegistryEntry{"temperature.month.8","scalar","degC","SURFACE_CORRECTIONS","months",8,"","",false,""},
        FieldRegistryEntry{"temperature.month.9","scalar","degC","SURFACE_CORRECTIONS","months",9,"","",false,""},
        FieldRegistryEntry{"temperature.month.10","scalar","degC","SURFACE_CORRECTIONS","months",10,"","",false,""},
        FieldRegistryEntry{"temperature.month.11","scalar","degC","SURFACE_CORRECTIONS","months",11,"","",false,""},
        FieldRegistryEntry{"temperature.month.12","scalar","degC","SURFACE_CORRECTIONS","months",12,"","",false,""},
        FieldRegistryEntry{"albedo.annual","scalar","1","ALBEDO","always",0,"","",false,""},
        FieldRegistryEntry{"precipitation.annual","scalar","mm/year","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"precipitation.month.1","scalar","mm","MOISTURE","months",1,"","",false,""},
        FieldRegistryEntry{"precipitation.month.2","scalar","mm","MOISTURE","months",2,"","",false,""},
        FieldRegistryEntry{"precipitation.month.3","scalar","mm","MOISTURE","months",3,"","",false,""},
        FieldRegistryEntry{"precipitation.month.4","scalar","mm","MOISTURE","months",4,"","",false,""},
        FieldRegistryEntry{"precipitation.month.5","scalar","mm","MOISTURE","months",5,"","",false,""},
        FieldRegistryEntry{"precipitation.month.6","scalar","mm","MOISTURE","months",6,"","",false,""},
        FieldRegistryEntry{"precipitation.month.7","scalar","mm","MOISTURE","months",7,"","",false,""},
        FieldRegistryEntry{"precipitation.month.8","scalar","mm","MOISTURE","months",8,"","",false,""},
        FieldRegistryEntry{"precipitation.month.9","scalar","mm","MOISTURE","months",9,"","",false,""},
        FieldRegistryEntry{"precipitation.month.10","scalar","mm","MOISTURE","months",10,"","",false,""},
        FieldRegistryEntry{"precipitation.month.11","scalar","mm","MOISTURE","months",11,"","",false,""},
        FieldRegistryEntry{"precipitation.month.12","scalar","mm","MOISTURE","months",12,"","",false,""},
        FieldRegistryEntry{"precipitation.ls_annual","scalar","mm/year","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"precipitation.conv_annual","scalar","mm/year","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"precipitation.oro_annual","scalar","mm/year","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"evaporation.annual","scalar","mm/year","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"moisture.W.annual","scalar","mm","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"moisture.rh_annual","scalar","1","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"moisture.qsat_annual","scalar","kg/kg","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"moisture.wsat_annual","scalar","mm","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"moisture.es_annual","scalar","Pa","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"cloudiness.annual","scalar","1","MOISTURE","always",0,"","",false,""},
        FieldRegistryEntry{"wind.annual","vector","m/s","WIND","always",0,"","",false,""},
        FieldRegistryEntry{"wind.month.1","vector","m/s","WIND","months",1,"","",false,""},
        FieldRegistryEntry{"wind.month.2","vector","m/s","WIND","months",2,"","",false,""},
        FieldRegistryEntry{"wind.month.3","vector","m/s","WIND","months",3,"","",false,""},
        FieldRegistryEntry{"wind.month.4","vector","m/s","WIND","months",4,"","",false,""},
        FieldRegistryEntry{"wind.month.5","vector","m/s","WIND","months",5,"","",false,""},
        FieldRegistryEntry{"wind.month.6","vector","m/s","WIND","months",6,"","",false,""},
        FieldRegistryEntry{"wind.month.7","vector","m/s","WIND","months",7,"","",false,""},
        FieldRegistryEntry{"wind.month.8","vector","m/s","WIND","months",8,"","",false,""},
        FieldRegistryEntry{"wind.month.9","vector","m/s","WIND","months",9,"","",false,""},
        FieldRegistryEntry{"wind.month.10","vector","m/s","WIND","months",10,"","",false,""},
        FieldRegistryEntry{"wind.month.11","vector","m/s","WIND","months",11,"","",false,""},
        FieldRegistryEntry{"wind.month.12","vector","m/s","WIND","months",12,"","",false,""},
        FieldRegistryEntry{"wind.psi_annual","scalar","m2/s","WIND","always",0,"","",false,""},
        FieldRegistryEntry{"wind.geopotential_annual","scalar","m","WIND","always",0,"","",false,""},
        FieldRegistryEntry{"wind.tAnomaly_annual","scalar","degC","WIND","always",0,"","",false,""},
        FieldRegistryEntry{"wind.kind","scalar","code","WIND","always",0,"","",false,""},
        FieldRegistryEntry{"currents.annual","vector","m/s","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.windDriven.annual","vector","m/s","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.thermohaline.annual","vector","m/s","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.psi_annual","scalar","m2/s","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.zetaTau_annual","scalar","1/s","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.tOcean_annual","scalar","degC","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.tAnomaly","scalar","degC","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.salinity_annual","scalar","ppt","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"currents.kind","scalar","code","OCEAN","always",0,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction","scalar","1","ICE","always",0,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m","scalar","m","ICE","always",0,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask","scalar","code","ICE","always",0,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.1","scalar","1","ICE","months",1,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.2","scalar","1","ICE","months",2,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.3","scalar","1","ICE","months",3,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.4","scalar","1","ICE","months",4,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.5","scalar","1","ICE","months",5,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.6","scalar","1","ICE","months",6,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.7","scalar","1","ICE","months",7,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.8","scalar","1","ICE","months",8,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.9","scalar","1","ICE","months",9,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.10","scalar","1","ICE","months",10,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.11","scalar","1","ICE","months",11,"","",false,""},
        FieldRegistryEntry{"ice.sea_ice_fraction.month.12","scalar","1","ICE","months",12,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.1","scalar","m","ICE","months",1,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.2","scalar","m","ICE","months",2,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.3","scalar","m","ICE","months",3,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.4","scalar","m","ICE","months",4,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.5","scalar","m","ICE","months",5,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.6","scalar","m","ICE","months",6,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.7","scalar","m","ICE","months",7,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.8","scalar","m","ICE","months",8,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.9","scalar","m","ICE","months",9,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.10","scalar","m","ICE","months",10,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.11","scalar","m","ICE","months",11,"","",false,""},
        FieldRegistryEntry{"ice.thickness_m.month.12","scalar","m","ICE","months",12,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.1","scalar","code","ICE","months",1,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.2","scalar","code","ICE","months",2,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.3","scalar","code","ICE","months",3,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.4","scalar","code","ICE","months",4,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.5","scalar","code","ICE","months",5,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.6","scalar","code","ICE","months",6,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.7","scalar","code","ICE","months",7,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.8","scalar","code","ICE","months",8,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.9","scalar","code","ICE","months",9,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.10","scalar","code","ICE","months",10,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.11","scalar","code","ICE","months",11,"","",false,""},
        FieldRegistryEntry{"ice.bridge_mask.month.12","scalar","code","ICE","months",12,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask","scalar","code","ICE","always",0,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.1","scalar","code","ICE","months",1,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.2","scalar","code","ICE","months",2,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.3","scalar","code","ICE","months",3,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.4","scalar","code","ICE","months",4,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.5","scalar","code","ICE","months",5,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.6","scalar","code","ICE","months",6,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.7","scalar","code","ICE","months",7,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.8","scalar","code","ICE","months",8,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.9","scalar","code","ICE","months",9,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.10","scalar","code","ICE","months",10,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.11","scalar","code","ICE","months",11,"","",false,""},
        FieldRegistryEntry{"ice.flow_mask.month.12","scalar","code","ICE","months",12,"","",false,""},
        FieldRegistryEntry{"classify.biome_id","scalar","code","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.koppen","scalar","code","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"biome.id","scalar","code","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.aridity","scalar","index","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.pth_mm_year","scalar","mm/year","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.mat_annual","scalar","degC","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.tmax_annual","scalar","degC","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.tmin_annual","scalar","degC","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"classify.pann_mm_year","scalar","mm/year","CLASSIFY","always",0,"","",false,""},
        FieldRegistryEntry{"surface.seasonality_a_annual","scalar","K","SURFACE_CORRECTIONS","always",0,"","",false,""},
        FieldRegistryEntry{"surface.continentality_fc","scalar","1","SURFACE_CORRECTIONS","always",0,"","",false,""},
        FieldRegistryEntry{"surface.distance_to_coast_km","scalar","km","SURFACE_CORRECTIONS","always",0,"","",false,""},
        FieldRegistryEntry{"spin.velocity","vector","m/s","VELOCITY","always",0,"","",false,""},
        FieldRegistryEntry{"geo.plate_id","scalar","code","STATE:lithosphere.plate_id","always",0,"static","lithosphere.plate_id",true,""},
        FieldRegistryEntry{"geo.seismic_potential","scalar","code","STATE:lithosphere.seismic_potential","always",0,"diagnostic","lithosphere.seismic_potential",true,""},
        FieldRegistryEntry{"geo.boundary_type","scalar","code","STATE:lithosphere.boundary_type","all",0,"diagnostic","lithosphere.boundary_type",true,""},
        FieldRegistryEntry{"geo.crust_type","scalar","code","STATE:lithosphere.crust_type","all",0,"static","lithosphere.crust_type",true,""},
        FieldRegistryEntry{"geo.crust_age_s","scalar","s","STATE:lithosphere.crust_age_s","all",0,"static","lithosphere.crust_age_s",true,"canonical uint64 seconds live in planet.state/1; slice is a float32 view"},
        FieldRegistryEntry{"geo.province_type","scalar","code","STATE:lithosphere.province_type","all",0,"static","lithosphere.province_type",true,""},
        FieldRegistryEntry{"geo.strain_rate","scalar","1/s","STATE:lithosphere.strain_rate","all",0,"diagnostic","lithosphere.strain_rate",true,""},
        FieldRegistryEntry{"geo.fault_density","scalar","km/km2","STATE:lithosphere.fault_density","all",0,"diagnostic","lithosphere.fault_density",true,""},
        FieldRegistryEntry{"geo.basin_id","scalar","code","STATE:lithosphere.basin_id","all",0,"static","lithosphere.basin_id",true,""},
        FieldRegistryEntry{"geo.basin_type","scalar","code","STATE:lithosphere.basin_type","all",0,"static","lithosphere.basin_type",true,""},
        FieldRegistryEntry{"geo.sediment_thickness_m","scalar","m","STATE:lithosphere.sediment_thickness_m","all",0,"initial","lithosphere.sediment_thickness_m",true,""},
        FieldRegistryEntry{"geo.heat_flow","scalar","W/m2","STATE:energy.heat_flow_wm2","all",0,"initial","energy.heat_flow_wm2",true,""},
        FieldRegistryEntry{"geo.lithology_class","scalar","code","STATE:lithosphere.lithology_class","all",0,"diagnostic","lithosphere.lithology_class",true,""},
        FieldRegistryEntry{"geo.ore_class","scalar","code","STATE:resources.ore_class","all",0,"diagnostic","resources.ore_class",true,""},
        FieldRegistryEntry{"geo.ore_potential","scalar","1","STATE:resources.ore_potential","all",0,"diagnostic","resources.ore_potential",true,""},
        FieldRegistryEntry{"water.river_mask","scalar","code","STATE:hydrosphere.river_mask","all",0,"static","hydrosphere.river_mask",true,""},
        FieldRegistryEntry{"water.lake_id","scalar","code","STATE:hydrosphere.lake_id","all",0,"static","hydrosphere.lake_id",true,""},
        FieldRegistryEntry{"water.river_discharge_m3s","scalar","m3/s","STATE:hydrosphere.river_discharge_m3s","all",0,"initial","hydrosphere.river_discharge_m3s",true,""},
        FieldRegistryEntry{"water.flow_direction_d4","scalar","index","STATE:hydrosphere.flow_direction_d4","all",0,"diagnostic","hydrosphere.flow_direction_d4",true,""},
        FieldRegistryEntry{"water.river_discharge_m3s_grid","scalar","m3/s","STATE:hydrosphere.river_discharge_m3s_grid","all",0,"diagnostic","hydrosphere.river_discharge_m3s_grid",true,""},
        FieldRegistryEntry{"water.drainage_flow_accum_m3_day","scalar","m3/day","STATE:hydrosphere.drainage_flow_accum_m3_day_grid","all",0,"diagnostic","hydrosphere.drainage_flow_accum_m3_day_grid",true,""},
        FieldRegistryEntry{"geo.resource_potential","scalar","1","STATE:resources.resource_potential_grid","all",0,"diagnostic","resources.resource_potential_grid",true,""},
    };
    return R;
}

inline std::string canonicalFieldId(const std::string& fieldId) {
    static const std::vector<std::pair<std::string,std::string>> aliases = {
        {"lithosphere.plate_id","geo.plate_id"},
        {"lithosphere.crust_type","geo.crust_type"},
        {"lithosphere.crust_age_s","geo.crust_age_s"},
        {"lithosphere.province_type","geo.province_type"},
        {"lithosphere.boundary_type","geo.boundary_type"},
        {"lithosphere.strain_rate","geo.strain_rate"},
        {"lithosphere.fault_density","geo.fault_density"},
        {"lithosphere.basin_id","geo.basin_id"},
        {"lithosphere.basin_type","geo.basin_type"},
        {"lithosphere.sediment_thickness_m","geo.sediment_thickness_m"},
        {"lithosphere.seismic_potential","geo.seismic_potential"},
        {"lithosphere.lithology_class","geo.lithology_class"},
        {"lithosphere.ore_class","geo.ore_class"},
        {"lithosphere.ore_potential","geo.ore_potential"},
        {"ore.enrichment_proxy","geo.ore_potential"},
        {"energy.heat_flow_wm2","geo.heat_flow"},
        {"hydrosphere.river_mask","water.river_mask"},
        {"hydrosphere.lake_id","water.lake_id"},
        {"hydrology.river_discharge_m3s","water.river_discharge_m3s"},
        {"hydrosphere.flow_direction_d4","water.flow_direction_d4"},
        {"hydrosphere.river_discharge_m3s_grid","water.river_discharge_m3s_grid"},
        {"hydrosphere.drainage_flow_accum_m3_day_grid","water.drainage_flow_accum_m3_day"},
        {"resources.resource_potential_grid","geo.resource_potential"},
    };
    for (const auto& kv : aliases) if (kv.first == fieldId) return kv.second;
    return fieldId;
}

inline const FieldRegistryEntry& registryEntry(const std::string& fieldId) {
    const std::string c = canonicalFieldId(fieldId);
    for (const auto& e : fieldRegistry()) if (e.fieldId == c) return e;
    throw std::runtime_error("unknown fieldId: " + fieldId);
}

inline std::vector<std::string> selectFieldIds(const std::string& selectionRaw) {
    std::string sel = selectionRaw;
    for (auto& c : sel) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    while(!sel.empty() && std::isspace(static_cast<unsigned char>(sel.front()))) sel.erase(sel.begin());
    while(!sel.empty() && std::isspace(static_cast<unsigned char>(sel.back()))) sel.pop_back();
    std::vector<std::string> out;
    if (sel == "none") return out;
    if (sel == "annual") { for (const auto& e : fieldRegistry()) if (e.scope == "always") out.push_back(e.fieldId); return out; }
    if (sel == "all" || sel == "full") { for (const auto& e : fieldRegistry()) out.push_back(e.fieldId); return out; }
    throw std::runtime_error("export-fields: expected annual|all|full|none, got " + selectionRaw);
}

inline bool isUnavailable(const FieldContextInput& ctx, const std::string& fieldIdRaw) {
    const std::string fieldId = canonicalFieldId(fieldIdRaw);
    if (fieldId == "ice.sea_ice_fraction") return !ctx.has_ice || ctx.ice_fraction_annual.empty();
    if (fieldId == "ice.thickness_m") return !ctx.has_ice || ctx.ice_thickness_annual.empty();
    if (fieldId == "ice.bridge_mask") return !ctx.has_ice || ctx.ice_bridge_mask_annual.empty();
    if (fieldId == "ice.flow_mask") return !ctx.has_ice || ctx.ice_flow_mask_annual.empty();
    if (fieldId.rfind("ice.sea_ice_fraction.month.", 0) == 0) return !ctx.has_ice || ctx.ice_fraction_month.empty();
    if (fieldId.rfind("ice.thickness_m.month.", 0) == 0) return !ctx.has_ice || ctx.ice_thickness_month.empty();
    if (fieldId.rfind("ice.bridge_mask.month.", 0) == 0) return !ctx.has_ice || ctx.ice_bridge_mask_month.empty();
    if (fieldId.rfind("ice.flow_mask.month.", 0) == 0) return !ctx.has_ice || ctx.ice_flow_mask_month.empty();
    if (fieldId == "precipitation.ls_annual") return ctx.p_ls_mm_year.empty();
    if (fieldId == "precipitation.conv_annual") return ctx.p_conv_mm_year.empty();
    if (fieldId == "precipitation.oro_annual") return ctx.p_oro_mm_year.empty();
    if (fieldId == "moisture.rh_annual") return ctx.rh.empty();
    if (fieldId == "moisture.qsat_annual") return ctx.q_sat.empty();
    if (fieldId == "moisture.wsat_annual") return ctx.w_sat.empty();
    if (fieldId == "moisture.es_annual") return ctx.e_s.empty();
    if (fieldId == "evaporation.annual") return ctx.evap_mm_year.empty();
    if (fieldId == "cloudiness.annual") return ctx.cloudiness.empty();
    if (fieldId == "moisture.W.annual") return ctx.moisture_w.empty();
    if (fieldId == "wind.psi_annual") return ctx.wind_psi.empty();
    if (fieldId == "wind.geopotential_annual") return ctx.geopotential_m.empty();
    if (fieldId == "wind.tAnomaly_annual") return ctx.t_anomaly.empty();
    // NOTE: parity quirk preserved from field_export.py `_is_unavailable`:
    // the source checks the non-existent id "wind.kind_annual", so "wind.kind"
    // is not reported unavailable here; buildFieldDocument turns a missing
    // wind_kind into an unavailable document with the source error reason.
    if (fieldId == "currents.psi_annual") return ctx.ocean_psi.empty();
    if (fieldId == "currents.zetaTau_annual") return ctx.zeta_tau.empty();
    if (fieldId == "currents.tAnomaly") return ctx.ocean_t_anomaly.empty();
    if (fieldId == "currents.tOcean_annual") return ctx.t_ocean.empty();
    if (fieldId == "currents.salinity_annual") return ctx.salinity_ppt.empty();
    if (fieldId == "currents.kind") return ctx.current_kind.empty();
    if (fieldId == "albedo.annual") return ctx.temperature_c.empty() || ctx.cloudiness.empty();
    if (fieldId == "surface.seasonality_a_annual") return ctx.a_season.empty();
    if (fieldId == "surface.continentality_fc") return ctx.f_c.empty();
    if (fieldId == "surface.distance_to_coast_km") return ctx.d_coast_km.empty();
    const auto& e = registryEntry(fieldId);
    if (!e.stateField.empty()) return ctx.state == nullptr;
    return false;
}

// Port of field_export.py `_field_is_ready` (struct form: empty vector == absent).
inline bool fieldIsReady(const FieldContextInput& ctx, const std::string& fieldIdRaw) {
    const std::string fieldId = canonicalFieldId(fieldIdRaw);
    const auto& e = registryEntry(fieldId);
    if (!e.stateField.empty()) return ctx.state != nullptr;
    if (fieldId == "relief.height") return !ctx.height_m.empty();
    if (fieldId == "water.mask") return !ctx.water.empty();
    if (fieldId == "spin.velocity") return ctx.has_params;
    if (fieldId == "insolation.annual") return !ctx.insolation_annual.empty();
    if (fieldId.rfind("insolation.month.", 0) == 0) return !ctx.insolation_monthly.empty();
    if (fieldId == "temperature.ebm_annual") return !ctx.temperature_c.empty();
    if (fieldId == "temperature.annual") return !ctx.t_sfc.empty();
    if (fieldId.rfind("temperature.month.", 0) == 0) return !ctx.t_month.empty();
    if (fieldId == "albedo.annual") return !ctx.temperature_c.empty() && !ctx.cloudiness.empty();
    if (fieldId == "precipitation.annual") return !ctx.precip_mm_year.empty();
    if (fieldId.rfind("precipitation.month.", 0) == 0) return !ctx.precip_month.empty();
    if (fieldId == "precipitation.ls_annual") return !ctx.p_ls_mm_year.empty();
    if (fieldId == "precipitation.conv_annual") return !ctx.p_conv_mm_year.empty();
    if (fieldId == "precipitation.oro_annual") return !ctx.p_oro_mm_year.empty();
    if (fieldId == "evaporation.annual") return !ctx.evap_mm_year.empty();
    if (fieldId == "moisture.W.annual") return !ctx.moisture_w.empty();
    if (fieldId == "moisture.rh_annual") return !ctx.rh.empty();
    if (fieldId == "moisture.qsat_annual") return !ctx.q_sat.empty();
    if (fieldId == "moisture.wsat_annual") return !ctx.w_sat.empty();
    if (fieldId == "moisture.es_annual") return !ctx.e_s.empty();
    if (fieldId == "cloudiness.annual") return !ctx.cloudiness.empty();
    if (fieldId == "wind.annual") return !ctx.wind_u.empty();
    if (fieldId.rfind("wind.month.", 0) == 0) return !ctx.wind_u_month.empty();
    if (fieldId == "wind.psi_annual") return !ctx.wind_psi.empty();
    if (fieldId == "wind.geopotential_annual") return !ctx.geopotential_m.empty();
    if (fieldId == "wind.tAnomaly_annual") return !ctx.t_anomaly.empty();
    if (fieldId == "wind.kind") return !ctx.wind_kind.empty();
    if (fieldId == "currents.annual") return !ctx.ocean_u.empty();
    if (fieldId == "currents.windDriven.annual") return !ctx.ocean_u_wind.empty();
    if (fieldId == "currents.thermohaline.annual") return !ctx.ocean_u_th.empty();
    if (fieldId == "currents.psi_annual") return !ctx.ocean_psi.empty();
    if (fieldId == "currents.zetaTau_annual") return !ctx.zeta_tau.empty();
    if (fieldId == "currents.tOcean_annual") return !ctx.t_ocean.empty();
    if (fieldId == "currents.tAnomaly") return !ctx.ocean_t_anomaly.empty();
    if (fieldId == "currents.salinity_annual") return !ctx.salinity_ppt.empty();
    if (fieldId == "currents.kind") return !ctx.current_kind.empty();
    if (fieldId == "ice.sea_ice_fraction") return ctx.has_ice && !ctx.ice_fraction_annual.empty();
    if (fieldId == "ice.thickness_m") return ctx.has_ice && !ctx.ice_thickness_annual.empty();
    if (fieldId == "ice.bridge_mask") return ctx.has_ice && !ctx.ice_bridge_mask_annual.empty();
    if (fieldId == "ice.flow_mask") return ctx.has_ice && !ctx.ice_flow_mask_annual.empty();
    if (fieldId.rfind("ice.sea_ice_fraction.month.", 0) == 0) return ctx.has_ice && !ctx.ice_fraction_month.empty();
    if (fieldId.rfind("ice.thickness_m.month.", 0) == 0) return ctx.has_ice && !ctx.ice_thickness_month.empty();
    if (fieldId.rfind("ice.bridge_mask.month.", 0) == 0) return ctx.has_ice && !ctx.ice_bridge_mask_month.empty();
    if (fieldId.rfind("ice.flow_mask.month.", 0) == 0) return ctx.has_ice && !ctx.ice_flow_mask_month.empty();
    if (fieldId == "classify.biome_id" || fieldId == "biome.id") return !ctx.biome_id.empty();
    if (fieldId == "classify.koppen") return !ctx.koppen.empty();
    if (fieldId == "classify.aridity") return !ctx.aridity.empty();
    if (fieldId == "classify.pth_mm_year") return !ctx.p_th.empty();
    if (fieldId == "classify.mat_annual") return !ctx.mat.empty();
    if (fieldId == "classify.tmax_annual") return !ctx.t_max.empty();
    if (fieldId == "classify.tmin_annual") return !ctx.t_min.empty();
    if (fieldId == "classify.pann_mm_year") return !ctx.p_ann.empty();
    if (fieldId == "surface.seasonality_a_annual") return !ctx.a_season.empty();
    if (fieldId == "surface.continentality_fc") return !ctx.f_c.empty();
    if (fieldId == "surface.distance_to_coast_km") return !ctx.d_coast_km.empty();
    return false;
}

inline std::vector<std::string> unavailableFields(const FieldContextInput& ctx, const std::string& selection) {
    std::vector<std::string> out;
    for (const auto& id : selectFieldIds(selection)) if (isUnavailable(ctx, id)) out.push_back(id);
    return out;
}
namespace detail {
inline int monthIndexFromId(const std::string& fieldId) {
    auto pos = fieldId.rfind('.');
    if (pos == std::string::npos) throw std::runtime_error("field_export: bad month field id " + fieldId);
    int m = std::stoi(fieldId.substr(pos+1));
    if (m < 1 || m > 12) throw std::runtime_error("field_export: month out of range");
    return m - 1;
}
inline worldsim::JsonValue nullDataScalar() { worldsim::JsonObject d; d.push_back({"v", worldsim::JsonValue(nullptr)}); return worldsim::JsonValue(std::move(d)); }
inline worldsim::JsonValue nullDataVector() { worldsim::JsonObject d; d.push_back({"u", worldsim::JsonValue(nullptr)}); d.push_back({"v", worldsim::JsonValue(nullptr)}); return worldsim::JsonValue(std::move(d)); }
} // namespace detail

inline std::string fieldJsonText(const worldsim::JsonValue& doc) {
    return worldsim::dump(doc, -1) + "\n";
}

inline std::string fieldFilename(const std::string& fieldId, const std::string& epoch, const std::string& fmt) {
    // Parity with field_export.field_filename: exact `fmt == 'yaml'` check,
    // any other value (including "YAML"/"JSON") yields .json.
    const std::string ext = (fmt == "yaml") ? ".yaml" : ".json";
    return fieldId + "@" + epoch + ext;
}

inline worldsim::JsonValue buildFieldDocument(const FieldContextInput& ctx, const std::string& fieldIdRaw) {
    const std::string fieldId = canonicalFieldId(fieldIdRaw);
    const auto& entry = registryEntry(fieldId);
    const int ny = ctx.ny;
    const int nx = ctx.nx;
    if (ny <= 0 || nx <= 0) throw std::runtime_error("field_export: invalid grid");

    worldsim::JsonObject grid;
    grid.push_back({"nx", worldsim::JsonValue(nx)});
    grid.push_back({"ny", worldsim::JsonValue(ny)});
    grid.push_back({"spacingDeg", worldsim::JsonValue(360.0 / nx)});
    grid.push_back({"originLon", worldsim::JsonValue(-180.0)});
    grid.push_back({"originLat", worldsim::JsonValue(90.0)});
    grid.push_back({"coverage", worldsim::JsonValue(ctx.vector_lat_clamp_deg >= 90.0 ? "sphere" : "clamped")});

    worldsim::JsonObject prov;
    prov.push_back({"seed", worldsim::JsonValue(detail::hexSeed64(ctx.seed))});
    prov.push_back({"rng", worldsim::JsonValue(ctx.rng)});
    prov.push_back({"climateVersion", worldsim::JsonValue(ctx.climateVersion)});
    prov.push_back({"producer", worldsim::JsonValue("planetgen.cli")});
    // inputsDigest: sha256(canonical {"seed":int,"rng":str,"climateVersion":int,"grid":[nx,ny]})
    {
        std::string payload = std::string("{\"climateVersion\":") + std::to_string(ctx.climateVersion) + ",\"grid\":[" + std::to_string(nx) + "," + std::to_string(ny) + "],\"rng\":\"" + ctx.rng + "\",\"seed\":" + std::to_string(static_cast<long long>(ctx.seed)) + "}";
        prov.push_back({"inputsDigest", worldsim::JsonValue("sha256:" + detail::sha256Hex(payload))});
    }
    prov.push_back({"epoch", worldsim::JsonValue(ctx.epoch)});

    auto unavailableDoc = [&](const std::string& reason) {
        worldsim::JsonObject p = prov;
        p.push_back({"unavailable", worldsim::JsonValue(true)});
        p.push_back({"reason", worldsim::JsonValue(reason)});
        worldsim::JsonObject compactGrid;
        compactGrid.push_back({"nx", worldsim::JsonValue(nx)});
        compactGrid.push_back({"ny", worldsim::JsonValue(ny)});
        worldsim::JsonObject doc;
        doc.push_back({"schema", worldsim::JsonValue("planet.field/1")});
        doc.push_back({"fieldId", worldsim::JsonValue(fieldId)});
        doc.push_back({"kind", worldsim::JsonValue(entry.kind)});
        doc.push_back({"units", worldsim::JsonValue(entry.units)});
        doc.push_back({"grid", worldsim::JsonValue(std::move(compactGrid))});
        doc.push_back({"dtype", worldsim::JsonValue("float32")});
        doc.push_back({"precision", worldsim::JsonValue("repr")});
        doc.push_back({"data", entry.kind == "vector" ? detail::nullDataVector() : detail::nullDataScalar()});
        doc.push_back({"provenance", worldsim::JsonValue(std::move(p))});
        return worldsim::JsonValue(std::move(doc));
    };

    if (isUnavailable(ctx, fieldId)) {
        return unavailableDoc("not produced by current climate source");
    }
    // Parity quirk: wind.kind is not flagged by isUnavailable (see note there),
    // but a missing wind_kind is reported as an unavailable document.
    if (fieldId == "wind.kind" && ctx.wind_kind.empty()) {
        return unavailableDoc("not produced by current climate source: 'wind_kind'");
    }

    auto makeDoc = [&](const worldsim::JsonValue& data, const std::string& kind) {
        worldsim::JsonObject doc;
        doc.push_back({"schema", worldsim::JsonValue("planet.field/1")});
        doc.push_back({"fieldId", worldsim::JsonValue(fieldId)});
        doc.push_back({"kind", worldsim::JsonValue(kind)});
        doc.push_back({"grid", worldsim::JsonValue(grid)});
        doc.push_back({"units", worldsim::JsonValue(entry.units)});
        doc.push_back({"dtype", worldsim::JsonValue("float32")});
        doc.push_back({"precision", worldsim::JsonValue("repr")});
        doc.push_back({"provenance", worldsim::JsonValue(prov)});
        doc.push_back({"data", data});
        return worldsim::JsonValue(std::move(doc));
    };

    auto scalarDoc = [&](const std::vector<double>& v) {
        auto g = detail::grid2(v, ny, nx, fieldId);
        worldsim::JsonObject d; d.push_back({"v", detail::scalarData(g, ny, nx)}); return makeDoc(worldsim::JsonValue(std::move(d)), "scalar");
    };
    auto scalarDocU8 = [&](const std::vector<std::uint8_t>& v) {
        auto g = detail::maskGrid2(v, ny, nx, fieldId);
        worldsim::JsonObject d; d.push_back({"v", detail::scalarDataU8(g, ny, nx)}); return makeDoc(worldsim::JsonValue(std::move(d)), "scalar");
    };
    auto scalarDocInt = [&](const std::vector<int>& v) {
        std::vector<double> d(v.begin(), v.end());
        auto g = detail::grid2(d, ny, nx, fieldId);
        worldsim::JsonObject dd; dd.push_back({"v", detail::scalarData(g, ny, nx)});
        return makeDoc(worldsim::JsonValue(std::move(dd)), "scalar");
    };
    auto vectorDoc = [&](const std::vector<double>& u, const std::vector<double>& v) {
        auto gu = detail::grid2(u, ny, nx, fieldId+".u");
        auto gv = detail::grid2(v, ny, nx, fieldId+".v");
        worldsim::JsonObject d; d.push_back({"u", detail::scalarData(gu, ny, nx)}); d.push_back({"v", detail::scalarData(gv, ny, nx)}); return makeDoc(worldsim::JsonValue(std::move(d)), "vector");
    };

    auto resolve = [&]() -> worldsim::JsonValue {
    // mapping
    if (fieldId == "relief.height") return scalarDoc(ctx.height_m);
    if (fieldId == "water.mask") return scalarDocU8(ctx.water);
    if (fieldId == "insolation.annual") return scalarDoc(ctx.insolation_annual);
    if (fieldId.rfind("insolation.month.",0)==0) return scalarDoc(detail::monthSlice(ctx.insolation_monthly, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId == "temperature.ebm_annual") return scalarDoc(ctx.temperature_c);
    if (fieldId == "temperature.annual") return scalarDoc(ctx.t_sfc.empty()?ctx.temperature_c:ctx.t_sfc);
    if (fieldId.rfind("temperature.month.",0)==0) return scalarDoc(detail::monthSlice(ctx.t_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId == "albedo.annual") {
        // Effective albedo (climate ALBEDO stage): surface -> smooth3x3 -> clouds.
        auto temp = detail::grid2(ctx.temperature_c, ny, nx, "albedo.annual.temperature_c");
        auto water = detail::maskGrid2(ctx.water, ny, nx, "albedo.annual.is_water");
        auto cloud = detail::grid2(ctx.cloudiness, ny, nx, "albedo.annual.cloudiness");
        auto alphaSfc = ::riftfall::sgm::climate::albedo::surfaceAlbedo(
            temp, water, ::riftfall::sgm::climate::albedo::ALBEDO_LAND_DEFAULT);
        auto alpha = ::riftfall::sgm::climate::albedo::smooth3x3(alphaSfc, ny, nx);
        auto eff = ::riftfall::sgm::climate::albedo::effectiveAlbedo(alpha, cloud);
        return scalarDoc(eff);
    }
    if (fieldId == "precipitation.annual") return scalarDoc(ctx.precip_mm_year);
    if (fieldId.rfind("precipitation.month.",0)==0) return scalarDoc(detail::monthSlice(ctx.precip_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId == "precipitation.ls_annual") return scalarDoc(ctx.p_ls_mm_year);
    if (fieldId == "precipitation.conv_annual") return scalarDoc(ctx.p_conv_mm_year);
    if (fieldId == "precipitation.oro_annual") return scalarDoc(ctx.p_oro_mm_year);
    if (fieldId == "evaporation.annual") return scalarDoc(ctx.evap_mm_year);
    if (fieldId == "moisture.W.annual") return scalarDoc(ctx.moisture_w);
    if (fieldId == "moisture.rh_annual") return scalarDoc(ctx.rh);
    if (fieldId == "moisture.qsat_annual") return scalarDoc(ctx.q_sat);
    if (fieldId == "moisture.wsat_annual") return scalarDoc(ctx.w_sat);
    if (fieldId == "moisture.es_annual") return scalarDoc(ctx.e_s);
    if (fieldId == "cloudiness.annual") return scalarDoc(ctx.cloudiness);
    if (fieldId == "wind.annual") return vectorDoc(ctx.wind_u, ctx.wind_v);
    if (fieldId.rfind("wind.month.",0)==0) { int mi=detail::monthIndexFromId(fieldId); return vectorDoc(detail::monthSlice(ctx.wind_u_month,mi,ny,nx,fieldId+".u"), detail::monthSlice(ctx.wind_v_month,mi,ny,nx,fieldId+".v")); }
    if (fieldId == "wind.psi_annual") return scalarDoc(ctx.wind_psi);
    if (fieldId == "wind.geopotential_annual") return scalarDoc(ctx.geopotential_m);
    if (fieldId == "wind.tAnomaly_annual") return scalarDoc(ctx.t_anomaly);
    if (fieldId == "wind.kind") return scalarDoc(ctx.wind_kind);
    if (fieldId == "currents.annual") return vectorDoc(ctx.ocean_u, ctx.ocean_v);
    if (fieldId == "currents.windDriven.annual") return vectorDoc(ctx.ocean_u_wind, ctx.ocean_v_wind);
    if (fieldId == "currents.thermohaline.annual") return vectorDoc(ctx.ocean_u_th, ctx.ocean_v_th);
    if (fieldId == "currents.psi_annual") return scalarDoc(ctx.ocean_psi);
    if (fieldId == "currents.zetaTau_annual") return scalarDoc(ctx.zeta_tau);
    if (fieldId == "currents.tOcean_annual") return scalarDoc(ctx.t_ocean);
    if (fieldId == "currents.tAnomaly") return scalarDoc(ctx.ocean_t_anomaly);
    if (fieldId == "currents.salinity_annual") return scalarDoc(ctx.salinity_ppt);
    if (fieldId == "currents.kind") return scalarDoc(ctx.current_kind);

    // ice
    if (fieldId == "ice.sea_ice_fraction") return scalarDoc(ctx.ice_fraction_annual);
    if (fieldId == "ice.thickness_m") return scalarDoc(ctx.ice_thickness_annual);
    if (fieldId == "ice.bridge_mask") return scalarDocU8(ctx.ice_bridge_mask_annual);
    if (fieldId == "ice.flow_mask") return scalarDocU8(ctx.ice_flow_mask_annual);
    if (fieldId.rfind("ice.sea_ice_fraction.month.",0)==0) return scalarDoc(detail::monthSlice(ctx.ice_fraction_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId.rfind("ice.thickness_m.month.",0)==0) return scalarDoc(detail::monthSlice(ctx.ice_thickness_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId.rfind("ice.bridge_mask.month.",0)==0) return scalarDocU8(detail::monthMaskSlice(ctx.ice_bridge_mask_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));
    if (fieldId.rfind("ice.flow_mask.month.",0)==0) return scalarDocU8(detail::monthMaskSlice(ctx.ice_flow_mask_month, detail::monthIndexFromId(fieldId), ny, nx, fieldId));

    // classify
    if (fieldId == "classify.biome_id" || fieldId == "biome.id") return scalarDocInt(ctx.biome_id);
    if (fieldId == "classify.koppen") return scalarDocInt(ctx.koppen);
    if (fieldId == "classify.aridity") return scalarDoc(ctx.aridity);
    if (fieldId == "classify.pth_mm_year") return scalarDoc(ctx.p_th);
    if (fieldId == "classify.mat_annual") return scalarDoc(ctx.mat);
    if (fieldId == "classify.tmax_annual") return scalarDoc(ctx.t_max);
    if (fieldId == "classify.tmin_annual") return scalarDoc(ctx.t_min);
    if (fieldId == "classify.pann_mm_year") return scalarDoc(ctx.p_ann);

    // surface corrections
    if (fieldId == "surface.seasonality_a_annual") return scalarDoc(ctx.a_season);
    if (fieldId == "surface.continentality_fc") return scalarDoc(ctx.f_c);
    if (fieldId == "surface.distance_to_coast_km") return scalarDoc(ctx.d_coast_km);
    // spin.velocity: rigid rotation v = omega x r on cell centers (port of velocity.velocity_at)
    if (fieldId == "spin.velocity") {
        if (!(ctx.rotation_period_seconds > 0.0)) throw std::runtime_error("field_export: periodSeconds must be > 0");
        const double pi = std::acos(-1.0);
        const double sign = ctx.rotation_retrograde ? -1.0 : 1.0;
        const double omega = sign * 2.0 * pi / ctx.rotation_period_seconds;
        const double tilt = ctx.rotation_axis_tilt_deg * pi / 180.0;
        const double az = ctx.rotation_axis_azimuth_deg * pi / 180.0;
        const double ax = std::sin(tilt) * std::cos(az);
        const double ay = std::sin(tilt) * std::sin(az);
        const double azv = std::cos(tilt);
        const double radiusM = ctx.planet_radius_km * 1000.0;
        std::vector<double> u(detail::n2(ny, nx), 0.0);
        std::vector<double> v(detail::n2(ny, nx), 0.0);
        for (int j = 0; j < ny; ++j) {
            const double lat = 90.0 - 180.0 * (j + 0.5) / ny;
            for (int i = 0; i < nx; ++i) {
                const double lon = -180.0 + 360.0 * (i + 0.5) / nx;
                const double lonR = lon * pi / 180.0;
                const double latR = lat * pi / 180.0;
                const double px = std::cos(latR) * std::cos(lonR);
                const double py = std::cos(latR) * std::sin(lonR);
                const double pz = std::sin(latR);
                const double rx = radiusM * px, ry = radiusM * py, rz = radiusM * pz;
                const double ox = omega * ax, oy = omega * ay, oz = omega * azv;
                const double vx = oy * rz - oz * ry;
                const double vy = oz * rx - ox * rz;
                const double vz = ox * ry - oy * rx;
                const double ex = -std::sin(lonR), ey = std::cos(lonR), ez = 0.0;
                const double nxv = -std::sin(latR) * std::cos(lonR);
                const double nyv = -std::sin(latR) * std::sin(lonR);
                const double nzv = std::cos(latR);
                const std::size_t k = static_cast<std::size_t>(j) * nx + i;
                u[k] = vx * ex + vy * ey + vz * ez;
                v[k] = vx * nxv + vy * nyv + vz * nzv;
            }
        }
        return vectorDoc(u, v);
    }

    throw std::runtime_error("field_export: unsupported fieldId in climate-only slice: " + fieldId);
    };
    try {
        return resolve();
    } catch (const detail::FieldNanError& e) {
        // Parity with field_export.build_field_document: ValueError on
        // NaN/inf becomes an unavailable document; shape errors propagate.
        return unavailableDoc(std::string("not produced by current climate source: ") + e.what());
    }
}
struct ExportedFieldInfo {
    std::string fieldId;
    std::string file;
    std::size_t bytes = 0;
    std::string sha256;
};

struct ExportReadyResult {
    std::vector<ExportedFieldInfo> written;
    std::vector<std::string> skipped;
};

inline std::string serializeField(const worldsim::JsonValue& doc, const std::string& fmtRaw = "json") {
    std::string fmt = fmtRaw.empty() ? "json" : fmtRaw;
    auto trim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    };
    trim(fmt);
    for (auto& c : fmt) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (fmt == "json") {
        return fieldJsonText(doc);
    }
    if (fmt == "yaml") {
        throw std::runtime_error("field_export: yaml format requires PyYAML; not supported in C++ port");
    }
    throw std::runtime_error("field_export: expected json|yaml, got '" + fmtRaw + "'");
}

inline ExportedFieldInfo writeFieldDocument(const std::filesystem::path& target,
                                            const worldsim::JsonValue& doc,
                                            const std::string& fmt = "json") {
    const std::string text = serializeField(doc, fmt);
    if (!target.parent_path().empty()) std::filesystem::create_directories(target.parent_path());
    std::ofstream out(target, std::ios::binary);
    if (!out) throw std::runtime_error("field_export: cannot open " + target.string());
    out << text;
    out.close();
    if (!out) throw std::runtime_error("field_export: write failed " + target.string());
    ExportedFieldInfo info;
    info.fieldId = doc.get("fieldId").as_string();
    info.file = "maps/fields/" + target.filename().generic_string();
    info.bytes = text.size();
    info.sha256 = detail::sha256FileHex(target);
    return info;
}

inline std::vector<std::pair<std::string, worldsim::JsonValue>> exportFieldDocuments(
        const FieldContextInput& ctx, const std::string& selection) {
    std::vector<std::pair<std::string, worldsim::JsonValue>> documents;
    for (const auto& fieldId : selectFieldIds(selection)) {
        if (isUnavailable(ctx, fieldId)) continue;
        try {
            documents.emplace_back(fieldId, buildFieldDocument(ctx, fieldId));
        } catch (const std::exception&) {
            if (isUnavailable(ctx, fieldId)) continue;
            throw;
        }
    }
    return documents;
}

inline ExportReadyResult exportReadyFields(const FieldContextInput& ctx,
                                           const std::string& selection,
                                           const std::filesystem::path& mapsDir,
                                           const std::string& fmt = "json",
                                           const std::optional<std::filesystem::path>& epochForName = std::nullopt) {
    (void)epochForName;
    ExportReadyResult res;
    for (const auto& fieldId : selectFieldIds(selection)) {
        if (!fieldIsReady(ctx, fieldId)) {
            if (isUnavailable(ctx, fieldId)) res.skipped.push_back(fieldId);
            continue;
        }
        worldsim::JsonValue doc;
        try {
            doc = buildFieldDocument(ctx, fieldId);
        } catch (const std::exception&) {
            // data missing in this context or unsupported in climate-only slice:
            // skip rather than fabricate or abort the remaining fields
            res.skipped.push_back(fieldId);
            continue;
        }
        const std::string fname = fieldFilename(fieldId, ctx.epoch, fmt);
        const std::filesystem::path target = mapsDir / "fields" / fname;
        ExportedFieldInfo info = writeFieldDocument(target, doc, fmt);
        res.written.push_back(std::move(info));
    }
    return res;
}

inline ExportReadyResult writeFieldDocuments(const FieldContextInput& ctx,
                                             const std::string& selection,
                                             const std::filesystem::path& mapsDir,
                                             const std::string& fmt = "json") {
    return exportReadyFields(ctx, selection, mapsDir, fmt);
}

} // namespace riftfall::sgm::exporters
