#!/usr/bin/env bash
# Builds the dev Flatpak bundle of the current working tree (ticket 26).
#
#   packaging/flatpak/build-bundle.sh            # -> packaging/flatpak/out/bigscreen.flatpak
#   packaging/flatpak/build-bundle.sh --install  # also flatpak install --user it here
#
# flatpak-builder's state (downloads, per-module cache, ccache) and the local
# OSTree repo live in $BIGSCREEN_FLATPAK_STATE (default
# ~/.cache/bigscreen-flatpak), outside the repo, so only changed modules
# rebuild: after the first run that is just bigscreen itself. Needs flatpak,
# flatpak-builder and the flathub remote added --user; the 26.08 Sdk and
# Platform are installed --user from it if missing.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$here/../.." && pwd)"
app_id=io.github.ctcherry.bigscreen
manifest="$here/$app_id.yml"
state="${BIGSCREEN_FLATPAK_STATE:-${XDG_CACHE_HOME:-$HOME/.cache}/bigscreen-flatpak}"
out="${BIGSCREEN_FLATPAK_OUT:-$here/out}"

install_here=false
for arg in "$@"; do
    case "$arg" in
        --install) install_here=true ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "build-bundle.sh: unknown argument: $arg" >&2; exit 2 ;;
    esac
done

mkdir -p "$state" "$out"
start=$(date +%s)

# What the bundle is: the commit, for BUILD.txt and for the app's first log
# line and --version. The build copies the tree without .git, so
# meson/build-commit.sh finds it in .bigscreen-commit (git-ignored).
rev="$("$repo_root/meson/build-commit.sh" "$repo_root")"
printf '%s\n' "$rev" > "$repo_root/.bigscreen-commit"
trap 'rm -f "$repo_root/.bigscreen-commit"' EXIT

flatpak-builder \
    --user \
    --install-deps-from=flathub \
    --state-dir="$state/builder" \
    --repo="$state/repo" \
    --ccache \
    --force-clean \
    --default-branch=master \
    "$state/build-dir" "$manifest"

flatpak build-bundle \
    --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$state/repo" "$out/bigscreen.flatpak" "$app_id" master

# What the bundle is, for whoever downloads it.
{
    echo "app:     $app_id"
    echo "commit:  $rev"
    echo "built:   $(date -u +%Y-%m-%dT%H:%M:%SZ) on $(hostname)"
    echo "runtime: org.freedesktop.Platform//26.08"
    echo "size:    $(stat -c %s "$out/bigscreen.flatpak") bytes"
} > "$out/BUILD.txt"
(cd "$out" && sha256sum bigscreen.flatpak BUILD.txt > SHA256SUMS)

echo "Built $out/bigscreen.flatpak ($rev) in $(( $(date +%s) - start ))s"
cat "$out/SHA256SUMS"

if $install_here; then
    flatpak install --user -y --noninteractive --reinstall "$out/bigscreen.flatpak"
fi
