"""The pinned sources of the Windows libmpv built from source
(packaging/windows/build-libmpv.sh, BT-6), one per line, tab-separated:

  name  version  kind  url  hash  directory

kind is "archive" (hash: the file's sha256) or "git" (hash: the commit the
tag must name; version is the tag). The pins are not repeated here where
the repo already has them, so the two platforms can't drift apart:

- mpv, FFmpeg, libass, libplacebo, uchardet and zimg come from the Flatpak
  manifest's modules (packaging/flatpak/io.github.ctcherry.bigscreen.yml),
  so Windows and Linux play with the same mpv and FFmpeg;
- FreeType, HarfBuzz and zlib come from the wraps in subprojects/, the same
  tarballs bigscreen itself links on Windows;
- the rest, which neither has, are pinned below (OTHER).

  python3 -I libmpv-pins.py REPO_ROOT

Exits non-zero, naming it, when a pin can't be read: a module renamed or
moved to a source type this doesn't know stops the build.
"""
import configparser
import os
import re
import sys

# The Flatpak modules the Windows libmpv shares.
FROM_MANIFEST = ["mpv", "ffmpeg", "libass", "libplacebo", "uchardet", "zimg"]
# The wraps it shares (name in subprojects/ -> name here).
FROM_WRAPS = {"freetype2": "freetype", "harfbuzz": "harfbuzz", "zlib": "zlib"}
# zlib.net keeps only its newest release, so a wrap's zlib.net URL breaks at
# the next one; the same file (same sha256) stays on zlib's GitHub releases.
WRAP_URL = {"zlib": "https://github.com/madler/zlib/releases/download/v{version}/{file}"}
# What neither pins. nasm is the assembler FFmpeg, dav1d and libass need
# for their x86 code: it is built for the dev box, not linked in.
OTHER = [
    ("nasm", "3.01", "archive",
     "https://www.nasm.us/pub/nasm/releasebuilds/3.01/nasm-3.01.tar.xz",
     "b7324cbe86e767b65f26f467ed8b12ad80e124e3ccb89076855c98e43a9eddd4", "nasm-3.01"),
    ("dav1d", "1.5.4", "archive",
     "https://downloads.videolan.org/pub/videolan/dav1d/1.5.4/dav1d-1.5.4.tar.xz",
     "686616b7c69eb88d44459391ab25cac13b6647a3b288835c5784e71c1514a5c5", "dav1d-1.5.4"),
    ("fribidi", "1.0.18", "archive",
     "https://github.com/fribidi/fribidi/releases/download/v1.0.18/fribidi-1.0.18.tar.xz",
     "1de5e8073d035388b71d0b2d452b1da1f8caeea8a7702997b401fe1b6250727f", "fribidi-1.0.18"),
    ("lcms2", "2.20", "archive",
     "https://github.com/mm2/Little-CMS/releases/download/lcms2.20/lcms2-2.20.tar.gz",
     "18ff5504fa9cc8a2b1f3591180d90ead16c8a2ea78e530523b46eab70e1ca6b9", "lcms2-2.20"),
    ("libiconv", "1.18", "archive",
     "https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.18.tar.gz",
     "3b08f5f4f9b4eb82f151a7040bfd6fe6c6fb922efe4b1659c66ea933276965e8", "libiconv-1.18"),
]


def fail(msg):
    sys.exit("libmpv-pins: " + msg)


def manifest_sources(path):
    """{module name: the first source's keys} from the manifest. A narrow
    reader of this one file's layout (no YAML library on the dev box):
    modules are "  - name: X" and each source key sits on its own line."""
    mods, name, in_sources, src = {}, None, False, None
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^  - name: (\S+)\s*$", line)
            if m:
                name, in_sources, src = m.group(1), False, None
                continue
            if name is None:
                continue
            if re.match(r"^    sources:\s*$", line):
                in_sources = True
                continue
            if in_sources and re.match(r"^    \S", line):
                in_sources = False
            if not in_sources:
                continue
            m = re.match(r"^      (- |  )([a-z0-9-]+): (.*?)\s*$", line)
            if m:
                if m.group(1) == "- ":
                    if name in mods:  # only the first source
                        in_sources = False
                        continue
                    src = mods[name] = {}
                src[m.group(2)] = m.group(3).strip("'\"")
    return mods


def main():
    if len(sys.argv) != 2:
        fail("usage: libmpv-pins.py REPO_ROOT")
    repo = sys.argv[1]
    rows = []
    manifest = os.path.join(repo, "packaging", "flatpak", "io.github.ctcherry.bigscreen.yml")
    mods = manifest_sources(manifest)
    for name in FROM_MANIFEST:
        s = mods.get(name)
        if s is None:
            fail("%s has no module %s" % (manifest, name))
        if s.get("type") == "git" and s.get("tag") and re.fullmatch(r"[0-9a-f]{40}", s.get("commit", "")):
            rows.append((name, s["tag"], "git", s["url"], s["commit"], "%s-%s" % (name, s["tag"])))
        elif s.get("type") == "archive" and re.fullmatch(r"[0-9a-f]{64}", s.get("sha256", "")):
            url = s["url"]
            m = re.search(r"(\d+(?:\.\d+)+)", url.rsplit("/", 1)[-1]) or re.search(r"(\d+(?:\.\d+)+)", url)
            if not m:
                fail("no version in %s's url %s" % (name, url))
            rows.append((name, m.group(1), "archive", url, s["sha256"], "%s-%s" % (name, m.group(1))))
        else:
            fail("%s's module %s has no git tag+commit or archive sha256: %r" % (manifest, name, s))
    for wrap, name in FROM_WRAPS.items():
        cp = configparser.ConfigParser(interpolation=None)
        if not cp.read(os.path.join(repo, "subprojects", wrap + ".wrap")):
            fail("no subprojects/%s.wrap" % wrap)
        w = cp["wrap-file"]
        directory = w["directory"]
        version = directory.rsplit("-", 1)[1]
        url = WRAP_URL.get(name, w["source_url"]).format(version=version, file=w["source_filename"])
        rows.append((name, version, "archive", url, w["source_hash"], directory))
    rows += OTHER
    for r in rows:
        if any(not f or "\t" in f or "\n" in f for f in r):
            fail("bad pin %r" % (r,))
        print("\t".join(r))


main()
