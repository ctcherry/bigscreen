#!/usr/bin/env bash
# Builds the Windows libmpv (libmpv-2.dll, its import library, headers,
# mpv.pc and every component's licence text) from pinned sources, and
# caches the result (BT-6). From the repo root:
#
#   mise exec -- packaging/windows/build-libmpv.sh          # or: mise run libmpv
#
# Prints the built prefix's path as the only line on stdout (the log goes to
# stderr), so packaging/windows/build-deps.sh can ask for it:
#   $ROOT/libmpv/<key>/{bin/libmpv-2.dll, lib/libmpv.dll.a, include/mpv/,
#                       lib/pkgconfig/mpv.pc, share/licenses/libmpv/, MANIFEST.txt}
# --key prints only the cache key; --pins the pinned sources.
#
# The pins: libmpv-pins.py (mpv, FFmpeg, libass, libplacebo, uchardet and
# zimg from the Flatpak manifest, FreeType, HarfBuzz and zlib from
# subprojects/, the rest in that file). The cache key hashes the pins, the
# toolchain's version, this script (its option lists are below) and
# libmpv-pins.py, so a change to any of them builds a new prefix. A hit is
# one file test. A miss builds every library statically under
# $ROOT/work/libmpv-<key> and links them into one libmpv-2.dll, as the
# prebuilt does; the work tree is deleted after the install, and only the
# newest two keys are kept. Sources stay in $ROOT/src (git checkouts as
# <name>-<commit>), and are checked against their sha256 or commit on every
# use; a download goes to <file>.part and is renamed only once it checks.
#
# What is in it: what bigscreen uses on Windows (src/ui/player_mpv.c,
# src/cli/app_os_win32.c), no more. The client and OpenGL render API (WGL),
# d3d11va-copy hardware decoding, FFmpeg's decoders (dav1d for AV1),
# WASAPI, libass with HarfBuzz and DirectWrite, uchardet, iconv, zimg and
# lcms2. No player, scripting, disc or capture inputs, Vulkan, or FFmpeg
# encoders and muxers. GPL, as the Flatpak's (FFmpeg --enable-gpl
# --enable-version3, mpv's default -Dgpl=true).
#
# Needs: the llvm-mingw toolchain (mise), meson, cmake, ninja, make,
# autoreconf, a host C compiler (cc) for nasm, git, curl, python3.
# JOBS (default: half the cores, and never more) sets the parallel jobs.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
SELF=$HERE/$(basename "$0")
ROOT=${BIGSCREEN_WIN_ROOT:-$HOME/.cache/bigscreen-win}
CACHE=$ROOT/libmpv SRC=$ROOT/src
ncpu=$(nproc)
half=$(( ncpu > 1 ? ncpu / 2 : 1 ))
JOBS=${JOBS:-$half}
[ "$JOBS" -le "$half" ] || JOBS=$half

mode=build
case "${1:-}" in
    "") ;;
    --key) mode=key ;;
    --pins) mode=pins ;;
    -h|--help) sed -n '2,37p' "$SELF"; exit 0 ;;
    *) echo "build-libmpv.sh: unknown argument: $1" >&2; exit 2 ;;
esac

command -v x86_64-w64-mingw32-clang >/dev/null ||
    { echo "build-libmpv.sh: llvm-mingw not on PATH: run under 'mise exec'" >&2; exit 1; }

PINS=$(python3 -I "$HERE/libmpv-pins.py" "$REPO")
if [ "$mode" = pins ]; then printf '%s\n' "$PINS"; exit 0; fi
tc_dir=$(cd "$(dirname "$(command -v x86_64-w64-mingw32-clang)")/.." && pwd -P)
TOOLCHAIN="llvm-mingw $(basename "$tc_dir"): $(x86_64-w64-mingw32-clang --version | head -n 1)"
INPUTS="pins:
$PINS
toolchain: $TOOLCHAIN
build-libmpv.sh: $(sha256sum < "$SELF" | cut -d' ' -f1)
libmpv-pins.py: $(sha256sum < "$HERE/libmpv-pins.py" | cut -d' ' -f1)"
KEY=$(printf '%s\n' "$INPUTS" | sha256sum | cut -c1-16)
if [ "$mode" = key ]; then echo "$KEY"; exit 0; fi
OUT=$CACHE/$KEY
if [ -f "$OUT/MANIFEST.txt" ]; then echo "$OUT"; exit 0; fi

