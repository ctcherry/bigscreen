#!/usr/bin/env bash
# Serves the bundle dir (bigscreen.flatpak, BUILD.txt, SHA256SUMS) on
# 0.0.0.0:8787 for linuxbox to download. Runs in the foreground; stop it
# with Ctrl-C (or kill it if you started it in the background).
#
#   packaging/flatpak/serve.sh [port]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="${BIGSCREEN_FLATPAK_OUT:-$here/out}"
port="${1:-8787}"

if [ ! -f "$out/bigscreen.flatpak" ]; then
    echo "serve.sh: no $out/bigscreen.flatpak; run packaging/flatpak/build-bundle.sh first" >&2
    exit 1
fi
# Refresh the sums in case the bundle was rebuilt or touched by hand.
files=(bigscreen.flatpak)
[ -f "$out/BUILD.txt" ] && files+=(BUILD.txt)
(cd "$out" && sha256sum "${files[@]}" > SHA256SUMS)
cat "$out/SHA256SUMS"
echo "Serving $out on 0.0.0.0:$port (Ctrl-C to stop)"
exec python3 -m http.server "$port" --bind 0.0.0.0 --directory "$out"
