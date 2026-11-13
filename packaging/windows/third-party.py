"""Writes the Windows zip's third-party notices (BT-8): licenses/<name>/
with each library's licence text, and THIRD-PARTY.txt naming every library
in the zip, its version and how it is linked. Run by build-zip.sh after the
build, so the subprojects are unpacked under subprojects/:

  python3 -I third-party.py --repo R --build B --prefix P --win-root W
      --toolchain T --sdl V --epoxy V --mpv DESC --out DIR

Exits non-zero, naming it, when a library yields no licence text: a new
wrap (or a renamed licence file) is then looked at on purpose.
"""
import argparse
import configparser
import json
import os
import re
import sys
import tarfile
import textwrap

LICENCE_FILE = re.compile(r"(?i)^(licen[cs]e|copying|copyright|notice|patents)([._-].*)?$")
# Files a library names as part of its licence beyond the top-level ones.
EXTRA = {
    "freetype2": ["docs/FTL.TXT"],      # LICENSE.TXT picks the FTL (or GPLv2)
    "libjpeg-turbo": ["README.ijg"],    # the IJG licence it refers to
}
# Libraries that carry no licence file, and why.
NO_FILE = {
    "sqlite3": "public domain (https://sqlite.org/copyright.html)",
}


def fail(msg):
    sys.exit("build-zip.sh: third-party: " + msg)


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def leading_comments(path):
    """The comment blocks at the top of a C header: its licence notice."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    m = re.match(r"(\s*/\*.*?\*/)+", text, re.S)
    if not m:
        fail("%s has no leading comment" % path)
    return (m.group(0).strip() + "\n").encode()


def from_tarball(tarball, member, dest):
    if not os.path.isfile(tarball):
        fail("no %s (packaging/windows/build-deps.sh fetches it)" % tarball)
    with tarfile.open(tarball) as t:
        try:
            f = t.extractfile(member)
        except KeyError:
            f = None
        if f is None:
            fail("%s holds no %s" % (tarball, member))
        write(dest, f.read())


def main():
    ap = argparse.ArgumentParser()
    for name in ("repo", "build", "prefix", "win-root", "toolchain", "sdl", "epoxy", "mpv", "out"):
        ap.add_argument("--" + name, required=True)
    a = ap.parse_args()
    lic = os.path.join(a.out, "licenses")
    rows = []  # (name, version, how, licence files or note)

    def shipped(name):
        d = os.path.join(lic, name)
        return ", ".join("licenses/%s/%s" % (name, f) for f in sorted(os.listdir(d)))

    # The static subprojects this build used, from their wraps.
    with open(os.path.join(a.build, "meson-info", "intro-projectinfo.json")) as f:
        used = {sp["name"]: sp["version"] for sp in json.load(f)["subprojects"]}
    subdir = os.path.join(a.repo, "subprojects")
    for wrap in sorted(w for w in os.listdir(subdir) if w.endswith(".wrap")):
        name = wrap[: -len(".wrap")]
        if name not in used:
            continue
        cp = configparser.ConfigParser(interpolation=None)
        cp.read(os.path.join(subdir, wrap))
        section = next(s for s in cp.sections() if s.startswith("wrap-"))
        src = os.path.join(subdir, cp[section].get("directory", name))
        if not os.path.isdir(src):
            fail("%s is not unpacked at %s" % (wrap, src))
        files = [f for f in os.listdir(src)
                 if LICENCE_FILE.match(f) and f != "LICENSE.build" and os.path.isfile(os.path.join(src, f))]
        files += EXTRA.get(name, [])
        for rel in files:
            p = os.path.join(src, rel)
            if not os.path.isfile(p):
                fail("%s has no %s" % (name, rel))
            with open(p, "rb") as f:
                write(os.path.join(lic, name, os.path.basename(rel)), f.read())
        if files:
            rows.append((name, used[name], "static", shipped(name)))
        elif name in NO_FILE:
            rows.append((name, used[name], "static", NO_FILE[name]))
        else:
            fail("found no licence file in %s for %s" % (src, name))
    missing = sorted(set(used) - {r[0] for r in rows})
    if missing:
        fail("subprojects with no wrap in subprojects/: %s" % ", ".join(missing))

    # The dependency prefix (build-deps.sh): SDL3 and libepoxy from their
    # source tarballs, libmpv's client API notice from its header, and,
    # when libmpv was built from source, the licences of everything in it.
    src = os.path.join(a.win_root, "src")
    from_tarball(os.path.join(src, "SDL3-%s.tar.gz" % a.sdl), "SDL3-%s/LICENSE.txt" % a.sdl,
                 os.path.join(lic, "SDL3", "LICENSE.txt"))
    rows.append(("SDL3", a.sdl, "SDL3.dll", shipped("SDL3")))
    from_tarball(os.path.join(src, "libepoxy-%s.tar.gz" % a.epoxy), "libepoxy-%s/COPYING" % a.epoxy,
                 os.path.join(lic, "libepoxy", "COPYING"))
    rows.append(("libepoxy", a.epoxy, "static", shipped("libepoxy")))
    write(os.path.join(lic, "mpv", "client-api-notice.txt"),
          leading_comments(os.path.join(a.prefix, "include", "mpv", "client.h")))
    built = os.path.join(a.prefix, "share", "licenses", "libmpv")
    if os.path.isdir(built):
        # Built from source (build-libmpv.sh): each library linked into the
        # DLL left its licence texts under <name>/ and its version in
        # <name>.tsv.
        components = sorted(f[: -len(".tsv")] for f in os.listdir(built) if f.endswith(".tsv"))
        if "mpv" not in components:
            fail("%s lists no mpv" % built)
        rows.append(("libmpv", a.mpv, "libmpv-2.dll", shipped("mpv")
                     + ". It links in the libraries below, each listed with its licence."))
        for name in components:
            with open(os.path.join(built, name + ".tsv"), encoding="utf-8") as f:
                version = f.read().split("\t")[1].strip()
            files = sorted(os.listdir(os.path.join(built, name)))
            if not files:
                fail("%s/%s holds no licence file" % (built, name))
            for fn in files:
                with open(os.path.join(built, name, fn), "rb") as f:
                    write(os.path.join(lic, "libmpv", name, fn), f.read())
            rows.append((name, version, "in libmpv-2.dll",
                         ", ".join("licenses/libmpv/%s/%s" % (name, fn) for fn in files)))
    else:
        rows.append(("libmpv", a.mpv, "libmpv-2.dll",
                     shipped("mpv") + ". The prebuilt archive (https://github.com/shinchiro/mpv-winbuild-cmake)"
                     " ships no licence texts; mpv is GPLv2+ (https://github.com/mpv-player/mpv) and"
                     " the DLL includes FFmpeg and the other libraries that recipe builds."))

    # The toolchain's runtime, linked into every exe: compiler-rt (LLVM)
    # and winpthreads (mingw-w64).
    tc_version = os.path.basename(os.path.realpath(a.toolchain))
    with open(os.path.join(a.toolchain, "LICENSE.TXT"), "rb") as f:
        write(os.path.join(lic, "llvm-mingw", "LICENSE.TXT"), f.read())
    rows.append(("llvm-mingw runtime (compiler-rt)", tc_version, "static", shipped("llvm-mingw")))
    write(os.path.join(lic, "winpthreads", "COPYING.txt"),
          leading_comments(os.path.join(a.toolchain, "generic-w64-mingw32", "include", "pthread.h")))
    rows.append(("winpthreads (mingw-w64)", tc_version, "static", shipped("winpthreads")))

    out = ["bigscreen for Windows includes the third-party software below. Each",
           "one's licence text is in the licenses folder, as listed. The Inter",
           "font's licence is fonts/OFL.txt.",
           ""]
    for name, version, how, files in rows:
        out.append("%s %s (%s)" % (name, version, how))
        out.append(textwrap.fill(files, 76, initial_indent="  ", subsequent_indent="  ",
                                 break_long_words=False, break_on_hyphens=False))
        out.append("")
    write(os.path.join(a.out, "THIRD-PARTY.txt"), "\n".join(out).encode())
    print("third-party: %d libraries, licences in licenses/" % len(rows))


main()
