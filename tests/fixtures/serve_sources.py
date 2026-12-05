"""A throwaway Sonarr + Radarr for running bigscreen natively with
real-looking data (not used by the test suites).

    python3 tests/fixtures/serve_sources.py [--port 7878]

Serves radarr/movie.json (52 Movies, 50 with a file) at /api/v3/movie, the
16 Series of sonarr_fixture.py at /api/v3/series and
/api/v3/episode?seriesId=N&includeEpisodeFile=true (air dates around
today: Missing, unaired and multi-episode Episodes, specials, Episodes
without tvdbIds), plus the system/status and rootfolder calls, for any
X-Api-Key. Then, with a config pointing both sources at it:

    [sonarr]
    url = "http://127.0.0.1:7878"
    api_key = "fixture"
    [radarr]
    url = "http://127.0.0.1:7878"
    api_key = "fixture"

    build/src/cli/bigscreen --config fixture.toml --sync-once   # fill catalog.db
    build/src/cli/bigscreen --config fixture.toml               # the window

Both sources share one port; the paths that differ are told apart by name.

Artwork: /api/v3/mediacover/<id>/<poster.jpg|fanart.jpg|clearlogo.png> serves
the generated images in radarr/art/ (see make_art.py), and only with an
X-Api-Key, as Radarr does. To exercise every path, the served /movie is
varied by id: every 9th Movie has no poster (a title card stands in), every
5th no fanart (the backdrop falls back to the blurred poster), every 4th a
clearlogo, Movie 3's poster is a WebP, Movie 7's fanart is smaller than the
backdrop, and Movie 11's poster download fails (HTTP 500: the card keeps
its placeholder). Series (Sonarr ids 101 and up) get sonarr/art/: their own
poster (Borrowed Time has none, and Echo Valley's fails with HTTP 500), one
of three landscape fanarts, and a clearlogo for four of them. An image is
the Series' when its id is a Series id, else the Movie's (copies included).
--slow-art <ms> delays each image, to watch posters fade in.

The bench library (ticket 250; tools/bench-fixture.sh serves it):
--copies N serves N copies of every Movie (new ids, tmdbIds and titles;
--copies 11 is 572 Movies), and --recent N gives the first N Movies with a
file an Arrival in the last N hours (`added` and movieFile.dateAdded), so
Home has a Recently Added Movies row of N cards; the others keep their 2025
dates. --now SECONDS is the Unix time those count back from (default: the
clock), and --dump-movies prints the /movie answer and exits
(tests/core/test_bench_fixture.c).

/api/v3/history/since (the quick check) answers [] for both sources, so a
long-running window sees nothing new. --hide-movies FILE (dev, ticket 17):
the Radarr ids listed in FILE (one per line, re-read on every request) are
left out of /movie, and while FILE lists any, history/since reports a
movieFileDeleted event, so the next quick check escalates to a light sync:
write an id into it while a Movie's page is open to see "No longer in the
Library".

--flaky-episodes SERIES_ID (the soak's not-presenting variant, ticket 192):
every other /episode fetch of that Series fails with HTTP 503 (the first
answers), and history/since reports an import into it dated now, so every
quick check escalates to a light sync that asks for it again: Sonarr's
syncs alternate between partial ("Can't get the Episodes of 1 Series") and
whole (the Notice clears). Radarr gets the same event and light-syncs too.
"""

import argparse
import json
import os
import re
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import sonarr_fixture

HERE = os.path.dirname(os.path.abspath(__file__))


# Media Facts: made-up files, by Movie id (every fifth one unmeasured).
MOVIE_MEDIA = [
    ({"resolution": "3840x1600", "videoDynamicRangeType": "HDR10", "videoCodec": "HEVC", "videoBitDepth": 10,
      "audioCodec": "TrueHD Atmos", "audioChannels": 7.1, "audioStreamCount": 6, "subtitles": "eng/fre/ger/spa",
      "videoFps": 23.976}, 58),
    ({"resolution": "3840x2160", "videoDynamicRangeType": "DV HDR10", "videoCodec": "x265", "videoBitDepth": 10,
      "audioCodec": "EAC3 Atmos", "audioChannels": 5.1, "audioStreamCount": 2, "subtitles": "eng",
      "videoFps": 23.976}, 21),
    ({"resolution": "1920x800", "videoDynamicRangeType": "", "videoCodec": "x264", "videoBitDepth": 8,
      "audioCodec": "DTS-HD MA", "audioChannels": 5.1, "audioStreamCount": 3, "subtitles": "eng/eng",
      "videoFps": 23.976}, 14),
    ({"resolution": "1280x720", "videoDynamicRangeType": "", "videoCodec": "h264", "videoBitDepth": 8,
      "audioCodec": "AAC", "audioChannels": 2, "audioStreamCount": 1, "subtitles": "", "videoFps": 24}, 3),
    None,
]


