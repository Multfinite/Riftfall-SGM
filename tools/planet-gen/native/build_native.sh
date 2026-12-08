#!/usr/bin/env bash
set -euo pipefail
# Build native kernels on Linux (VM/WSL). Produces libplanetgen_kernels.so.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${1:-$ROOT/bin-linux}"
mkdir -p "$OUT"
CXX="${CXX:-g++}"
CXXFLAGS=(-std=c++17 -O2 -fPIC -Wall -Wextra -DPLANETGEN_KERNELS_EXPORTS -I"$ROOT/include")
LDFLAGS=(-shared -fopenmp)
if command -v nproc >/dev/null 2>&1; then :; fi
# OpenMP
CXXFLAGS+=(-fopenmp)
# AVX2 TU
"$CXX" "${CXXFLAGS[@]}" -mavx2 -mfma -c "$ROOT/src/moisture_avx2.cpp" -o "$OUT/moisture_avx2.o"
# Common TUs
for f in kernels point_in_polygon moisture ocean; do
  "$CXX" "${CXXFLAGS[@]}" -c "$ROOT/src/$f.cpp" -o "$OUT/$f.o"
done
"$CXX" -fPIC -shared -fopenmp -o "$OUT/libplanetgen_kernels.so" \
  "$OUT/kernels.o" "$OUT/point_in_polygon.o" "$OUT/moisture.o" "$OUT/ocean.o" "$OUT/moisture_avx2.o"
echo "Built: $OUT/libplanetgen_kernels.so"