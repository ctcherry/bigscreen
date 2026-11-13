#!/usr/bin/env bash
# Serves the build, and only the build, over HTTP for linuxbox and
# winbox to download (finding BT-2: a config.toml with real API keys was
# once published from a folder served whole).
#
#   packaging/flatpak/serve.sh [--bind ADDR] [--port N] [--stage NAME=DIR]... [PORT]
#
# It copies an allowlist into a fresh staging folder and serves that folder:
#   /            bigscreen.flatpak, BUILD.txt, SHA256SUMS   from out/
#   /windows/    the two zips, BUILD.txt, SHA256SUMS        from packaging/windows/out/
#   /NAME/       the same allowlist from DIR, for each --stage NAME=DIR
#                (a build staged for testing, e.g. --stage windows-next13=/path)
# Nothing else in those folders can be reached; a directory is 404.
#
# Before serving, it refuses to start if a source folder holds a file named
# *.toml, *.log, *.db, *.json or a dotfile (anywhere below it), and checks
# each folder's SHA256SUMS with `sha256sum -c` (the build scripts write it;
# it is never regenerated here). A mismatch or a missing listed file stops it.
#
# --bind defaults to 0.0.0.0 (all interfaces: the TVs fetch over the LAN);
# --port (or the bare PORT) defaults to 8787. Runs in the foreground; stop it
# with Ctrl-C or kill it. The staging folder is removed on exit.
# BIGSCREEN_FLATPAK_OUT and BIGSCREEN_WINDOWS_OUT override the two folders.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="${BIGSCREEN_FLATPAK_OUT:-$here/out}"
win_out="${BIGSCREEN_WINDOWS_OUT:-$here/../windows/out}"
port=8787
bind=0.0.0.0
stage_names=()
stage_dirs=()

die() { echo "serve.sh: $*" >&2; exit 1; }
usage() { sed -n '6p' "$0" | sed 's/^#   //'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --bind) [ $# -ge 2 ] || die "--bind needs an address"; bind="$2"; shift 2 ;;
        --bind=*) bind="${1#--bind=}"; shift ;;
        --port) [ $# -ge 2 ] || die "--port needs a number"; port="$2"; shift 2 ;;
        --port=*) port="${1#--port=}"; shift ;;
        --stage) [ $# -ge 2 ] || die "--stage needs NAME=DIR"
                 [[ "$2" == *=* ]] || die "--stage needs NAME=DIR, got '$2'"
                 stage_names+=("${2%%=*}"); stage_dirs+=("${2#*=}"); shift 2 ;;
        --stage=*) v="${1#--stage=}"; [[ "$v" == *=* ]] || die "--stage needs NAME=DIR, got '$v'"
                   stage_names+=("${v%%=*}"); stage_dirs+=("${v#*=}"); shift ;;
        -h|--help) usage; exit 0 ;;
        -*) usage >&2; die "unknown option $1" ;;
        *) port="$1"; shift ;;
    esac
done
[[ "$port" =~ ^[0-9]+$ ]] && [ "$port" -ge 1 ] && [ "$port" -le 65535 ] || die "bad port '$port'"

# The allowlist: the only names ever copied into the staging folder.
allow=(bigscreen.flatpak bigscreen-windows-x86_64.zip bigscreen-windows-x86_64-tests.zip BUILD.txt SHA256SUMS)

# Sources: "<url prefix>|<folder>"; the prefix is "" for the root.
sources=()
[ -f "$out/bigscreen.flatpak" ] && sources+=("|$out")
[ -f "$win_out/bigscreen-windows-x86_64.zip" ] && sources+=("windows|$win_out")
for i in "${!stage_names[@]}"; do
    name="${stage_names[$i]}" dir="${stage_dirs[$i]}"
    [[ "$name" =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ ]] || die "--stage name '$name' must be letters, digits, '.', '_' or '-'"
    [ "$name" != windows ] || die "--stage name 'windows' is taken by packaging/windows/out"
    for s in "${sources[@]}"; do
        [ "${s%%|*}" != "$name" ] || die "--stage name '$name' given twice"
    done
    [ -d "$dir" ] || die "--stage $name: no folder $dir"
    sources+=("$name|$dir")
