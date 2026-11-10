#!/bin/sh
# Regenerate every icon file from the four SVGs in assets/ (the sources):
#   assets/icon.svg           master, drawn for 48 px and up
#   assets/icon-24.svg        24 px grid
#   assets/icon-small.svg     16 px grid, used at 16 and 32 px
#   assets/icon-symbolic.svg  one colour (currentColor), for in-UI use
# Outputs:
#   packaging/icons/hicolor/<N>x<N>/apps/<app id>.png   (16 24 32 48 64 128 256 512)
#   packaging/icons/hicolor/scalable/apps/<app id>.svg  (the master)
#   packaging/icons/hicolor/symbolic/apps/<app id>-symbolic.svg
#   assets/icon.ico   (16 24 32 48 64 256; Windows exe, src/cli/bigscreen.rc)
# Tools: rsvg-convert (rasteriser) and python3 (packs the .ico). Run it after editing an SVG and commit the result.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
id=io.github.ctcherry.bigscreen
assets=$root/assets
out=$here/hicolor

command -v rsvg-convert >/dev/null || { echo "update-icons: rsvg-convert not found" >&2; exit 1; }
command -v python3 >/dev/null || { echo "update-icons: python3 not found" >&2; exit 1; }

# Which SVG draws which size.
src_for() {
    case $1 in
        16|32) echo "$assets/icon-small.svg" ;;
        24) echo "$assets/icon-24.svg" ;;
        *) echo "$assets/icon.svg" ;;
    esac
}

rm -rf "$out"
for n in 16 24 32 48 64 128 256 512; do
    mkdir -p "$out/${n}x${n}/apps"
    rsvg-convert -w "$n" -h "$n" "$(src_for $n)" -o "$out/${n}x${n}/apps/$id.png"
done
mkdir -p "$out/scalable/apps" "$out/symbolic/apps"
cp "$assets/icon.svg" "$out/scalable/apps/$id.svg"
cp "$assets/icon-symbolic.svg" "$out/symbolic/apps/$id-symbolic.svg"

# The .ico: PNG-compressed entries (what Vista and later read), packed by
# hand because ImageMagick writes the 256 px entry as a 300 KB bitmap.
python3 -I - "$assets/icon.ico" "$out" "$id" <<'PY'
import struct, sys
dest, out, app = sys.argv[1:4]
sizes = [16, 24, 32, 48, 64, 256]
pngs = [open(f"{out}/{n}x{n}/apps/{app}.png", "rb").read() for n in sizes]
data = struct.pack("<HHH", 0, 1, len(sizes))
off = 6 + 16 * len(sizes)
for n, png in zip(sizes, pngs):
    data += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(png), off)
    off += len(png)
open(dest, "wb").write(data + b"".join(pngs))
PY

echo "update-icons: done (rsvg-convert, python3)"
