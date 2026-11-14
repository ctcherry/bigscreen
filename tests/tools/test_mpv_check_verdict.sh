#!/usr/bin/env bash
# The verdicts of tools/check-mpv-dr.sh and tools/check-mpv-wine.sh, run on
# canned logs and times, and check-mpv-dr.sh's private runtime dir (the
# scripts themselves need a GPU, Wine and a nested KWin). Sources
# tools/mpv-check-common.sh.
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

# ---- check-mpv-wine.sh: the watchdog (Codex BX-2) ---------------------------
# Times in seconds from the start; the script's limits.
FIRST_FRAME_S=40 EXIT_S=20 QUIT_AFTER_MS=7000
wd() { # <tff> <tquit> <now>
    mc_wine_watchdog 1000.0 "${1:+$(awk -v x="$1" 'BEGIN { print 1000 + x }')}" \
        "${2:+$(awk -v x="$2" 'BEGIN { print 1000 + x }')}" "$(awk -v x="$3" 'BEGIN { print 1000 + x }')"
    echo "$hang"
}
expect "wine: waiting for the first frame" "" "$(wd "" "" 39.9)"
expect "wine: no first frame" "no first frame within 40 s" "$(wd "" "" 40.0)"
expect "wine: playing, before the quit" "" "$(wd 10.0 "" 36.9)"
expect "wine: quit, waiting for the exit" "" "$(wd 10.0 17.0 36.9)"
expect "wine: no exit after the quit" "no exit 20 s after the quit" "$(wd 10.0 17.0 37.0)"
# The first frame came, then the loop stalled before the screenshot: the
# first-frame limit no longer applies and the exit limit hasn't started.
expect "wine: no quit after the first frame" \
    "no quit within 27 s of the first frame (loop stuck?)" "$(wd 10.0 "" 37.0)"
expect "wine: stuck for good" \
    "no quit within 27 s of the first frame (loop stuck?)" "$(wd 10.0 "" 3600)"
expect "wine: the quit came before the first frame" "no exit 20 s after the quit" "$(wd "" 5.0 25.0)"

# ---- check-mpv-dr.sh: the private runtime dir (Codex BX-7) -------------------
# A desktop runtime dir with a native bigscreen's lock and the audio sockets.
desk=$tmp/desk
mkdir -p "$desk/pulse" "$tmp/t"
: >"$desk/bigscreen.lock"
: >"$desk/pipewire-0"
rt_case() { # <what> <TMPDIR>: RT is new, 0700, short, holds only the audio links
    local what=$1 base
    RT=
    TMPDIR=$2 XDG_RUNTIME_DIR=$desk mc_runtime_dir bs-drcheck-123456 || { fail "$what: mc_runtime_dir failed"; return; }
    base=$2; [ $((${#base} + 14 + 17)) -le 100 ] || base=/tmp
    case $RT in "$base"/bs-rt.*) ok "$what: under $base" ;; *) fail "$what: RT=$RT, not under $base" ;; esac
    expect "$what: mode" 700 "$(stat -c %a "$RT")"
    [ $((${#RT} + 1 + 17)) -lt 108 ] && ok "$what: socket path fits" || fail "$what: $RT is too long for a socket"
    expect "$what: contents" "pipewire-0 pulse" "$(cd "$RT" && echo *)"
    expect "$what: pulse is the desktop's" "$desk/pulse" "$(readlink "$RT/pulse")"
    rm -rf -- "$RT"
}
rt_case "rt: a short TMPDIR" "$tmp/t"
long=$tmp/t/$(printf 'x%.0s' $(seq 90))
mkdir -p "$long"
rt_case "rt: a TMPDIR too long for a socket" "$long"
# Without audio sockets on the desktop, nothing is linked.
RT=
XDG_RUNTIME_DIR=$tmp/t TMPDIR=$tmp/t mc_runtime_dir s
expect "rt: no audio sockets" "*" "$(cd "$RT" && echo *)"
rm -rf -- "$RT"

if [ $fails -gt 0 ]; then echo "$fails failed"; exit 1; fi
echo "all passed"
