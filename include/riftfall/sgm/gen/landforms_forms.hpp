#pragma once
// [G] C++ port of planetgen/landforms/forms/*.py (literal formulas/thresholds/PRNG seeds).
#include "landforms_core.hpp"

namespace riftfall::sgm::gen::landforms {


inline Params mergeParams(Params base, const Params& overrides) {
  for (const auto& kv : overrides) base[kv.first] = kv.second;
  return base;
}

// ---- hills ----
inline Landform makeHills(const Params& overrides) {
  Params p;
  p["enabled"] = false;
  p["count"] = 18;
  p["height_m"] = 260.0;
  p["radius_deg"] = 1.8;
  p["min_height_m"] = 0.0;
  p["max_height_m"] = 1500.0;
  p["irregularity"] = 0.25;
  p = mergeParams(p, overrides);
  auto activate = [](LandformContext& ctx) -> bool {
    const int count = paramAsInt(ctx.params, "count", 18);
    const double amp = paramAsDouble(ctx.params, "height_m", 260.0);
    if (!(count > 0 && amp != 0.0)) return false;
    // candidates
    const double lo = paramAsDouble(ctx.params, "min_height_m", 0.0);
    const double hi = paramAsDouble(ctx.params, "max_height_m", 1500.0);
    const int rows = ctx.ny + 1;
    const int cols = ctx.nx + 1;
    for (int j = 0; j < rows; ++j) for (int i = 0; i < cols; ++i) { const double v = cellValue(ctx,j,i); if (lo <= v && v <= hi) return true; }
    return false;
  };
  auto apply = [](LandformContext& ctx) -> void {
    std::vector<std::pair<int,int>> pts;
    const double lo = paramAsDouble(ctx.params, "min_height_m", 0.0);
    const double hi = paramAsDouble(ctx.params, "max_height_m", 1500.0);
    const int rows = ctx.ny + 1;
    const int cols = ctx.nx + 1;
    for (int j = 0; j < rows; ++j) for (int i = 0; i < cols; ++i) { const double v = cellValue(ctx,j,i); if (lo <= v && v <= hi) pts.push_back({j,i}); }
    if (pts.empty()) { collapsePoles(ctx); return; }
    const int count = std::max(0, paramAsInt(ctx.params, "count", 18));
    const double amp = paramAsDouble(ctx.params, "height_m", 260.0);
    const double radius = std::max(0.1, paramAsDouble(ctx.params, "radius_deg", 1.8));
    const double irregularity = std::max(0.0, std::min(0.9, paramAsDouble(ctx.params, "irregularity", 0.25)));
    std::mt19937 rng(2203);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    for (int n = 0; n < count; ++n) {
      const auto [j0,i0] = pts[static_cast<size_t>(std::uniform_int_distribution<int>(0, static_cast<int>(pts.size()) - 1)(rng))];
      const auto [lat0, lon0] = latLon(ctx, j0, i0);
      struct Harm { int k; double a; double ph; };
      std::vector<Harm> harmonics;
      for (int k : {2,3,5}) harmonics.push_back({k, irregularity * 0.5 / static_cast<double>(k), uni(rng) * 2.0 * 3.141592653589793});
      const double localAmp = amp * (0.6 + uni(rng) * 0.6);
      for (int jj = 0; jj < rows; ++jj) {
        const double rowLat = 90.0 - 180.0 * static_cast<double>(jj) / static_cast<double>(ctx.ny);
        const double cosLat = std::cos(lat0 * 3.141592653589793 / 180.0);
        for (int ii = 0; ii < cols; ++ii) {
          const double rowLon = 360.0 * static_cast<double>(ii) / static_cast<double>(ctx.nx) - 180.0;
          const double dlat = rowLat - lat0;
          double dlon = std::abs(rowLon - lon0);
          dlon = std::min(dlon, 360.0 - dlon) * cosLat;
          const double dist = std::hypot(dlat, dlon);
          if (dist > radius * 1.5) continue;
          double factor = 1.0;
          if (dist > 1e-9) {
            const double az = std::atan2(dlat, dlon);
            for (const auto& h : harmonics) factor += h.a * std::sin(static_cast<double>(h.k) * az + h.ph);
          }
          const double localR = radius * std::max(0.35, factor);
          const double t = dist / localR;
          if (t < 1.0) {
            const double q = (1.0 - t * t);
            (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp * q * q;
          }
        }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("hills", p, activate, apply, "", "1.0.0", "python");
}

// ---- mountain_range ----
inline Landform makeMountainRange(const Params& overrides) {
  Params p;
  p["enabled"] = false; p["count"] = 3; p["height_m"] = 1800.0; p["length_deg"] = 28.0; p["width_deg"] = 4.0;
  p["min_lat"] = -65.0; p["max_lat"] = 65.0; p["edge_irregularity"] = 0.3;
  p = mergeParams(p, overrides);
  auto activate = [](LandformContext& ctx) -> bool {
    if (!(paramAsInt(ctx.params,"count",3) > 0 && paramAsDouble(ctx.params,"height_m",1800.0) != 0.0)) return false;
    const double minLat = paramAsDouble(ctx.params,"min_lat",-65.0);
    const double maxLat = paramAsDouble(ctx.params,"max_lat",65.0);
    for (int j=0;j<=ctx.ny;++j) {
      const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ctx.ny);
      if (!(minLat <= lat && lat <= maxLat)) continue;
      for (int i=0;i<=ctx.nx;++i) if (cellValue(ctx,j,i) > 0.0) return true;
    }
    return false;
  };
  auto apply = [](LandformContext& ctx) -> void {
    const int rows = ctx.ny + 1; const int cols = ctx.nx + 1;
    const int count = std::max(0, paramAsInt(ctx.params,"count",3));
    const double amp = paramAsDouble(ctx.params,"height_m",1800.0);
    const double length = std::max(1.0, paramAsDouble(ctx.params,"length_deg",28.0));
    const double width = std::max(0.2, paramAsDouble(ctx.params,"width_deg",4.0));
    const double irregularity = std::max(0.0, std::min(0.9, paramAsDouble(ctx.params,"edge_irregularity",0.3)));
    const double minLat = paramAsDouble(ctx.params,"min_lat",-65.0);
    const double maxLat = paramAsDouble(ctx.params,"max_lat",65.0);
    std::mt19937 rng(3301);
    std::uniform_real_distribution<double> uni(0.0,1.0);
    std::vector<std::pair<int,int>> candidates;
    for (int j=0;j<rows;++j) {
      const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ctx.ny);
      if (!(minLat <= lat && lat <= maxLat)) continue;
      for (int i=0;i<static_cast<int>((*ctx.field)[static_cast<size_t>(j)].size()); ++i) {
        if ((*ctx.field)[static_cast<size_t>(j)][static_cast<size_t>(i)] > 0.0) candidates.push_back({j,i});
      }
    }
    if (candidates.empty()) { collapsePoles(ctx); return; }
    for (int n=0;n<count;++n) {
      const auto [j0,i0] = candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0, static_cast<int>(candidates.size())-1)(rng))];
      const auto [lat0,lon0] = latLon(ctx,j0,i0);
      const double az = uni(rng) * 3.141592653589793;
      const double dirLat = std::sin(az);
      const double dirLon = std::cos(az);
      const double nLat = -dirLon;
      const double nLon = dirLat;
      struct Harm { int k; double a; double ph; }; std::vector<Harm> harmonics;
      for (int k : {1,2,3}) harmonics.push_back({k, irregularity * 0.6 / static_cast<double>(k), uni(rng) * 2.0 * 3.141592653589793});
      const double localAmp = amp * (0.7 + uni(rng) * 0.5);
      for (int jj=0;jj<rows;++jj) {
        const double rowLat = 90.0 - 180.0 * static_cast<double>(jj) / static_cast<double>(ctx.ny);
        const double cosLat = std::cos(lat0 * 3.141592653589793 / 180.0);
        for (int ii=0;ii<cols;++ii) {
          const double rowLon = 360.0 * static_cast<double>(ii) / static_cast<double>(ctx.nx) - 180.0;
          const double dlat = rowLat - lat0;
          const double dlon = wrapDlon(rowLon - lon0) * cosLat;
          const double along = dlat * dirLat + dlon * dirLon;
          const double across = dlat * nLat + dlon * nLon;
          if (std::abs(along) > length * 0.6) continue;
          const double tAlong = along / std::max(length * 0.5, 1e-9);
          const double envelope = std::max(0.0, 1.0 - tAlong * tAlong);
          if (envelope <= 0.0) continue;
          double wiggle = 0.0;
          for (const auto& h : harmonics) wiggle += h.a * width * std::sin(static_cast<double>(h.k) * 3.141592653589793 * (along / std::max(length * 0.5, 1e-9)) + h.ph);
          const double dist = std::abs(across - wiggle);
          const double localW = width * (0.7 + 0.3 * envelope);
          if (dist > localW * 2.5) continue;
          const double g = std::exp(-(dist * dist) / (2.0 * localW * localW));
          (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp * envelope * g;
        }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("mountain_range", p, activate, apply, "", "1.0.0", "python");
}
// ---- depression_basin ----
inline Landform makeDepressionBasin(const Params& overrides) {
  Params p; p["enabled"]=false; p["count"]=3; p["depth_m"]=900.0; p["radius_deg"]=6.0; p["min_height_m"]=-200.0; p["max_height_m"]=2500.0; p["rim_uplift_m"]=120.0; p["irregularity"]=0.25;
  p = mergeParams(p, overrides);
  auto activate = [](LandformContext& ctx)->bool{
    if (!(paramAsInt(ctx.params,"count",3)>0 && paramAsDouble(ctx.params,"depth_m",900.0)>0.0)) return false;
    const double lo=paramAsDouble(ctx.params,"min_height_m",-200.0), hi=paramAsDouble(ctx.params,"max_height_m",2500.0);
    for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true; }
    return false;
  };
  auto apply = [](LandformContext& ctx)->void{
    const double lo=paramAsDouble(ctx.params,"min_height_m",-200.0), hi=paramAsDouble(ctx.params,"max_height_m",2500.0);
    std::vector<std::pair<int,int>> pts; for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) pts.push_back({j,i}); }
    if(pts.empty()){ collapsePoles(ctx); return; }
    const int count=std::max(0,paramAsInt(ctx.params,"count",3)); const double depth=paramAsDouble(ctx.params,"depth_m",900.0);
    const double radius=std::max(0.2,paramAsDouble(ctx.params,"radius_deg",6.0)); const double rim=paramAsDouble(ctx.params,"rim_uplift_m",120.0);
    const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"irregularity",0.25)));
    std::mt19937 rng(4407); std::uniform_real_distribution<double> uni(0.0,1.0);
    const int rows=ctx.ny+1, cols=ctx.nx+1;
    for(int n=0;n<count;++n){
      const auto [j0,i0]=pts[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(pts.size())-1)(rng))];
      const auto [lat0,lon0]=latLon(ctx,j0,i0);
      struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{2,3,5}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793});
      const double localDepth=depth*(0.7+uni(rng)*0.5); const double localR=radius*(0.75+uni(rng)*0.5);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; double dlon=std::abs(rowLon-lon0); dlon=std::min(dlon,360.0-dlon)*cosLat; const double dist=std::hypot(dlat,dlon); if(dist>localR*1.4) continue; double factor=1.0; if(dist>1e-9){ const double az=std::atan2(dlat,dlon); for(auto& h:harmonics) factor += h.a*std::sin(static_cast<double>(h.k)*az+h.ph);} const double r=localR*std::max(0.35,factor); const double t=dist/r; if(t>=1.2) continue; const double bowl = -(std::pow(1.0-std::min(1.0,t)*std::min(1.0,t),2)); double rimTerm=0.0; if(t>=0.75 && t<=1.2){ double x=(t-0.75)/0.45; double xx=std::min(1.0,std::max(0.0,x)); rimTerm=std::sin(3.141592653589793*xx)*std::sin(3.141592653589793*xx);} (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localDepth*bowl + rim*rimTerm; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("depression_basin", p, activate, apply, "", "1.0.0", "python");
}