def movie_media(m):
    """The movieFile's mediaInfo and size for MOVIE_MEDIA's entry."""
    entry = MOVIE_MEDIA[m["id"] % len(MOVIE_MEDIA)]
    if not entry:
        m["movieFile"].setdefault("size", 1800000000)
        return
    info, gb = entry
    info = dict(info)
    runtime = m.get("runtime") or 110
    info["runTime"] = "%d:%02d:%02d" % (runtime // 60, runtime % 60, 12)
    m["movieFile"]["mediaInfo"] = info
    m["movieFile"]["size"] = int(gb * 1024 ** 3 * runtime / 120)


def build_movies(copies, recent, now):
    """The /movie answer: radarr/movie.json `copies` times, varied by id
    (above), the first `recent` Movies with a file arrived in the hours
    before `now` (Unix seconds)."""
    with open(os.path.join(HERE, "radarr", "movie.json")) as f:
        base = json.load(f)
    catalog = []
    for c in range(copies):
        for m in base:
            m = json.loads(json.dumps(m))
            if c:
                m["id"] += 1000 * c
                m["tmdbId"] = m.get("tmdbId", 0) + 10000000 * c
                m["title"] = "%s (%d)" % (m["title"], c + 1)
                m["sortTitle"] = m.get("sortTitle", m["title"].lower()) + " %d" % (c + 1)
                for img in m.get("images", []):
                    img["url"] = img["url"].replace("/%d/" % (m["id"] - 1000 * c), "/%d/" % m["id"])
            catalog.append(m)
    for m in catalog:
        i = m["id"]
        images = []
        for img in m.get("images", []):
            if img["coverType"] == "poster" and i % 9 == 0:
                continue
            if img["coverType"] == "fanart" and i % 5 == 0:
                continue
            images.append(img)
        if i % 4 == 0:
            images.append({"coverType": "clearlogo", "url": "/MediaCover/%d/clearlogo.png?lastWrite=1700000000" % i})
        m["images"] = images
        if m.get("movieFile"):
            movie_media(m)
    recent_left = recent
    for m in catalog:
        if recent_left <= 0:
            break
        if m.get("movieFile"):
            # An hour apart, newest first; a Movie's Arrival is its file's dateAdded.
            added = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(now - 3600 * (recent - recent_left + 1)))
            m["added"] = added
            m["movieFile"]["dateAdded"] = added
            recent_left -= 1
    return catalog


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=7878)
    ap.add_argument("--slow-art", type=int, default=0, metavar="MS")
    ap.add_argument("--copies", type=int, default=1, metavar="N",
                    help="serve N copies of every Movie (new ids and tmdbIds), for big-library runs")
    ap.add_argument("--hide-movies", metavar="FILE",
                    help="leave out the Radarr ids listed in FILE (re-read on every request)")
    ap.add_argument("--recent", type=int, default=0, metavar="N",
                    help="the first N Movies with a file arrived in the last N hours (Home's Recently Added row)")
    ap.add_argument("--now", type=float, default=None, metavar="SECONDS",
                    help="the Unix time --recent counts back from (default: the clock)")
    ap.add_argument("--dump-movies", action="store_true", help="print the /movie answer and exit")
    ap.add_argument("--flaky-episodes", type=int, metavar="SERIES_ID",
                    help="every other /episode fetch of this Series fails, and history/since names it")
    args = ap.parse_args()
    flaky_fetches = [0]
    flaky_lock = threading.Lock()

    catalog = build_movies(args.copies, args.recent, time.time() if args.now is None else args.now)
    if args.dump_movies:
        print(json.dumps(catalog))
        return
    movies = json.dumps(catalog).encode()
    art = os.path.join(HERE, "radarr", "art")
    sonarr_art = os.path.join(HERE, "sonarr", "art")
    series, episodes = sonarr_fixture.build()
    # Told apart by membership, not by range: --copies gives Movies ids
    # 1001 and up, above the Series' 101 and up.
    series_ids = {s["id"] for s in series}
    episode_bodies = {sid: json.dumps(eps).encode() for sid, eps in episodes.items()}

    def series_art_file(series_id, kind):
        """(directory, file) for a Series image, or None to fail."""
        if kind == "poster":
            if series_id == 115:  # Echo Valley
                return None
            return sonarr_art, "poster-%d.jpg" % series_id
        if kind == "fanart":
            return sonarr_art, "fanart-%d.jpg" % (series_id % 3)
        return sonarr_art, "clearlogo-%d.png" % series_id

    def art_file(movie_id, kind):
        if kind == "poster":
            if movie_id == 11:
                return None
            if movie_id == 3:
                return "poster-webp.webp"
            return "poster-%d.jpg" % (movie_id % 1000)
        if kind == "fanart":
            return "fanart-small.jpg" if movie_id == 7 else "fanart-%d.jpg" % (movie_id % 3)
        return "clearlogo-%d.png" % (movie_id % 3)

    routes = {
        "/api/v3/movie": movies,
        "/api/v3/system/status": json.dumps({"appName": "Radarr", "version": "6.4.4.1"}).encode(),
        "/api/v3/rootfolder": json.dumps([{"id": 1, "path": "/movies/", "accessible": True}]).encode(),
        "/api/v3/series": json.dumps(series).encode(),
    }

    def hidden_ids():
        if not args.hide_movies:
            return set()
        try:
            with open(args.hide_movies) as f:
                return {int(line) for line in f if line.strip().isdigit()}
        except OSError:
            return set()

    class Handler(BaseHTTPRequestHandler):
        def send(self, status, body, ctype):
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split("?", 1)[0]
            cover = re.fullmatch(r"/api/v3/mediacover/(\d+)/(poster|fanart|clearlogo)\.(jpg|png)", path)
            if cover:
                if not self.headers.get("X-Api-Key"):
                    return self.send(401, b"Unauthorized", "text/plain")
                if args.slow_art:
                    time.sleep(args.slow_art / 1000)
                cover_id = int(cover.group(1))
                if cover_id in series_ids:
                    found = series_art_file(cover_id, cover.group(2))
                    folder, name = found if found else (None, None)
                else:
                    folder, name = art, art_file(cover_id, cover.group(2))
                if name is None:
                    return self.send(500, b"fixture: this download fails on purpose", "text/plain")
                try:
                    with open(os.path.join(folder, name), "rb") as f:
                        data = f.read()
                except OSError:
                    return self.send(404, b"Not Found", "text/plain")
                return self.send(200, data, "image/png" if name.endswith(".png") else "image/jpeg")
            if path == "/api/v3/episode":
                query = urllib.parse.parse_qs(self.path.split("?", 1)[1] if "?" in self.path else "")
                sid = int(query.get("seriesId", ["0"])[0] or 0)
                if args.flaky_episodes and sid == args.flaky_episodes:
                    with flaky_lock:
                        flaky_fetches[0] += 1
                        fails = flaky_fetches[0] % 2 == 0
                    if fails:
                        return self.send(503, b"fixture: this Episode fetch fails on purpose", "text/plain")
                body = episode_bodies.get(sid, b"[]")
                return self.send(200, body, "application/json")
            hidden = hidden_ids()
            if path == "/api/v3/history/since":
                events = [{"eventType": "movieFileDeleted", "date": "2026-01-01T00:00:00Z"}] if hidden else []
                if args.flaky_episodes:
                    now = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
                    events.append({"eventType": "downloadFolderImported", "date": now,
                                   "seriesId": args.flaky_episodes})
                return self.send(200, json.dumps(events).encode(), "application/json")
            if path == "/api/v3/movie" and hidden:
                kept = [m for m in catalog if m["id"] not in hidden]
                return self.send(200, json.dumps(kept).encode(), "application/json")
            body = routes.get(path)
            status = 200 if body is not None else 404
            body = body if body is not None else b'{"message":"NotFound"}'
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    ThreadingHTTPServer.daemon_threads = True
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print("serving on http://127.0.0.1:%d" % args.port, flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
