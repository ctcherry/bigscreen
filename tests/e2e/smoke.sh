#!/usr/bin/env bash
# The headless end-to-end smoke run (BT-5): the real bigscreen binary in a
# headless nested KWin, against the fixture Sonarr/Radarr, with the fake
# Player, driven by a BIGSCREEN_ACTIONS script that ends with a screenshot.
#
#   tests/e2e/smoke.sh <bigscreen binary> <source root> <scenario>
#
# Scenarios: browse, play-stop, pointer-window, idle-sync (below). Asserts that the app
# exits 0, writes a PNG of the expected size, logs no `error` line and no
# unknown action, and that no sanitizer printed anything. No picture is
# compared. Exits 77 (skipped) when a program it needs is missing.
#
# Scenario `soak` (run by tests/e2e/soak.sh; not a Meson test): one app run
# that loops browse, play-and-stop and Search for BS_SOAK_SECONDS (default
# 1800) with the script's "repeat" token, samples the app's RSS, open fds
# and threads every BS_SOAK_EVERY s (default 5) into a CSV, then ends it
# with SIGTERM so LeakSanitizer reports at exit (a sanitizer build). No
# shot; instead tests/e2e/soak_curves.py checks the curves stay flat after
# the warm-up.
#
# Scenario `soak-tv-off` (tests/e2e/soak.sh <bin> <src> <s> soak-tv-off):
# the soak's round, then the output stops presenting (BIGSCREEN_ACTIONS
# "hide:<ms>": the window hidden and shown again) on Home and twice during
# a film, once for less than the not-presenting grace and once for more
# (the film pauses; UL-3, ticket 166); and Sonarr's syncs alternate
# between partial and whole (ticket 192): the fixture's --flaky-episodes
# fails every other Episode fetch of one Series and names it in every
# history/since, with quick_check_interval at its 1-minute floor.
#
# It never touches the desktop session it was started from: DISPLAY,
# WAYLAND_DISPLAY and DBUS_SESSION_BUS_ADDRESS are unset first; KWin runs
# --virtual on its own D-Bus session (dbus-run-session); HOME, the XDG
# folders and XDG_RUNTIME_DIR are in a fresh temp folder. Everything it
# starts runs in process groups of its own (setsid) that a trap kills on
# exit, error or interrupt, and a last check fails the run if any process
# carrying this run's marker survives.
#
# Meson runs it as suite `e2e`, which plain `meson test` leaves out:
#   meson test -C <builddir> --setup e2e --suite e2e
# BS_E2E_KEEP=<dir> keeps the run's folder (logs, shot) there for a look.
set -uo pipefail

BIN=${1:?usage: smoke.sh <bigscreen> <source root> <scenario>}
SRC=${2:?usage: smoke.sh <bigscreen> <source root> <scenario>}
SCENARIO=${3:?usage: smoke.sh <bigscreen> <source root> <scenario>}

# The pointer's tokens are canvas units (1920x1080 whatever the window).
# Each scenario: the actions, then the window size the shot must have.
case $SCENARIO in
browse)
    # Home; the rail to the Movies grid, a Movie page and back; the rail to
    # the Series grid and a Series page; Search with typed text; the keys
    # overlay; the Menu (on the Series grid, where Back from Search lands).
    ACTIONS="wait:300,left,down,select,wait:800,right,down,select,wait:800,back,wait:600"
    ACTIONS+=",left,left,left,left,left,left,left,down,select,wait:800,right,select,wait:800,back,wait:600"
    ACTIONS+=",search,wait:600,text:the,wait:800,back,wait:400,show_help,wait:800,back,wait:400,menu,wait:800"
    SIZE=1280x720
    ;;