// ---- abyssal_hills ----
inline Landform makeAbyssalHills(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=40; p["amplitude_m"]=180.0; p["radius_deg"]=1.2; p["max_depth_m"]=-2500.0; p["min_depth_m"]=-6500.0; p["irregularity"]=0.35;
  p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{
    if(!(paramAsInt(ctx.params,"count",40)>0 && paramAsDouble(ctx.params,"amplitude_m",180.0)>0.0)) return false;
    const double minD=paramAsDouble(ctx.params,"min_depth_m",-6500.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-2500.0);
    for(int j=0;j<=ctx.ny;++j){ for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) return true; } }
    return false;
  };
  auto apply=[](LandformContext& ctx)->void{
    const double minD=paramAsDouble(ctx.params,"min_depth_m",-6500.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-2500.0);
    std::vector<std::pair<int,int>> pts; for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) pts.push_back({j,i}); }
    if(pts.empty()){ collapsePoles(ctx); return; }
    const int count=std::max(0,paramAsInt(ctx.params,"count",40)); const double amp=paramAsDouble(ctx.params,"amplitude_m",180.0); const double radius=std::max(0.1,paramAsDouble(ctx.params,"radius_deg",1.2)); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"irregularity",0.35)));
    std::mt19937 rng(5519); std::uniform_real_distribution<double> uni(0.0,1.0); const int rows=ctx.ny+1, cols=ctx.nx+1;
    for(int n=0;n<count;++n){ const auto [j0,i0]=pts[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(pts.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double localAmp = amp * (uni(rng)*2.0 - 1.0); struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{2,3}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793});
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; double dlon=std::abs(rowLon-lon0); dlon=std::min(dlon,360.0-dlon)*cosLat; const double dist=std::hypot(dlat,dlon); if(dist>radius*1.4) continue; double factor=1.0; if(dist>1e-9){ const double azm=std::atan2(dlat,dlon); for(auto& h:harmonics) factor+=h.a*std::sin(static_cast<double>(h.k)*azm+h.ph);} const double r=radius*std::max(0.35,factor); const double t=dist/r; if(t<1.0){ (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp * (1.0 - t*t); } }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("abyssal_hills", p, activate, apply, "", "1.0.0", "python");
}
// ---- mid_ocean_ridge ----
inline Landform makeMidOceanRidge(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=2; p["height_m"]=1200.0; p["length_deg"]=50.0; p["width_deg"]=5.0; p["max_depth_m"]=-1200.0; p["min_depth_m"]=-5500.0; p["axial_valley_depth_m"]=200.0; p["edge_irregularity"]=0.25;
  p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{
    if(!(paramAsInt(ctx.params,"count",2)>0 && paramAsDouble(ctx.params,"height_m",1200.0)!=0.0)) return false;
    const double minD=paramAsDouble(ctx.params,"min_depth_m",-5500.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-1200.0);
    for(int j=0;j<=ctx.ny;++j){ for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) return true; } }
    return false;
  };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const int count=std::max(0,paramAsInt(ctx.params,"count",2)); const double amp=paramAsDouble(ctx.params,"height_m",1200.0);
    const double length=std::max(1.0,paramAsDouble(ctx.params,"length_deg",50.0)); const double width=std::max(0.2,paramAsDouble(ctx.params,"width_deg",5.0)); const double axial=paramAsDouble(ctx.params,"axial_valley_depth_m",200.0);
    const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.25)));
    const double minD=paramAsDouble(ctx.params,"min_depth_m",-5500.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-1200.0);
    std::mt19937 rng(6611); std::uniform_real_distribution<double> uni(0.0,1.0);
    std::vector<std::pair<int,int>> candidates; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) candidates.push_back({j,i}); }
    if(candidates.empty()){ collapsePoles(ctx); return; }
    for(int n=0;n<count;++n){ const auto [j0,i0]=candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double az=uni(rng)*3.141592653589793; const double dirLat=std::sin(az), dirLon=std::cos(az); const double nLat=-dirLon, nLon=dirLat;
      struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{1,2,4}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localAmp=amp*(0.8+uni(rng)*0.4);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; if(std::abs(along)>length*0.6) continue; const double tAlong=along/std::max(length*0.5,1e-9); const double envelope=std::max(0.0,1.0-tAlong*tAlong); if(envelope<=0.0) continue; double wiggle=0.0; for(auto& h:harmonics) wiggle += h.a*width*std::sin(static_cast<double>(h.k)*3.141592653589793*tAlong+h.ph); const double dist=std::abs(across-wiggle); const double localW=width*(0.7+0.3*envelope); if(dist>localW*3.0) continue; const double g=std::exp(-(dist*dist)/(2.0*localW*localW)); const double crest=std::exp(-(dist*dist)/(2.0*(localW*0.2)*(localW*0.2))); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp*envelope*g - axial*envelope*crest*0.3; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("mid_ocean_ridge", p, activate, apply, "", "1.0.0", "python");
}

