#!/usr/bin/env bash
# Remove CatMascot for the current user. Leaves the udev typing rule in place
# unless --purge-input-rule is passed (it needs root).
set -euo pipefail

DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
PREFIX="$HOME/.local/opt/catmascot"

pkill -x catmascot 2>/dev/null || true

rm -f "$HOME/.local/bin/catmascot"
rm -f "$DATA_HOME/applications/catmascot.desktop"
rm -f "$CONFIG_HOME/autostart/catmascot.desktop"
rm -rf "$PREFIX"
for size in 16 24 32 48 64 128 256 512; do
    rm -f "$DATA_HOME/icons/hicolor/${size}x${size}/apps/catmascot.png"
done
rm -rf "$CONFIG_HOME/catmascot"

command -v update-desktop-database >/dev/null && update-desktop-database "$DATA_HOME/applications" >/dev/null 2>&1 || true
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -f -t "$DATA_HOME/icons/hicolor" >/dev/null 2>&1 || true

echo "CatMascot removed."
if [[ "${1:-}" == "--purge-input-rule" ]]; then
    sudo rm -f /etc/udev/rules.d/70-catmascot-input.rules
    sudo udevadm control --reload-rules
    sudo udevadm trigger --subsystem-match=input --action=change
    echo "Typing permission rule removed."
else
    echo "The udev typing rule is still installed at /etc/udev/rules.d/70-catmascot-input.rules."
    echo "Remove it with: sudo $0 --purge-input-rule"
fi
