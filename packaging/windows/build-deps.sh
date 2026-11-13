#!/usr/bin/env bash
# Build bigscreen's Windows dependency prefix on the dev box.
# From the repo root:  mise exec -- packaging/windows/build-deps.sh
# Produces $ROOT/x86_64/{bin,lib,include} and $ROOT/x86_64/prefix.ini.
# The WrapDB libraries are NOT built here: the Windows build pulls them as
# static subprojects (--wrap-mode=forcefallback). This prefix holds only
# what WrapDB lacks: SDL3 (CMake), libepoxy (Meson), libmpv (prebuilt).
set -euo pipefail
ROOT=${BIGSCREEN_WIN_ROOT:-$HOME/.cache/bigscreen-win}
HERE=$(cd "$(dirname "$0")" && pwd)
CROSS=$HERE/../../meson/cross/windows-x86_64.ini
PREFIX=$ROOT/x86_64
SRC=$ROOT/src MIRROR=$ROOT/mirror WORK=$ROOT/work
JOBS=${JOBS:-$(nproc)}

SDL_VER=3.4.20
SDL_SHA=f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f
SDL_URL=https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL3-$SDL_VER.tar.gz
EPOXY_VER=1.5.10
EPOXY_SHA=a7ced37f4102b745ac86d6a70a9da399cc139ff168ba6b8002b4d8d43c900c15
EPOXY_URL=https://github.com/anholt/libepoxy/archive/refs/tags/$EPOXY_VER.tar.gz
# shinchiro mpv-winbuild-cmake 20261109 (GPL, mpv v0.42.0-11-g8bc468896, client API 2.6).
# Upstream deletes releases after ~30 days: the mirror copy is the source of truth.
MPV_FILE=mpv-dev-x86_64-20261109-git-8bc468896e.7z
MPV_SHA=4e888424015f7146893d03c4d40e2aaf9474d8d47e761bcc6a97489008a7e425
MPV_URL=https://github.com/shinchiro/mpv-winbuild-cmake/releases/download/20261109/$MPV_FILE
MPV_API=2.6.0

# The file appears under its own name only once its sha256 matches: a
# download goes to $f.part, and an interrupted or wrong one (left from an
# earlier run, or failing the check now) is thrown away, not trusted later.
fetch() { # dir file url sha
  local f=$1/$2
  if [ ! -f "$f" ]; then
    rm -f "$f.part"
    curl -sSfL -o "$f.part" "$3"
    echo "$4  $f.part" | sha256sum -c --quiet - || { rm -f "$f.part"; return 1; }
    mv -f "$f.part" "$f"
  fi
  echo "$4  $f" | sha256sum -c --quiet -
}
command -v x86_64-w64-mingw32-clang >/dev/null || { echo "llvm-mingw not on PATH: run under 'mise exec'"; exit 1; }
mkdir -p "$SRC" "$MIRROR" "$WORK" "$PREFIX"
fetch "$SRC" SDL3-$SDL_VER.tar.gz "$SDL_URL" $SDL_SHA
fetch "$SRC" libepoxy-$EPOXY_VER.tar.gz "$EPOXY_URL" $EPOXY_SHA
fetch "$MIRROR" $MPV_FILE "$MPV_URL" $MPV_SHA

# SDL3: shared (SDL3.dll ships in the zip), UCRT via llvm-mingw.
rm -rf "$WORK/SDL3-$SDL_VER" "$WORK/sdl-build"
tar -C "$WORK" -xf "$SRC/SDL3-$SDL_VER.tar.gz"
cmake -S "$WORK/SDL3-$SDL_VER" -B "$WORK/sdl-build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$HERE/toolchain-windows-x86_64.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF
cmake --build "$WORK/sdl-build" -j "$JOBS"
cmake --install "$WORK/sdl-build"

# libepoxy: static (WGL dispatch; no EGL/GLX/X11 on Windows).
rm -rf "$WORK/libepoxy-$EPOXY_VER" "$WORK/epoxy-build"
tar -C "$WORK" -xf "$SRC/libepoxy-$EPOXY_VER.tar.gz"
meson setup "$WORK/epoxy-build" "$WORK/libepoxy-$EPOXY_VER" \
  --cross-file "$CROSS" --prefix "$PREFIX" --libdir lib \
  --buildtype release -Ddefault_library=static \
  -Dtests=false -Ddocs=false -Degl=no -Dglx=no -Dx11=false
meson install -C "$WORK/epoxy-build"
# epoxy finds GL via Meson's Windows system lookup (opengl32) yet still writes
# "Requires.private: gl", which no .pc satisfies; Libs already has -lopengl32.
sed -i '/^Requires.private: gl$/d' "$PREFIX/lib/pkgconfig/epoxy.pc"

# libmpv: prebuilt; install the DLL, import lib and headers, write mpv.pc.
rm -rf "$WORK/mpv" && mkdir -p "$WORK/mpv" "$PREFIX/bin" "$PREFIX/lib/pkgconfig" "$PREFIX/include"
7z x -y -o"$WORK/mpv" "$MIRROR/$MPV_FILE" >/dev/null
cp "$WORK/mpv/libmpv-2.dll" "$PREFIX/bin/"
cp "$WORK/mpv/libmpv.dll.a" "$PREFIX/lib/"
rm -rf "$PREFIX/include/mpv" && cp -r "$WORK/mpv/include/mpv" "$PREFIX/include/"
cat > "$PREFIX/lib/pkgconfig/mpv.pc" <<PC
prefix=$PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: mpv
Description: mpv media player client library (shinchiro $MPV_FILE)
Version: $MPV_API
Libs: -L\${libdir} -lmpv
Cflags: -I\${includedir}
PC

# The prefix half of the cross config, layered after windows-x86_64.ini.
cat > "$PREFIX/prefix.ini" <<INI
[constants]
win_prefix = '$PREFIX'
[properties]
pkg_config_libdir = [win_prefix / 'lib/pkgconfig']
[cmake]
CMAKE_PREFIX_PATH = '$PREFIX'
INI
echo "prefix ready: $PREFIX"
