#!/usr/bin/env bash
set -euo pipefail
target=$1 os=$2 runner=${3:-}
if [ -z "$runner" ]; then
  case "$target" in
    mac-*) runner=macos-15 ;;
    win-*) runner=windows-2025 ;;
    linux-arm64) runner=ubuntu-24.04-arm ;;
    *) runner=ubuntu-24.04 ;;
  esac
fi
cd "$(git rev-parse --show-toplevel)"
b=.github/scripts/build
h() { if command -v sha256sum >/dev/null; then sha256sum; else shasum -a 256; fi | cut -c1-16; }
code_files() { git ls-files -s -- "$@" | awk -F '\t' '$2 !~ /\.md$/'; }
code_tree() { code_files "$@" | h; }
deps=(engine/deps engine/cmake/modules "$b/deps.sh" "$b/deps-targets.txt" "$b/deps-$os.sh")
deps_hash=$(printf '%s\n%s\n%s\n' "$target" "$runner" "$(code_tree "${deps[@]}")" | h)
code=(engine/src engine/deps_src engine/cmake engine/CMakeLists.txt engine/version.inc engine/tests/CMakeLists.txt engine/tests/fff_print/CMakeLists.txt ':(glob)engine/tests/fff_print/nonplanar_*')
source_sha=$(code_files "${code[@]}" | if command -v sha1sum >/dev/null; then sha1sum; else shasum -a 1; fi | cut -c1-40)
engine_hash=$(printf '%s\n%s\n' "$deps_hash" "$(code_tree "${code[@]}" "$b/engine.sh" "$b/engine-$os.sh")" | h)
reference_hash=$(printf '%s\n%s\n' "$source_sha" "$(code_tree engine/resources engine/scripts/qualification)" | h)
{
  echo "deps=deps-$target-$deps_hash.tar.gz"
  echo "engine=engine-$target-$engine_hash.tar.gz"
  echo "source=$source_sha"
  echo "reference=engine-reference-$reference_hash.tar.gz"
} >> "${GITHUB_OUTPUT:-/dev/stdout}"
