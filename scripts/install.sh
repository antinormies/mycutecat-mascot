#!/usr/bin/env bash
# Install CatMascot for the current user (no root required).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
PREFIX="$HOME/.local/opt/catmascot"
BIN_DIR="$HOME/.local/bin"
APP_DIR="$DATA_HOME/applications"
ICON_ROOT="$DATA_HOME/icons/hicolor"
AUTOSTART_DIR="$CONFIG_HOME/autostart"

echo "==> Building"
make -C "$ROOT" -j"$(nproc)" catmascot

echo "==> Installing to $PREFIX"
install -d "$PREFIX/bin" "$PREFIX/share" "$BIN_DIR" "$APP_DIR" "$AUTOSTART_DIR"
install -m755 "$ROOT/build/catmascot" "$PREFIX/bin/catmascot"
install -m644 "$ROOT/assets/cat.glb" "$PREFIX/share/cat.glb"
for who in mother daughter; do
    if [[ -f "$ROOT/assets/family/$who.glb" ]]; then
        install -Dm644 "$ROOT/assets/family/$who.glb" "$PREFIX/share/family/$who.glb"
    fi
done

echo "==> Desktop entry + autostart"
sed "s|/home/dani/.local/bin/catmascot|$BIN_DIR/catmascot|g" \
    "$ROOT/packaging/catmascot.desktop" > "$APP_DIR/catmascot.desktop"
sed "s|/home/dani/.local/bin/catmascot|$BIN_DIR/catmascot|g" \
    "$ROOT/packaging/catmascot-autostart.desktop" > "$AUTOSTART_DIR/catmascot.desktop"
ln -sfn "$PREFIX/bin/catmascot" "$BIN_DIR/catmascot"

echo "==> Icons"
for size in 16 24 32 48 64 128 256 512; do
    src="$ROOT/packaging/icons/catmascot-${size}.png"
    if [[ -f "$src" ]]; then
        install -Dm644 "$src" "$ICON_ROOT/${size}x${size}/apps/catmascot.png"
    fi
done
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -f -t "$ICON_ROOT" >/dev/null 2>&1 || true
command -v update-desktop-database >/dev/null && update-desktop-database "$APP_DIR" >/dev/null 2>&1 || true

cat <<EOF

Installed.

  Start now:      catmascot
  App menu:       "CatMascot"
  Autostart:      $AUTOSTART_DIR/catmascot.desktop (remove to disable)
  Config:         $CONFIG_HOME/catmascot/config.ini
  Uninstall:      $ROOT/scripts/uninstall.sh

Typing reactions need a one-time permission (Wayland blocks key logging):
  sudo $ROOT/scripts/enable-typing-sense.sh

Music reactions work immediately (output monitor only, no microphone).
EOF