# A miss. stdout carries only the result; everything else goes to stderr.
exec 3>&1 1>&2
mkdir -p "$CACHE" "$SRC"
exec 9>"$CACHE/.lock"
flock 9
if [ -f "$OUT/MANIFEST.txt" ]; then echo "$OUT" >&3; exit 0; fi  # built while we waited
start=$(date +%s)
echo "libmpv: cache miss for key $KEY; building from source with $JOBS jobs"
# A miss that failed part way resumes after the last library it built (the
# work tree is the key's; BIGSCREEN_LIBMPV_WORK names another, to work on
# this script without starting over at each edit).
WORK=${BIGSCREEN_LIBMPV_WORK:-$ROOT/work/libmpv-$KEY}
DEPS=$WORK/deps TOOLS=$WORK/tools LIC=$WORK/licenses
rm -rf "$OUT.part"
mkdir -p "$WORK/src" "$WORK/build" "$DEPS" "$TOOLS" "$LIC"
peak=0
note_disk() { local kb; kb=$(du -sk "$WORK" | cut -f1); [ "$kb" -le "$peak" ] || peak=$kb; }

pin() { # name -> version kind url hash dir (into the PIN_* variables)
    local line
    line=$(printf '%s\n' "$PINS" | awk -F'\t' -v n="$1" '$1 == n') ||:
    [ -n "$line" ] || { echo "build-libmpv.sh: no pin for $1" >&2; exit 1; }
    IFS=$'\t' read -r _ PIN_VER PIN_KIND PIN_URL PIN_HASH PIN_DIR <<<"$line"
}

# Unpacks (archive) or copies (git checkout) the pinned source of $1 into
# $WORK/src/<dir>, after checking it, and sets S to that folder.
source_of() {
    pin "$1"
    S=$WORK/src/$PIN_DIR
    rm -rf "$S" && mkdir -p "$S"
    if [ "$PIN_KIND" = archive ]; then
        local base=${PIN_URL##*/}
        case "$base" in *.tar.*|*.tgz) ;; *) base=$PIN_DIR.tar ;; esac
        local f=$SRC/$base
        if [ ! -f "$f" ]; then
            rm -f "$f.part"
            echo "fetch $PIN_URL"
            curl -sSfL -o "$f.part" "$PIN_URL"
            echo "$PIN_HASH  $f.part" | sha256sum -c --quiet - || { rm -f "$f.part"; exit 1; }
            mv -f "$f.part" "$f"
        fi
        echo "$PIN_HASH  $f" | sha256sum -c --quiet -
        tar -xf "$f" -C "$S" --strip-components=1
    else
        local g=$SRC/$1-$PIN_HASH
        if [ ! -d "$g" ]; then
            rm -rf "$g.part"
            echo "clone $PIN_URL $PIN_VER"
            git -c advice.detachedHead=false clone -q --depth 1 --branch "$PIN_VER" \
                --recurse-submodules --shallow-submodules "$PIN_URL" "$g.part"
            [ "$(git -C "$g.part" rev-parse HEAD)" = "$PIN_HASH" ] ||
                { echo "build-libmpv.sh: $1 tag $PIN_VER is not commit $PIN_HASH" >&2; rm -rf "$g.part"; exit 1; }
            mv "$g.part" "$g"
        fi
        # The checkout is the pinned commit, unchanged, submodules included.
        if [ "$(git -C "$g" rev-parse HEAD)" != "$PIN_HASH" ] ||
           [ -n "$(git -C "$g" status --porcelain --ignore-submodules=none)" ] ||
           git -C "$g" submodule status --recursive | grep -q '^[^ ]'; then
            echo "build-libmpv.sh: $g is not a clean checkout of $PIN_HASH; delete it to fetch again" >&2
            exit 1
        fi
        cp -a "$g/." "$S/"
        find "$S" -name .git -prune -exec rm -rf {} +
    fi
}

# Copies $1's licence files (the top-level ones by name, plus the paths
# given after the name, saved as path_with_underscores) to $LIC/$1/, and
# its version to $LIC/$1.tsv.
licence() {
    local name=$1; shift
    mkdir -p "$LIC/$name"
    find "$S" -maxdepth 1 -type f | grep -iE '/(licen[cs]e|copying|copyright|notice)([._-][^/]*)?$' |
        while read -r f; do cp "$f" "$LIC/$name/"; done
    for f in "$@"; do cp "$S/$f" "$LIC/$name/${f//\//_}"; done
    if [ -z "$(ls -A "$LIC/$name")" ]; then
        echo "build-libmpv.sh: no licence file found for $name in $S" >&2
        exit 1
    fi
    printf '%s\t%s\n' "$name" "$PIN_VER" > "$LIC/$name.tsv"
}

