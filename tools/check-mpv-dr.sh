#!/usr/bin/env bash
# check-mpv-dr.sh: the regression check for the mpv direct-rendering deadlock
# (Linux only; run it before cutting a build that touches src/ui/player_mpv.c
# or the display switch path).
#
# The bug (fixed in 3bd465b): with MPV_RENDER_PARAM_ADVANCED_CONTROL, mpv
# turns on direct rendering (DR) for software decode when GL_VENDOR is
# NVIDIA's or AMD's. The decoder then gets each frame buffer from the render
# thread (our loop thread) through a dispatch with no timeout, served only
# inside mpv_render_context_update. Whenever the loop blocks (the synchronous
# Windows mode change, a sync mpv_get_property, or the wait after the closing
# stop, where nothing calls update) decoder, core and loop deadlock: the stop
# at quit never ends ("mpv didn't finish stopping") or the start freezes.
#
# What it does:
#   - builds build/ (or takes --bin), and tools/shim/loop_hold.c into an
#     LD_PRELOAD shim that holds the loop thread where Windows blocks it (see
#     the shim's header for how it finds those moments):
#       --hold-ms (1500): at the pre-play display switch, both the early one
#         and the one at the first frame, like Windows' synchronous mode
#         change;
#       --quit-hold-ms (1000): just before the closing stop, after the Resume
#         Point is written (a slow SQLite write or any sync call there);
#       --stop-hold-ms (0): at the display restore after the stop.
#     Measured on a GTX 1650 with 8b0a133 (the bug): with no holds 1 of 8
#     rounds abandoned; with only the switch hold 0 of 14; with the hold
#     before the stop 6 of 6. That hold parks the decoder in DR's dispatch
#     when the stop reaches mpv's core, which makes the race certain;
##   - generates once a 30 s 2160p HEVC 10-bit clip with silent AAC, cached in
#     $BIGSCREEN_DR_CACHE (default ${TMPDIR:-/tmp}/bigscreen-dr-cache;
#     --clean-cache deletes it at the end);
#   - starts the fixture Sonarr/Radarr (tests/fixtures/serve_sources.py) on a
#     free port and a headless nested KWin on its own D-Bus session, and
#     kills both by PID on exit (trap); runs with the lock fd closed under
#     flock -o $BIGSCREEN_BENCH_LOCK (default $XDG_RUNTIME_DIR/bigscreen-bench.lock);
#   - writes a fixture config (hwdec=no, vd-lavc-threads=4, log_level debug)
#     whose [[path_map]] sends every fixture file to the clip, in private XDG
#     folders; never reads your config or media;
#   - runs bigscreen on the NVIDIA GPU through PRIME offload
#     (__EGL_VENDOR_LIBRARY_FILENAMES) when there is one, else DRI_PRIME=1 on
#     an AMD GPU; if the GL renderer is neither NVIDIA nor AMD, mpv never
#     enables DR, so it says "DR can't be exercised here" and exits 77 (skip);
#   - pins bigscreen to CPU 0 (--cpus, "all" for none), so software decode of
#     4K lags as on winbox's CPU;
#   - each round: BIGSCREEN_ACTIONS plays an Episode (select,select), the
#     shim holds the loop at the display switch, the first frame comes, and
#     BIGSCREEN_SCREENSHOT quits --quit-after-ms after the actions (during
#     playback). The log must say "the stop ended", not "didn't finish
#     stopping". Watchdog: no first frame within 20 s of the Play, or no exit
#     within 15 s of the quit, is a hang: the threads are dumped with
#     eu-stack (or gdb) into the run folder, and the process is killed.
#
# Prints a table per round; exit 0 when every round's stop ended, 1 on any
# hang, abandon or failed round, 77 when DR can't be exercised, 2 on a setup
# error.
#
# Usage: tools/check-mpv-dr.sh [--bin PATH] [--rounds N] [--cpus LIST|all]
#            [--hold-ms MS] [--quit-hold-ms MS] [--stop-hold-ms MS] [--quit-after-ms MS]
#            [--keep] [--clean-cache]
set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SELF="$ROOT/tools/$(basename "${BASH_SOURCE[0]}")"
MC_NAME=check-mpv-dr
. "$ROOT/tools/mpv-check-common.sh"
BIN= ROUNDS=6 CPUS=0 HOLD_MS=1500 STOP_HOLD_MS=0 QUIT_HOLD_MS=1000 QUIT_AFTER_MS=7000 KEEP=0 CLEAN_CACHE=0
ACTIONS=${BS_DR_ACTIONS:-select,select}
FIRST_FRAME_S=20 EXIT_S=15
CACHE=${BIGSCREEN_DR_CACHE:-${TMPDIR:-/tmp}/bigscreen-dr-cache}

