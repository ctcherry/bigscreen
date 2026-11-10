#!/usr/bin/env bash
# Serves the bundle dir (bigscreen.flatpak, BUILD.txt, SHA256SUMS) on
# 0.0.0.0:8787 for linuxbox to download, and the Windows zips
# (packaging/windows/build-zip.sh's out dir) under /windows/ for winbox.
# Runs in the foreground; stop it with Ctrl-C (or kill it if you started it
# in the background).
#
#   packaging/flatpak/serve.sh [port]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="${BIGSCREEN_FLATPAK_OUT:-$here/out}"
win_out="${BIGSCREEN_WINDOWS_OUT:-$here/../windows/out}"
port="${1:-8787}"

have_flatpak=false
have_windows=false
[ -f "$out/bigscreen.flatpak" ] && have_flatpak=true
[ -f "$win_out/bigscreen-windows-x86_64.zip" ] && have_windows=true
if ! $have_flatpak && ! $have_windows; then
    echo "serve.sh: no $out/bigscreen.flatpak and no $win_out/bigscreen-windows-x86_64.zip;" \
         "run packaging/flatpak/build-bundle.sh or packaging/windows/build-zip.sh first" >&2
    exit 1
fi
mkdir -p "$out"
if $have_flatpak; then
    # Refresh the sums in case the bundle was rebuilt or touched by hand.
    files=(bigscreen.flatpak)
    [ -f "$out/BUILD.txt" ] && files+=(BUILD.txt)
    (cd "$out" && sha256sum "${files[@]}" > SHA256SUMS)
    cat "$out/SHA256SUMS"
fi
# The Windows files keep their own BUILD.txt and SHA256SUMS: a link puts
# them at /windows/ (build-zip.sh writes the sums).
if $have_windows; then
    ln -sfn "$(cd "$win_out" && pwd)" "$out/windows"
    sed 's|  |  windows/|' "$win_out/SHA256SUMS"
elif [ -L "$out/windows" ]; then
    rm "$out/windows"
fi
echo "Serving $out on 0.0.0.0:$port (Ctrl-C to stop)"
exec python3 -m http.server "$port" --bind 0.0.0.0 --directory "$out"
