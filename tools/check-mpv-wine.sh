#!/usr/bin/env bash
# check-mpv-wine.sh: a smoke test of the Windows build's playback start and
# quit under Wine. Run it with tools/check-mpv-dr.sh before cutting a build
# that touches src/ui/player_mpv.c or the display switch path.
#
# It is NOT the direct-rendering regression check: Wine's GL is Mesa, and
# mpv enables DR only when GL_VENDOR is NVIDIA's or AMD's ("DR path
# suspected slow/uncached, disabling"), so the deadlock can't happen here
# with or without the bug. tools/check-mpv-dr.sh is the regression check.
# This one shows the Windows build still plays to the first frame and that
# its stop at quit ends.
#
# What it does:
#   - builds build-win (README's cross build: meson/cross/windows-x86_64.ini
#     plus ~/.cache/bigscreen-win/x86_64/prefix.ini), or takes --exe-dir, a
#     folder with bigscreen.exe and bigscreen.com (build-win/src/cli or an
#     unzipped release), copied into the run folder with SDL3.dll and
#     libmpv-2.dll (from beside the exe, else the dependency prefix's bin):
#     libmpv is loaded on the first Play, and under Wine that LoadLibrary
#     fails (error 126) unless the DLL is beside the exe: WINEPATH isn't
#     enough;
#   - makes the same cached clip as check-mpv-dr.sh (2160p HEVC 10-bit,
#     silent AAC; $BIGSCREEN_DR_CACHE) and the fixture Sonarr/Radarr with
#     every file linked to it; the config (hwdec=no, vd-lavc-threads=4,
#     debug log) maps the paths through Z:;
#   - runs in a throwaway Wine prefix in the run folder (Graphics=null, made
#     by meson/cross/wine-wrapper.sh), so no window shows and nothing of
#     yours is read; the prefix's wineserver is stopped and the folder
#     deleted at exit (trap); takes $BIGSCREEN_BENCH_LOCK with flock -o;
#   - syncs with --sync-once, then plays an Episode with BIGSCREEN_ACTIONS
#     (select,select) and quits with BIGSCREEN_SCREENSHOT --quit-after-ms
#     after the actions; checks "mpv: first frame" before the quit, "the
#     stop ended" and no "didn't finish stopping", and exit code 0.
#     Watchdog: no first frame within 40 s, or no exit 20 s after the quit.
#
# Exit 0 pass, 1 fail, 2 setup error.
# Usage: tools/check-mpv-wine.sh [--exe-dir DIR] [--quit-after-ms MS] [--keep] [--clean-cache]
set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SELF="$ROOT/tools/$(basename "${BASH_SOURCE[0]}")"
MC_NAME=check-mpv-wine
. "$ROOT/tools/mpv-check-common.sh"
EXE_DIR= QUIT_AFTER_MS=7000 KEEP=0 CLEAN_CACHE=0
FIRST_FRAME_S=40 EXIT_S=20
CACHE=${BIGSCREEN_DR_CACHE:-${TMPDIR:-/tmp}/bigscreen-dr-cache}
WIN_DEPS=${BIGSCREEN_WIN_DEPS:-$HOME/.cache/bigscreen-win/x86_64}

die() { echo "check-mpv-wine: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
    --exe-dir) EXE_DIR=$2; shift ;;
    --quit-after-ms) QUIT_AFTER_MS=$2; shift ;;
    --keep) KEEP=1 ;;
    --clean-cache) CLEAN_CACHE=1 ;;
    -h|--help) sed -n '2,/^set -uo/p' "$SELF" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) die "unknown argument $1 (see --help)" ;;
    esac
    shift
done

LOCK=${BIGSCREEN_BENCH_LOCK:-${XDG_RUNTIME_DIR:-/tmp}/bigscreen-bench.lock}
if [ -z "${BS_WINE_LOCKED:-}" ]; then
    export BS_WINE_LOCKED=1
    echo "check-mpv-wine: waiting for $LOCK" >&2
    exec flock -o "$LOCK" "$SELF" --quit-after-ms "$QUIT_AFTER_MS" ${EXE_DIR:+--exe-dir "$EXE_DIR"} \
        $([ $KEEP = 1 ] && echo --keep) $([ $CLEAN_CACHE = 1 ] && echo --clean-cache)