// ---- trench ----
inline Landform makeTrench(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=2; p["depth_m"]=2500.0; p["length_deg"]=35.0; p["width_deg"]=2.0; p["max_depth_m"]=-1500.0; p["min_depth_m"]=-7000.0; p["edge_irregularity"]=0.2; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",2)>0 && paramAsDouble(ctx.params,"depth_m",2500.0)>0.0)) return false; const double minD=paramAsDouble(ctx.params,"min_depth_m",-7000.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-1500.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const int count=std::max(0,paramAsInt(ctx.params,"count",2)); const double depth=paramAsDouble(ctx.params,"depth_m",2500.0); const double length=std::max(1.0,paramAsDouble(ctx.params,"length_deg",35.0)); const double width=std::max(0.1,paramAsDouble(ctx.params,"width_deg",2.0)); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.2))); const double minD=paramAsDouble(ctx.params,"min_depth_m",-7000.0), maxD=paramAsDouble(ctx.params,"max_depth_m",-1500.0);
    std::mt19937 rng(7723); std::uniform_real_distribution<double> uni(0.0,1.0); std::vector<std::pair<int,int>> candidates; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(minD<=v && v<=maxD) candidates.push_back({j,i}); } if(candidates.empty()){ collapsePoles(ctx); return; }
    for(int n=0;n<count;++n){ const auto [j0,i0]=candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double az=uni(rng)*3.141592653589793; const double dirLat=std::sin(az), dirLon=std::cos(az); const double nLat=-dirLon, nLon=dirLat; struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{1,2,3}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localDepth=depth*(0.75+uni(rng)*0.5);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; if(std::abs(along)>length*0.6) continue; const double tAlong=along/std::max(length*0.5,1e-9); const double envelope=std::max(0.0,1.0-tAlong*tAlong); if(envelope<=0.0) continue; double wiggle=0.0; for(auto& h:harmonics) wiggle += h.a*width*std::sin(static_cast<double>(h.k)*3.141592653589793*tAlong+h.ph); const double dist=std::abs(across-wiggle); const double localW=width*(0.7+0.3*envelope); if(dist>localW*2.5) continue; const double g=std::exp(-(dist*dist)/(2.0*localW*localW)); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] -= localDepth*envelope*g; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("trench", p, activate, apply, "", "1.0.0", "python");
}

// ---- rift ----
inline Landform makeRift(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=2; p["depth_m"]=700.0; p["length_deg"]=25.0; p["width_deg"]=2.5; p["min_height_m"]=-4000.0; p["max_height_m"]=2000.0; p["shoulder_uplift_m"]=150.0; p["edge_irregularity"]=0.25; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",2)>0 && paramAsDouble(ctx.params,"depth_m",700.0)>0.0)) return false; const double lo=paramAsDouble(ctx.params,"min_height_m",-4000.0), hi=paramAsDouble(ctx.params,"max_height_m",2000.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const int count=std::max(0,paramAsInt(ctx.params,"count",2)); const double depth=paramAsDouble(ctx.params,"depth_m",700.0); const double length=std::max(1.0,paramAsDouble(ctx.params,"length_deg",25.0)); const double width=std::max(0.1,paramAsDouble(ctx.params,"width_deg",2.5)); const double shoulder=paramAsDouble(ctx.params,"shoulder_uplift_m",150.0); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.25))); const double lo=paramAsDouble(ctx.params,"min_height_m",-4000.0), hi=paramAsDouble(ctx.params,"max_height_m",2000.0);
    std::mt19937 rng(8819); std::uniform_real_distribution<double> uni(0.0,1.0); std::vector<std::pair<int,int>> candidates; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) candidates.push_back({j,i}); } if(candidates.empty()){ collapsePoles(ctx); return; }
    for(int n=0;n<count;++n){ const auto [j0,i0]=candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double az=uni(rng)*3.141592653589793; const double dirLat=std::sin(az), dirLon=std::cos(az); const double nLat=-dirLon, nLon=dirLat; struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{1,2,3}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localDepth=depth*(0.75+uni(rng)*0.45);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; if(std::abs(along)>length*0.6) continue; const double tAlong=along/std::max(length*0.5,1e-9); const double envelope=std::max(0.0,1.0-tAlong*tAlong); if(envelope<=0.0) continue; double wiggle=0.0; for(auto& h:harmonics) wiggle += h.a*width*std::sin(static_cast<double>(h.k)*3.141592653589793*tAlong+h.ph); const double dist=std::abs(across-wiggle); const double localW=width*(0.7+0.3*envelope); if(dist>localW*3.0) continue; const double core=std::exp(-(dist*dist)/(2.0*(localW*0.6)*(localW*0.6))); const double shoulders=std::exp(-((dist-localW*1.1)*(dist-localW*1.1))/(2.0*(localW*0.35)*(localW*0.35))); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += -localDepth*envelope*core + shoulder*envelope*shoulders; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("rift", p, activate, apply, "", "1.0.0", "python");
}
// ---- shelf ----
inline Landform makeShelf(const Params& overrides){
  Params p; p["enabled"]=false; p["target_depth_m"]=-120.0; p["min_depth_m"]=-1500.0; p["max_depth_m"]=0.0; p["strength"]=0.35; p["coast_window_cells"]=2; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ (void)ctx; return paramAsDouble(ctx.params,"strength",0.35)>0.0; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const double target=paramAsDouble(ctx.params,"target_depth_m",-120.0); const double minDepth=paramAsDouble(ctx.params,"min_depth_m",-1500.0); const double maxDepth=paramAsDouble(ctx.params,"max_depth_m",0.0); const double strength=std::max(0.0,std::min(1.0,paramAsDouble(ctx.params,"strength",0.35))); const int window=std::max(1,paramAsInt(ctx.params,"coast_window_cells",2));
    Grid original = *ctx.field;
    for(int j=0;j<rows;++j){ for(int i=0;i<cols;++i){ const double z=original[static_cast<size_t>(j)][static_cast<size_t>(i)]; if(!(minDepth<=z && z<=maxDepth)) continue; bool landNear=false; for(int dj=-window; dj<=window && !landNear; ++dj){ int jj=j+dj; if(jj<0||jj>=rows) continue; for(int di=-window; di<=window; ++di){ int ii=(i+di)%cols; if(ii<0) ii+=cols; if(original[static_cast<size_t>(jj)][static_cast<size_t>(ii)]>0.0){ landNear=true; break; } } } if(!landNear) continue; double t=0.0; const double span=std::abs(minDepth); if(span>1e-9) t=1.0-std::min(1.0,std::abs(z)/span); const double w=strength*(0.4+0.6*t); (*ctx.field)[static_cast<size_t>(j)][static_cast<size_t>(i)] = z + (target - z) * w; } }
    collapsePoles(ctx);
  };
  return Landform("shelf", p, activate, apply, "", "1.0.0", "python");
}

