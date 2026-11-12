# Shared by tools/check-mpv-dr.sh and tools/check-mpv-wine.sh (sourced, not
# run): the cached clip and the fixture library whose every file is that clip.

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
