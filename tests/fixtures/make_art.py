"""Generates the fixture's artwork (tests/fixtures/radarr/art/) with
ImageMagick: licence-clean stand-ins for Radarr's mediacover images, made
from gradients, soft shapes and the shipped Inter font (OFL). Run it again
only to change them; serve_sources.py serves what's committed.

    python3 tests/fixtures/make_art.py

Writes, for each Movie in radarr/movie.json:
    poster-<id>.jpg     600x900 JPEG, the title on a gradient
and, shared by all Movies:
    fanart-<n>.jpg      3840x2160 JPEG (exercises the scaled JPEG decode)
    fanart-small.jpg    1280x720 JPEG (smaller than the backdrop: never upscaled)
    poster-webp.webp    a WebP poster (exercises the WebP decoder)
    clearlogo-<n>.png   PNG with alpha
"""

import json
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "radarr", "art")
FONT = os.path.join(HERE, "..", "..", "assets", "fonts", "Inter-SemiBold.ttf")

PALETTE = [
    ("#1d3b6e", "#0b0f1a", "#e0a03a"),
    ("#5a1f2b", "#120a0e", "#f0c27a"),
    ("#1f4d3a", "#081410", "#9fd8b8"),
    ("#3b2a5e", "#0d0a16", "#d48fd8"),
    ("#6b4a1c", "#140e06", "#f4d58d"),
    ("#234a5c", "#071218", "#7fc8e8"),
    ("#4a4a4a", "#0e0e0e", "#d8d0c0"),
]


def magick(*args):
    subprocess.run(["magick", *args], check=True)


def poster(path, title, year, i):
    top, bottom, glow = PALETTE[i % len(PALETTE)]
    cx, cy = 180 + (i * 97) % 240, 220 + (i * 53) % 200
    magick(
        "-size", "600x900", "gradient:%s-%s" % (top, bottom),
        "(", "-size", "600x900", "xc:none", "-fill", glow,
        "-draw", "circle %d,%d %d,%d" % (cx, cy, cx, cy - 150), "-blur", "0x40", ")",
        "-composite",
        "(", "-size", "520x300", "-background", "none", "-fill", "#f2ede4", "-font", FONT,
        "-gravity", "center", "caption:%s" % title, ")",
        "-gravity", "south", "-geometry", "+0+110", "-composite",
        "-fill", "#f2ede499", "-font", FONT, "-pointsize", "30", "-gravity", "south",
        "-annotate", "+0+50", str(year),
        "-quality", "80", path,
    )


def fanart(path, i, size):
    top, bottom, glow = PALETTE[(i * 3) % len(PALETTE)]
    w, h = size
    magick(
        "-size", "%dx%d" % (w, h), "gradient:%s-%s" % (top, bottom), "-rotate", "90", "-resize", "%dx%d!" % (w, h),
        "(", "-size", "%dx%d" % (w, h), "xc:none", "-fill", glow,
        "-draw", "circle %d,%d %d,%d" % (w * 2 // 3, h * 2 // 5, w * 2 // 3, h * 2 // 5 - h // 3),
        "-blur", "0x%d" % (w // 30), ")",
        "-composite", "-quality", "72", path,
    )


def clearlogo(path, text):
    magick(
        "-size", "800x310", "xc:none", "-fill", "#f4efe6", "-font", FONT, "-pointsize", "110",
        "-gravity", "center", "-annotate", "+0+0", text, "-trim", "+repage", path,
    )


def main():
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(HERE, "radarr", "movie.json")) as f:
        movies = json.load(f)
    for i, m in enumerate(movies):
        poster(os.path.join(OUT, "poster-%d.jpg" % m["id"]), m["title"], m.get("year", ""), i)
    for n in range(3):
        fanart(os.path.join(OUT, "fanart-%d.jpg" % n), n, (3840, 2160))
    fanart(os.path.join(OUT, "fanart-small.jpg"), 4, (1280, 720))
    magick(os.path.join(OUT, "poster-3.jpg"), "-quality", "80",  # served for Movie 3
           os.path.join(OUT, "poster-webp.webp"))
    for n, text in enumerate(["Cinema", "Feature", "Picture"]):
        clearlogo(os.path.join(OUT, "clearlogo-%d.png" % n), text)


if __name__ == "__main__":
    main()