// ---- plateau ----
inline Landform makePlateau(const Params& overrides){
  Params p; p["enabled"]=true; p["count"]=4; p["uplift_m"]=1400.0; p["radius_deg"]=6.0; p["flatten"]=0.7; p["edge_irregularity"]=0.35; p["rim_fraction"]=0.35; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ for(const auto& row : *ctx.field) for(double v : row) if(v>0.0) return true; return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; std::vector<std::pair<int,int>> land; for(int j=0;j<static_cast<int>(ctx.field->size());++j){ for(int i=0;i<static_cast<int>((*ctx.field)[static_cast<size_t>(j)].size());++i){ if((*ctx.field)[static_cast<size_t>(j)][static_cast<size_t>(i)]>0.0) land.push_back({j,i}); } }
    if(land.empty()) return;
    const int count=paramAsInt(ctx.params,"count",4); const double uplift=paramAsDouble(ctx.params,"uplift_m",1400.0); const double radius=paramAsDouble(ctx.params,"radius_deg",6.0); const double flatten=std::max(0.0,std::min(1.0,paramAsDouble(ctx.params,"flatten",0.7))); const double irregularity=paramAsDouble(ctx.params,"edge_irregularity",0.35); const double rim=std::max(0.05,std::min(0.9,paramAsDouble(ctx.params,"rim_fraction",0.35))); std::mt19937 rng(2718); std::uniform_real_distribution<double> uni(0.0,1.0);
    for(int n=0;n<count;++n){ const auto [j0,i0]=land[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(land.size())-1)(rng))]; const double lat=90.0-180.0*static_cast<double>(j0)/static_cast<double>(ctx.ny); const double lon=360.0*static_cast<double>(i0)/static_cast<double>(ctx.nx)-180.0; const double irr=std::max(0.0,std::min(0.9,irregularity)); struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{2,3,5}) harmonics.push_back({k, irr*0.55/static_cast<double>(k), uni(rng)*2.0*3.141592653589793});
      std::vector<std::pair<int,int>> inside; std::vector<double> weights; inside.clear(); weights.clear();
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const auto [distance, azimuth]=greatCircleDeg(rowLat,rowLon,lat,lon); if(distance>radius) continue; double factor=1.0; for(auto& h:harmonics) factor += h.a*std::sin(static_cast<double>(h.k)*azimuth+h.ph); const double local=radius*std::max(0.3,factor); if(distance>local) continue; const double t=distance/local; double weight = (t <= 1.0-rim) ? 1.0 : ((1.0-t)/rim); weight=std::max(0.0,std::min(1.0,weight)); inside.push_back({jj,ii}); weights.push_back(weight*weight*(3.0-2.0*weight)); } }
      if(inside.empty()) continue;
      double sum=0.0; for(auto& idx:inside) sum += (*ctx.field)[static_cast<size_t>(idx.first)][static_cast<size_t>(idx.second)]; const double mean=sum/static_cast<double>(inside.size()); for(size_t k=0;k<inside.size();++k){ auto [jj,ii]=inside[k]; const double value=(*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)]; const double w=weights[k]; (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] = (value*(1.0-flatten*w) + mean*flatten*w + uplift*w); }
    }
  };
  return Landform("plateau", p, activate, apply, "", "1.0.0", "python");
}

