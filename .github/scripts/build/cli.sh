#!/usr/bin/env bash
set -euo pipefail
version=$1
mkdir -p "$2"
out=$(cd "$2" && pwd)
cd "$(dirname "$0")/../../../server"
for target in linux/amd64 linux/arm64 darwin/arm64 darwin/amd64 windows/amd64; do
  os=${target%/*} arch=${target#*/} suffix=
  [ "$os" = windows ] && suffix=.exe
  CGO_ENABLED=0 GOOS=$os GOARCH=$arch go build -trimpath -mod=vendor -ldflags "-s -w -X main.version=$version" -o "$out/pancake-$os-$arch$suffix" ./cmd/pancake
done
ls -l "$out"
