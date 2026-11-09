"""A small fake Sonarr/Radarr for the CLI tests (started by cli_harness.c).

    fake_source.py --api-key KEY --routes DIR --log FILE --port-file FILE

Listens on 127.0.0.1 on a free port and writes the port to --port-file.
Every request is appended to --log as "METHOD PATH key=<X-Api-Key or ->".
A request without the right X-Api-Key gets 401, as Sonarr and Radarr do.

Routes are files in --routes, read on every request so tests can add them
at any time. Each holds "PATH STATUS" on its first line (PATH includes any
query string) and the body after it. When several match, the one whose
file name sorts last wins. Anything unrouted is a 404.
"""

import argparse
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--api-key", required=True)
    ap.add_argument("--routes", required=True)
    ap.add_argument("--log", required=True)
    ap.add_argument("--port-file", required=True)
    args = ap.parse_args()

    def find_route(path):
        found = None
        for name in sorted(os.listdir(args.routes)):
            with open(os.path.join(args.routes, name), "rb") as f:
                data = f.read()
            head, _, body = data.partition(b"\n")
            route_path, _, status = head.decode().rpartition(" ")
            if route_path == path:
                found = (int(status), body)
        return found

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *a):
            pass

        def respond(self, status, body):
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body)

        def handle_any(self):
            key = self.headers.get("X-Api-Key")
            with open(args.log, "a") as log:
                log.write("%s %s key=%s\n" % (self.command, self.path, key if key is not None else "-"))
            if key != args.api_key:
                self.respond(401, b'{"error":"Unauthorized"}')
                return
            route = find_route(self.path)
            if route is None:
                self.respond(404, b'{"message":"NotFound"}')
            else:
                self.respond(*route)

        do_GET = do_POST = do_PUT = do_DELETE = do_HEAD = handle_any

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    tmp = args.port_file + ".tmp"
    with open(tmp, "w") as f:
        f.write(str(server.server_address[1]))
    os.rename(tmp, args.port_file)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