// ---- volcano ----
inline Landform makeVolcano(const Params& overrides){
  Params p; p["enabled"]=true; p["count"]=6; p["height_m"]=2200.0; p["radius_deg"]=3.0; p["min_lat"]=-70.0; p["max_lat"]=70.0; p["edge_irregularity"]=0.25; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ bool hasLand=false; for(const auto& row:*ctx.field) for(double v:row) if(v>0.0){hasLand=true; break;} return hasLand && paramAsInt(ctx.params,"count",6)>0; };
  auto apply=[](LandformContext& ctx)->void{
    std::vector<std::pair<int,int>> cells; for(int j=0;j<static_cast<int>(ctx.field->size());++j) for(int i=0;i<static_cast<int>((*ctx.field)[static_cast<size_t>(j)].size());++i) if((*ctx.field)[static_cast<size_t>(j)][static_cast<size_t>(i)]>0.0) cells.push_back({j,i});
    if(cells.empty()) return;
    const int count=paramAsInt(ctx.params,"count",6); const double height=paramAsDouble(ctx.params,"height_m",2200.0); const double radius=paramAsDouble(ctx.params,"radius_deg",3.0); const double minLat=paramAsDouble(ctx.params,"min_lat",-70.0); const double maxLat=paramAsDouble(ctx.params,"max_lat",70.0); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.25))); std::mt19937 rng(1717); std::uniform_real_distribution<double> uni(0.0,1.0); const int rows=ctx.ny+1, cols=ctx.nx+1;
    for(int n=0;n<count;++n){ const auto [j0,i0]=cells[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(cells.size())-1)(rng))]; const double lat=90.0-180.0*static_cast<double>(j0)/static_cast<double>(ctx.ny); if(!(minLat<=lat && lat<=maxLat)) continue; const double lon=360.0*static_cast<double>(i0)/static_cast<double>(ctx.nx)-180.0; struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{2,3,5}) harmonics.push_back({k, irregularity*0.55/static_cast<double>(k), uni(rng)*2.0*3.141592653589793});
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const auto [distance, azimuth]=greatCircleDeg(rowLat,rowLon,lat,lon); if(distance>radius) continue; double factor=1.0; if(distance>1e-9){ for(auto& h:harmonics) factor += h.a*std::sin(static_cast<double>(h.k)*azimuth+h.ph);} const double local=radius*std::max(0.3,factor); const double d=distance/std::max(local,0.1); if(d<1.0){ (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += height * (1.0-d) * (1.0-d); } } }
    }
  };
  return Landform("volcano", p, activate, apply, "", "1.0.0", "python");
}
// ---- ridge ----
inline Landform makeRidge(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=6; p["height_m"]=500.0; p["length_deg"]=10.0; p["width_deg"]=1.2; p["min_height_m"]=50.0; p["max_height_m"]=3500.0; p["edge_irregularity"]=0.25; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",6)>0 && paramAsDouble(ctx.params,"height_m",500.0)!=0.0)) return false; const double lo=paramAsDouble(ctx.params,"min_height_m",50.0), hi=paramAsDouble(ctx.params,"max_height_m",3500.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const int count=std::max(0,paramAsInt(ctx.params,"count",6)); const double amp=paramAsDouble(ctx.params,"height_m",500.0); const double length=std::max(0.5,paramAsDouble(ctx.params,"length_deg",10.0)); const double width=std::max(0.1,paramAsDouble(ctx.params,"width_deg",1.2)); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.25))); const double lo=paramAsDouble(ctx.params,"min_height_m",50.0), hi=paramAsDouble(ctx.params,"max_height_m",3500.0);
    std::mt19937 rng(5107); std::uniform_real_distribution<double> uni(0.0,1.0); std::vector<std::pair<int,int>> candidates; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) candidates.push_back({j,i}); } if(candidates.empty()){ collapsePoles(ctx); return; }
    for(int n=0;n<count;++n){ const auto [j0,i0]=candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double az=uni(rng)*3.141592653589793; const double dirLat=std::sin(az), dirLon=std::cos(az); const double nLat=-dirLon, nLon=dirLat; struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{1,2,3}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localAmp=amp*(0.7+uni(rng)*0.55);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; if(std::abs(along)>length*0.6) continue; const double tAlong=along/std::max(length*0.5,1e-9); const double envelope=std::max(0.0,1.0-tAlong*tAlong); if(envelope<=0.0) continue; double wiggle=0.0; for(auto& h:harmonics) wiggle += h.a*width*std::sin(static_cast<double>(h.k)*3.141592653589793*tAlong+h.ph); const double dist=std::abs(across-wiggle); const double localW=width*(0.75+0.25*envelope); if(dist>localW*2.5) continue; const double g=std::exp(-(dist*dist)/(2.0*localW*localW)); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp*envelope*g; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("ridge", p, activate, apply, "", "1.0.0", "python");
}

// ---- canyon ----
inline Landform makeCanyon(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=4; p["depth_m"]=500.0; p["length_deg"]=12.0; p["width_deg"]=0.8; p["min_height_m"]=100.0; p["max_height_m"]=3500.0; p["edge_irregularity"]=0.3; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",4)>0 && paramAsDouble(ctx.params,"depth_m",500.0)>0.0)) return false; const double lo=paramAsDouble(ctx.params,"min_height_m",100.0), hi=paramAsDouble(ctx.params,"max_height_m",3500.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const int count=std::max(0,paramAsInt(ctx.params,"count",4)); const double depth=paramAsDouble(ctx.params,"depth_m",500.0); const double length=std::max(0.5,paramAsDouble(ctx.params,"length_deg",12.0)); const double width=std::max(0.05,paramAsDouble(ctx.params,"width_deg",0.8)); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"edge_irregularity",0.3))); const double lo=paramAsDouble(ctx.params,"min_height_m",100.0), hi=paramAsDouble(ctx.params,"max_height_m",3500.0);
    std::mt19937 rng(6619); std::uniform_real_distribution<double> uni(0.0,1.0); std::vector<std::pair<int,int>> candidates; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) candidates.push_back({j,i}); } if(candidates.empty()){ collapsePoles(ctx); return; }
    for(int n=0;n<count;++n){ const auto [j0,i0]=candidates[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0);
      // local downhill dir
      const int jm=std::max(0,j0-1), jp=std::min(rows-1,j0+1); const int im=(i0-1+cols)%cols, ip=(i0+1)%cols;
      const double dzDcol=(cellValue(ctx,j0,ip)-cellValue(ctx,j0,im))*0.5; const double dzDrow=(cellValue(ctx,jp,i0)-cellValue(ctx,jm,i0))*0.5; const double uphillLat=-dzDrow; const double uphillLon=dzDcol; double downLat=-uphillLat; double downLon=-uphillLon; double norm=std::hypot(downLat,downLon); if(norm<1e-9){ downLat=0.0; downLon=1.0; norm=1.0; } downLat/=norm; downLon/=norm;
      const double azJitter=(uni(rng)*2.0-1.0)*0.35; const double ca=std::cos(azJitter), sa=std::sin(azJitter); double dirLat=downLat*ca - downLon*sa; double dirLon=downLat*sa + downLon*ca; norm=std::hypot(dirLat,dirLon); if(norm==0.0) norm=1.0; dirLat/=norm; dirLon/=norm; const double nLat=-dirLon, nLon=dirLat;
      struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{1,2,3}) harmonics.push_back({k, irregularity*0.6/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localDepth=depth*(0.7+uni(rng)*0.55);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; if(along < -length*0.15 || along > length*0.85) continue; const double tAlong=(along-length*0.35)/std::max(length*0.5,1e-9); const double envelope=std::max(0.0,1.0-tAlong*tAlong); if(envelope<=0.0) continue; double wiggle=0.0; for(auto& h:harmonics) wiggle += h.a*width*std::sin(static_cast<double>(h.k)*3.141592653589793*(along/std::max(length*0.5,1e-9))+h.ph); const double dist=std::abs(across-wiggle); const double localW=width*(0.7+0.35*(1.0-envelope*0.3)); if(dist>localW*2.8) continue; const double g=std::exp(-(dist*dist)/(2.0*localW*localW)); const double core=std::exp(-(dist*dist)/(2.0*(localW*0.35)*(localW*0.35))); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] -= localDepth*envelope*(0.55*g + 0.45*core); }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("canyon", p, activate, apply, "", "1.0.0", "python");
}

