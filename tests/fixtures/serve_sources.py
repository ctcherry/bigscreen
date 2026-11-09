"""A throwaway Sonarr + Radarr for running bigscreen natively with
real-looking data (not used by the test suites).

    python3 tests/fixtures/serve_sources.py [--port 7878]

Serves radarr/movie.json (52 Movies, 50 with a file) at /api/v3/movie plus
the system/status and rootfolder calls, and an empty Sonarr, for any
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
"""

import argparse
import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=7878)
    args = ap.parse_args()

    with open(os.path.join(HERE, "radarr", "movie.json"), "rb") as f:
        movies = f.read()
    routes = {
        "/api/v3/movie": movies,
        "/api/v3/system/status": json.dumps({"appName": "Radarr", "version": "6.4.4.1"}).encode(),
        "/api/v3/rootfolder": json.dumps([{"id": 1, "path": "/movies/", "accessible": True}]).encode(),
        "/api/v3/series": b"[]",
    }

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            path = self.path.split("?", 1)[0]
            body = routes.get(path)
            status = 200 if body is not None else 404
            body = body if body is not None else b'{"message":"NotFound"}'
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print("serving on http://127.0.0.1:%d" % args.port, flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