die() { echo "check-mpv-dr: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
    --bin) BIN=$2; shift ;;
    --rounds) ROUNDS=$2; shift ;;
    --cpus) CPUS=$2; shift ;;
    --hold-ms) HOLD_MS=$2; shift ;;
    --stop-hold-ms) STOP_HOLD_MS=$2; shift ;;
    --quit-hold-ms) QUIT_HOLD_MS=$2; shift ;;
    --quit-after-ms) QUIT_AFTER_MS=$2; shift ;;
    --keep) KEEP=1 ;;
    --clean-cache) CLEAN_CACHE=1 ;;
    -h|--help) sed -n '2,/^set -uo/p' "$SELF" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) die "unknown argument $1 (see --help)" ;;
    esac
    shift
done

# The bench lock, taken with -o so nothing this script starts (KWin, its
# D-Bus) inherits it.
LOCK=${BIGSCREEN_BENCH_LOCK:-${XDG_RUNTIME_DIR:-/tmp}/bigscreen-bench.lock}
if [ -z "${BS_DR_LOCKED:-}" ]; then
    export BS_DR_LOCKED=1
    echo "check-mpv-dr: waiting for $LOCK" >&2
    exec flock -o "$LOCK" "$SELF" --rounds "$ROUNDS" --cpus "$CPUS" --hold-ms "$HOLD_MS" \
        --stop-hold-ms "$STOP_HOLD_MS" --quit-hold-ms "$QUIT_HOLD_MS" --quit-after-ms "$QUIT_AFTER_MS" ${BIN:+--bin "$BIN"} \
        $([ $KEEP = 1 ] && echo --keep) $([ $CLEAN_CACHE = 1 ] && echo --clean-cache)
fi

for tool in ffmpeg kwin_wayland dbus-run-session python3 cc; do
    command -v $tool >/dev/null || die "$tool is needed"
done
[ -n "${XDG_RUNTIME_DIR:-}" ] || die "XDG_RUNTIME_DIR isn't set"

# ---- The binary --------------------------------------------------------------
meson_run() { if command -v mise >/dev/null; then (cd "$ROOT" && mise exec -- meson "$@"); else (cd "$ROOT" && meson "$@"); fi; }
if [ -z "$BIN" ]; then
    [ -f "$ROOT/build/build.ninja" ] || meson_run setup build >/dev/null || die "meson setup build failed"
    meson_run compile -C build >/dev/null || die "meson compile -C build failed"
    BIN=$ROOT/build/src/cli/bigscreen
fi
[ -x "$BIN" ] || die "no bigscreen at $BIN"
BIN=$(realpath "$BIN")

