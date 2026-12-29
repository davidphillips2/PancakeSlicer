#!/usr/bin/env bash
set -euo pipefail
os=$1 arch=$2 mode=${3:-}
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
common=(-DCMAKE_BUILD_TYPE=Release -DSLIC3R_GUI=OFF -DSLIC3R_PCH=ON -DCMAKE_UNITY_BUILD=ON -DBUILD_TESTS=OFF -DSLIC3R_BUILD_SLICE_TOOL=ON -DDEP_BUILD_DIR="$PWD/engine/deps/build")
if command -v ccache >/dev/null; then
  common+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
  ccache --max-size=1G
  ccache -z
fi
source "$(dirname "$0")/engine-$os.sh"
configure "$arch"
[ "$mode" = --configure-only ] && exit 0
status=0
cmake --build build-native --config Release --target nonplanar_slice_tool --parallel "$jobs" -- -k 0 || status=$?
if command -v ccache >/dev/null; then ccache -s; fi
[ "$status" = 0 ] || exit "$status"
mkdir -p build-native/tool
find build-native/tests/fff_print -path '*Release*' -type f \( -name nonplanar_slice_tool -o -name nonplanar_slice_tool.exe \) \
  -exec cp {} build-native/tool/ \;
ls -la build-native/tool
[ -n "$(ls build-native/tool)" ]