// ---- impact_crater ----
inline Landform makeImpactCrater(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=2; p["depth_m"]=900.0; p["radius_deg"]=3.0; p["rim_height_m"]=180.0; p["min_height_m"]=-6000.0; p["max_height_m"]=6000.0; p["irregularity"]=0.2; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",2)>0 && paramAsDouble(ctx.params,"depth_m",900.0)>0.0 && paramAsDouble(ctx.params,"radius_deg",3.0)>0.0)) return false; const double lo=paramAsDouble(ctx.params,"min_height_m",-6000.0), hi=paramAsDouble(ctx.params,"max_height_m",6000.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const double lo=paramAsDouble(ctx.params,"min_height_m",-6000.0), hi=paramAsDouble(ctx.params,"max_height_m",6000.0); std::vector<std::pair<int,int>> pts; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) pts.push_back({j,i}); } if(pts.empty()){ collapsePoles(ctx); return; }
    const int count=std::max(0,paramAsInt(ctx.params,"count",2)); const double depth=paramAsDouble(ctx.params,"depth_m",900.0); const double radius=std::max(0.1,paramAsDouble(ctx.params,"radius_deg",3.0)); const double rimHeight=paramAsDouble(ctx.params,"rim_height_m",180.0); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"irregularity",0.2))); std::mt19937 rng(9011); std::uniform_real_distribution<double> uni(0.0,1.0);
    for(int n=0;n<count;++n){ const auto [j0,i0]=pts[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(pts.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); struct Harm{int k; double a; double ph;}; std::vector<Harm> harmonics; for(int k:{2,3,5}) harmonics.push_back({k, irregularity*0.5/static_cast<double>(k), uni(rng)*2.0*3.141592653589793}); const double localDepth=depth*(0.75+uni(rng)*0.45); const double localRim=rimHeight*(0.75+uni(rng)*0.45); const double localR=radius*(0.8+uni(rng)*0.4);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double dist=std::hypot(dlat,dlon); if(dist>localR*1.6) continue; double factor=1.0; if(dist>1e-9){ const double azm=std::atan2(dlat,dlon); for(auto& h:harmonics) factor += h.a*std::sin(static_cast<double>(h.k)*azm+h.ph);} const double r=localR*std::max(0.35,factor); const double t=dist/r; if(t>=1.6) continue; double bowl=0.0; if(t<1.0){ bowl = -(1.0-t*t)*(1.0-t*t); } double rimTerm=0.0; if(t>=0.7 && t<=1.5){ double x=(t-0.7)/0.8; double xx=std::min(1.0,std::max(0.0,x)); rimTerm=std::sin(3.141592653589793*xx)*std::sin(3.141592653589793*xx);} (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localDepth*bowl + localRim*rimTerm; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("impact_crater", p, activate, apply, "", "1.0.0", "python");
}

// ---- dune_field ----
inline Landform makeDuneField(const Params& overrides){
  Params p; p["enabled"]=false; p["count"]=4; p["height_m"]=80.0; p["radius_deg"]=5.0; p["spacing_deg"]=1.2; p["min_height_m"]=-200.0; p["max_height_m"]=2000.0; p["irregularity"]=0.25; p=mergeParams(p,overrides);
  auto activate=[](LandformContext& ctx)->bool{ if(!(paramAsInt(ctx.params,"count",4)>0 && paramAsDouble(ctx.params,"height_m",80.0)!=0.0 && paramAsDouble(ctx.params,"radius_deg",5.0)>0.0)) return false; const double lo=paramAsDouble(ctx.params,"min_height_m",-200.0), hi=paramAsDouble(ctx.params,"max_height_m",2000.0); for(int j=0;j<=ctx.ny;++j) for(int i=0;i<=ctx.nx;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) return true;} return false; };
  auto apply=[](LandformContext& ctx)->void{
    const int rows=ctx.ny+1, cols=ctx.nx+1; const double lo=paramAsDouble(ctx.params,"min_height_m",-200.0), hi=paramAsDouble(ctx.params,"max_height_m",2000.0); std::vector<std::pair<int,int>> pts; for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){ double v=cellValue(ctx,j,i); if(lo<=v && v<=hi) pts.push_back({j,i}); } if(pts.empty()){ collapsePoles(ctx); return; }
    const int count=std::max(0,paramAsInt(ctx.params,"count",4)); const double amp=paramAsDouble(ctx.params,"height_m",80.0); const double radius=std::max(0.2,paramAsDouble(ctx.params,"radius_deg",5.0)); const double spacing=std::max(0.1,paramAsDouble(ctx.params,"spacing_deg",1.2)); const double irregularity=std::max(0.0,std::min(0.9,paramAsDouble(ctx.params,"irregularity",0.25))); std::mt19937 rng(10037); std::uniform_real_distribution<double> uni(0.0,1.0);
    for(int n=0;n<count;++n){ const auto [j0,i0]=pts[static_cast<size_t>(std::uniform_int_distribution<int>(0,static_cast<int>(pts.size())-1)(rng))]; const auto [lat0,lon0]=latLon(ctx,j0,i0); const double az=uni(rng)*3.141592653589793; const double dirLat=std::sin(az), dirLon=std::cos(az); const double nLat=-dirLon, nLon=dirLat; const double phase=uni(rng)*2.0*3.141592653589793; const double localAmp=amp*(0.7+uni(rng)*0.5);
      for(int jj=0;jj<rows;++jj){ const double rowLat=90.0-180.0*static_cast<double>(jj)/static_cast<double>(ctx.ny); const double cosLat=std::cos(lat0*3.141592653589793/180.0);
        for(int ii=0;ii<cols;++ii){ const double rowLon=360.0*static_cast<double>(ii)/static_cast<double>(ctx.nx)-180.0; const double dlat=rowLat-lat0; const double dlon=wrapDlon(rowLon-lon0)*cosLat; const double dist=std::hypot(dlat,dlon); if(dist>radius) continue; const double along=dlat*dirLat+dlon*dirLon; const double across=dlat*nLat+dlon*nLon; const double t=dist/radius; const double envelope=(1.0-t*t)*(1.0-t*t); double wave=std::sin((2.0*3.141592653589793*across/spacing)+phase); wave += 0.35*irregularity*std::sin((4.0*3.141592653589793*across/spacing)-phase*0.7); const double mod=1.0 + 0.25*irregularity*std::sin((2.0*3.141592653589793*along/std::max(radius,1e-9))+phase*0.3); (*ctx.field)[static_cast<size_t>(jj)][static_cast<size_t>(ii)] += localAmp*envelope*wave*mod; }
      }
    }
    collapsePoles(ctx);
  };
  return Landform("dune_field", p, activate, apply, "", "1.0.0", "python");
}

// forward decls from forms
Landform makeAbyssalHills(const Params& overrides = {});
Landform makeCanyon(const Params& overrides = {});
Landform makeDepressionBasin(const Params& overrides = {});
Landform makeDuneField(const Params& overrides = {});
Landform makeHills(const Params& overrides = {});
Landform makeImpactCrater(const Params& overrides = {});
Landform makeMidOceanRidge(const Params& overrides = {});
Landform makeMountainRange(const Params& overrides = {});
Landform makePlateau(const Params& overrides = {});
Landform makeRidge(const Params& overrides = {});
Landform makeRift(const Params& overrides = {});
Landform makeShelf(const Params& overrides = {});
Landform makeTrench(const Params& overrides = {});
Landform makeVolcano(const Params& overrides = {});

inline std::vector<std::string> builtinLandformNames() {
  return {"abyssal_hills","canyon","depression_basin","dune_field","hills","impact_crater","mid_ocean_ridge","mountain_range","plateau","ridge","rift","shelf","trench","volcano"};
}

inline Landform makeBuiltinByName(const std::string& name, const Params& overrides) {
  if (name == "abyssal_hills") return makeAbyssalHills(overrides);
  if (name == "canyon") return makeCanyon(overrides);
  if (name == "depression_basin") return makeDepressionBasin(overrides);
  if (name == "dune_field") return makeDuneField(overrides);
  if (name == "hills") return makeHills(overrides);
  if (name == "impact_crater") return makeImpactCrater(overrides);
  if (name == "mid_ocean_ridge") return makeMidOceanRidge(overrides);
  if (name == "mountain_range") return makeMountainRange(overrides);
  if (name == "plateau") return makePlateau(overrides);
  if (name == "ridge") return makeRidge(overrides);
  if (name == "rift") return makeRift(overrides);
  if (name == "shelf") return makeShelf(overrides);
  if (name == "trench") return makeTrench(overrides);
  if (name == "volcano") return makeVolcano(overrides);
  throw std::out_of_range("unknown builtin landform: " + name);
}

