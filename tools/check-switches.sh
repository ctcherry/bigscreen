#!/usr/bin/env bash
# check-switches.sh: the environment switches stay in one table (XC-16;
# src/platform/switches.c). Run as a Meson test on Linux (suite tools).
#
#   tools/check-switches.sh [repo root]
#
# Fails (exit 1, saying what) when:
#   - anything in src/ calls getenv on a BIGSCREEN_ name outside switches.c;
#   - a name passed to bs_switch_on, _auto or _text isn't in the table;
#   - a BIGSCREEN_ name in src/ (code or comment) isn't in the table, so the
#     README's `grep -rhoE 'BIGSCREEN_[A-Z0-9_]+' src` still lists exactly
#     what is read;
#   - the table and README.md's "Environment switches" table name different
#     sets.
set -uo pipefail

root="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
cd "$root" || exit 2
table_file=src/platform/switches.c
[ -f "$table_file" ] && [ -f README.md ] || { echo "check-switches: run from the repo (or pass its root)"; exit 2; }

fail=0
complain() { echo "check-switches: $*"; fail=1; }

# The table: the names in its entries, one per line, as B("..."), A(...), N(...), T(...).
table=$(sed -nE 's/^[[:space:]]*[BANT]\("(BIGSCREEN_[A-Z0-9_]+)".*/\1/p' "$table_file" | sort)
[ -n "$table" ] || { echo "check-switches: no table found in $table_file"; exit 2; }
dups=$(printf '%s\n' "$table" | uniq -d)
[ -z "$dups" ] || complain "named twice in the table: $dups"

direct=$(grep -rnE 'getenv\("BIGSCREEN_' src | grep -v "^$table_file:")
[ -z "$direct" ] || complain "read without the table (use bs_switch_on/_auto/_text):
$direct"

read_names=$(grep -rhoE 'bs_switch_(on|auto|text)\("BIGSCREEN_[A-Z0-9_]+"' src | sed -E 's/.*"(BIGSCREEN_[A-Z0-9_]+)"/\1/' | sort -u)
missing=$(comm -23 <(printf '%s\n' "$read_names") <(printf '%s\n' "$table"))
[ -z "$missing" ] || complain "read but not in the table: $missing"

all_names=$(grep -rhoE 'BIGSCREEN_[A-Z0-9_]+' src | sort -u)
stray=$(comm -23 <(printf '%s\n' "$all_names") <(printf '%s\n' "$table"))
[ -z "$stray" ] || complain "named in src/ but not in the table (a removed or misspelt switch?): $stray"

readme=$(sed -n '/^## Environment switches/,/^## /p' README.md | grep '^| `' | grep -oE '`[A-Z0-9_]+`' | tr -d '`' |
    sed 's/^/BIGSCREEN_/' | sort -u)
only_table=$(comm -23 <(printf '%s\n' "$table") <(printf '%s\n' "$readme"))
only_readme=$(comm -13 <(printf '%s\n' "$table") <(printf '%s\n' "$readme"))
[ -z "$only_table" ] || complain "in the table, not in README.md's: $only_table"
[ -z "$only_readme" ] || complain "in README.md's table, not in the code's: $only_readme"

[ "$fail" = 0 ] && echo "check-switches: $(printf '%s\n' "$table" | wc -l) switches, one table, README agrees"
exit "$fail"
