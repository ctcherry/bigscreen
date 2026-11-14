#!/usr/bin/env bash
# check.sh: the check before a merge (and before build-bundle.sh cuts a
# Flatpak). Runs, each in its own build folder under a scratch root:
#
#   1. debug     the default (dev) build and its suite
#   1b. release  --buildtype=release (-O3) with -Werror, compiled but not
#                run: GCC's optimiser finds warnings (-Wnull-dereference,
#                -Wmaybe-uninitialized...) that the -O0 builds never see
#   2. asan      -Db_sanitize=address,undefined -Dc_args=-fno-sanitize-recover=all
#                plus -fsanitize=pointer-compare, and its suite with
#                detect_invalid_pointer_pairs=1 (a < or >= between pointers
#                into different objects is undefined: Codex UG08)
#   3. e2e       the headless smoke test (suite e2e, setup e2e) against the
#                asan build; "skip" when the tree has none or its
#                prerequisites are missing (it exits 77)
#   4. windows   with --windows: the cross build and its suite under Wine,
#                with at most 4 test processes and timeouts tripled (Wine on
#                a loaded box otherwise times out at random), then the test
#                zip's manifest step (packaging/windows/test-manifest.py
#                --check): a test the zip can't carry fails "test-zip"
#
#   tools/check.sh [--windows] [--debug-only] [--keep] [--root DIR] [-j N]
#
#   --root DIR    scratch root for the build folders (default
#                 ~/.cache/bigscreen-check/<this tree's path>; never the
#                 repo's build/). $BIGSCREEN_CHECK_ROOT does the same.
#   -j N          compile jobs and test processes (default half the cores)
#   --debug-only  step 1 only (build-bundle.sh uses this)
#   --keep        keep the build folders (default: deleted at the end, as
#                 they take gigabytes; the logs stay)
#
# Prints one summary line per configuration (ok/fail/timeout/skip counts,
# a timeout counted apart from a failed check) and exits non-zero if any
# configuration failed or timed out. The tests run with HOME and the XDG
# folders pointed at an empty folder under the root, so nothing reads or
# writes the owner's config. Runs itself under `mise exec` (meson, and
# llvm-mingw for --windows); also `mise run check`.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$here/.." && pwd)"

windows=false
debug_only=false
keep=false
root="${BIGSCREEN_CHECK_ROOT:-}"
jobs=$(( $(nproc 2>/dev/null || echo 2) / 2 ))
[ "$jobs" -ge 1 ] || jobs=1
args=("$@")
while [ $# -gt 0 ]; do
    case "$1" in
        --windows) windows=true ;;
        --debug-only) debug_only=true ;;
        --keep) keep=true ;;
        --root) root="$2"; shift ;;
        --root=*) root="${1#--root=}" ;;
        -j) jobs="$2"; shift ;;
        -j*) jobs="${1#-j}" ;;
        -h|--help) sed -n '2,33p' "$0"; exit 0 ;;
        *) echo "check.sh: unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done

# meson (and llvm-mingw) are pinned in mise.toml: run under it.
if [ -z "${BIGSCREEN_CHECK_UNDER_MISE:-}" ]; then
    mise="$(command -v mise || echo "$HOME/.local/bin/mise")"
    BIGSCREEN_CHECK_UNDER_MISE=1 exec "$mise" exec -C "$repo_root" -- "$0" "${args[@]}"
fi

real_home=$HOME
if [ -z "$root" ]; then
    root="${XDG_CACHE_HOME:-$HOME/.cache}/bigscreen-check/$(printf '%s' "$repo_root" | tr -c 'A-Za-z0-9._-' '_')"
