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

# The panel starts when the user starts it: + > Launch a program > vrboot. launch.sh registers it with SteamVR the
# first time. "Start with SteamVR" in the panel (off unless the user turns it on) adds the user service vrboot.service,
# which starts the panel once each time SteamVR starts; the marker file keeps that choice across installs.
cat > "$PREFIX/launch.sh" <<EOF
#!/bin/sh
[ -f "$PREFIX/.registered" ] || { "$PREFIX/bin/vrboot-panel" --register && touch "$PREFIX/.registered"; }
exec "$PREFIX/bin/vrboot-panel"
EOF
chmod +x "$PREFIX/launch.sh"
rm -f "$PREFIX/run.sh"
mkdir -p "$(dirname "$UNIT")" "$(dirname "$DESKTOP")"
if [ -f "$HOME/.config/vrboot/autostart" ]; then
  cat > "$UNIT" <<'EOF'
[Unit]
Description=Start vrboot with SteamVR (turned on in vrboot's panel)

[Service]
ExecStart=/bin/sh -c 'last=; while :; do p=$$(pgrep -x vrcompositor | head -n1); if [ -n "$$p" ] && [ "$$p" != "$$last" ]; then last=$$p; sleep 8; systemctl --user -q is-active vrboot-panel.service || /usr/bin/systemd-run --user --unit=vrboot-panel --collect %h/.local/share/vrboot/launch.sh; fi; sleep 3; done'
Restart=always
RestartSec=5

[Install]
WantedBy=default.target
EOF
  systemctl --user daemon-reload
  systemctl --user enable vrboot.service >/dev/null 2>&1
else
  # vrboot 1.1.1 and earlier always kept the panel in the dashboard: no longer, unless the user turns it on
  systemctl --user disable vrboot.service >/dev/null 2>&1 || true
  rm -f "$UNIT"
  systemctl --user daemon-reload
fi
# In the Frame's menu (+ > Launch a program > vrboot): the user starts the panel from there.
cat > "$DESKTOP" <<EOF
[Desktop Entry]
Type=Application
Name=vrboot
Comment=Start or restart SteamVR on your PC
Exec=/usr/bin/systemd-run --user --unit=vrboot-panel --collect $PREFIX/launch.sh
Icon=$PREFIX/share/vrboot/vrboot.png
Terminal=false
Categories=Utility;
EOF
rm -f "$PREFIX/.registered"
if [ -x "$HOME/.local/share/handpeek/current/bin/handpeek-holes" ]; then
  say "handpeek can now start or restart SteamVR on the PC from its panel"
fi
say "start the vrboot panel from the Frame's menu: + > Launch a program > vrboot"
