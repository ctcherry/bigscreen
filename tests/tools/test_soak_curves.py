#!/usr/bin/env python3
"""tests/e2e/soak_curves.py's verdicts on made-up samples (code review
ticket 64): flat curves pass, an fd, thread or RSS that keeps growing after
the warm-up fails, RSS that swings within each round but stays level
passes, and --no-rss (a sanitizer build) reports RSS without failing it.

    tests/tools/test_soak_curves.py <path to soak_curves.py>
"""

import os
import subprocess
import sys
import tempfile


def csv_of(n, rss, fds, threads, rounds=lambda i: i // 3):
    lines = ["t_s,rss_kb,fds,threads,rounds"]
    for i in range(n):
        lines.append("%d,%d,%d,%d,%d" % (i * 5, rss(i), fds(i), threads(i), rounds(i)))
    return "\n".join(lines) + "\n"


def verdict(script, text, *args):
    with tempfile.NamedTemporaryFile("w", suffix=".csv", delete=False) as f:
        f.write(text)
    try:
        r = subprocess.run([sys.executable, "-I", script, f.name, *args], capture_output=True, text=True)
        return r.returncode, r.stdout
    finally:
        os.unlink(f.name)


def main():
    script = os.path.abspath(sys.argv[1])
    flat = lambda v: (lambda i: v)
    # The warm-up's growth (the first third) is allowed.
    warming = lambda i: 20000 + min(i, 40) * 500
    cases = [
        ("flat after a warm-up", csv_of(120, warming, flat(35), flat(22)), [], 0),
        ("RSS swinging 40 MB within rounds, level", csv_of(120, lambda i: 20000 + (i % 6) * 8000, flat(35), flat(22)), [], 0),
        ("an fd a round", csv_of(120, flat(20000), lambda i: 35 + i // 3, flat(22)), [], 1),
        ("a thread every 20 samples", csv_of(120, flat(20000), flat(35), lambda i: 22 + i // 20), [], 1),
        ("RSS up 1 MB a sample", csv_of(120, lambda i: 20000 + i * 1024, flat(35), flat(22)), [], 1),
        ("RSS up, sanitizer build", csv_of(120, lambda i: 20000 + i * 1024, flat(35), flat(22)), ["--no-rss"], 0),
        ("fds up, sanitizer build", csv_of(120, flat(20000), lambda i: 35 + i // 3, flat(22)), ["--no-rss"], 1),
        ("one round only", csv_of(120, flat(20000), flat(35), flat(22), rounds=lambda i: 1), [], 1),
        ("too few samples", csv_of(4, flat(20000), flat(35), flat(22)), [], 1),
    ]
    failed = 0
    for name, text, args, want in cases:
        rc, out = verdict(script, text, *args)
        ok = rc == want
        failed += not ok
        print("%s: %s (exit %d, wanted %d)" % ("ok" if ok else "FAIL", name, rc, want))
        if not ok:
            print(out)
    print("%d of %d" % (len(cases) - failed, len(cases)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