inline std::vector<Landform> loadLandforms(const std::string& directory, const std::map<std::string, Params>& overrides = {}, bool includeBuiltin = true) {
  // [G] Python dynamic plugin loading (importlib/path, native dll) not ported.
  // Falsy/empty directory means no external plugin directory (same as Python).
  // External directory is accepted but ignored (no-op) for C++ port; builtins still loaded.
  std::vector<Landform> out;
  if (includeBuiltin) {
    for (const auto& name : builtinLandformNames()) {
      Params ov;
      auto it = overrides.find(name);
      if (it != overrides.end()) ov = it->second;
      out.push_back(makeBuiltinByName(name, ov));
    }
  }
  // External plugins: [G] not supported in C++; we intentionally do nothing.
  (void)directory;
  std::sort(out.begin(), out.end(), [](const Landform& a, const Landform& b){ return a.name < b.name; });
  return out;
}

inline std::vector<Landform> loadLandforms(const char* directory, const std::map<std::string, Params>& overrides = {}, bool includeBuiltin = true) {
  return loadLandforms(directory ? std::string(directory) : std::string(), overrides, includeBuiltin);
}

inline std::vector<ProvenanceRecord> applyLandforms(const std::vector<Landform>& landforms, LandformContext& ctx) {
  std::vector<ProvenanceRecord> provenance;
  for (const auto& landform : landforms) {
    try {
      ctx.params = landform.parameters;
      // Opt-in gating (LF-FINAL/B1): default enabled unless explicitly false.
      bool enabled = true;
      auto it = landform.parameters.find("enabled");
      if (it != landform.parameters.end()) enabled = paramAsBool(landform.parameters, "enabled", true);
      if (!enabled) {
        provenance.push_back(makeProvenance(landform, "skipped", "disabled"));
        continue;
      }
      if (!landform.activate(ctx)) {
        provenance.push_back(makeProvenance(landform, "skipped", "activate-false"));
        continue;
      }
      landform.apply(ctx);
      provenance.push_back(makeProvenance(landform, "applied"));
    } catch (const std::exception& e) {
      provenance.push_back(makeProvenance(landform, "error", std::string(e.what())));
      std::cerr << "landform " << landform.name << " failed: " << e.what() << std::endl;
    } catch (...) {
      provenance.push_back(makeProvenance(landform, "error", "unknown error"));
      std::cerr << "landform " << landform.name << " failed: unknown error" << std::endl;
    }
  }
  return provenance;
}
// (namespace continued)

struct LandformThresholds {
  double seaLevelM = 0.0;
  double shelfDepthM = -200.0;
  double mountainHeightM = 1500.0;
  double mountainSlope = 0.02;
  double hillHeightM = 300.0;
  double hillSlope = 0.008;
  double plateauHeightM = 800.0;
  double plateauMaxSlope = 0.01;
  double basinDepthM = -50.0;
  double ridgeProminenceM = 200.0;
  double ridgeSlope = 0.015;
  double canyonDepthM = 150.0;
  double canyonSlope = 0.02;
  double trenchDepthM = -5000.0;
  double midOceanRidgeHeightM = -2500.0;
  double midOceanRidgeProminenceM = 400.0;
  double riftDepthM = 200.0;
  double abyssalHillProminenceM = 80.0;
  double abyssalHillSlope = 0.003;
  int window = 1;
};

inline std::pair<int,int> gridSize(const Grid& field) {
  const int ny = static_cast<int>(field.size());
  const int nx = (ny > 0) ? static_cast<int>(field[0].size()) : 0;
  return {ny, nx};
}

inline Grid nodeGridToCell(const Grid& field) {
  const int nyN = static_cast<int>(field.size());
  const int nxN = (nyN > 0) ? static_cast<int>(field[0].size()) : 0;
  if (nyN < 2 || nxN < 2) {
    return field;
  }
  const int ny = nyN - 1;
  const int nx = nxN - 1;
  Grid out(static_cast<size_t>(ny), std::vector<double>(static_cast<size_t>(nx), 0.0));
  for (int j = 0; j < ny; ++j) {
    for (int i = 0; i < nx; ++i) {
      out[static_cast<size_t>(j)][static_cast<size_t>(i)] = 0.25 * (
        field[static_cast<size_t>(j)][static_cast<size_t>(i)] +
        field[static_cast<size_t>(j + 1)][static_cast<size_t>(i)] +
        field[static_cast<size_t>(j)][static_cast<size_t>(i + 1)] +
        field[static_cast<size_t>(j + 1)][static_cast<size_t>(i + 1)]);
    }
  }
  return out;
}

struct SlopeRelief {
  double slope = 0.0;
  double localMean = 0.0;
  double localMin = 0.0;
  double localMax = 0.0;
  double lap = 0.0;
};

inline SlopeRelief slopeAndRelief(const Grid& field, int j, int i, int nx, int ny, double dxM, double dyM) {
  const double z = field[static_cast<size_t>(j)][static_cast<size_t>(i)];
  const int iL = (i - 1 + nx) % nx;
  const int iR = (i + 1) % nx;
  const int jU = (j > 0) ? (j - 1) : j;
  const int jD = (j < ny - 1) ? (j + 1) : j;
  const double zL = field[static_cast<size_t>(j)][static_cast<size_t>(iL)];
  const double zR = field[static_cast<size_t>(j)][static_cast<size_t>(iR)];
  const double zU = field[static_cast<size_t>(jU)][static_cast<size_t>(i)];
  const double zD = field[static_cast<size_t>(jD)][static_cast<size_t>(i)];
  const double ddx = (dxM > 0.0) ? ((zR - zL) / (2.0 * dxM)) : 0.0;
  double ddy = 0.0;
  if (jU != jD) {
    ddy = (dyM > 0.0) ? ((zD - zU) / (2.0 * dyM)) : 0.0;
  }
  const double slope = std::sqrt(ddx * ddx + ddy * ddy);
  std::vector<double> vals;
  vals.reserve(9);
  for (int dj = -1; dj <= 1; ++dj) {
    int jj = j + dj;
    if (jj < 0 || jj >= ny) jj = j;
    for (int di = -1; di <= 1; ++di) {
      const int ii = (i + di + nx) % nx;
      vals.push_back(field[static_cast<size_t>(jj)][static_cast<size_t>(ii)]);
    }
  }
  double sum = 0.0;
  double localMin = vals[0];
  double localMax = vals[0];
  for (double v : vals) { sum += v; if (v < localMin) localMin = v; if (v > localMax) localMax = v; }
  const double localMean = sum / static_cast<double>(vals.size());
  const double lap = z - localMean;
  return SlopeRelief{slope, localMean, localMin, localMax, lap};
}


