# Shared by tools/check-mpv-dr.sh and tools/check-mpv-wine.sh (sourced, not
# run): the cached clip and the fixture library whose every file is that clip,
# and the verdicts (tests/tools/test_mpv_check_verdict.sh runs them on canned
# logs).

# mc_make_clip <cache dir>: sets CLIP to a 30 s 2160p HEVC 10-bit clip with
# silent AAC, made once (about a minute) and kept in the cache folder.
mc_make_clip() {
    CLIP=$1/clip-2160p-hevc10-30s.mkv
    [ -s "$CLIP" ] && return 0
    mkdir -p "$1" || return 1
    echo "$MC_NAME: making the clip $CLIP (once; about a minute)" >&2
    ffmpeg -nostdin -loglevel error -y -f lavfi -i "testsrc2=size=3840x2160:rate=24:duration=30" \
        -f lavfi -i "anullsrc=channel_layout=stereo:sample_rate=48000" -t 30 \
        -c:v libx265 -preset ultrafast -pix_fmt yuv420p10le -x265-params log-level=error \
        -c:a aac -b:a 64k -shortest "$CLIP.part.mkv" || return 1
    mv "$CLIP.part.mkv" "$CLIP"
}

# mc_start_fixture <repo root> <log file>: the fixture Sonarr/Radarr
# (tests/fixtures/serve_sources.py) on a free port. Sets PORT and FX (its
# PID, for the caller's trap) and waits until it answers.
mc_start_fixture() {
    PORT=$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
    PYTHONDONTWRITEBYTECODE=1 python3 "$1/tests/fixtures/serve_sources.py" --port "$PORT" >"$2" 2>&1 &
    FX=$!
    local i
    for i in $(seq 50); do
        python3 -I -c "import urllib.request as u; u.urlopen('http://127.0.0.1:$PORT/api/v3/system/status')" \
            2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}

# mc_link_share <port> <share dir> <clip>: <share>/movies/... and
# <share>/tv/..., every file the fixture lists, each a link to the clip.
mc_link_share() {
    python3 -I - "$1" "$2" "$3" <<'EOF'
import json, os, sys, urllib.request
port, share, clip = sys.argv[1:]
def get(path):
    req = urllib.request.Request("http://127.0.0.1:%s%s" % (port, path), headers={"X-Api-Key": "fixture"})
    return json.load(urllib.request.urlopen(req))
paths = [m["movieFile"]["path"] for m in get("/api/v3/movie") if m.get("movieFile")]
for s in get("/api/v3/series"):
    for e in get("/api/v3/episode?seriesId=%d&includeEpisodeFile=true" % s["id"]):
        if e.get("episodeFile"):
            paths.append(e["episodeFile"]["path"])
for p in set(paths):
    dest = os.path.join(share, p.lstrip("/"))
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    if not os.path.lexists(dest):
        os.symlink(clip, dest)
EOF
}

# mc_config <file> <port> <movies folder> <tv folder>: the fixture config
# (both sources on the fixture, every path to the share, software decode
# with 4 threads, debug log), private to this user.
mc_config() {
    cat >"$1" <<EOF
log_level = "debug"
[sonarr]
url = "http://127.0.0.1:$2"
api_key = "fixture"
[radarr]
url = "http://127.0.0.1:$2"
api_key = "fixture"
[[path_map]]
from = "/movies"
to = '$3'
[[path_map]]
from = "/tv"
to = '$4'
[ui]
fullscreen = false
[mpv]
hwdec = "no"
vd-lavc-threads = 4
EOF
    chmod 600 "$1"
}

