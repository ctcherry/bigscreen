#!/usr/bin/env bash
# The soak run (code review ticket 64): smoke.sh's harness (headless nested
# KWin on its own D-Bus session, private HOME and XDG folders, the fixture
# Sonarr/Radarr, the fake Player, the same cleanup) running one app for
# <seconds> (default 1800) that loops browse, play-and-stop and Search with
# typed text, its RSS, open fds and threads sampled into a CSV, and
# LeakSanitizer's report at exit. Meant for a sanitizer build:
#
#   meson setup <dir> -Db_sanitize=address,undefined ...   (as tools/check.sh)
#   tests/e2e/soak.sh <dir>/bigscreen . [seconds] [scenario]
#
# The scenario is `soak` (the default) or `soak-tv-off`, which adds the
# output stopping and starting to present (the window hidden, during a
# film too: it pauses) and Sonarr syncs that alternate between partial and
# whole (see smoke.sh).
#
# Fails on any sanitizer or LSan report, an `error` line in the log, the app
# not exiting 0 at the end, or RSS, fds or threads growing after the warm-up
# (tests/e2e/soak_curves.py). Not a Meson test: it takes as long as asked.
#   BS_SOAK_CSV=<file>   keep the samples (t_s,rss_kb,fds,threads,rounds)
#   BS_SOAK_EVERY=<s>    the sampling interval (default 5)
#   BS_SOAK_RSS_MB=<MB>  the RSS growth allowed after the warm-up (default 32)
#   BS_E2E_KEEP=<dir>    keep the run's folder (logs, CSV)
#   BS_SOAK_FIXTURE_ARGS="<args>"  more tests/fixtures/serve_sources.py
#                        arguments, e.g. the bench library (tools/bench-fixture.sh)
#                        and partial syncs in either scenario:
#                        "--copies 11 --recent 13 --flaky-episodes 103"
#                        (a --flaky-episodes also sets quick_check_interval to 1m)
set -uo pipefail
BIN=${1:?usage: soak.sh <bigscreen> <source root> [seconds]}
SRC=${2:?usage: soak.sh <bigscreen> <source root> [seconds]}
case ${4:-soak} in
soak | soak-tv-off) ;;
*) echo "soak.sh: unknown scenario ${4}" >&2; exit 2 ;;
esac
BS_SOAK_SECONDS=${3:-1800} exec "$(dirname "$0")/smoke.sh" "$BIN" "$SRC" "${4:-soak}"
