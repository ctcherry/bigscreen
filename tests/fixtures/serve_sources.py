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
of three landscape fanarts, and a clearlogo for four of them.
--slow-art <ms> delays each image, to watch posters fade in.
"""

import argparse
import json
import os
import re
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import sonarr_fixture

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=7878)
    ap.add_argument("--slow-art", type=int, default=0, metavar="MS")
    ap.add_argument("--copies", type=int, default=1, metavar="N",
                    help="serve N copies of every Movie (new ids and tmdbIds), for big-library runs")
    args = ap.parse_args()

    with open(os.path.join(HERE, "radarr", "movie.json")) as f:
        base = json.load(f)
    catalog = []
    for c in range(args.copies):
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
    movies = json.dumps(catalog).encode()
    art = os.path.join(HERE, "radarr", "art")
    sonarr_art = os.path.join(HERE, "sonarr", "art")
    series, episodes = sonarr_fixture.build()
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
                if cover_id >= sonarr_fixture.FIRST_ID:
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
                body = episode_bodies.get(sid, b"[]")
                return self.send(200, body, "application/json")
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
