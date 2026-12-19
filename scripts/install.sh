#!/usr/bin/env bash
# vrboot for the Steam Frame: installs the panel in your user folder (no sudo, nothing outside ~/).
#   curl -fsSL https://raw.githubusercontent.com/ppeau/vrboot/main/scripts/install.sh | bash
#   ... | bash -s -- --uninstall
# VRBOOT_TARBALL=/path/to/vrboot-linux-arm64.tar.gz installs a local build instead of the latest release.
set -euo pipefail
PREFIX="$HOME/.local/share/vrboot"
URL="https://github.com/ppeau/vrboot/releases/latest/download/vrboot-linux-arm64.tar.gz"
say() { echo "vrboot: $*"; }

if [ "${1:-}" = "--uninstall" ]; then
  systemctl --user stop vrboot-panel 2>/dev/null || true
  pkill -x vrboot-panel 2>/dev/null || true
  rm -rf "$PREFIX" "$HOME/.config/vrboot"
  say "removed (SteamVR forgets the panel when it next starts)"
  exit 0
fi

[ "$(uname -m)" = "aarch64" ] || { say "this is for the Steam Frame (Linux ARM64)"; exit 1; }
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
if [ -n "${VRBOOT_TARBALL:-}" ]; then
  cp "$VRBOOT_TARBALL" "$TMP/v.tar.gz"
else
  say "downloading the latest release"
  curl -fsSL -o "$TMP/v.tar.gz" "$URL"
fi
tar -C "$TMP" -xzf "$TMP/v.tar.gz"
[ -x "$TMP/vrboot/bin/vrboot-panel" ] || { say "bad package"; exit 1; }

# Stop the running panel (started by SteamVR or by a previous install), then replace the files.
systemctl --user stop vrboot-panel 2>/dev/null || true
pkill -x vrboot-panel 2>/dev/null || true
mkdir -p "$PREFIX"
rm -rf "$PREFIX/bin" "$PREFIX/lib" "$PREFIX/share"
cp -r "$TMP/vrboot/." "$PREFIX/"
say "installed $(cat "$PREFIX/VERSION" 2>/dev/null) in $PREFIX"

if pgrep -x vrserver >/dev/null 2>&1; then
  "$PREFIX/bin/vrboot-panel" --register || say "could not register with SteamVR: run $PREFIX/bin/vrboot-panel --register"
  /usr/bin/systemd-run --user --unit=vrboot-panel --collect "$PREFIX/bin/vrboot-panel" >/dev/null
  say "the vrboot panel is in the SteamVR dashboard; it starts with SteamVR from now on"
else
  say "start SteamVR, then run: $PREFIX/bin/vrboot-panel --register"
fi
