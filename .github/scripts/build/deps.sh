#!/usr/bin/env bash
set -euo pipefail
os=$1 arch=$2
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
here=$(dirname "$0")
source "$here/deps-$os.sh"
configure "$arch"
targets=()
for t in $(cat "$here/deps-targets.txt"); do
  if has "$t"; then targets+=("$t"); fi
done
echo "Building: ${targets[*]}"
cmake --build engine/deps/build --config Release --target "${targets[@]}" --parallel "$jobs"
