"""The Windows test zip's manifest (build-zip.sh step 4): tests.json, Meson's
test list with every exe and every path in a test's environment made
relative to the test folder, copying the built test exes (.exe and .com)
there. A test variable that is neither a built test binary, the product,
nor a fixture stops it with "don't know how to ship", so a test change that
the zip can't carry fails here (tickets 67 and 68).

  python3 -I test-manifest.py <introspect.json> <build> <repo> <dest>
  python3 -I test-manifest.py --check <introspect.json> <build> <repo>

--check (tools/check.sh --windows, ticket 69) copies and writes nothing: it
checks every test can be shipped, each built file exists and each fixture is
in the source tree's tests/fixtures/, and prints the count.
"""
import json, os, shutil, sys

check = len(sys.argv) > 1 and sys.argv[1] == "--check"
if check:
    introspect, build, repo = sys.argv[2:]
    dest = None
else:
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
        if check:
            if not os.path.isfile(p):
                sys.exit("build-zip.sh: %s: %s isn't built" % (what, path))
        else:
            shutil.copy2(p, os.path.join(dest, rel))
    elif p.startswith(os.path.join(repo, "tests", "fixtures") + os.sep):
        rel = os.path.relpath(p, os.path.join(repo, "tests"))
        if not os.path.exists(os.path.join(repo, "tests", rel) if check else os.path.join(dest, rel)):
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
if check:
    print("test zip manifest: all %d tests can be shipped" % len(tests))
    sys.exit(0)
with open(os.path.join(dest, "tests.json"), "w") as f:
    json.dump({"tests": tests}, f, indent=1)
print("test zip: %d tests" % len(tests))
