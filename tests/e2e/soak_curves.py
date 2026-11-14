"""The soak run's verdict on its samples (tests/e2e/smoke.sh, scenario soak).

    python3 -I soak_curves.py <soak.csv> [--no-rss]

The CSV: t_s,rss_kb,fds,threads,rounds, one row every few seconds. The
first third is the warm-up (the texture cache, the art and the fonts fill
there). After it, each curve's last quarter is compared with its first
quarter: fds and threads by their peaks (slack 2: one open only mid-round),
RSS by its medians (it swings by tens of MB within a round as art is
decoded and freed), slack BS_SOAK_RSS_MB (default 16) MB. --no-rss prints
RSS without judging it: a sanitizer build's RSS follows its allocator's
quarantine (seen swinging 40-290 MB over 30 minutes of the same rounds)
and says nothing about leaks; LeakSanitizer does. Prints start, plateau
and end of each curve; exits 1 on growth, on fewer than 6 samples or on
fewer than 2 rounds.
"""
import csv
import os
import sys


def median(v):
    s = sorted(v)
    return s[len(s) // 2]


def main():
    rows = list(csv.DictReader(open(sys.argv[1])))
    judge_rss = "--no-rss" not in sys.argv[2:]
    if len(rows) < 6:
        print("soak: only %d samples" % len(rows))
        return 1
    rss_slack = float(os.environ.get("BS_SOAK_RSS_MB", "16")) * 1024
    warm = rows[len(rows) // 3:]
    q = max(1, len(warm) // 4)
    bad = False
    for key, slack, pick, how in (("rss_kb", rss_slack if judge_rss else None, median, "median"),
                                  ("fds", 2, max, "peak"), ("threads", 2, max, "peak")):
        every = [int(r[key]) for r in rows]
        after = [int(r[key]) for r in warm]
        plateau, end = pick(after[:q]), pick(after[-q:])
        print("soak: %-7s start %d, plateau %d, end %d (%s of the first and last quarter after the warm-up), "
              "peak %d%s" % (key, every[0], plateau, end, how, max(every), "" if slack is not None else "; not judged"))
        if slack is not None and end - plateau > slack:
            print("soak: FAIL: %s grew by %d after the warm-up (at most %d)" % (key, end - plateau, slack))
            bad = True
    rounds = int(rows[-1]["rounds"])
    print("soak: %d rounds in %s s, %d samples" % (rounds, rows[-1]["t_s"], len(rows)))
    if rounds < 2:
        print("soak: FAIL: fewer than 2 rounds")
        bad = True
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