done
if [ ${#sources[@]} -eq 0 ]; then
    die "no $out/bigscreen.flatpak and no $win_out/bigscreen-windows-x86_64.zip;" \
        "run packaging/flatpak/build-bundle.sh or packaging/windows/build-zip.sh first"
fi

# Refuse a folder that holds anything that looks like config, logs, data or a
# dotfile, anywhere below it (find does not follow symlinks, but a link's own
# name counts).
for s in "${sources[@]}"; do
    dir="${s#*|}"
    bad="$(find "$dir" -mindepth 1 \( -name '*.toml' -o -name '*.log' -o -name '*.db' \
                -o -name '*.json' -o -name '.*' \) -print)"
    [ -z "$bad" ] || die "refusing to serve $dir: it holds $(echo "$bad" | tr '\n' ' ')(move it out first)"
    [ -f "$dir/SHA256SUMS" ] && [ ! -L "$dir/SHA256SUMS" ] || die "no SHA256SUMS in $dir"
    (cd "$dir" && sha256sum -c --strict --quiet SHA256SUMS) >&2 \
        || die "SHA256SUMS in $dir does not match its files; rebuild instead of serving it"
done

stage="$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-serve.XXXXXX")"
server_pid=
cleanup() {
    [ -z "$server_pid" ] || kill "$server_pid" 2>/dev/null || true
    [ -z "$server_pid" ] || wait "$server_pid" 2>/dev/null || true
    rm -rf -- "$stage"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

served=()
for s in "${sources[@]}"; do
    prefix="${s%%|*}" dir="${s#*|}"
    dest="$stage${prefix:+/$prefix}"
    mkdir -p "$dest"
    for f in "${allow[@]}"; do
        [ -e "$dir/$f" ] || [ -L "$dir/$f" ] || continue
        [ -f "$dir/$f" ] && [ ! -L "$dir/$f" ] || die "$dir/$f is not a regular file"
        # A copy, not a link: what is served is what was checked below.
        cp --reflink=auto -- "$dir/$f" "$dest/$f"
        served+=("${prefix:+$prefix/}$f")
    done
    # Check the copies too, so a file swapped after the first check isn't served.
    (cd "$dest" && sha256sum -c --strict --quiet SHA256SUMS) >&2 \
        || die "SHA256SUMS in $dir does not match the files copied from it"
    sed "s|  |  ${prefix:+$prefix/}|" "$dest/SHA256SUMS"
done

# The handler: GET/HEAD of a regular file inside the staging folder, else 404.
# No listings, no symlinks out, no query strings.
handler='
import http.server, os, socket, sys, urllib.parse
root = os.path.realpath(sys.argv[1])
class H(http.server.BaseHTTPRequestHandler):
    server_version = "bigscreen-serve"
    sys_version = ""
    def find(self):
        path = urllib.parse.unquote(self.path.split("?", 1)[0].split("#", 1)[0])
        if not path.startswith("/") or "\0" in path or "\\" in path:
            return None
        parts = path[1:].split("/")
        if any(p in ("", ".", "..") for p in parts):
            return None
        full = os.path.realpath(os.path.join(root, *parts))
        if os.path.commonpath([root, full]) != root or full == root:
            return None
        if not os.path.isfile(full):
            return None
        return full
    def send(self, body):
        full = self.find()
        if full is None:
            self.send_error(404)
            return
        with open(full, "rb") as f:
            size = os.fstat(f.fileno()).st_size
            self.send_response(200)
            text = full.endswith(".txt") or os.path.basename(full) == "SHA256SUMS"
            self.send_header("Content-Type", "text/plain; charset=utf-8" if text else "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            if body:
                while chunk := f.read(1 << 20):
                    self.wfile.write(chunk)
    def do_GET(self): self.send(True)
    def do_HEAD(self): self.send(False)
class S(http.server.ThreadingHTTPServer):
    address_family = socket.AF_INET6 if ":" in sys.argv[2] else socket.AF_INET
    daemon_threads = True
S((sys.argv[2], int(sys.argv[3])), H).serve_forever()
'

if [ "$bind" = 0.0.0.0 ] || [ "$bind" = :: ]; then
    # The LAN addresses (IPv4, global scope) to put in the URLs.
    hosts="$(ip -o -4 addr show scope global 2>/dev/null | awk '{ sub(/\/.*/, "", $4); print $4 }' || true)"
    [ -n "${hosts// }" ] || hosts="$bind"
else
    hosts="$bind"
fi
echo "Serving on $bind:$port (Ctrl-C to stop):"
for h in $hosts; do
    [[ "$h" == *:* ]] && h="[$h]"
    for f in "${served[@]}"; do echo "  http://$h:$port/$f"; done
done

python3 -I -c "$handler" "$stage" "$bind" "$port" &
server_pid=$!
wait "$server_pid"
