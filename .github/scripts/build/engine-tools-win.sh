#!/usr/bin/env bash
set -euo pipefail

install_tool() {
  local name=$1 url=$2 checksum=$3 directory=$4
  if command -v "$name" >/dev/null; then return; fi
  curl --fail --location --silent --show-error --retry 3 "$url" -o "$name.zip"
  echo "$checksum  $name.zip" | sha256sum --check -
  7z x -y "$name.zip" >/dev/null
  test -f "$directory/$name.exe"
  cygpath -aw "$directory" >> "$GITHUB_PATH"
}

cd "$(cygpath -u "$RUNNER_TEMP")"
if ! cmake --version | head -1 | grep -Eq 'version (3\.3[01]|4\.[012])\.'; then
  python -m pip install --quiet 'cmake>=3.30,<4.3'
  python -c 'import cmake; print(cmake.CMAKE_BIN_DIR)' >> "$GITHUB_PATH"
fi
command -v ninja
install_tool ccache https://github.com/ccache/ccache/releases/download/v4.14.4/ccache-4.14.4-windows-x86_64.zip \
  e3084bd3660319dd27d561edb95e33a926b11ca1617985ea50ed8a2ec24fe80e ccache-4.14.4-windows-x86_64
if [ "$1" = true ]; then
  install_tool nasm https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/nasm-2.16.03-win64.zip \
    3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6 nasm-2.16.03
fi