# mc_dr_verdict <log> <round>: check-mpv-dr.sh's verdict on one round. Reads
# hang, stop, tff, tquit, code (the Supervisor's exit status, "-" when the
# watchdog killed it), HOLD_MS and QUIT_HOLD_MS; sets verdict ("ok" or why
# not).
mc_dr_verdict() {
    verdict=ok
    if [ -n "$hang" ]; then verdict="HANG: $hang (threads: stack-$2.txt)"
    elif [[ $stop == ABANDONED* ]]; then verdict=ABANDON
    elif [ -z "$tff" ]; then verdict="FAIL: no first frame"
    elif [ -z "$tquit" ] || [ "$(awk -v a="$tff" -v b="$tquit" 'BEGIN{print (b > a)}')" != 1 ]; then verdict="FAIL: quit not during playback"
    elif [ "$stop" = "no stop line" ]; then verdict="FAIL: no stop line"
    elif [ "$code" != 0 ]; then verdict="FAIL: exit code $code" # a crash after the stop line
    elif [ "$HOLD_MS" -gt 0 ] && ! grep -q '^### loop_hold: .* at the display switch' "$1"; then
        verdict="FAIL: the shim never held the loop at the display switch"
    elif [ "$QUIT_HOLD_MS" -gt 0 ] && ! grep -q '^### loop_hold: .* at the closing stop' "$1"; then
        verdict="FAIL: the shim never held the loop before the closing stop"
    fi
}

# mc_wine_watchdog <t0> <tff> <tquit> <now>: check-mpv-wine.sh's watchdog,
# times from `date +%s.%N` (tff and tquit empty until seen). Reads
# FIRST_FRAME_S, EXIT_S and QUIT_AFTER_MS; sets hang (empty: keep waiting).
# Every phase has a limit (before the first frame, between it and the quit,
# after the quit), so a run ends within FIRST_FRAME_S + QUIT_AFTER_MS/1000 +
# 2 * EXIT_S whatever it logs.
mc_wine_watchdog() {
    local up ff q
    up=$(awk -v a="$1" -v b="$4" 'BEGIN { printf "%d", b - a }')
    ff=$([ -n "$2" ] && awk -v a="$2" -v b="$4" 'BEGIN { printf "%d", b - a }')
    q=$([ -n "$3" ] && awk -v a="$3" -v b="$4" 'BEGIN { printf "%d", b - a }')
    hang=
    if [ -z "$2" ] && [ "$up" -ge "$FIRST_FRAME_S" ]; then hang="no first frame within $FIRST_FRAME_S s"
    elif [ -n "$3" ] && [ "$q" -ge "$EXIT_S" ]; then hang="no exit $EXIT_S s after the quit"
    elif [ -n "$2" ] && [ -z "$3" ] && [ "$ff" -ge $((QUIT_AFTER_MS / 1000 + EXIT_S)) ]; then
        hang="no quit within $((QUIT_AFTER_MS / 1000 + EXIT_S)) s of the first frame (loop stuck?)"
    fi
}

# mc_runtime_dir <socket name>: sets RT to a new private (0700) runtime dir
# for check-mpv-dr.sh's nested KWin and app, so the app's instance lock and
# socket (bigscreen.lock, bigscreen.sock) never meet a native bigscreen
# running from the desktop's XDG_RUNTIME_DIR. Under TMPDIR when the longer
# of "$RT/<socket name>" and "$RT/bigscreen.sock" stays inside a socket's
# path limit with room to spare, else under /tmp. The audio server's
# sockets (pipewire-0, pulse/) are linked in from XDG_RUNTIME_DIR, so mpv
# plays to the same server as before; nothing else is.
mc_runtime_dir() {
    local base=${TMPDIR:-/tmp} n=${#1} f
    [ "$n" -ge 14 ] || n=14 # bigscreen.sock
    [ $((${#base} + 14 + n)) -le 100 ] || base=/tmp # 14: "/bs-rt.XXXXXX/"
    RT=$(mktemp -d "$base/bs-rt.XXXXXX") || return 1
    chmod 700 "$RT" || return 1
    for f in pipewire-0 pulse; do
        if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -e "$XDG_RUNTIME_DIR/$f" ]; then
            ln -s "$XDG_RUNTIME_DIR/$f" "$RT/$f" || return 1
        fi
    done
}
