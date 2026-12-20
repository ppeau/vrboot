#!/usr/bin/env bash
# vrboot for the Steam Frame: installs the panel in your user folder (no sudo, nothing outside ~/).
#   curl -fsSL https://raw.githubusercontent.com/ppeau/vrboot/main/scripts/install.sh | bash
#   ... | bash -s -- --uninstall
# VRBOOT_TARBALL=/path/to/vrboot-linux-arm64.tar.gz installs a local build instead of the latest release.
set -euo pipefail
PREFIX="$HOME/.local/share/vrboot"
URL="https://github.com/ppeau/vrboot/releases/latest/download/vrboot-linux-arm64.tar.gz"
say() { echo "vrboot: $*"; }
UNIT="$HOME/.config/systemd/user/vrboot.service"
DESKTOP="$HOME/.local/share/applications/vrboot.desktop"

if [ "${1:-}" = "--uninstall" ]; then
  systemctl --user disable --now vrboot.service 2>/dev/null || true
  systemctl --user stop vrboot-panel 2>/dev/null || true
  pkill -x vrboot-panel 2>/dev/null || true
  rm -f "$UNIT" "$DESKTOP"
  systemctl --user daemon-reload 2>/dev/null || true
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
systemctl --user stop vrboot.service 2>/dev/null || true
systemctl --user stop vrboot-panel 2>/dev/null || true
pkill -x vrboot-panel 2>/dev/null || true
mkdir -p "$PREFIX"
rm -rf "$PREFIX/bin" "$PREFIX/lib" "$PREFIX/share"
cp -r "$TMP/vrboot/." "$PREFIX/"
say "installed $(cat "$PREFIX/VERSION" 2>/dev/null) in $PREFIX"

# Keep the panel in the dashboard: a user service waits for SteamVR, runs the panel, and runs it again after
# SteamVR restarts (it never starts SteamVR itself).
cat > "$PREFIX/run.sh" <<EOF
#!/bin/sh
while :; do
  if pgrep -x vrcompositor >/dev/null 2>&1; then
    [ -f "$PREFIX/.registered" ] || { "$PREFIX/bin/vrboot-panel" --register && touch "$PREFIX/.registered"; }
    "$PREFIX/bin/vrboot-panel"
  fi
  sleep 5
done
EOF
chmod +x "$PREFIX/run.sh"
mkdir -p "$(dirname "$UNIT")" "$(dirname "$DESKTOP")"
cat > "$UNIT" <<EOF
[Unit]
Description=vrboot panel in the SteamVR dashboard
StartLimitIntervalSec=0

[Service]
ExecStart=$PREFIX/run.sh
Restart=always
RestartSec=5

[Install]
WantedBy=default.target
EOF
# Also in the Frame's menu (+ > Launch a program > vrboot), to bring the panel back by hand.
cat > "$DESKTOP" <<EOF
[Desktop Entry]
Type=Application
Name=vrboot
Comment=Start or restart SteamVR on your PC
Exec=/usr/bin/systemctl --user restart vrboot.service
Icon=$PREFIX/share/vrboot/vrboot.png
Terminal=false
Categories=Utility;
EOF
rm -f "$PREFIX/.registered"
systemctl --user daemon-reload
systemctl --user enable vrboot.service >/dev/null 2>&1
systemctl --user restart vrboot.service
say "the vrboot panel is in the SteamVR dashboard, and starts with SteamVR from now on"
say "it is also in the Frame's menu: + > Launch a program > vrboot"
