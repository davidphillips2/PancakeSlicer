#!/usr/bin/env bash
set -euo pipefail

usage() {
  echo "usage: dev-engine.sh [path|key] [--preset NAME] [--ephemeral] [-j N]" >&2
  echo "       dev-engine.sh gc [KEEP]" >&2
  exit 2
}

root=$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)
cache=${PANCAKE_ENGINE_CACHE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/pancakeslicer/engine}
preset=dev
ephemeral=0
jobs=${PANCAKE_BUILD_JOBS:-}
mesh_plugin=${PANCAKE_MESH_FORMAT_PLUGIN:-OFF}
keep=5
cmd=path

case "${1:-}" in path|key|gc) cmd=$1; shift ;; esac
if [ "$cmd" = gc ] && [ $# -gt 0 ]; then
  [[ $1 =~ ^[0-9]+$ ]] || usage
  keep=$1
  shift
fi
while [ $# -gt 0 ]; do
  case "$1" in
    --ephemeral) ephemeral=1; shift ;;
    --preset) preset=${2:?}; shift 2 ;;
    -j) jobs=${2:?}; shift 2 ;;
    *) usage ;;
  esac
done
case "$preset" in
  dev) bdir=build-dev ;;
  dev-relwithdebinfo) bdir=build-dev-debug ;;
  *) usage ;;
esac
case "$mesh_plugin" in
  ON|OFF) ;;
  *) echo "PANCAKE_MESH_FORMAT_PLUGIN must be ON or OFF" >&2; exit 2 ;;
esac

inputs=(
  engine/src
  engine/deps_src
  engine/deps
  engine/cmake
  engine/CMakeLists.txt
  engine/CMakePresets.json
  engine/dev.cmake
  engine/version.inc
  engine/tests/CMakeLists.txt
  engine/tests/fff_print
  ':!engine/tests/fff_print/test_*'
  ':!*.md'
)

hash() {
  if command -v sha256sum >/dev/null; then sha256sum; else shasum -a 256; fi | cut -c1-16
}

source_list() (
  cd "$root"
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  objects=$(cd "$(git rev-parse --git-path objects)" && pwd)
  cp -p "$(git rev-parse --git-path index)" "$tmp/index"
  mkdir "$tmp/objects"
  export GIT_INDEX_FILE=$tmp/index GIT_OBJECT_DIRECTORY=$tmp/objects GIT_ALTERNATE_OBJECT_DIRECTORIES=$objects
  git add -A -- "${inputs[@]}"
  git ls-files -s -- "${inputs[@]}"
)

engine_key() {
  local os arch compiler sources
  os=$(uname -s | tr '[:upper:]' '[:lower:]')
  arch=$(uname -m)
  compiler=$(${CXX:-c++} --version)
  sources=$(source_list)
  printf '%s-%s-%s-' "$os" "$arch" "$preset"
  printf '%s\n' "$compiler" "${CFLAGS:-}" "${CXXFLAGS:-}" "${LDFLAGS:-}" "${PANCAKE_DEPS_DIR:-}" "$mesh_plugin" "$sources" | hash
}

default_jobs() {
  local cpus mem
  if [ -r /proc/meminfo ]; then
    cpus=$(nproc)
    mem=$(awk '/^MemAvailable:/ {print int($2 / 2621440)}' /proc/meminfo)
  else
    cpus=$(sysctl -n hw.ncpu)
    mem=$(( $(sysctl -n hw.memsize) / 4294967296 ))
  fi
  printf '%s\n' "$cpus" "$mem" 4 | sort -n | head -n 1 | sed 's/^0$/1/'
}

build() {
  local key=$1 tool=$2
  mkdir -p "$cache"
  if command -v flock >/dev/null; then
    exec 8>"$cache/$key.lock" 9>"$(cd "$root" && cd "$(git rev-parse --git-dir)" && pwd)/dev-engine.lock"
    flock 8
    [ -x "$tool" ] && return
    flock 9
  fi
  jobs=${jobs:-$(default_jobs)}
  echo "building $key with $jobs jobs" >&2
  (
    cd "$root/engine"
    cmake --preset "$preset" -DPANCAKE_MESH_FORMAT_PLUGIN="$mesh_plugin"
    git_commit_hash=0000000000000000000000000000000000000000 cmake --build --preset "$preset" --parallel "$jobs"
  ) >&2 8>&- 9>&-
  if [ "$(engine_key)" != "$key" ]; then
    echo "engine sources changed during the build, run it again" >&2
    return 1
  fi
  mkdir -p "${tool%/*}"
  if [ "$mesh_plugin" = ON ]; then
    cp "$root/$bdir/tests/fff_print/libpancake_assimp.so" "${tool%/*}/"
  fi
  cp "$root/$bdir/tests/fff_print/nonplanar_slice_tool" "$tool.$$"
  mv -f "$tool.$$" "$tool"
  if [ "$ephemeral" = 1 ]; then rm -rf "${root:?}/$bdir"; fi
}

case "$cmd" in
  key) engine_key ;;
  path)
    key=$(engine_key)
    tool=$cache/$key/nonplanar_slice_tool
    [ -x "$tool" ] || build "$key" "$tool"
    touch "$tool"
    echo "$tool"
    ;;
  gc)
    for tool in "$cache"/*/nonplanar_slice_tool; do
      [ -e "$tool" ] || exit 0
    done
    ls -t "$cache"/*/nonplanar_slice_tool | tail -n "+$((keep + 1))" | while IFS= read -r tool; do
      rm -rf "${tool%/*}" "${tool%/*}.lock"
    done
    ;;
esac
