#!/usr/bin/env bash
# bench-fixture.sh: serves "the bench library" (ticket 250), the fixture
# Sonarr/Radarr every headless or dev-box `bigscreen --bench` runs against,
# so every run measures the same thing and no phase is skipped:
#
#   - 572 Movies (tests/fixtures/serve_sources.py --copies 11; 550 with a
#     file), enough for movies-grid's holds and for fast-scroll to run
#     through the grid as on winbox (573 cards);
#   - the first 13 Movies with a file arrived in the last 13 hours
#     (--recent 13), so Home has a Recently Added Movies row of 13 cards
#     and home-scroll runs (it needs a row of BS_BENCH_SCROLL_ROW_MIN, 12);
#   - real JPEG art: 600x900 posters, which the Artwork Pipeline stores as
#     480x720 variants (artwork.h), 3840x2160 fanart, PNG clearlogos;
#   - the 16 Series of sonarr_fixture.py.
#
# The 52-Movie default fixture is for e2e and by-hand runs: on it
# home-scroll is skipped and the grid phases measure a short grid.
# tests/core/test_bench_fixture.c checks this library's shape.
#
# It also makes a Media Share folder with a stub file at every path the
# fixture lists (the bench's return phase plays Movies with a stand-in
# Player, which only needs the file to exist), prints the URL and a config
# for `--sync-once` and `--bench`, and serves until killed (Ctrl+C).
#
#   tools/bench-fixture.sh [--port N] [--share DIR] [--config FILE]
#
#   --port N       loopback port (default: a free one)
#   --share DIR    the stub Media Share (default ~/.cache/bigscreen-bench-fixture/share)
#   --config FILE  also write the config there (mode 600)
#
# Then, in private XDG folders (never your own config or library):
#   bigscreen --config FILE --sync-once   # the catalog and the art, once
#   bigscreen --config FILE --bench       # in a nested KWin, not on the real display
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
COPIES=11 RECENT=13
PORT= SHARE=$HOME/.cache/bigscreen-bench-fixture/share CONFIG=
die() { echo "bench-fixture: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
    --port) PORT=$2; shift ;;
    --share) SHARE=$2; shift ;;
    --config) CONFIG=$2; shift ;;
    -h|--help) sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) die "unknown argument $1 (see --help)" ;;
    esac
    shift
done
command -v python3 >/dev/null || die "python3 is needed"
[ -n "$PORT" ] || PORT=$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')

PYTHONDONTWRITEBYTECODE=1 python3 "$ROOT/tests/fixtures/serve_sources.py" --port "$PORT" \
    --copies "$COPIES" --recent "$RECENT" >&2 &
FX=$!
trap 'kill $FX 2>/dev/null; wait $FX 2>/dev/null' EXIT
trap 'exit 130' INT TERM
for _ in $(seq 100); do
    python3 -I -c "import urllib.request as u; u.urlopen('http://127.0.0.1:$PORT/api/v3/system/status')" \
        2>/dev/null && break
    kill -0 $FX 2>/dev/null || die "the fixture didn't start (port $PORT taken?)"
    sleep 0.1
done

mkdir -p "$SHARE/movies" "$SHARE/tv"
SHARE=$(cd "$SHARE" && pwd)
: >"$SHARE/stub.mkv"
MC_NAME=bench-fixture
. "$ROOT/tools/mpv-check-common.sh"
mc_link_share "$PORT" "$SHARE" "$SHARE/stub.mkv" || die "couldn't list the fixture's files"

config() {
    cat <<EOF
[sonarr]
url = "http://127.0.0.1:$PORT"
api_key = "fixture"
[radarr]
url = "http://127.0.0.1:$PORT"
api_key = "fixture"
[[path_map]]
from = "/movies"
to = '$SHARE/movies'
[[path_map]]
from = "/tv"
to = '$SHARE/tv'
EOF
}
if [ -n "$CONFIG" ]; then
    (umask 077; config >"$CONFIG")
    chmod 600 "$CONFIG"
fi
echo "bench-fixture: the bench library ($((52 * COPIES)) Movies, $RECENT recent) on http://127.0.0.1:$PORT"
echo "bench-fixture: config${CONFIG:+ (also in $CONFIG)}:"
config | sed 's/^/    /'
echo "bench-fixture: serving until killed"
wait $FX
