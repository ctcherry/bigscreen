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

and tests/fixtures/sonarr/art/ for the Series in sonarr_fixture.py:
    poster-<id>.jpg     600x900 JPEG per Series
    fanart-<n>.jpg      3840x2160 JPEG, snowy ridges under a dark sun and
                        two other landscapes, shared round-robin
    clearlogo-<id>.png  PNG with alpha, the Series' title, for those with one

    python3 tests/fixtures/make_art.py --sonarr-only   # just the Series' art
"""

import json
import os
import subprocess
import sys

import sonarr_fixture

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "radarr", "art")
SONARR_OUT = os.path.join(HERE, "sonarr", "art")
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


def clearlogo(path, text, kerning=0, fill="#f4efe6"):
    magick(
        "-size", "%dx310" % (800 + kerning * len(text) * 2), "xc:none", "-fill", fill, "-font", FONT,
        "-pointsize", "110", "-kerning", str(kerning), "-gravity", "center", "-annotate", "+0+0", text,
        "-trim", "+repage", path,
    )


def landscape(path, i):
    """A 4K stand-in fanart: a gradient sky, a soft dark sun, and ridges of
    jagged 'mountains' in front, so backdrops look like scenes."""
    skies = [("#26324a", "#090c14", "#e8eef8"), ("#3a2440", "#0c0810", "#f2c9a0"), ("#1d3a3a", "#061010", "#cfe8d8")]
    top, bottom, snow = skies[i % len(skies)]
    w, h = 3840, 2160
    args = ["-size", "%dx%d" % (w, h), "gradient:%s-%s" % (top, bottom),
            "(", "-size", "%dx%d" % (w, h), "xc:none", "-fill", "#f6d9a0",
            "-draw", "circle %d,%d %d,%d" % (w * 3 // 4, h // 5, w * 3 // 4, h // 5 - 230), "-blur", "0x60", ")",
            "-composite",
            "-fill", "#05070b", "-draw", "circle %d,%d %d,%d" % (w * 3 // 4, h // 5, w * 3 // 4, h // 5 - 190)]
    for layer, (base, shade) in enumerate([(0.62, "#2a3346"), (0.72, "#161c28"), (0.84, "#0a0d14")]):
        pts = []
        x, step = -100, 260 - layer * 50
        k = i * 7 + layer * 13
        while x <= w + 300:
            peak = int(h * base - ((k * 37 + x * 13) % 360) - (250 if (x // step + k) % 3 == 0 else 0))
            pts.append("%d,%d" % (x, peak))
            x += step
            pts.append("%d,%d" % (x, int(h * base + ((k + x) % 140))))
            x += step // 2
            k += 1
        pts += ["%d,%d" % (w + 300, h), "-100,%d" % h]
        args += ["-fill", shade, "-draw", "polygon " + " ".join(pts)]
    args += ["-fill", snow + "18", "-draw", "rectangle 0,%d %d,%d" % (h - 120, w, h),
             "-quality", "72", path]
    magick(*args)


def make_sonarr():
    os.makedirs(SONARR_OUT, exist_ok=True)
    series, _ = sonarr_fixture.build()
    for i, s in enumerate(series):
        poster(os.path.join(SONARR_OUT, "poster-%d.jpg" % s["id"]), s["title"], s["year"], i + 3)
        if any(img["coverType"] == "clearlogo" for img in s["images"]):
            # Spaced capitals in a warm white, so a logo is told apart from
            # the styled title that stands in for it.
            clearlogo(os.path.join(SONARR_OUT, "clearlogo-%d.png" % s["id"]), s["title"].upper(), 14, "#ece3d0")
    for n in range(3):
        landscape(os.path.join(SONARR_OUT, "fanart-%d.jpg" % n), n)


def main():
    if "--sonarr-only" in sys.argv:
        make_sonarr()
        return
    make_sonarr()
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