cat > "$WORK/cross.ini" <<INI
[binaries]
c = 'x86_64-w64-mingw32-clang'
cpp = 'x86_64-w64-mingw32-clang++'
ar = 'llvm-ar'
ranlib = 'llvm-ranlib'
strip = 'llvm-strip'
windres = 'x86_64-w64-mingw32-windres'
nasm = '$TOOLS/bin/nasm'
pkg-config = 'pkg-config'
cmake = 'cmake'

[properties]
pkg_config_libdir = ['$DEPS/lib/pkgconfig']

[built-in options]
default_library = 'static'
prefer_static = true
wrap_mode = 'nofallback'
c_args = ['-I$DEPS/include']
cpp_args = ['-I$DEPS/include']
c_link_args = ['-L$DEPS/lib']
cpp_link_args = ['-L$DEPS/lib']

[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
INI
export PKG_CONFIG_LIBDIR=$DEPS/lib/pkgconfig PKG_CONFIG_PATH=
export PATH=$TOOLS/bin:$PATH
host=x86_64-w64-mingw32
autotools_env=(CC=$host-clang CXX=$host-clang++ AR=llvm-ar RANLIB=llvm-ranlib NM=llvm-nm STRIP=llvm-strip
               "CPPFLAGS=-I$DEPS/include" "LDFLAGS=-L$DEPS/lib")

meson_build() { # name meson-options...
    local name=$1; shift
    rm -rf "$WORK/build/$name"
    meson setup "$WORK/build/$name" "$S" --cross-file "$WORK/cross.ini" --prefix "$DEPS" --libdir lib \
        --buildtype release "$@"
    meson compile -C "$WORK/build/$name" -j "$JOBS"
    meson install -C "$WORK/build/$name" --quiet
}
cmake_build() { # name cmake-options...
    local name=$1; shift
    rm -rf "$WORK/build/$name"
    cmake -S "$S" -B "$WORK/build/$name" -G Ninja -Wno-dev \
        -DCMAKE_TOOLCHAIN_FILE="$HERE/toolchain-windows-x86_64.cmake" \
        -DCMAKE_FIND_ROOT_PATH="$DEPS" -DCMAKE_PREFIX_PATH="$DEPS" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" -DBUILD_SHARED_LIBS=OFF "$@"
    cmake --build "$WORK/build/$name" -j "$JOBS"
    cmake --install "$WORK/build/$name" >/dev/null
}
autotools_build() { # configure-options... (in $S)
    (cd "$S" && env "${autotools_env[@]}" ./configure -q --host=$host --prefix="$DEPS" \
        --enable-static --disable-shared "$@" &&
     make -s -j "$JOBS" && make -s install) >/dev/null
}

# One function per library, in build order; each one's source, build and
# licence. nasm: the x86 assembler for FFmpeg's, dav1d's and libass's SIMD
# code, a tool for the dev box (not in the DLL), so no system package.
b_nasm() {
    source_of nasm
    (cd "$S" && CC=cc ./configure -q --prefix="$TOOLS" && make -s -j "$JOBS" nasm) >/dev/null
    mkdir -p "$TOOLS/bin" && cp "$S/nasm" "$TOOLS/bin/"
}
b_zlib() {
    source_of zlib; licence zlib
    (cd "$S" && env "${autotools_env[@]}" CHOST=$host ./configure --static --prefix="$DEPS" &&
     make -s -j "$JOBS" libz.a && make -s install) >/dev/null
}
b_libiconv() {
    source_of libiconv; licence libiconv
    autotools_build --disable-nls
}
b_freetype() {
    source_of freetype; licence freetype docs/FTL.TXT
    meson_build freetype -Dbrotli=disabled -Dbzip2=disabled -Dharfbuzz=disabled -Dpng=disabled \
        -Dzlib=system -Dtests=disabled
}
b_fribidi() {
    source_of fribidi; licence fribidi
    meson_build fribidi -Ddocs=false -Dbin=false -Dtests=false
}
b_harfbuzz() {
    source_of harfbuzz; licence harfbuzz
    meson_build harfbuzz --auto-features=disabled -Dfreetype=enabled -Dtests=disabled -Ddocs=disabled \
        -Dutilities=disabled
}
b_libass() {
    source_of libass; licence libass
    meson_build libass --auto-features=disabled -Ddirectwrite=enabled -Dasm=enabled -Dtest=disabled
}
b_uchardet() {
    source_of uchardet; licence uchardet
    cmake_build uchardet -DBUILD_BINARY=OFF -DBUILD_STATIC=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5
}
b_zimg() {
    source_of zimg; licence zimg
    (cd "$S" && ./autogen.sh) >/dev/null 2>&1
    # zimg.cpp uses std::exception_ptr without <exception>, which this
    # libc++ no longer pulls in through the headers it does include.
    autotools_build --disable-testapp --disable-example --disable-unit-test "CXXFLAGS=-O2 -include exception"
}
b_lcms2() {
    source_of lcms2; licence lcms2
    meson_build lcms2 -Dutils=false -Djpeg=disabled -Dtiff=disabled -Dtests=disabled
}
b_dav1d() {
    source_of dav1d; licence dav1d
    meson_build dav1d -Denable_tools=false -Denable_tests=false -Denable_asm=true
}
# FFmpeg: decoders, demuxers, parsers and filters as configured by default,
# d3d11va (and dxva2) hardware decoding, dav1d, zlib and iconv; nothing found
# by autodetection, so nothing from the host creeps in. No TLS (Schannel):
# bigscreen plays files, and FFmpeg's Schannel code imports ncrypt.dll.
b_ffmpeg() {
    source_of ffmpeg; licence ffmpeg
    rm -rf "$WORK/build/ffmpeg" && mkdir -p "$WORK/build/ffmpeg"
    (cd "$WORK/build/ffmpeg" && "$S/configure" --prefix="$DEPS" \
        --enable-cross-compile --target-os=mingw32 --arch=x86_64 --cross-prefix=$host- \
        --cc=$host-clang --cxx=$host-clang++ --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm \
        --strip=llvm-strip --pkg-config=pkg-config --pkg-config-flags=--static --x86asmexe=nasm \
        --extra-cflags="-I$DEPS/include" --extra-ldflags="-L$DEPS/lib" \
        --enable-static --disable-shared --disable-programs --disable-doc --disable-debug \
        "${ffmpeg_licence[@]}" --disable-autodetect \
        --enable-w32threads --enable-d3d11va --enable-dxva2 \
        --enable-zlib --enable-iconv --enable-libdav1d \
        --disable-avdevice --disable-encoders --disable-muxers \
     && make -s -j "$JOBS" && make -s install) >/dev/null
}
ffmpeg_licence=(--enable-gpl --enable-version3)
b_libplacebo() {
    source_of libplacebo; licence libplacebo 3rdparty/fast_float/LICENSE-MIT 3rdparty/glad/LICENSE
    meson_build libplacebo -Dvulkan=disabled -Dopengl=enabled -Dd3d11=disabled -Dglslang=disabled \
        -Dshaderc=disabled -Dlcms=enabled -Ddovi=enabled -Dlibdovi=disabled -Dunwind=disabled \
        -Dxxhash=disabled -Ddemos=false -Dtests=false -Dbench=false -Dfuzz=false
}
# mpv: libmpv only, the one shared library, with everything above linked in
# statically, as are the C++ runtime (HarfBuzz, uchardet, zimg and
# libplacebo are C++) and winpthreads: it imports only Windows DLLs.
b_mpv() {
    source_of mpv; licence mpv
    # mpv 0.42.0 builds vf_d3d11vpp.c (with d3d11va) but the d3d11 helpers
    # it calls only with the d3d11 output, ANGLE or Vulkan, all off here, so
    # it fails to link: build the helpers (and their header check) for
    # d3d11va too. One edit to meson.build, checked.
    local hook="                     'video/filter/vf_d3d11vpp.c')"
    [ "$(grep -cxF "$hook" "$S/meson.build")" = 1 ] ||
        { echo "build-libmpv.sh: mpv's meson.build changed; look at the d3d11 helpers edit" >&2; exit 1; }
    sed -i "\\|^$hook\$|a\\
    if not (features['d3d11'] or features['egl-angle-win32'] or (features['vulkan'] and win32))\\
        sources += files('video/out/gpu/d3d11_helpers.c')\\
        features += {'dxgi-debug-d3d11': cc.has_header_symbol('d3d11sdklayers.h', 'DXGI_DEBUG_D3D11')}\\
    endif" "$S/meson.build"
    # GNU libiconv has no .pc, and Meson's iconv lookup tries only "builtin"
    # (plain link) and a library search that ignores -L: so -liconv goes on
    # every link (lld takes archive members whatever their order).
    local mpv_link="-L$DEPS/lib -liconv -static-libgcc -Wl,-Bstatic -lc++ -lunwind -lwinpthread -Wl,-Bdynamic"
    meson_build mpv --auto-features=disabled -Ddefault_library=shared -Dlibmpv=true -Dcplayer=false \
        -Dtests=false -Dfuzzers=false -Dbuild-date=false -Dwerror=false \
        -Dwin32-threads=enabled -Dvector=enabled \
        -Dgl=enabled -Dplain-gl=enabled -Dd3d-hwaccel=enabled -Dwasapi=enabled \
        -Duchardet=enabled -Diconv=enabled -Dzimg=enabled -Dlcms2=enabled -Dzlib=enabled \
        -Dc_link_args="$mpv_link" -Dcpp_link_args="$mpv_link"
}
for step in nasm zlib libiconv freetype fribidi harfbuzz libass uchardet zimg lcms2 dav1d ffmpeg libplacebo mpv; do
    [ ! -f "$WORK/build/$step.done" ] || continue
    echo "libmpv: $step ($(( $(date +%s) - start ))s)"
    "b_$step"
    note_disk
    touch "$WORK/build/$step.done"
done

dll=$DEPS/bin/libmpv-2.dll
imports=$(llvm-objdump -p "$dll" | sed -n 's/^ *DLL Name: //p' | tr 'A-Z' 'a-z' | sort -u | tr '\n' ' ')
case " $imports" in
    *" libc++"*|*" libunwind"*|*" libwinpthread"*|*" libgcc"*|*" vulkan-1"*)
        echo "build-libmpv.sh: libmpv-2.dll imports a runtime DLL: $imports" >&2; exit 1 ;;