play-stop)
    # A Movie plays (the fake Player sends its track list); the overlay, the
    # track picker (Audio and subtitles: a track picked); Back asks "Stop
    # watching?", Back answers "keep watching"; Back asks again and Right,
    # Select stops. (Back, not Play/Pause, answers the first time: Play/Pause
    # there is the use-after-free CS-2.)
    ACTIONS="wait:300,left,down,select,wait:800,select,wait:800,select,wait:1500,down,wait:800"
    ACTIONS+=",menu,wait:800,down,down,select,wait:800,back,wait:600,back,wait:600,back,wait:800"
    ACTIONS+=",back,wait:600,right,select,wait:1200"
    SIZE=1280x720
    ;;
pointer-window)
    # The pointer hovers Home's cards, clicks the rail's Movies, hovers and
    # wheels the grid, clicks a card (its Movie page); Back; the window is
    # resized, fullscreen goes on and off again. Canvas units (1920x1080
    # whatever the window's size).
    ACTIONS="wait:300,move:780:540,wait:300,move:300:540,wait:300,click:64:222,wait:800"
    ACTIONS+=",move:720:350,wait:300,wheel:-2:720:600,wait:600,move:960:600,wait:300,click:960:600,wait:800"
    ACTIONS+=",back,wait:600,size:1600x900,wait:800,toggle_fullscreen,wait:1000,toggle_fullscreen,wait:1000"
    ACTIONS+=",move:300:300"
    SIZE=1600x900
    ;;
idle-sync)
    # Home left alone while the launch's light sync of both sources
    # answers, after --sync-once stored the same catalog: the answers
    # change nothing, so they draw nothing (D-loop step 3: a wake never
    # draws by itself). Checked on the exit line `wakes:` (below).
    ACTIONS="wait:4000"
    SIZE=1280x720
    IDLE_MAX_FRAMES=40 # the first frames and their fade-ins; ~22 seen
    ;;
soak | soak-tv-off)
    # One round from Home back to Home: the Movies grid, its first Movie's
    # page and back, the grid to its end and back (every card's art); that
    # Movie plays (the overlay; "Stop watching?" answered with Stop); the
    # Series grid the same way and a Series page; Search with typed text, a
    # letter deleted and typed again; Home. The grids are left at their
    # first card, so every round is the same ("first not handled" there).
    ACTIONS="wait:300,left,down,select,wait:800,first,wait:400,select,wait:800,back,wait:600,last,wait:800,first,wait:600"
    ACTIONS+=",select,wait:800,select,wait:1500,down,wait:800,back,wait:600,back,wait:600,right,select,wait:1200,back,wait:600"
    ACTIONS+=",left,down,select,wait:800,last,wait:800,first,wait:400,select,wait:800,back,wait:600"
    ACTIONS+=",search,wait:600,text:the,wait:800,key:Backspace,text:e,wait:800,back,wait:400,home,wait:800"
    if [ "$SCENARIO" = soak-tv-off ]; then
        # Home hidden (no film: nothing to pause); then the first Movie
        # plays, hidden for 2.5 s (back inside the 5 s grace: it plays
        # on) and for 7.5 s (the grace ends: paused, the overlay up once
        # it presents again); Play/Pause plays it on; stopped as above.
        # A wait's time runs while hidden, and the script resumes with the
        # first frame after: "hide:N,wait:N,wait:M" waits M once shown.
        ACTIONS+=",hide:3000,wait:3000,wait:1500"
        ACTIONS+=",left,down,select,wait:800,first,wait:400,select,wait:800,select,wait:1500"
        ACTIONS+=",hide:2500,wait:2500,wait:3000,hide:7500,wait:7500,wait:2500,play_pause,wait:4000"
        ACTIONS+=",down,wait:800,back,wait:600,back,wait:600,right,select,wait:1200,back,wait:600"
        ACTIONS+=",home,wait:800"
        FIXTURE_ARGS=(--flaky-episodes 103)
        CONFIG_TOP='quick_check_interval = "1m"'
    fi
    # BS_SOAK_FIXTURE_ARGS: more serve_sources.py arguments (split on
    # spaces), e.g. the bench library's "--copies 11 --recent 13"; with a
    # --flaky-episodes among them the quick check is at its 1-minute floor
    # here too, so partial syncs keep coming in either scenario.
    if [ -n "${BS_SOAK_FIXTURE_ARGS:-}" ]; then
        read -ra more <<<"$BS_SOAK_FIXTURE_ARGS"
        FIXTURE_ARGS=(${FIXTURE_ARGS[@]+"${FIXTURE_ARGS[@]}"} "${more[@]}")
        case " $BS_SOAK_FIXTURE_ARGS " in
        *" --flaky-episodes "*) CONFIG_TOP='quick_check_interval = "1m"' ;;
        esac
    fi
    ACTIONS+=",repeat"
    SIZE=1280x720
    SOAK_S=${BS_SOAK_SECONDS:-1800}
    SOAK_EVERY=${BS_SOAK_EVERY:-5}
    ;;
