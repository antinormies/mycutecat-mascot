#!/usr/bin/env bash
# One-time: grant the current desktop user read access to keyboard devices so
# CatMascot can react to typing. Requires sudo (root), because /dev/input is
# root:input by design. Reversible: see the rule file header.
set -euo pipefail

if [[ ${EUID} -ne 0 ]]; then
  echo "This script needs root. Run:"
  echo "  sudo $0"
  exit 1
fi

USER_NAME="${SUDO_USER:-}"
if [[ -z "$USER_NAME" || "$USER_NAME" == "root" ]]; then
  echo "Run this via sudo from your normal user account (SUDO_USER is unset)." >&2
  exit 1
fi

HERE="$(cd "$(dirname "$0")" && pwd)"
install -Dm644 "$HERE/../packaging/70-catmascot-input.rules" /etc/udev/rules.d/70-catmascot-input.rules
udevadm control --reload-rules
udevadm trigger --subsystem-match=input --action=change
sleep 1

echo "Installed /etc/udev/rules.d/70-catmascot-input.rules"
echo "ACLs for ${USER_NAME}:"
found=0
for dev in /dev/input/event*; do
  if getfacl -p "$dev" 2>/dev/null | grep -q "^user:${USER_NAME}:rw"; then
    echo "  ok  $dev"
    found=1
  fi
done
if [[ $found -eq 0 ]]; then
  echo "  (no keyboard event device got an ACL yet)" >&2
  echo "  Try: sudo udevadm trigger --subsystem-match=input --action=change" >&2
  exit 2
fi
echo "Done. CatMascot can now sense typing. Restart it if it is already running."
