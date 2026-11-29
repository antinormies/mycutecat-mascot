#!/usr/bin/env bash
# End-to-end smoke test for the installed/built mascot. Captures the composited
# desktop, exercises IPC, and verifies a clean shutdown. Safe to rerun.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${1:-$ROOT/build/catmascot}"
SHOTS="$ROOT/build/shots"
LOG="$SHOTS/catmascot-smoke.log"
mkdir -p "$SHOTS"

if [[ ! -x "$BIN" ]]; then
  echo "missing binary: $BIN (run make catmascot)" >&2
  exit 1
fi

pkill -x catmascot 2>/dev/null || true
sleep 0.5

echo "==> launching $BIN"
setsid env GDK_BACKEND=x11 DISPLAY="${DISPLAY:-:1}" "$BIN" --background \
  >"$LOG" 2>&1 </dev/null &
for _ in $(seq 1 60); do
  if "$BIN" --status >/tmp/opencode/catmascot-status.txt 2>/dev/null; then
    break
  fi
  sleep 0.25
done
"$BIN" --status

PID="$(pgrep -x catmascot | head -1)"
echo "==> pid=$PID"
ps -o pid,rss,pcpu,etime,cmd -p "$PID"
awk '/^Pss:/{print "PSS: " $2 " " $3}' "/proc/$PID/smaps_rollup" 2>/dev/null || true

echo "==> screenshot (idle)"
spectacle -b -n -f -o "$SHOTS/app_idle.png" >/dev/null 2>&1 || true

echo "==> ipc: say + dance"
"$BIN" --say "smoke test"
"$BIN" --dance
sleep 2
spectacle -b -n -f -o "$SHOTS/app_dance.png" >/dev/null 2>&1 || true

echo "==> ipc: pause/resume/toggle"
"$BIN" --pause
"$BIN" --resume
"$BIN" --toggle
sleep 0.5
"$BIN" --toggle

echo "==> ipc: quit"
"$BIN" --quit
for _ in $(seq 1 20); do
  if ! pgrep -x catmascot >/dev/null; then
    echo "quit cleanly"
    exit 0
  fi
  sleep 0.25
done
echo "FAIL: process still running" >&2
exit 1