custom)
    # For trying a script by hand: BS_E2E_ACTIONS and BS_E2E_SIZE.
    ACTIONS=${BS_E2E_ACTIONS:?}
    SIZE=${BS_E2E_SIZE:-1280x720}
    ;;
*)
    echo "smoke: unknown scenario $SCENARIO" >&2
    exit 2
    ;;
esac

skip() { echo "smoke: SKIP: $*"; exit 77; }
for p in kwin_wayland dbus-run-session setsid timeout python3 pgrep; do
    command -v "$p" >/dev/null 2>&1 || skip "$p not found"
done
[ -x "$BIN" ] || skip "no binary at $BIN"
[ -f "$SRC/tests/fixtures/serve_sources.py" ] || skip "no fixture under $SRC"

# Nothing of the session we were started from reaches anything we start.
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET DBUS_SESSION_BUS_ADDRESS XAUTHORITY \
    SESSION_MANAGER XDG_SESSION_ID XDG_SEAT XDG_VTNR

E=$(mktemp -d "${TMPDIR:-/tmp}/bs-e2e.XXXXXX") || exit 1
mkdir -p "$E/home" "$E/config" "$E/data" "$E/cache" "$E/state" "$E/run" "$E/share" || exit 1
chmod 700 "$E/run"
export HOME=$E/home XDG_CONFIG_HOME=$E/config XDG_DATA_HOME=$E/data XDG_CACHE_HOME=$E/cache \
    XDG_STATE_HOME=$E/state XDG_RUNTIME_DIR=$E/run
SOCK=bs-e2e-$$

GROUPS_STARTED=()
FAILS=()
fail() { FAILS+=("$*"); echo "smoke: FAIL: $*"; }

# Each child is a session and process group leader of its own: from a
# script, `setsid cmd &` execs cmd in place, so $! is the group's id.
# Each carries BS_E2E_RUN (only they do, not this script's own subshells),
# which the last check looks for.
start_group() {
    setsid env BS_E2E_RUN="$E" "$@" &
    GROUPS_STARTED+=($!)
    LAST_PID=$!
}

