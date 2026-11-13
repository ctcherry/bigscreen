#!/usr/bin/env bash
# Checks meson/cross/wine-wrapper.sh against ticket 27's stall: a program the
# wrapper runs while no Wine server is up must not hand its stdout to the
# server and its background processes. Meson waits for EOF on a test's
# output, so the test that started the server was held until the server
# exited (never, while another test kept it busy) and marked TIMEOUT.
#
# Usage: tools/check-wine-wrapper.sh [wrapper]   (default: the repo's)
# Uses a throwaway Wine prefix under $TMPDIR (or BIGSCREEN_WINEPREFIX) and
# stops that prefix's server first. Exit 0: EOF came with the exit.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
wrapper=${1:-$here/meson/cross/wine-wrapper.sh}
work=$(mktemp -d "${TMPDIR:-/tmp}/check-wine-wrapper.XXXXXX")
export BIGSCREEN_WINEPREFIX=${BIGSCREEN_WINEPREFIX:-$work/wineprefix}
export WINEPREFIX=$BIGSCREEN_WINEPREFIX WINEDEBUG=-all
other=
cleanup() {
    [ -n "$other" ] && kill "$other" 2>/dev/null || true
    wineserver -k 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

# Make the prefix, then stop its server so the program below starts it.
"$wrapper" cmd /c exit </dev/null >/dev/null 2>&1
wineserver -k 2>/dev/null || true
wineserver -w

mkfifo "$work/out"
( cat "$work/out" >"$work/text"; date +%s.%N >"$work/eof" ) &
reader=$!
"$wrapper" cmd /c echo hello >"$work/out" 2>&1 &
prog=$!
sleep 1
# The other parallel test, keeping the server busy for 40 s.
"$wrapper" cmd /c "ping -n 40 127.0.0.1 >nul" </dev/null >/dev/null 2>&1 &
other=$!
wait "$prog"
exited=$(date +%s.%N)
for _ in $(seq 1 50); do
    [ -e "$work/eof" ] && break
    sleep 0.2
done
grep -q hello "$work/text" || { echo "FAIL: the program's output is missing"; exit 1; }
if [ ! -e "$work/eof" ]; then
    echo "FAIL: the output pipe is still open 10 s after the program exited (held by the Wine server's processes)"
    exit 1
fi
awk -v a="$exited" -v b="$(cat "$work/eof")" 'BEGIN { d = b - a; printf "ok: EOF %.1f s after the program exited\n", d < 0 ? 0 : d }'
wait "$reader" || true