esac

# The prefix, in the layout build-deps.sh installs from.
mkdir -p "$OUT.part/bin" "$OUT.part/lib/pkgconfig" "$OUT.part/include" "$OUT.part/share/licenses"
cp "$dll" "$OUT.part/bin/"
cp "$DEPS/lib/libmpv.dll.a" "$OUT.part/lib/"
cp -r "$DEPS/include/mpv" "$OUT.part/include/"
cp -r "$LIC" "$OUT.part/share/licenses/libmpv"
api=$(sed -n 's/^#define MPV_CLIENT_API_VERSION MPV_MAKE_VERSION(\([0-9]*\), *\([0-9]*\)).*/\1.\2.0/p' \
      "$OUT.part/include/mpv/client.h")
pin mpv; mpv_ver=$PIN_VER; pin ffmpeg; ffmpeg_ver=$PIN_VER
cat > "$OUT.part/lib/pkgconfig/mpv.pc" <<PC
prefix=$OUT
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: mpv
Description: mpv media player client library (built from source: mpv $mpv_ver, FFmpeg $ffmpeg_ver, key $KEY)
Version: $api
Libs: -L\${libdir} -lmpv
Cflags: -I\${includedir}
PC
note_disk
elapsed=$(( $(date +%s) - start ))
{
    echo "key: $KEY"
    echo "mpv: $mpv_ver"
    echo "ffmpeg: $ffmpeg_ver"
    echo "client-api: $api"
    echo "libmpv-2.dll sha256: $(sha256sum < "$OUT.part/bin/libmpv-2.dll" | cut -d' ' -f1)"
    echo "libmpv-2.dll imports: $imports"
    echo "built: $(date -u +%Y-%m-%dT%H:%M:%SZ) in ${elapsed}s with $JOBS jobs; work tree peak $(( peak / 1024 )) MiB"
    printf '%s\n' "$INPUTS"
} > "$OUT.part/MANIFEST.txt"
mv "$OUT.part" "$OUT"
rm -rf "$WORK"

# Keep the newest two keys.
ls -1dt "$CACHE"/*/ 2>/dev/null | tail -n +3 | while read -r old; do
    [ -f "$old/MANIFEST.txt" ] && rm -rf "$old"
done
echo "libmpv: built $OUT in ${elapsed}s, work tree peak $(( peak / 1024 )) MiB"
echo "$OUT" >&3