inline int classifyCellFull(double z, double slope, double localMean, double localMin, double localMax, const LandformThresholds& t) {
  const double prominence = z - localMean;
  const double depression = localMean - z;
  const double relief = localMax - localMin;

  if (z >= t.seaLevelM) {
    // Land
    if (depression >= t.canyonDepthM && slope >= t.canyonSlope * 0.5) {
      return LandformClass::CANYON;
    }
    if (prominence >= t.ridgeProminenceM && slope >= t.ridgeSlope && z >= t.hillHeightM) {
      return LandformClass::RIDGE;
    }
    if (z >= t.mountainHeightM && (slope >= t.mountainSlope || prominence >= t.ridgeProminenceM)) {
      return LandformClass::MOUNTAIN;
    }
    if (z >= t.plateauHeightM && slope <= t.plateauMaxSlope && prominence >= -50.0) {
      return LandformClass::PLATEAU;
    }
    if (depression >= std::abs(t.basinDepthM) && prominence < -20.0) {
      return LandformClass::BASIN;
    }
    if (z >= t.hillHeightM || (slope >= t.hillSlope && z >= 100.0)) {
      return LandformClass::HILL;
    }
    if (prominence >= 30.0 && slope >= t.hillSlope * 0.5) {
      return LandformClass::HILL;
    }
    return LandformClass::NONE;
  }

  // Ocean
  if (z <= t.trenchDepthM) {
    return LandformClass::TRENCH;
  }
  if (z >= t.shelfDepthM) {
    return LandformClass::SHELF;
  }
  if (prominence >= t.midOceanRidgeProminenceM && z >= t.midOceanRidgeHeightM - 1500.0) {
    if (depression >= t.riftDepthM && slope >= t.abyssalHillSlope) {
      return LandformClass::RIFT;
    }
    return LandformClass::MID_OCEAN_RIDGE;
  }
  if (depression >= t.riftDepthM && slope >= t.abyssalHillSlope) {
    return LandformClass::RIFT;
  }
  if (relief >= t.abyssalHillProminenceM || slope >= t.abyssalHillSlope) {
    return LandformClass::ABYSSAL_HILL;
  }
  return LandformClass::NONE;
}

inline IntGrid labelComponents(const IntGrid& classes) {
  const int ny = static_cast<int>(classes.size());
  const int nx = (ny > 0) ? static_cast<int>(classes[0].size()) : 0;
  IntGrid out(static_cast<size_t>(ny), std::vector<int>(static_cast<size_t>(nx), 0));
  int nextId = 1;
  for (int j = 0; j < ny; ++j) {
    for (int i = 0; i < nx; ++i) {
      const int cls = classes[static_cast<size_t>(j)][static_cast<size_t>(i)];
      if (cls == LandformClass::NONE || out[static_cast<size_t>(j)][static_cast<size_t>(i)] != 0) {
        continue;
      }
      std::vector<std::pair<int,int>> stack;
      stack.push_back({j, i});
      out[static_cast<size_t>(j)][static_cast<size_t>(i)] = nextId;
      while (!stack.empty()) {
        const auto [cj, ci] = stack.back();
        stack.pop_back();
        const int d[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
        for (auto& dxy : d) {
          const int nj = cj + dxy[0];
          const int ni = (ci + dxy[1] + nx) % nx;
          if (nj < 0 || nj >= ny) continue;
          if (out[static_cast<size_t>(nj)][static_cast<size_t>(ni)] == 0 && classes[static_cast<size_t>(nj)][static_cast<size_t>(ni)] == cls) {
            out[static_cast<size_t>(nj)][static_cast<size_t>(ni)] = nextId;
            stack.push_back({nj, ni});
          }
        }
      }
      nextId += 1;
    }
  }
  return out;
}

struct ClassifierResult {
  IntGrid landformClass;
  IntGrid landformId;
  LandformManifest manifest = classifierManifest();
  std::map<std::string, int> stats;
};

inline ClassifierResult classifyLandforms(const Grid& fieldIn, double width = 360.0, double height = 180.0, double radiusM = 6371000.0,
                                          const LandformThresholds& thresholds = LandformThresholds{}, bool inputIsNode = false) {
  const Grid field = inputIsNode ? nodeGridToCell(fieldIn) : fieldIn;
  const auto [ny, nx] = gridSize(field);
  ClassifierResult result;
  result.manifest = classifierManifest();
  if (ny == 0 || nx == 0) {
    return result;
  }
  double dxM = (2.0 * 3.141592653589793 * radiusM) * (width / 360.0) / static_cast<double>(std::max(1, nx));
  double dyM = (3.141592653589793 * radiusM) * (height / 180.0) / static_cast<double>(std::max(1, ny));
  if (dxM <= 0.0) dxM = 1.0;
  if (dyM <= 0.0) dyM = 1.0;

  result.landformClass.assign(static_cast<size_t>(ny), std::vector<int>(static_cast<size_t>(nx), LandformClass::NONE));
  for (int j = 0; j < ny; ++j) {
    for (int i = 0; i < nx; ++i) {
      const double z = static_cast<double>(field[static_cast<size_t>(j)][static_cast<size_t>(i)]);
      const SlopeRelief sr = slopeAndRelief(field, j, i, nx, ny, dxM, dyM);
      result.landformClass[static_cast<size_t>(j)][static_cast<size_t>(i)] = classifyCellFull(z, sr.slope, sr.localMean, sr.localMin, sr.localMax, thresholds);
    }
  }
  result.landformId = labelComponents(result.landformClass);
  for (const auto& row : result.landformClass) {
    for (int v : row) {
      result.stats[std::to_string(v)] += 1;
    }
  }
  return result;
}

struct LandformExtras {
  std::vector<std::map<std::string, ParamValue>> landforms; // pluginSummaries/landforms
  std::vector<ProvenanceRecord> landformProvenance;
  std::vector<std::map<std::string, ParamValue>> pluginSummaries;
  // classifier outputs
  IntGrid landformClass;
  IntGrid landformId;
  bool hasLandformClass = false;
  LandformManifest landformClassifierManifest = classifierManifest();
  std::map<std::string, int> landformClassifierStats;
  bool hasLandformClassifier = false;
};

inline std::map<std::string, ParamValue> summaryOf(const Landform& lf) {
  std::map<std::string, ParamValue> m;
  m["id"] = lf.manifest.id;
  m["name"] = lf.name;
  m["kind"] = lf.kind;
  m["source"] = lf.source;
  // store parameters as strings for portability? keep scalar values as entries with prefix not ideal.
  // Also provide "parameters" count not possible. We'll keep simple and also expose typed access in C++ tests.
  // For Python parity keys exist; values are not deeply inspected in our tests except provenance fields.
  return m;
}

inline void fillLandformExtras(const std::vector<Landform>& landforms, const std::vector<ProvenanceRecord>& provenance, LandformExtras& extras) {
  extras.pluginSummaries.clear();
  extras.landforms.clear();
  extras.pluginSummaries.reserve(landforms.size());
  extras.landforms.reserve(landforms.size());
  for (const auto& lf : landforms) {
    extras.pluginSummaries.push_back(summaryOf(lf));
    extras.landforms.push_back(summaryOf(lf));
  }
  extras.landformProvenance = provenance;
}

inline ClassifierResult applyClassifierToExtras(const Grid& field, LandformExtras* extras, double width = 360.0, double height = 180.0,
                                                double radiusM = 6371000.0, const LandformThresholds& thresholds = LandformThresholds{},
                                                bool inputIsNode = false) {
  ClassifierResult result = classifyLandforms(field, width, height, radiusM, thresholds, inputIsNode);
  if (extras != nullptr) {
    extras->landformClass = result.landformClass;
    extras->landformId = result.landformId;
    extras->hasLandformClass = true;
    extras->landformClassifierManifest = result.manifest;
    extras->landformClassifierStats = result.stats;
    extras->hasLandformClassifier = true;
  }
  return result;
}

} // namespace riftfall::sgm::gen::landforms



