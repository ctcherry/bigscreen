#!/usr/bin/env bash
# fuzz.sh: builds the libFuzzer targets in tests/fuzz/ (code-review ticket
# 63) and runs each for a while; meant for a few minutes before a release,
# not for every check (tools/check.sh never builds them).
#
#   tools/fuzz.sh [-t SECONDS] [-j N] [--root DIR] [--build-only] [TARGET...]
#
#   TARGET        target names (radarr_movies, config, art_pack, ...; see
#                 tests/fuzz/meson.build); default every one
#   -t SECONDS    how long each target runs (default 120)
#   -j N          targets fuzzed at once, and compile jobs (default and at
#                 most half the cores)
#   --root DIR    where the build folder, the growing corpora, the crash
#                 files and the logs go (default
#                 ~/.cache/bigscreen-fuzz/<this tree's path>; never /tmp,
#                 never the repo's build/)
#   --build-only  set up and compile, don't run
#
# The build: the SYSTEM clang (/usr/bin/clang, or $BIGSCREEN_FUZZ_CC), as
# the clang on mise's PATH is llvm-mingw and has no libFuzzer runtime, with
# -Dfuzz=true and -Db_sanitize=address,undefined (UBSan aborting), with
# libFuzzer's coverage on the subprojects too (tomlc17) and the few checks
# tests/fuzz/ignorelist.txt leaves out of code that isn't ours. Each
# target starts from its seeds in tests/fuzz/corpus/<name>/ (and
# tests/fuzz/dict/<name>.dict when there is one) and keeps what it finds in
# <root>/corpus/<name>/, so later runs carry on from there.
#
# A crash, leak, timeout (10 s on one input) or out-of-memory (2 GB) leaves
# its input in <root>/artifacts/<name>/. Minimise it with
#   <root>/build/tests/fuzz/fuzz_<name> -minimize_crash=1 -runs=100000 \
#       -exact_artifact_path=<out> <crash file>
# and add it to the parser's test in the normal suite before fixing it.
#
# Prints one line per target (time, exec/s, coverage, features, findings)
# and exits non-zero if any target left an artifact or failed to run.
#
# Adding a target: tests/fuzz/fuzz_<name>.c (LLVMFuzzerTestOneInput; fuzz.h
# has a quiet log sink), an entry in tests/fuzz/meson.build, and a few small
# seeds in tests/fuzz/corpus/<name>/.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$here/.." && pwd)"

half=$(( $(nproc 2>/dev/null || echo 2) / 2 ))
[ "$half" -ge 1 ] || half=1
jobs=$half
seconds=120
root="${BIGSCREEN_FUZZ_ROOT:-}"
build_only=false
targets=()
args=("$@")
while [ $# -gt 0 ]; do
    case "$1" in
        -t) seconds="$2"; shift ;;
        -t*) seconds="${1#-t}" ;;
        -j) jobs="$2"; shift ;;
        -j*) jobs="${1#-j}" ;;
        --root) root="$2"; shift ;;
        --root=*) root="${1#--root=}" ;;
        --build-only) build_only=true ;;
        -h|--help) sed -n '2,38p' "$0"; exit 0 ;;
        -*) echo "fuzz.sh: unknown argument: $1" >&2; exit 2 ;;
        *) targets+=("$1") ;;
    esac
    shift
done
[ "$jobs" -ge 1 ] 2>/dev/null || { echo "fuzz.sh: -j needs a number" >&2; exit 2; }
[ "$jobs" -le "$half" ] || jobs=$half
[ "$seconds" -ge 1 ] 2>/dev/null || { echo "fuzz.sh: -t needs a number of seconds" >&2; exit 2; }

# meson is pinned in mise.toml: run under it (the compiler is set below).
if [ -z "${BIGSCREEN_FUZZ_UNDER_MISE:-}" ]; then
    mise="$(command -v mise || echo "$HOME/.local/bin/mise")"
    BIGSCREEN_FUZZ_UNDER_MISE=1 exec "$mise" exec -C "$repo_root" -- "$0" "${args[@]}"
fi

cc="${BIGSCREEN_FUZZ_CC:-/usr/bin/clang}"
if ! printf 'int LLVMFuzzerTestOneInput(const char *d, long n) { return 0; }\n' |
        "$cc" -x c -fsanitize=fuzzer,address,undefined -o /dev/null - 2>/dev/null; then
    echo "fuzz.sh: $cc can't link -fsanitize=fuzzer (needs clang with compiler-rt's libFuzzer)" >&2
    exit 2