# ---- The run folder and the teardown ----------------------------------------
RUN=$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-dr.XXXXXX") || die "can't make a temp folder"
PIDS=$RUN/pids
DRS= FX= BP=
kill_tree_of_run() { # bigscreen: the supervisor and its forked app
    [ -n "$BP" ] || return 0
    local c
    c=$(pgrep -P "$BP" 2>/dev/null)
    kill -KILL $c "$BP" 2>/dev/null
    wait "$BP" 2>/dev/null
    BP=
}
cleanup() {
    kill_tree_of_run
    if [ -n "$DRS" ]; then
        local kids
        kids=$(pgrep -P "$DRS" 2>/dev/null) # kwin_wayland and dbus-daemon
        [ -n "$kids" ] && echo "kwin+dbus $kids" >>"$PIDS" && kill $kids 2>/dev/null
        kill "$DRS" 2>/dev/null
        wait "$DRS" 2>/dev/null
    fi
    if [ -n "$FX" ]; then kill "$FX" 2>/dev/null; wait "$FX" 2>/dev/null; fi
    if [ $KEEP = 1 ]; then echo "check-mpv-dr: kept $RUN" >&2; else rm -rf "$RUN"; fi
    [ $CLEAN_CACHE = 1 ] && rm -rf "$CACHE"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# ---- The GPU ------------------------------------------------------------------
GPU_ENV=() GPU=
for d in /usr/share/glvnd/egl_vendor.d /etc/glvnd/egl_vendor.d; do
    if [ -f $d/10_nvidia.json ] && command -v nvidia-smi >/dev/null && nvidia-smi -L >/dev/null 2>&1; then
        GPU_ENV=(__EGL_VENDOR_LIBRARY_FILENAMES=$d/10_nvidia.json __NV_PRIME_RENDER_OFFLOAD=1
                 __GLX_VENDOR_LIBRARY_NAME=nvidia)
        GPU=nvidia
        break
    fi
done
if [ -z "$GPU" ] && grep -qx 0x1002 /sys/class/drm/card*/device/vendor 2>/dev/null; then
    GPU_ENV=(DRI_PRIME=1)
    GPU=amd
fi
if [ -z "$GPU" ]; then
    echo "check-mpv-dr: no NVIDIA or AMD GPU: mpv enables DR only on their GL, so DR can't be exercised here (skip)"
    exit 77
fi

# ---- The clip (once) -----------------------------------------------------------
mc_make_clip "$CACHE" || die "ffmpeg couldn't make the clip"
echo "check-mpv-dr: clip $CLIP"

# ---- The shim --------------------------------------------------------------------
SHIM=$RUN/loop_hold.so
cc -O2 -Wall -shared -fPIC -o "$SHIM" "$ROOT/tools/shim/loop_hold.c" -ldl || die "the shim didn't build"

# ---- The fixture library -----------------------------------------------------
mc_start_fixture "$ROOT" "$RUN/fixture.log" || die "the fixture didn't start (see $RUN/fixture.log)"
echo "fixture $FX" >>"$PIDS"
X=$RUN/xdg
mkdir -p "$X/config" "$X/data" "$X/cache" "$X/state" "$RUN/share"
CFG=$RUN/config.toml
mc_config "$CFG" "$PORT" "$RUN/share/movies" "$RUN/share/tv"
mc_link_share "$PORT" "$RUN/share" "$CLIP" || die "couldn't list the fixture's files"
XDG_ENV=(XDG_CONFIG_HOME=$X/config XDG_DATA_HOME=$X/data XDG_CACHE_HOME=$X/cache XDG_STATE_HOME=$X/state)
env "${XDG_ENV[@]}" "$BIN" --config "$CFG" --sync-once >"$RUN/sync.log" 2>&1 || die "--sync-once failed (see $RUN/sync.log; --keep keeps it)"
cp -a "$X/data" "$RUN/data.pristine"
cp -a "$X/state" "$RUN/state.pristine"

# ---- The nested KWin ------------------------------------------------------------
SOCK=bs-drcheck-$$
dbus-run-session -- sh -c 'exec env -u WAYLAND_DISPLAY -u DISPLAY kwin_wayland --virtual --width 1920 --height 1080 --socket "$1" --no-lockscreen' \
    sh "$SOCK" >"$RUN/kwin.log" 2>&1 &
DRS=$!
echo "dbus-run-session $DRS" >>"$PIDS"
for i in $(seq 100); do [ -S "$XDG_RUNTIME_DIR/$SOCK" ] && break; sleep 0.1; done
[ -S "$XDG_RUNTIME_DIR/$SOCK" ] || die "the nested KWin didn't start (see $RUN/kwin.log)"

# ---- The rounds ------------------------------------------------------------------
PIN=()
[ "$CPUS" != all ] && PIN=(taskset -c "$CPUS")
now() { date +%s.%N; }
since() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.1f", b - a }'; }

dump_threads() { # $1: the supervisor's pid, $2: the file
    local app
    app=$(pgrep -P "$1" 2>/dev/null | head -1)
    [ -n "$app" ] || app=$1
    if command -v eu-stack >/dev/null; then
        eu-stack -p "$app" >"$2" 2>&1
    elif command -v gdb >/dev/null; then
        gdb -p "$app" -batch -nx -ex "set debuginfod enabled off" -ex "thread apply all bt 25" >"$2" 2>&1
    else
        echo "no eu-stack or gdb" >"$2"
    fi
}

printf '%-5s %-5s %-4s %-11s %-10s %-26s %-6s %s\n' round holds DR "first frame" "quit→exit" stop exit verdict
FAILS=0 OKS=0 RENDERER=
for r in $(seq "$ROUNDS"); do
    rm -rf "$X/data" "$X/state"
    cp -a "$RUN/data.pristine" "$X/data"
    cp -a "$RUN/state.pristine" "$X/state"
    LOG=$RUN/round-$r.log
    : >"$LOG"
    env -u DISPLAY WAYLAND_DISPLAY="$SOCK" SDL_VIDEO_DRIVER=wayland "${XDG_ENV[@]}" "${GPU_ENV[@]}" \
        LD_PRELOAD="$SHIM" BS_HOLD_SWITCH_MS="$HOLD_MS" BS_HOLD_STOP_MS="$STOP_HOLD_MS" BS_HOLD_QUIT_MS="$QUIT_HOLD_MS" \
        BIGSCREEN_WINDOW_SIZE=1280x720 BIGSCREEN_ACTIONS="$ACTIONS" \
        BIGSCREEN_SCREENSHOT="$RUN/shot-$r.png" BIGSCREEN_SCREENSHOT_DELAY_MS="$QUIT_AFTER_MS" \
        "${PIN[@]}" "$BIN" --config "$CFG" >"$LOG" 2>&1 &
    BP=$!
    echo "bigscreen round $r $BP" >>"$PIDS"
    t0=$(now) tplay= tff= tquit= texit= hang=
    while :; do
        t=$(now)
        alive=1
        kill -0 "$BP" 2>/dev/null || alive=0
        [ -z "$tplay" ] && grep -q ' playback: play ' "$LOG" && tplay=$t
        [ -z "$tff" ] && grep -q ' mpv: first frame' "$LOG" && tff=$t
        [ -z "$tquit" ] && grep -q ' ui: screenshot written' "$LOG" && tquit=$t
        if [ $alive = 0 ]; then texit=$t; break; fi
        if [ -z "$tff" ]; then
            ref=${tplay:-$t0} lim=$FIRST_FRAME_S
            [ -z "$tplay" ] && lim=$((FIRST_FRAME_S + 15))
            if [ "$(since "$ref" "$t" | cut -d. -f1)" -ge $lim ]; then hang="no first frame"; break; fi
        fi
        if [ -n "$tquit" ] && [ "$(since "$tquit" "$t" | cut -d. -f1)" -ge $EXIT_S ]; then hang="no exit after quit"; break; fi
        if [ -n "$tff" ] && [ -z "$tquit" ] &&
            [ "$(since "$tff" "$t" | cut -d. -f1)" -ge $((QUIT_AFTER_MS / 1000 + EXIT_S)) ]; then
            hang="no quit (loop stuck?)"; break
        fi
        sleep 0.1
    done
    code=-
    if [ -n "$hang" ]; then
        dump_threads "$BP" "$RUN/stack-$r.txt"
        kill_tree_of_run
    else
        wait "$BP"; code=$?
        BP=
    fi
    [ -z "$RENDERER" ] && RENDERER=$(grep -m1 -o ' ui: SDL .*, GL .*' "$LOG" | sed 's/^ ui: //')
    if [ $r = 1 ] && [ -n "$RENDERER" ] && ! echo "$RENDERER" | grep -qE 'NVIDIA|AMD|Radeon|ATI'; then
        echo "check-mpv-dr: bigscreen got $RENDERER: not NVIDIA or AMD GL, so DR can't be exercised here (skip)"
        exit 77
    fi
    holds=$(grep -c '^### loop_hold: ' "$LOG")
    dr=?
    grep -q 'DR enabled: yes' "$LOG" && dr=on
    grep -qE 'DR failed - disabling|DR path suspected slow' "$LOG" && [ $dr = ? ] && dr=off
    ff=-; [ -n "$tff" ] && ff="$(since "${tplay:-$t0}" "$tff") s"
    qe=-; [ -n "$tquit" ] && [ -n "$texit" ] && qe="$(since "$tquit" "$texit") s"
    stop=$(grep -o 'the stop ended [0-9.]* ms' "$LOG" | tail -1 | sed 's/the stop //')
    if grep -q "didn't finish stopping" "$LOG"; then
        stop="ABANDONED ($(grep -o "didn't finish stopping within [0-9.]* s" "$LOG" | head -1 | sed 's/.*within //'))"
    fi
    [ -z "$stop" ] && stop="no stop line"
    verdict=ok
    if [ -n "$hang" ]; then verdict="HANG: $hang (threads: stack-$r.txt)"
    elif [[ $stop == ABANDONED* ]]; then verdict=ABANDON
    elif [ -z "$tff" ]; then verdict="FAIL: no first frame"
    elif [ -z "$tquit" ] || [ "$(awk -v a="$tff" -v b="$tquit" 'BEGIN{print (b > a)}')" != 1 ]; then verdict="FAIL: quit not during playback"
    elif [ "$stop" = "no stop line" ]; then verdict="FAIL: no stop line"
    elif [ "$HOLD_MS" -gt 0 ] && ! grep -q '^### loop_hold: .* at the display switch' "$LOG"; then
        verdict="FAIL: the shim never held the loop at the display switch"
    elif [ "$QUIT_HOLD_MS" -gt 0 ] && ! grep -q '^### loop_hold: .* at the closing stop' "$LOG"; then
        verdict="FAIL: the shim never held the loop before the closing stop"
    fi
    [ "$verdict" = ok ] && OKS=$((OKS + 1)) || FAILS=$((FAILS + 1))
    printf '%-5s %-5s %-4s %-11s %-10s %-26s %-6s %s\n' "$r" "$holds" "$dr" "$ff" "$qe" "$stop" "$code" "$verdict"
done

echo "check-mpv-dr: $(basename "$BIN") $(grep -m1 -o 'commit [0-9a-f]*' "$RUN/round-1.log"), $GPU: $RENDERER"
echo "check-mpv-dr: loop held ${HOLD_MS} ms at the display switch, ${QUIT_HOLD_MS} ms before the closing stop, ${STOP_HOLD_MS} ms after it; cpus $CPUS, quit ${QUIT_AFTER_MS} ms after the actions"
if [ $FAILS -gt 0 ]; then
    echo "check-mpv-dr: FAIL: $FAILS of $ROUNDS rounds hung, abandoned mpv or failed$([ $KEEP = 1 ] || echo ' (--keep keeps the logs and thread dumps)')"
    exit 1
fi
echo "check-mpv-dr: PASS: $OKS of $ROUNDS rounds, every stop ended"
exit 0
