#!/usr/bin/env bash
# Builds the Windows zips of the current working tree (ticket 10).
#
#   packaging/windows/build-zip.sh   # -> packaging/windows/out/
#
# Writes, for packaging/flatpak/serve.sh to serve under /windows/ on :8787:
#   bigscreen-windows-x86_64.zip        the product: one flat bigscreen/ folder
#   bigscreen-windows-x86_64-tests.zip  the tests, product and run-tests.ps1,
#                                       flat, plus crash.exe (test zip only)
#   BUILD.txt, SHA256SUMS
#   pdb/<commit>/bigscreen.pdb          the exe's symbols, kept per commit
#
# Steps: meson setup (both machine files, --buildtype=debugoptimized) and
# compile in $BIGSCREEN_WINDOWS_BUILD (default build-win), which must be an
# optimised build (-O0 and -Og are refused), meson test under Wine, meson
# install into a staging folder, copy in SDL3.dll and libmpv-2.dll, strip,
# collect the third-party licences (licenses/, THIRD-PARTY.txt), check every
# PE's imports with objdump, zip. Runs itself under `mise exec` (llvm-mingw).
# Needs the dependency prefix from packaging/windows/build-deps.sh, wine, 7z
# and python3. $BIGSCREEN_WINDOWS_OUT overrides the output folder.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$here/../.." && pwd)"

for arg in "$@"; do
    case "$arg" in
        -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
        *) echo "build-zip.sh: unknown argument: $arg" >&2; exit 2 ;;
    esac
done

# The toolchain is pinned in mise.toml: run under it if it isn't on PATH yet.
if ! command -v x86_64-w64-mingw32-clang >/dev/null; then
    if [ -n "${BIGSCREEN_ZIP_UNDER_MISE:-}" ]; then
        echo "build-zip.sh: llvm-mingw isn't on PATH even under mise; run 'mise install'" >&2
        exit 1
    fi
    mise="$(command -v mise || echo "$HOME/.local/bin/mise")"
    BIGSCREEN_ZIP_UNDER_MISE=1 exec "$mise" exec -C "$repo_root" -- "$0" "$@"
fi

build="${BIGSCREEN_WINDOWS_BUILD:-$repo_root/build-win}"
out="${BIGSCREEN_WINDOWS_OUT:-$here/out}"
win_root="${BIGSCREEN_WIN_ROOT:-$HOME/.cache/bigscreen-win}"
prefix="$win_root/x86_64"
zip_name=bigscreen-windows-x86_64.zip
tests_zip_name=bigscreen-windows-x86_64-tests.zip

if [ ! -f "$prefix/prefix.ini" ]; then
    echo "build-zip.sh: no $prefix/prefix.ini; run 'mise exec -- packaging/windows/build-deps.sh' first" >&2
    exit 1
fi
start=$(date +%s)

# 1. Configure (first time) and compile. The zip is debugoptimized: -O2
# with -g, so the PDB has lines and types, and assert() left on as in the
# builds the tests run on (release is -O3 with no -g and sets NDEBUG). The
# project's default build type is debug (-O0), about twice as slow on the
# CPU (BT-1).
if [ ! -f "$build/build.ninja" ]; then
    meson setup "$build" "$repo_root" \
        --buildtype=debugoptimized \
        --cross-file "$repo_root/meson/cross/windows-x86_64.ini" \
        --cross-file "$prefix/prefix.ini"
fi
# Never ship an unoptimised build, also not from a folder someone made by
# hand and named in $BIGSCREEN_WINDOWS_BUILD.
read -r buildtype optimization < <(meson introspect --buildoptions "$build" | python3 -I -c '
import json, sys
o = {x["name"]: x["value"] for x in json.load(sys.stdin) if x.get("subproject") is None}
print(o["buildtype"], o["optimization"])')
case "$optimization" in
    0|g)
        echo "build-zip.sh: $build is buildtype $buildtype, optimization $optimization (unoptimised);" \
             "the zip must be optimised: meson configure --buildtype=debugoptimized $build" >&2
        exit 1 ;;
esac
echo "build: $build, buildtype $buildtype, optimization $optimization"
meson compile -C "$build"

