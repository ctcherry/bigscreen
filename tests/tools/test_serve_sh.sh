#!/usr/bin/env bash
# packaging/flatpak/serve.sh publishes only the build (finding BT-2).
#
#   tests/tools/test_serve_sh.sh <path to serve.sh>
#
# Fixture folders in a temp dir; the server binds 127.0.0.1 on a free high
# port and is killed by the trap. Exit 77 (skip) without curl or python3.
set -uo pipefail

serve="${1:?usage: test_serve_sh.sh <serve.sh>}"
command -v curl >/dev/null && command -v python3 >/dev/null || { echo "SKIP: needs curl and python3"; exit 77; }

tmp="$(mktemp -d "${TMPDIR:-/tmp}/bigscreen-test-serve.XXXXXX")"
pgid=
cleanup() {
    [ -z "$pgid" ] || { kill -TERM -- "-$pgid" 2>/dev/null; wait "$pgid" 2>/dev/null; } || true
    rm -rf -- "$tmp"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

fails=0
ok()   { echo "ok   - $*"; }
fail() { echo "FAIL - $*"; fails=$((fails + 1)); }

# A built tree: the Flatpak folder (with a file not on the allowlist and a
# symlink out) and the Windows folder (with its pdb/), and a staged build.
mk_sums() { (cd "$1" && shift && sha256sum "$@" > SHA256SUMS); }
out="$tmp/out" win="$tmp/winout" next="$tmp/next13"
mkdir -p "$out" "$win/pdb/abc" "$next"
head -c 300000 /dev/urandom > "$out/bigscreen.flatpak"
printf 'commit: abc\n' > "$out/BUILD.txt"
mk_sums "$out" bigscreen.flatpak BUILD.txt
printf 'not for the LAN\n' > "$out/notes.txt"
ln -s /etc/hostname "$out/hostname"
head -c 200000 /dev/urandom > "$win/bigscreen-windows-x86_64.zip"
head -c 100000 /dev/urandom > "$win/bigscreen-windows-x86_64-tests.zip"
printf 'commit: abc\n' > "$win/BUILD.txt"
printf 'pdb\n' > "$win/pdb/abc/bigscreen.pdb"
mk_sums "$win" bigscreen-windows-x86_64.zip bigscreen-windows-x86_64-tests.zip BUILD.txt
head -c 150000 /dev/urandom > "$next/bigscreen-windows-x86_64.zip"
printf 'commit: def\n' > "$next/BUILD.txt"
mk_sums "$next" bigscreen-windows-x86_64.zip BUILD.txt

port="$(python3 -I -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')"
# serve.sh makes its staging folder under TMPDIR: here, so its removal can be checked.
mkdir -p "$tmp/t"
export BIGSCREEN_FLATPAK_OUT="$out" BIGSCREEN_WINDOWS_OUT="$win" TMPDIR="$tmp/t"
args=(--bind 127.0.0.1 --port "$port" --stage "windows-next13=$next")

# Runs serve.sh expecting a refusal before it serves: non-zero exit, no
# timeout, and stderr naming $2.
expect_refusal() {
    local what="$1" needle="$2" rc
    timeout 10 bash "$serve" "${args[@]}" > "$tmp/refuse.out" 2> "$tmp/refuse.err"
    rc=$?
    if [ $rc -ne 0 ] && [ $rc -ne 124 ] && grep -qF -- "$needle" "$tmp/refuse.err"; then
        ok "$what: refused ($(head -n1 "$tmp/refuse.err"))"
    else
        fail "$what: exit $rc, stderr: $(cat "$tmp/refuse.err")"
    fi
}

printf '[sonarr]\napi_key = "secret"\n' > "$out/config.toml"
expect_refusal "stray config.toml in the Flatpak folder" "config.toml"
rm "$out/config.toml"

printf 'KEY=1\n' > "$next/.env"
expect_refusal "dotfile in a --stage folder" ".env"
rm "$next/.env"

cp "$win/BUILD.txt" "$tmp/BUILD.txt.good"
printf 'commit: swapped\n' > "$win/BUILD.txt"
expect_refusal "SHA256SUMS mismatch in the Windows folder" "SHA256SUMS"
cp "$tmp/BUILD.txt.good" "$win/BUILD.txt"

mv "$next/BUILD.txt" "$tmp/BUILD.txt.next"
expect_refusal "file listed in SHA256SUMS missing" "SHA256SUMS"
mv "$tmp/BUILD.txt.next" "$next/BUILD.txt"

# A clean stage: serve it in its own process group.
setsid bash "$serve" "${args[@]}" > "$tmp/serve.out" 2> "$tmp/serve.err" &
pgid=$!
base="http://127.0.0.1:$port"
up=false
for _ in $(seq 50); do
    curl -s -o /dev/null "$base/BUILD.txt" && { up=true; break; }
    kill -0 "$pgid" 2>/dev/null || break
    sleep 0.1
done
if ! $up; then
    fail "server did not come up: $(cat "$tmp/serve.out" "$tmp/serve.err")"
    echo "$fails failed"; exit 1
fi
grep -qF "$base/windows-next13/BUILD.txt" "$tmp/serve.out" && ok "prints the URLs" \
    || fail "URLs not printed: $(cat "$tmp/serve.out")"

expect_same() {
    if curl -sf -o "$tmp/got" "$base/$1" && cmp -s "$tmp/got" "$2"; then ok "/$1 downloads byte-identical"
    else fail "/$1 not served as $2"; fi
}
expect_same bigscreen.flatpak "$out/bigscreen.flatpak"
expect_same BUILD.txt "$out/BUILD.txt"
expect_same SHA256SUMS "$out/SHA256SUMS"
expect_same windows/bigscreen-windows-x86_64.zip "$win/bigscreen-windows-x86_64.zip"
expect_same windows/bigscreen-windows-x86_64-tests.zip "$win/bigscreen-windows-x86_64-tests.zip"
expect_same windows/BUILD.txt "$win/BUILD.txt"
expect_same windows/SHA256SUMS "$win/SHA256SUMS"
expect_same windows-next13/bigscreen-windows-x86_64.zip "$next/bigscreen-windows-x86_64.zip"
expect_same windows-next13/BUILD.txt "$next/BUILD.txt"

expect_404() {
    local code
    code="$(curl -s --path-as-is -o /dev/null -w '%{http_code}' "$base$1")"
    if [ "$code" = 404 ]; then ok "$1 is 404"; else fail "$1 gave $code, not 404"; fi
}
expect_404 /
expect_404 /windows/
expect_404 /windows
expect_404 /windows-next13/
expect_404 /notes.txt
expect_404 /hostname
expect_404 /windows/pdb/abc/bigscreen.pdb
expect_404 /windows/pdb/
expect_404 /../../../../etc/passwd
expect_404 /windows/../../../../etc/passwd
expect_404 /%2e%2e/%2e%2e/%2e%2e/%2e%2e/etc/passwd
expect_404 /windows/%2e%2e%2f%2e%2e%2f%2e%2e%2fetc%2fpasswd
expect_404 /%2fetc%2fpasswd
expect_404 "/windows/..%5c..%5cetc%5cpasswd"

# Stopping it (as kill does) ends the server and removes the staging folder.
kill -TERM "$pgid"
wait "$pgid" 2>/dev/null
pgid_was=$pgid pgid=
if pgrep -g "$pgid_was" >/dev/null; then fail "processes left in group $pgid_was"; else ok "stopped: nothing left running"; fi
if [ -z "$(ls -A "$tmp/t")" ]; then ok "staging folder removed"; else fail "left behind: $(ls -A "$tmp/t")"; fi

echo "$fails failed"
[ "$fails" -eq 0 ]
