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
#
# It first runs the check's debug build and suite (tools/check.sh
# --debug-only) on this tree and refuses to build if that fails.
# BIGSCREEN_BUNDLE_SKIP_CHECK=1 skips it for an emergency, and BUILD.txt
# then says so. Only tracked files (`git ls-files`, as they are in the
# working tree) and .bigscreen-commit reach the build, through a staging copy
# at a fixed path ($BIGSCREEN_FLATPAK_STATE/stage), so flatpak-builder's
# module cache, which it keys by the manifest's path, serves every checkout.
# $BIGSCREEN_FLATPAK_JOBS limits flatpak-builder's parallel jobs.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$here/../.." && pwd)"
app_id=io.github.ctcherry.bigscreen
state="${BIGSCREEN_FLATPAK_STATE:-${XDG_CACHE_HOME:-$HOME/.cache}/bigscreen-flatpak}"
out="${BIGSCREEN_FLATPAK_OUT:-$here/out}"

install_here=false
for arg in "$@"; do
    case "$arg" in
        --install) install_here=true ;;
        -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
        *) echo "build-bundle.sh: unknown argument: $arg" >&2; exit 2 ;;
    esac
done

# meson/build-commit.sh prefers .bigscreen-commit to git, so one left in the
# repo would stamp the bundle with an old commit. (Older versions of this
# script wrote it there for the length of a build.)
if [ -e "$repo_root/.bigscreen-commit" ]; then
    echo "build-bundle.sh: $repo_root/.bigscreen-commit would stamp the wrong commit; delete it" >&2
    exit 1
fi

mkdir -p "$state" "$out"
start=$(date +%s)

# What the bundle is: the commit, for BUILD.txt and for the app's first log
# line and --version.
rev="$("$repo_root/meson/build-commit.sh" "$repo_root")"

# The check. It builds in its own scratch root (tools/check.sh --root), never
# in the repo's build/.
if [ -n "${BIGSCREEN_BUNDLE_SKIP_CHECK:-}" ]; then
    echo "build-bundle.sh: BIGSCREEN_BUNDLE_SKIP_CHECK is set: NOT running tools/check.sh" >&2
    check_line="SKIPPED (BIGSCREEN_BUNDLE_SKIP_CHECK was set)"
else
    check_log="$state/check.log"
    if ! "$repo_root/tools/check.sh" --debug-only 2>&1 | tee "$check_log"; then
        echo "build-bundle.sh: tools/check.sh --debug-only failed on this tree; no bundle built" >&2
        echo "  (log: $check_log; BIGSCREEN_BUNDLE_SKIP_CHECK=1 overrides in an emergency)" >&2
        exit 1
    fi
    check_line="tools/check.sh --debug-only passed ($(grep -m1 -o 'pass  .*' "$check_log" | sed 's/^pass  //'))"
fi

# The build context: the tracked files only, copied with their mtimes, plus
# the commit (the copy has no .git; meson/build-commit.sh reads it there).
# flatpak-builder runs the staged copy of the manifest, whose `dir` source
# (../..) is then the staging folder.
stage="$state/stage"
rm -rf "$stage"
mkdir -p "$stage"
trap 'rm -rf "$stage"' EXIT
(
    cd "$repo_root"
    # Tracked files still present (a deleted, uncommitted file is left out),
    # minus the tickets and agent folders, which the build never reads.
    git ls-files -z --cached -- . ':!.scratch' ':!.claude' ':!.agents' | while IFS= read -r -d '' f; do
        if [ -e "$f" ] || [ -L "$f" ]; then printf '%s\0' "$f"; fi
    done | tar --null --no-recursion -T - -cf -
) | tar -C "$stage" -xf -
printf '%s\n' "$rev" > "$stage/.bigscreen-commit"

flatpak-builder \
    --user \
    --install-deps-from=flathub \
    --state-dir="$state/builder" \
    --repo="$state/repo" \
    --ccache \
    --force-clean \
    --default-branch=master \
    ${BIGSCREEN_FLATPAK_JOBS:+--jobs="$BIGSCREEN_FLATPAK_JOBS"} \
    "$state/build-dir" "$stage/packaging/flatpak/$app_id.yml"

flatpak build-bundle \
    --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$state/repo" "$out/bigscreen.flatpak" "$app_id" master

# What the bundle is, for whoever downloads it.
{
    echo "app:     $app_id"
    echo "commit:  $rev"
    echo "built:   $(date -u +%Y-%m-%dT%H:%M:%SZ) on $(hostname)"
    echo "check:   $check_line"
    echo "runtime: org.freedesktop.Platform//26.08"
    echo "size:    $(stat -c %s "$out/bigscreen.flatpak") bytes"
} > "$out/BUILD.txt"
(cd "$out" && sha256sum bigscreen.flatpak BUILD.txt > SHA256SUMS)

echo "Built $out/bigscreen.flatpak ($rev) in $(( $(date +%s) - start ))s"
cat "$out/BUILD.txt"
cat "$out/SHA256SUMS"

if $install_here; then
    flatpak install --user -y --noninteractive --reinstall "$out/bigscreen.flatpak"
fi
