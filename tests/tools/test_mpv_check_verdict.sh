#!/usr/bin/env bash
# The verdicts of tools/check-mpv-dr.sh and tools/check-mpv-wine.sh, run on
# canned logs and times (the scripts themselves need a GPU, Wine and a
# nested KWin). Sources tools/mpv-check-common.sh.
#
#   tests/tools/test_mpv_check_verdict.sh <path to mpv-check-common.sh>
set -uo pipefail

common="${1:?usage: test_mpv_check_verdict.sh <mpv-check-common.sh>}"
MC_NAME=test-mpv-check
. "$common"

tmp="$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-test-mpv-check.XXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT

fails=0
ok()   { echo "ok   - $*"; }
fail() { echo "FAIL - $*"; fails=$((fails + 1)); }
expect() { # <what> <expected> <got>
    if [ "$3" = "$2" ]; then ok "$1: $3"; else fail "$1: expected \"$2\", got \"$3\""; fi
}

# ---- check-mpv-dr.sh: one round's verdict (Codex BX-1) ----------------------
# A round that did everything: both holds, first frame, quit during
# playback, the stop ended.
LOG=$tmp/round.log
cat >"$LOG" <<'EOF'
### loop_hold: holding the loop thread 1500 ms at the display switch
12:00:01.000 info  mpv: first frame
12:00:08.000 info  ui: screenshot written
### loop_hold: holding the loop thread 1000 ms at the closing stop
12:00:08.100 debug mpv: the stop ended 40.0 ms after it was sent
EOF
HOLD_MS=1500 QUIT_HOLD_MS=1000
dr_round() { # <code>: the rest as in the clean round
    hang= stop="ended 40.0 ms" tff=100.5 tquit=107.5 code=$1
    mc_dr_verdict "$LOG" 1
    echo "$verdict"
}
expect "dr: a clean round with exit 0" ok "$(dr_round 0)"
# The app crashed after the stop line (in mpv_render_context_free, say):
# everything in the log looks fine, but the Supervisor exits nonzero.
expect "dr: a crash after the stop (exit 139)" "FAIL: exit code 139" "$(dr_round 139)"
expect "dr: exit 1 after the stop" "FAIL: exit code 1" "$(dr_round 1)"
hang="no exit after quit" stop="no stop line" tff=100.5 tquit=107.5 code=-
mc_dr_verdict "$LOG" 3
expect "dr: a hang still says HANG" "HANG: no exit after quit (threads: stack-3.txt)" "$verdict"

if [ $fails -gt 0 ]; then echo "$fails failed"; exit 1; fi
echo "all passed"