# 2. The whole suite under Wine, with few processes and timeouts tripled:
# Wine on a loaded box otherwise times tests out at random.
meson test -C "$build" --print-errorlogs --num-processes "${BIGSCREEN_ZIP_TEST_PROCESSES:-4}" -t 3

# 3. Install into a staging folder; only bigscreen's own files.
stage="$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-zip.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
meson install -C "$build" --no-rebuild --skip-subprojects --destdir "$stage/install" >/dev/null
installed_exe="$(find "$stage/install" -name bigscreen.exe -print -quit)"
if [ -z "$installed_exe" ]; then
    echo "build-zip.sh: meson install put no bigscreen.exe in $stage/install" >&2
    exit 1
fi
bindir="$(dirname "$installed_exe")"

# The product folder: both exes, both DLLs, fonts/, README.txt, BUILD.txt.
product="$stage/zip/bigscreen"
mkdir -p "$product"
cp "$bindir/bigscreen.exe" "$bindir/bigscreen.com" "$prefix/bin/SDL3.dll" "$prefix/bin/libmpv-2.dll" "$product/"
cp -r "$bindir/fonts" "$product/"
# Our binaries lose their symbols (they are in the PDB); the DLLs ship as built.
llvm-strip --strip-all "$product/bigscreen.exe" "$product/bigscreen.com"
cp "$here/README.txt" "$product/"