fi

if [ -z "$root" ]; then
    root="${XDG_CACHE_HOME:-$HOME/.cache}/bigscreen-fuzz/$(printf '%s' "$repo_root" | tr -c 'A-Za-z0-9._-' '_')"
fi
mkdir -p "$root"
root="$(cd "$root" && pwd)"
case "$root/" in
    "$repo_root"/build*/*) echo "fuzz.sh: --root must not be the repo's build folders" >&2; exit 2 ;;
esac
build="$root/build"

all=()
for f in "$repo_root"/tests/fuzz/fuzz_*.c; do
    n="$(basename "$f" .c)"
    all+=("${n#fuzz_}")
done
[ ${#targets[@]} -gt 0 ] || targets=("${all[@]}")
for t in "${targets[@]}"; do
    [ -f "$repo_root/tests/fuzz/fuzz_$t.c" ] || { echo "fuzz.sh: no target $t (have: ${all[*]})" >&2; exit 2; }
done

echo "== build in $build"
if [ ! -f "$build/build.ninja" ]; then
    CC="$cc" meson setup "$build" "$repo_root" -Dfuzz=true -Db_sanitize=address,undefined -Db_lundef=false \
        -Dbuildtype=debugoptimized \
        "-Dc_args=-fsanitize=fuzzer-no-link -fno-sanitize-recover=all -fsanitize-ignorelist=$repo_root/tests/fuzz/ignorelist.txt" \
        >"$root/setup.log" 2>&1 ||
        { cat "$root/setup.log"; exit 1; }
fi
names=()
for t in "${targets[@]}"; do names+=("fuzz_$t"); done
meson compile -C "$build" -j "$jobs" "${names[@]}"
$build_only && exit 0

export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"
# The pack target's files (and anything else a target writes) stay here.
export TMPDIR="$root/tmp"
mkdir -p "$TMPDIR"

# run <target>: one libFuzzer process for $seconds, its log in logs/.
run() {
    local t=$1
    local corpus="$root/corpus/$t" art="$root/artifacts/$t" log="$root/logs/$t.log"
    mkdir -p "$corpus" "$art" "$root/logs"
    local extra=()
    [ -f "$repo_root/tests/fuzz/dict/$t.dict" ] && extra+=("-dict=$repo_root/tests/fuzz/dict/$t.dict")
    local seeds=()
    [ -d "$repo_root/tests/fuzz/corpus/$t" ] && seeds+=("$repo_root/tests/fuzz/corpus/$t")
    "$build/tests/fuzz/fuzz_$t" -max_total_time="$seconds" -timeout=10 -rss_limit_mb=2048 -max_len=65536 \
        -print_final_stats=1 -artifact_prefix="$art/" "${extra[@]}" "$corpus" "${seeds[@]}" >"$log" 2>&1
}

echo "== fuzzing ${targets[*]} for ${seconds}s each, $jobs at a time (logs: $root/logs)"
names=()
status=0
for t in "${targets[@]}"; do
    while [ "$(jobs -rp | wc -l)" -ge "$jobs" ]; do
        wait -n || true
    done
    run "$t" &
done
wait || true

# Summary: libFuzzer's closing stats and the artifacts left behind.
for t in "${targets[@]}"; do
    log="$root/logs/$t.log"
    found=$(find "$root/artifacts/$t" -type f | wc -l)
    line=$(awk '
        /^stat::number_of_executed_units:/ {runs=$2}
        /^stat::average_exec_per_sec:/ {eps=$2}
        /^#[0-9]+.*cov: / {for (i=1;i<=NF;i++){if($i=="cov:")cov=$(i+1); if($i=="ft:")ft=$(i+1)}}
        END {printf "%s runs, %s exec/s, cov %s, ft %s", runs, eps, cov, ft}' "$log")
    if [ "$found" -gt 0 ] || ! grep -q '^stat::number_of_executed_units' "$log"; then
        printf '%-16s FAIL  %ss  %s  %d artifact(s) in %s  (log: %s)\n' "$t" "$seconds" "$line" "$found" \
            "$root/artifacts/$t" "$log"
        status=1
    else
        printf '%-16s ok    %ss  %s\n' "$t" "$seconds" "$line"
    fi
done
exit $status