fi

for tool in ffmpeg wine wineserver python3; do
    command -v $tool >/dev/null || die "$tool is needed"
done

# ---- The binaries --------------------------------------------------------------
meson_run() { if command -v mise >/dev/null; then (cd "$ROOT" && mise exec -- meson "$@"); else (cd "$ROOT" && meson "$@"); fi; }
if [ -z "$EXE_DIR" ]; then
    if [ ! -f "$ROOT/build-win/build.ninja" ]; then
        meson_run setup build-win --cross-file meson/cross/windows-x86_64.ini --cross-file "$WIN_DEPS/prefix.ini" \
            >/dev/null || die "meson setup build-win failed"
    fi
    meson_run compile -C build-win >/dev/null || die "meson compile -C build-win failed"
    EXE_DIR=$ROOT/build-win/src/cli
fi
EXE_DIR=$(realpath "$EXE_DIR")
[ -f "$EXE_DIR/bigscreen.exe" ] && [ -f "$EXE_DIR/bigscreen.com" ] || die "no bigscreen.exe and bigscreen.com in $EXE_DIR"

winpath() { echo "Z:$1" | tr / '\\'; }

# ---- The run folder and the teardown ----------------------------------------
RUN=$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-wine.XXXXXX") || die "can't make a temp folder"
export BIGSCREEN_WINEPREFIX=$RUN/wineprefix
export WINEPATH="$(winpath "$WIN_DEPS/bin")"
FX= WP=
cleanup() {
    [ -n "$WP" ] && kill -KILL "$WP" 2>/dev/null
    # Only this prefix's wineserver and the processes in it: ours.
    [ -d "$BIGSCREEN_WINEPREFIX" ] && WINEPREFIX=$BIGSCREEN_WINEPREFIX wineserver -k 2>/dev/null
    [ -n "$WP" ] && wait "$WP" 2>/dev/null
    if [ -n "$FX" ]; then kill "$FX" 2>/dev/null; wait "$FX" 2>/dev/null; fi
    if [ $KEEP = 1 ]; then echo "check-mpv-wine: kept $RUN" >&2; else rm -rf "$RUN"; fi
    [ $CLEAN_CACHE = 1 ] && rm -rf "$CACHE"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

APP=$RUN/app
mkdir -p "$APP"
cp "$EXE_DIR/bigscreen.exe" "$EXE_DIR/bigscreen.com" "$APP/" || die "couldn't copy the exe"
[ -d "$EXE_DIR/fonts" ] && cp -r "$EXE_DIR/fonts" "$APP/"
for dll in SDL3.dll libmpv-2.dll; do
    if [ -f "$EXE_DIR/$dll" ]; then cp "$EXE_DIR/$dll" "$APP/"
    elif [ -f "$WIN_DEPS/bin/$dll" ]; then cp "$WIN_DEPS/bin/$dll" "$APP/"
    else die "no $dll beside the exe or in $WIN_DEPS/bin"; fi
done

mc_make_clip "$CACHE" || die "ffmpeg couldn't make the clip"
echo "check-mpv-wine: clip $CLIP"
mc_start_fixture "$ROOT" "$RUN/fixture.log" || die "the fixture didn't start (see $RUN/fixture.log)"
mkdir -p "$RUN/share"
mc_link_share "$PORT" "$RUN/share" "$CLIP" || die "couldn't list the fixture's files"
CFG=$RUN/config.toml
mc_config "$CFG" "$PORT" "$(winpath "$RUN/share/movies")" "$(winpath "$RUN/share/tv")"
WRAP=$ROOT/meson/cross/wine-wrapper.sh

"$WRAP" "$APP/bigscreen.com" --config "$(winpath "$CFG")" --sync-once >"$RUN/sync.log" 2>&1 ||
    die "--sync-once failed (see $RUN/sync.log; --keep keeps it)"

# ---- The run ----------------------------------------------------------------------
LOG=$RUN/run.log
: >"$LOG"
env BIGSCREEN_WINDOW_SIZE=1280x720 BIGSCREEN_ACTIONS=select,select \
    BIGSCREEN_SCREENSHOT="$(winpath "$RUN/shot.png")" BIGSCREEN_SCREENSHOT_DELAY_MS="$QUIT_AFTER_MS" \
    "$WRAP" "$APP/bigscreen.com" --config "$(winpath "$CFG")" >"$LOG" 2>&1 &
WP=$!
now() { date +%s.%N; }
since() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%d", b - a }'; }
t0=$(now) tff= tquit= hang=
while kill -0 "$WP" 2>/dev/null; do
    t=$(now)
    [ -z "$tff" ] && grep -q ' mpv: first frame' "$LOG" && tff=$t
    [ -z "$tquit" ] && grep -q ' ui: screenshot written' "$LOG" && tquit=$t
    if [ -z "$tff" ] && [ "$(since "$t0" "$t")" -ge $FIRST_FRAME_S ]; then hang="no first frame within $FIRST_FRAME_S s"; break; fi
    if [ -n "$tquit" ] && [ "$(since "$tquit" "$t")" -ge $EXIT_S ]; then hang="no exit $EXIT_S s after the quit"; break; fi
    sleep 0.2
done
code=-
if [ -z "$hang" ]; then
    wait "$WP"; code=$?
    WP=
fi
APPLOG=$BIGSCREEN_WINEPREFIX/drive_c/users/$USER/AppData/Local/bigscreen/bigscreen.log
[ -f "$APPLOG" ] && cp "$APPLOG" "$RUN/app.log"

# ---- The verdict ---------------------------------------------------------------------
fails=()
[ -n "$hang" ] && fails+=("$hang")
grep -q ' mpv: first frame' "$LOG" || fails+=("no first frame")
grep -q ' ui: screenshot written' "$LOG" || fails+=("no quit (screenshot)")
if [ -n "$(grep -m1 -n ' ui: screenshot written' "$LOG")" ] && [ -n "$(grep -m1 -n ' mpv: first frame' "$LOG")" ] &&
    [ "$(grep -m1 -n ' ui: screenshot written' "$LOG" | cut -d: -f1)" -lt "$(grep -m1 -n ' mpv: first frame' "$LOG" | cut -d: -f1)" ]; then
    fails+=("the quit came before the first frame")
fi
grep -q "didn't finish stopping" "$LOG" && fails+=("mpv didn't finish stopping")
grep -q 'the stop ended' "$LOG" || fails+=("no \"the stop ended\" line")
[ "$code" = 0 ] || fails+=("exit code $code")

echo "check-mpv-wine: $(grep -m1 -o 'commit [0-9a-f+a-z]*' "$LOG"), $(grep -m1 -o ' ui: SDL .*, GL .*' "$LOG" | sed 's/^ ui: //')"
grep -m1 -o 'mpv: libmpv .* started in [0-9.]* ms' "$LOG" | sed 's/^/check-mpv-wine: /'
grep -m1 -o 'mpv: first frame: .*' "$LOG" | sed 's/^/check-mpv-wine: /'
grep -m1 -oE 'DR path suspected slow[^.]*|DR enabled: yes|DR failed - disabling' "$LOG" | sed 's/^/check-mpv-wine: [vd] /'
grep -m1 -oE "the stop ended [0-9.]* ms after it was sent|mpv didn't finish stopping within [0-9.]* s" "$LOG" | sed 's/^/check-mpv-wine: /'
echo "check-mpv-wine: exit code $code"
if [ ${#fails[@]} -gt 0 ]; then
    printf 'check-mpv-wine: FAIL: %s\n' "${fails[@]}"
    [ $KEEP = 1 ] || echo "check-mpv-wine: (--keep keeps the logs)"
    exit 1
fi
echo "check-mpv-wine: PASS (a smoke test: Wine's Mesa GL never enables DR)"
exit 0