# The commit, as the exe logs it and prints it with --version (the same script).
rev="$("$repo_root/meson/build-commit.sh" "$repo_root")"
pc() { PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" pkg-config "$@"; }
version="$(meson introspect --projectinfo "$build" | python3 -c 'import json,sys; print(json.load(sys.stdin)["version"])')"
mpv_build="$(sed -n 's/^Description: .*(\(.*\))$/\1/p' "$prefix/lib/pkgconfig/mpv.pc")"
compiler="$(meson introspect --compilers "$build" | python3 -I -c '
import json, sys
c = json.load(sys.stdin)["host"]["c"]
print(c["full_version"].splitlines()[0])')"
{
    echo "app:       bigscreen $version, Windows x86-64"
    echo "commit:    $rev"
    echo "buildtype: $buildtype (optimization $optimization)"
    echo "compiler:  $compiler"
    echo "built:     $(date -u +%Y-%m-%dT%H:%M:%SZ) on $(hostname)"
    echo "SDL:       $(pc --modversion sdl3)"
    echo "libmpv:    client API $(pc --modversion mpv), ${mpv_build:-unknown build}"
} > "$stage/BUILD.txt"
cp "$stage/BUILD.txt" "$product/"

# The third-party notices (BT-8): every library in the zip, statically
# linked or beside the exe, with its licence text under licenses/<name>/
# and its version in THIRD-PARTY.txt. A subproject that yields no licence
# file stops the build, so a new wrap is looked at on purpose.
python3 -I "$here/third-party.py" \
    --repo "$repo_root" --build "$build" --prefix "$prefix" --win-root "$win_root" \
    --toolchain "$(dirname "$(dirname "$(command -v x86_64-w64-mingw32-clang)")")" \
    --sdl "$(pc --modversion sdl3)" --epoxy "$(pc --modversion epoxy)" \
    --mpv "${mpv_build:-unknown build}" \
    --out "$product"

# No configure_file placeholder ("@VERSION4@") left in the text we ship,
# nor in the exe's embedded manifest: real Windows refuses to start an exe
# whose manifest version isn't four numbers (error 14001), and Wine doesn't.
for f in "$product/BUILD.txt" "$product/README.txt"; do
    if grep -qE '@[A-Za-z0-9_]+@' "$f"; then
        echo "build-zip.sh: $(basename "$f") holds an unfilled @...@ placeholder" >&2
        exit 1
    fi
done
# The exe says the same commit as BUILD.txt (its first log line and
# --version): a tree changed after the compile would make them differ.
if ! LC_ALL=C grep -aqF "(commit $rev, built " "$product/bigscreen.exe"; then
    echo "build-zip.sh: bigscreen.exe wasn't built from commit $rev; run it again" >&2
    exit 1
fi
manifest="$(LC_ALL=C grep -aoE '<assemblyIdentity[^>]*>' "$product/bigscreen.exe" | head -n 1)"
if ! printf '%s' "$manifest" | grep -qE 'version="[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}"'; then
    echo "build-zip.sh: bigscreen.exe's manifest has no four-part version: ${manifest:-none found}" >&2
    exit 1
fi

# Nothing but the agreed layout goes in the zip (an install rule that adds
# a file shows up here first).
expected="BUILD.txt README.txt SDL3.dll THIRD-PARTY.txt bigscreen.com bigscreen.exe fonts libmpv-2.dll licenses"
got="$(cd "$product" && LC_ALL=C ls | tr '\n' ' ' | sed 's/ $//')"
if [ "$got" != "$expected" ]; then
    echo "build-zip.sh: the product folder holds [$got], expected [$expected]" >&2
    exit 1
fi

# 4. The test folder, flat: the product's files, every bigscreen test exe,
# crash.exe, the whole tests/fixtures tree as fixtures/ (less the e2e
# suite's Python, which the PC doesn't run), run-tests.ps1 and tests.json
# (Meson's test list with paths made relative to the folder). A test finds
# a fixture through a path in its environment, which tests.json rewrites
# to the folder's copy; step 4b stops the build if a test has a build-box
# path compiled in instead (ticket 31: test_bench_report had).
tests="$stage/tests"
mkdir -p "$tests"
cp -r "$product/." "$tests/"
rm "$tests/README.txt"
cp "$build/tests/crash.exe" "$here/run-tests.ps1" "$tests/"
(cd "$repo_root/tests" && find fixtures -name __pycache__ -prune -o -type f ! -name '*.py' -print0 |
    cpio -0pdm --quiet "$tests")
meson introspect --tests "$build" > "$stage/tests-introspect.json"
python3 -I - "$stage/tests-introspect.json" "$build" "$repo_root" "$tests" <<'PY'
import json, os, shutil, sys

introspect, build, repo, dest = sys.argv[1:]
build = os.path.realpath(build)
repo = os.path.realpath(repo)

def local(path):
    """A path as Meson wrote it (Wine's Z: prefix for Windows-side ones)."""
    if path[:2] in ("Z:", "z:"):
        path = path[2:]
    return os.path.realpath(path)

def place(path, what):
    """Copies a built file or a source fixture into the test folder and
    returns the {root}-relative Windows path run-tests.ps1 uses."""
    p = local(path)
    if p == os.path.join(build, "src", "cli", "bigscreen.exe"):
        rel = "bigscreen.exe"  # already there, stripped
    elif p == os.path.join(build, "src", "cli", "bigscreen.com"):
        rel = "bigscreen.com"
    elif p.startswith(os.path.join(build, "tests") + os.sep) and p.endswith((".exe", ".com")):
        rel = os.path.basename(p)
        shutil.copy2(p, os.path.join(dest, rel))
    elif p.startswith(os.path.join(repo, "tests", "fixtures") + os.sep):
        rel = os.path.relpath(p, os.path.join(repo, "tests"))
        if not os.path.exists(os.path.join(dest, rel)):
            sys.exit("build-zip.sh: %s: %s isn't in the test folder's fixtures/" % (what, path))
    else:
        sys.exit("build-zip.sh: %s: don't know how to ship %s for the test zip" % (what, path))
    return "{root}\\" + rel.replace("/", "\\")

tests = []
for t in json.load(open(introspect)):
    if not any(s.startswith("bigscreen:") for s in t["suite"]):
        continue  # a subproject's own tests (zlib, utf8proc, libpng)
    if len(t["cmd"]) != 1 or t.get("workdir"):
        sys.exit("build-zip.sh: %s takes arguments or a workdir; run-tests.ps1 can't run it" % t["name"])
    env = {}
    for name, value in t["env"].items():
        if name == "WINEPATH":
            continue  # the DLLs sit beside the exes in the test zip
        if name == "BIGSCREEN_WINE_DESKTOP":
            continue  # meson/cross/wine-wrapper.sh's, for Wine's desktop (ticket 35): nothing on the PC
        env[name] = place(value, t["name"] + " " + name)
    tests.append({
        "name": t["name"],
        "suite": [s.split(":", 1)[1] for s in t["suite"] if s.startswith("bigscreen:")][0],
        "exe": place(t["cmd"][0], t["name"])[len("{root}\\"):],
        "timeout": t["timeout"] or 30,
        "env": env,
    })
with open(os.path.join(dest, "tests.json"), "w") as f:
    json.dump({"tests": tests}, f, indent=1)
print("test zip: %d tests" % len(tests))
PY
find "$tests" -maxdepth 1 -type f \( -iname '*.exe' -o -iname '*.com' \) -exec llvm-strip --strip-all {} +

# 4b. No test exe holds a path on this box (the source tree or the build
# folder, as Meson passes them, Z: or not): on the PC nothing is there, so
# a test reading one fails there and passes here. Paths reach the tests
# through their environment (tests.json). __FILE__ names are relative
# ("../tests/..."), so they don't count.
python3 -I - "$repo_root" "$build" "$tests" <<'PY'
import os, re, sys

repo, build, dest = sys.argv[1:]
roots = {os.path.realpath(repo), os.path.abspath(repo), os.path.realpath(build), os.path.abspath(build)}
found = re.compile(r"(?<![.\w/])(?:[A-Za-z]:)?(?:%s)(?:[/\\][^\x00]*)?" % "|".join(re.escape(r) for r in roots))
bad = 0
for name in sorted(os.listdir(dest)):
    if not name.lower().endswith((".exe", ".com")) or name in ("bigscreen.exe", "bigscreen.com"):
        continue
    data = open(os.path.join(dest, name), "rb").read()
    texts = [m.group().decode("ascii") for m in re.finditer(rb"[\x20-\x7e]{6,}", data)]
    texts += [m.group().decode("utf-16-le") for m in re.finditer(rb"(?:[\x20-\x7e]\x00){6,}", data)]
    for path in sorted({m.group() for t in texts for m in found.finditer(t)}):
        print("build-zip.sh: %s has a path on this box compiled in: %s (pass it in the test's env)" % (name, path),
              file=sys.stderr)
        bad = 1
if bad:
    sys.exit(1)
print("test zip: no test exe names a path on this box")
PY

# 5. Every PE in both folders imports only the two shipped DLLs and Windows
# system/UCRT DLLs; anything else new must be added here on purpose. (The
# source-built libmpv imports no vulkan-1.dll.)
system_dlls='^(api-ms-win-crt-.*|api-ms-win-core-.*|kernel32|user32|gdi32|advapi32|comctl32|shell32|ole32|oleaut32|shlwapi|shcore|secur32|crypt32|bcrypt|bcryptprimitives|ws2_32|iphlpapi|mpr|netapi32|normaliz|wldap32|ntdll|version|setupapi|winmm|imm32|avrt|dwmapi|uxtheme|opengl32|dwrite|d2d1|avicap32)\.dll$'
bad=0
while IFS= read -r -d '' pe; do
    while read -r dll; do
        dll="${dll,,}"
        case "$dll" in
            sdl3.dll|libmpv-2.dll) ;;
            *) if ! [[ "$dll" =~ $system_dlls ]]; then
                   echo "build-zip.sh: ${pe#"$stage"/} imports $dll, which is neither shipped nor a Windows DLL" >&2
                   bad=1
               fi ;;
        esac
    done < <(llvm-objdump -p "$pe" | sed -n 's/^ *DLL Name: //p')
done < <(find "$stage/zip" "$tests" -type f \( -iname '*.exe' -o -iname '*.com' -o -iname '*.dll' \) -print0)
if [ "$bad" != 0 ]; then exit 1; fi
echo "imports: every exe and DLL imports only SDL3.dll, libmpv-2.dll and Windows DLLs"

# 6. Zip, then swap into $out with the sums and this commit's PDB.
(cd "$stage/zip" && 7z a -tzip -bd -bso0 "$stage/$zip_name" bigscreen)
(cd "$tests" && 7z a -tzip -bd -bso0 "$stage/$tests_zip_name" .)
mkdir -p "$out/pdb/$rev"
cp "$build/src/cli/bigscreen.pdb" "$out/pdb/$rev/"
cp "$stage/$zip_name" "$stage/$tests_zip_name" "$stage/BUILD.txt" "$out/"
(cd "$out" && sha256sum "$zip_name" "$tests_zip_name" BUILD.txt > SHA256SUMS)

echo "Built $out ($rev) in $(( $(date +%s) - start ))s"
ls -l "$out/$zip_name" "$out/$tests_zip_name" "$out/pdb/$rev/bigscreen.pdb"
cat "$out/SHA256SUMS"
