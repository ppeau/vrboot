#!/usr/bin/env bash
# Cross-compile the Frame panel (Linux ARM64) and package it. Runs on x86_64 Linux (WSL Ubuntu or CI).
# One-time setup: sudo apt install -y cmake ninja-build g++-aarch64-linux-gnu
# Output: dist/vrboot-linux-arm64.tar.gz
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${VRBOOT_BUILD:-$HOME/.cache/vrboot-build}"
STAGE="$BUILD/stage/vrboot"
cmake -S "$ROOT/frame" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/frame/cmake/toolchain-aarch64-linux.cmake"
cmake --build "$BUILD"
rm -rf "$STAGE"
cmake --install "$BUILD" --prefix "$STAGE"
git -C "$ROOT" describe --tags --always --dirty 2>/dev/null > "$STAGE/VERSION" || echo dev > "$STAGE/VERSION"
mkdir -p "$ROOT/dist"
tar -C "$BUILD/stage" -czf "$ROOT/dist/vrboot-linux-arm64.tar.gz" vrboot
echo "built $ROOT/dist/vrboot-linux-arm64.tar.gz ($(cat "$STAGE/VERSION"))"