# Ends every group: TERM, up to 5 s to go, then KILL. With "now" (a signal:
# Meson's timeout sends TERM and KILLs the script 0.5 s later) KILL at once.
kill_groups() {
    local g i alive
    [ ${#GROUPS_STARTED[@]} -eq 0 ] && return
    if [ "${1:-}" != now ]; then
        for g in "${GROUPS_STARTED[@]}"; do kill -TERM -- "-$g" 2>/dev/null; done
        for i in $(seq 50); do
            alive=0
            for g in "${GROUPS_STARTED[@]}"; do pgrep -g "$g" >/dev/null 2>&1 && alive=1; done
            [ $alive = 0 ] && break
            sleep 0.1
        done
    fi
    for g in "${GROUPS_STARTED[@]}"; do kill -KILL -- "-$g" 2>/dev/null; done
    for g in "${GROUPS_STARTED[@]}"; do wait "$g" 2>/dev/null; done
}

# Any process (ours: /proc/<pid>/environ is readable only for our own)
# still carrying this run's marker, or still in one of its groups.
survivors() {
    local p g
    for p in /proc/[0-9]*; do
        [ -O "$p" ] || continue
        { tr '\0' '\n' <"$p/environ"; } 2>/dev/null | grep -qxF "BS_E2E_RUN=$E" && echo "${p#/proc/}"
    done
    for g in "${GROUPS_STARTED[@]}"; do pgrep -g "$g" 2>/dev/null; done
}

finish() {
    local rc=$1 left
    trap - EXIT INT TERM HUP
    kill_groups "${2:-}"
    if [ -n "${BS_E2E_KEEP:-}" ] && [ "${2:-}" != now ]; then
        rm -rf "$BS_E2E_KEEP" && cp -a "$E" "$BS_E2E_KEEP" && echo "smoke: kept the run in $BS_E2E_KEEP"
    fi
    rm -rf "$E"
    left=$(survivors | sort -u)
    if [ -n "$left" ]; then
        echo "smoke: FAIL: processes of this run survived the cleanup:"
        ps -o pid,pgid,args -p "$(echo $left | tr ' ' ',')" 2>/dev/null
        kill -KILL $left 2>/dev/null
        rc=1
    fi
    exit "$rc"
}
trap 'finish $?' EXIT
trap 'echo "smoke: interrupted"; finish 130 now' INT
trap 'echo "smoke: terminated"; finish 143 now' TERM HUP

show_log() { echo "--- $1 (last 40 lines)"; tail -n 40 "$1"; echo "---"; }

# Sanitizer output: ASan, LSan, UBSan (runtime error), TSan, MSan.
SAN_RE='(Address|Leak|Thread|Memory|UndefinedBehavior)Sanitizer|runtime error:'
# An `error` line in bigscreen's log, and BIGSCREEN_ACTIONS tokens it didn't know.
ERR_RE='^[0-9T:.-]+ +error '
check_log() {
    local log=$1 what=$2
    if grep -Eq "$SAN_RE" "$log"; then fail "$what: sanitizer output"; grep -En "$SAN_RE" "$log" | head -5; fi
    if grep -Eq "$ERR_RE" "$log"; then fail "$what: error lines in the log"; grep -En "$ERR_RE" "$log" | head -5; fi
    if grep -q 'BIGSCREEN_ACTIONS: unknown action' "$log"; then
        fail "$what: unknown action in the script"; grep -n 'BIGSCREEN_ACTIONS: unknown' "$log" | head -5
    fi
    # A screen drew a base-pass layer list the start-up warm-up doesn't
    # link (src/ui/gfx.c's prewarm_sigs): after an update its first frame
    # would compile a shader mid-frame (ticket 65/66). Debug level.
    if grep -q 'not in the warm-up list' "$log"; then
        fail "$what: a base program outside the warm-up list"; grep -n 'not in the warm-up list' "$log" | head -5
    fi
}

# Sanitizers (a sanitizer build) print and exit with their own codes; the
# app's own leaks are reported too.
SAN_ENV=(ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}abort_on_error=0:halt_on_error=1:exitcode=66:detect_leaks=1"
    UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}print_stacktrace=1:halt_on_error=1:exitcode=67")

# The fixture Sonarr/Radarr on a free loopback port, a stand-in file at
# every path it lists, and a config pointing at both.
MC_NAME=smoke
. "$SRC/tools/mpv-check-common.sh"
PORT=$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
PYTHONDONTWRITEBYTECODE=1 start_group python3 "$SRC/tests/fixtures/serve_sources.py" --port "$PORT" \
    ${FIXTURE_ARGS[@]+"${FIXTURE_ARGS[@]}"} >"$E/fixture.log" 2>&1
up=0
for i in $(seq 100); do
    python3 -I -c "import urllib.request as u; u.urlopen('http://127.0.0.1:$PORT/api/v3/system/status')" \
        2>/dev/null && { up=1; break; }
    sleep 0.1
done
[ $up = 1 ] || { show_log "$E/fixture.log"; fail "the fixture didn't answer on port $PORT"; exit 1; }
echo "not a video" >"$E/standin.mkv"
mc_link_share "$PORT" "$E/share" "$E/standin.mkv" || { fail "couldn't make the share"; exit 1; }
mc_config "$E/config.toml" "$PORT" "$E/share/movies" "$E/share/tv"
if [ -n "${CONFIG_TOP:-}" ]; then
    { printf '%s\n' "$CONFIG_TOP"; cat "$E/config.toml"; } >"$E/config.new" && mv "$E/config.new" "$E/config.toml"
    chmod 600 "$E/config.toml"
fi

# The catalog and art, headless.
env "${SAN_ENV[@]}" timeout -k 5 120 "$BIN" --config "$E/config.toml" --sync-once >"$E/sync.log" 2>&1
rc=$?
[ $rc = 0 ] || { show_log "$E/sync.log"; fail "--sync-once exited $rc"; }
check_log "$E/sync.log" "--sync-once"

# A headless KWin on its own D-Bus session, at the TV's size.
start_group dbus-run-session -- kwin_wayland --virtual --width 1920 --height 1080 \
    --socket "$SOCK" --no-lockscreen >"$E/kwin.log" 2>&1
for i in $(seq 150); do
    [ -S "$XDG_RUNTIME_DIR/$SOCK" ] && break
    sleep 0.1
done
[ -S "$XDG_RUNTIME_DIR/$SOCK" ] || { show_log "$E/kwin.log"; fail "KWin didn't make its socket"; exit 1; }

# The app in it, with the fake Player, the script and the shot (a soak:
# no shot; the app runs until it is told to end).
SHOT_ENV=(BIGSCREEN_SCREENSHOT="$E/shot.png" BIGSCREEN_SCREENSHOT_DELAY_MS=1200)
APP_LIMIT=150
if [ -n "${SOAK_S:-}" ]; then
    SHOT_ENV=()
    APP_LIMIT=$((SOAK_S + 300))
fi
start_group env "${SAN_ENV[@]}" WAYLAND_DISPLAY="$SOCK" SDL_VIDEO_DRIVER=wayland \
    BIGSCREEN_DEV_FAKE_PLAYER=1 BIGSCREEN_WINDOW_SIZE=1280x720 BIGSCREEN_ACTIONS="$ACTIONS" \
    "${SHOT_ENV[@]}" timeout -k 5 "$APP_LIMIT" "$BIN" --config "$E/config.toml" >"$E/run.log" 2>&1
APP=$LAST_PID
if [ -n "${SOAK_S:-}" ]; then
    # The app itself (in the group, under `timeout` and the Supervisor):
    # its RSS (kB), open fds and threads every SOAK_EVERY s, with the
    # rounds done so far.
    CSV=$E/soak.csv
    echo "t_s,rss_kb,fds,threads,rounds" >"$CSV"
    pid=
    for i in $(seq 100); do
        # The app is the Supervisor's child (cli/watcher.h): the newer of
        # the two (the one, should the Supervisor not have started).
        procs=$(pgrep -g "$APP" -x "$(basename "$BIN" | cut -c1-15)" | wc -l)
        [ "$procs" -ge 2 ] || [ "$i" = 100 ] || { sleep 0.1; continue; }
        pid=$(pgrep -n -g "$APP" -x "$(basename "$BIN" | cut -c1-15)")
        [ -n "$pid" ] && break
        sleep 0.1
    done
    [ -n "$pid" ] || { show_log "$E/run.log"; fail "the app didn't start"; exit 1; }
    t0=$SECONDS
    while [ -d "/proc/$pid" ] && [ $((SECONDS - t0)) -lt "$SOAK_S" ]; do
        rss=$(awk '/^VmRSS:/{print $2}' "/proc/$pid/status" 2>/dev/null)
        thr=$(awk '/^Threads:/{print $2}' "/proc/$pid/status" 2>/dev/null)
        fds=$(find "/proc/$pid/fd" -mindepth 1 -maxdepth 1 2>/dev/null | wc -l)
        rounds=$(grep -c 'BIGSCREEN_ACTIONS: round' "$E/run.log")
        [ -n "$rss" ] && [ -n "$thr" ] && echo "$((SECONDS - t0)),$rss,$fds,$thr,$rounds" >>"$CSV"
        sleep "$SOAK_EVERY"
    done
    # SDL turns SIGTERM into a quit: the app closes as from the window, and
    # LeakSanitizer reports at exit.
    [ -d "/proc/$pid" ] && kill -TERM "$pid"
fi
wait "$APP"
rc=$?
echo "smoke: $SCENARIO: the app exited $rc after $SECONDS s"
[ $rc = 0 ] || { show_log "$E/run.log"; fail "the app exited $rc"; }
check_log "$E/run.log" "the app"
grep -q 'error' "$E/kwin.log" && echo "smoke: (KWin logged errors; not judged)"

# A soak: the curves after the warm-up (soak_curves.py).
if [ -n "${SOAK_S:-}" ]; then
    # A sanitizer build's RSS is its allocator's, not the app's: printed,
    # not judged (LeakSanitizer judges the leaks there).
    RSS_ARG=()
    grep -q __asan_init "$BIN" && RSS_ARG=(--no-rss)
    python3 -I "$SRC/tests/e2e/soak_curves.py" "$CSV" "${RSS_ARG[@]}" || fail "the soak's curves (above)"
    [ -n "${BS_SOAK_CSV:-}" ] && cp "$CSV" "$BS_SOAK_CSV"
fi

# The shot: a PNG of the window's size.
if [ -n "${SOAK_S:-}" ]; then
    : # a soak takes none
elif [ ! -s "$E/shot.png" ]; then
    fail "no screenshot"
else
    got=$(python3 -I - "$E/shot.png" <<'EOF'
import struct, sys
d = open(sys.argv[1], "rb").read(24)
if d[:8] != b"\x89PNG\r\n\x1a\n" or d[12:16] != b"IHDR":
    print("not-a-png")
else:
    print("%dx%d" % struct.unpack(">II", d[16:24]))
EOF
)
    [ "$got" = "$SIZE" ] || fail "the shot is $got, expected $SIZE"
fi

# idle-sync: HTTP answers came, and frames stayed at what Home's first
# frames take (the exit line: "window closed after N frames", then
# "wakes: http N, ...").
if [ -n "${IDLE_MAX_FRAMES:-}" ]; then
    frames=$(sed -n 's/.*window closed after \([0-9]*\) frames.*/\1/p' "$E/run.log" | tail -1)
    wakes=$(grep -o 'wakes: .*' "$E/run.log" | tail -1)
    http=$(printf '%s' "$wakes" | sed -n 's/^wakes: http \([0-9]*\),.*/\1/p')
    echo "smoke: $SCENARIO: ${frames:-?} frames; $wakes"
    if [ -z "$frames" ] || [ -z "$http" ]; then
        fail "no frame count or wakes line in the log"
    else
        [ "$http" -ge 2 ] || fail "only $http HTTP wakes: the light syncs didn't answer"
        [ "$frames" -le "$IDLE_MAX_FRAMES" ] || fail "$frames frames while idle (at most $IDLE_MAX_FRAMES)"
    fi
fi

if [ ${#FAILS[@]} -gt 0 ]; then
    exit 1
fi
if [ -n "${SOAK_S:-}" ]; then
    echo "smoke: $SCENARIO: PASS (${SOAK_S} s)"
else
    echo "smoke: $SCENARIO: PASS (shot $SIZE)"
fi
exit 0