fi
mkdir -p "$root"
root="$(cd "$root" && pwd)"
case "$root/" in
    "$repo_root"/build*/*) echo "check.sh: --root must not be the repo's build folders" >&2; exit 2 ;;
esac
win_root="${BIGSCREEN_WIN_ROOT:-$real_home/.cache/bigscreen-win}"
export BIGSCREEN_WINEPREFIX="${BIGSCREEN_WINEPREFIX:-$root/wineprefix}"

# An empty home for the tests, fresh every run.
home="$root/home"
rm -rf "$home"
mkdir -p "$home/config" "$home/state" "$home/cache" "$home/data"
sandboxed() {
    HOME="$home" XDG_CONFIG_HOME="$home/config" XDG_STATE_HOME="$home/state" \
        XDG_CACHE_HOME="$home/cache" XDG_DATA_HOME="$home/data" "$@"
}

summary=()
failed=false
note() { summary+=("$(printf '%-8s %s' "$1" "$2")"); }

# The counts from `meson test`'s closing summary in log $1.
counts() {
    awk '/^Ok:/{ok=$2} /^Expected Fail:/{xf=$3} /^Fail:/{f=$2} /^Unexpected Pass:/{up=$3}
         /^Skipped:/{s=$2} /^Timeout:/{t=$2}
         END{printf "%d ok, %d fail, %d timeout, %d skip", ok+xf, f+up, t, s}' "$1"
}

# run_suite <name> <builddir> <log> <processes> [meson test args...]
run_suite() {
    local name=$1 dir=$2 log=$3 procs=$4
    shift 4
    echo "== $name: meson test $*"
    if sandboxed meson test -C "$dir" --num-processes "$procs" --print-errorlogs "$@" 2>&1 | tee "$log"; then
        note "$name" "pass  $(counts "$log")"
    else
        note "$name" "FAIL  $(counts "$log")  (log: $log)"
        failed=true
    fi
}

# build <name> <builddir> [meson setup args...]: set up (first time) and compile.
build() {
    local name=$1 dir=$2
    shift 2
    echo "== $name: build in $dir"
    if [ ! -f "$dir/build.ninja" ]; then
        meson setup "$dir" "$repo_root" "$@" >"$root/$name-setup.log" 2>&1 ||
            { cat "$root/$name-setup.log"; return 1; }
    fi
    meson compile -C "$dir" -j "$jobs"
}

# 1. The default debug build.
if build debug "$root/debug"; then
    run_suite debug "$root/debug" "$root/debug-test.log" "$jobs"
else
    note debug "FAIL  (build; see above)"
    failed=true
fi

if ! $debug_only; then
    # 1b. Optimised, warnings still errors: compile everything, tests too.
    if build release "$root/release" --buildtype=release; then
        note release "pass  (compiled at -O3 with -Werror)"
    else
        note release "FAIL  (build; see above)"
        failed=true
    fi

    # 2. Address and UB sanitizers; any UB report ends the test. ASan's
    # pointer-compare also reports < or >= between pointers into different
    # objects (Codex UG08) but only with detect_invalid_pointer_pairs. Meson
    # adds its ASAN_OPTIONS defaults only when none is set, so they are
    # repeated here. -fsanitize=address is given with it again: meson's
    # compiler check uses c_args and c_link_args without b_sanitize, and
    # pointer-compare alone does not build.
    export ASAN_OPTIONS="${ASAN_OPTIONS:-halt_on_error=1:abort_on_error=1:print_summary=1}:detect_invalid_pointer_pairs=1"
    asan_built=false
    if build asan "$root/asan" -Db_sanitize=address,undefined \
        "-Dc_args=-fno-sanitize-recover=all -fsanitize=address -fsanitize=pointer-compare" \
        "-Dc_link_args=-fsanitize=address -fsanitize=pointer-compare"; then
        asan_built=true
        run_suite asan "$root/asan" "$root/asan-test.log" "$jobs"
    else
        note asan "FAIL  (build; see above)"
        failed=true
    fi

    # 3. The headless smoke test, on the sanitizer build.
    if ! $asan_built; then
        note e2e "skip  (no asan build)"
    else
        log="$root/e2e-test.log"
        echo "== e2e: meson test --setup e2e --suite e2e"
        if sandboxed meson test -C "$root/asan" --setup e2e --suite e2e --print-errorlogs 2>&1 | tee "$log"; then
            e2e_ok=true
        else
            e2e_ok=false
        fi
        if grep -qE 'Unknown test setup|No suitable tests|No tests defined' "$log"; then
            note e2e "skip  (no e2e test in this tree)"
        elif $e2e_ok && grep -q '^Ok: *[1-9]' "$log"; then
            note e2e "pass  $(counts "$log")"
        elif $e2e_ok; then
            note e2e "skip  $(counts "$log")"
        else
            note e2e "FAIL  $(counts "$log")  (log: $log)"
            failed=true
        fi
    fi

    # 4. The Windows cross build under Wine.
    if ! $windows; then
        note windows "skip  (--windows not given)"
    elif [ ! -f "$win_root/x86_64/prefix.ini" ]; then
        note windows "FAIL  (no $win_root/x86_64/prefix.ini; run packaging/windows/build-deps.sh)"
        failed=true
    elif build windows "$root/windows" --cross-file "$repo_root/meson/cross/windows-x86_64.ini" \
            --cross-file "$win_root/x86_64/prefix.ini"; then
        win_procs=$(( jobs < 4 ? jobs : 4 ))
        run_suite windows "$root/windows" "$root/windows-test.log" "$win_procs" --suite bigscreen -t 3
        # The test zip's manifest step (build-zip.sh step 4, without copying):
        # a test whose environment the zip can't carry fails here, not at the
        # release (tickets 67, 68, 69).
        echo "== test-zip: packaging/windows/test-manifest.py --check"
        if meson introspect --tests "$root/windows" > "$root/windows-tests.json" &&
           python3 -I "$repo_root/packaging/windows/test-manifest.py" --check "$root/windows-tests.json" \
               "$root/windows" "$repo_root" > "$root/test-zip.log" 2>&1; then
            note test-zip "pass  ($(tail -n 1 "$root/test-zip.log"))"
        else
            cat "$root/test-zip.log"
            note test-zip "FAIL  ($(tail -n 1 "$root/test-zip.log"))"
            failed=true
        fi
    else
        note windows "FAIL  (build; see above)"
        failed=true
    fi
fi

if ! $keep; then
    rm -rf "$root/debug" "$root/release" "$root/asan" "$root/windows" "$home"
fi

echo
echo "check.sh: $repo_root (logs in $root$($keep && echo '; build folders kept'))"
printf '  %s\n' "${summary[@]}"
if $failed; then
    echo "check.sh: FAILED"
    exit 1
fi
echo "check.sh: passed"
