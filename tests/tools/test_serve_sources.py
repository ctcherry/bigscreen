#!/usr/bin/env python3
"""tests/fixtures/serve_sources.py serves each image from its own source's
folder, with --copies too (finding Codex BX-6): a copied Movie (Radarr id
1001 and up) gets Radarr's art, and a Series (Sonarr id 101 and up) gets
Sonarr's.

    tests/tools/test_serve_sources.py <path to serve_sources.py>

Starts the fixture on a free loopback port with --copies 2 and asks for
images as bigscreen would (with an X-Api-Key). Exit 0 if all hold.
"""

import os
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def main():
    serve = os.path.abspath(sys.argv[1])
    fixtures = os.path.dirname(serve)
    radarr = os.path.join(fixtures, "radarr", "art")
    sonarr = os.path.join(fixtures, "sonarr", "art")
    port = free_port()
    proc = subprocess.Popen([sys.executable, serve, "--port", str(port), "--copies", "2"],
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, cwd=fixtures)
    fails = 0
    try:
        line = proc.stdout.readline().decode()
        if "serving on" not in line:
            print("FAIL - the fixture didn't start: %r" % line)
            return 1

        def get(path):
            req = urllib.request.Request("http://127.0.0.1:%d%s" % (port, path), headers={"X-Api-Key": "fixture"})
            for _ in range(50):
                try:
                    with urllib.request.urlopen(req, timeout=5) as r:
                        return r.status, r.read()
                except urllib.error.HTTPError as e:
                    return e.code, b""
                except OSError:
                    time.sleep(0.1)
            return None, b""

        def expect(what, path, folder, name):
            nonlocal fails
            status, body = get(path)
            with open(os.path.join(folder, name), "rb") as f:
                want = f.read()
            if status == 200 and body == want:
                print("ok   - %s: %s is %s/%s" % (what, path, os.path.basename(os.path.dirname(folder)), name))
            else:
                print("FAIL - %s: %s gave %s, %d bytes; expected %s (%d bytes)"
                      % (what, path, status, len(body), os.path.join(folder, name), len(want)))
                fails += 1

        expect("a Movie's poster", "/api/v3/mediacover/1/poster.jpg", radarr, "poster-1.jpg")
        expect("a copied Movie's poster", "/api/v3/mediacover/1001/poster.jpg", radarr, "poster-1.jpg")
        expect("a copied Movie's fanart", "/api/v3/mediacover/1001/fanart.jpg", radarr, "fanart-2.jpg")
        expect("a copied Movie's clearlogo", "/api/v3/mediacover/1004/clearlogo.png", radarr, "clearlogo-2.png")
        expect("a Series' poster", "/api/v3/mediacover/101/poster.jpg", sonarr, "poster-101.jpg")
        expect("a Series' fanart", "/api/v3/mediacover/101/fanart.jpg", sonarr, "fanart-2.jpg")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
