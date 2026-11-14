#!/usr/bin/env bash
# Meson's exe_wrapper for the Windows build: runs a cross-built .exe under
# Wine in bigscreen's own Wine prefix. Usage: wine-wrapper.sh prog.exe [args]
#
# - umask 077: Wine makes up file DACLs from Unix modes, so files the tests
#   create must not look readable by others.
# - The prefix is dedicated (not ~/.wine) and has no display driver
#   (Graphics=null), so tests never open windows or touch the desktop.
# - It is created on first use at 192 DPI, which also skips Wine's
#   first-run dialog. BIGSCREEN_WINEPREFIX overrides where it lives.
# - BIGSCREEN_WINE_DESKTOP=1 (the CLI tests): Wine's desktop is kept up by
#   a process of the wrapper's for the test's whole run (see below).
set -euo pipefail
umask 077
export WINEPREFIX=${BIGSCREEN_WINEPREFIX:-$HOME/.cache/bigscreen-win/wineprefix}
export WINEDEBUG=-all
# No Mono or Gecko install prompt.
export WINEDLLOVERRIDES='mscoree,mshtml='

ready=$WINEPREFIX/.bigscreen-ready
if [ ! -e "$ready" ]; then
    # Tests run in parallel: one of them sets the prefix up, the rest wait.
    mkdir -p "$(dirname "$WINEPREFIX")"
    exec 9>"$WINEPREFIX.lock"
    flock 9
    if [ ! -e "$ready" ]; then
        wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 192 /f >/dev/null
        wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d null /f >/dev/null
        wineserver -w
        touch "$ready"
    fi
    exec 9>&-
fi
# Start Wine's server and its background processes (services.exe,
# winedevice.exe, explorer.exe, rpcss.exe, ...) with nothing on stdio, or
# make sure they are running, before the test. Whichever process starts
# them hands them its stdout and stderr, and they live until the server
# exits: 3 s after the last process, or never while the other parallel
# tests keep it busy. Meson waits for EOF on a test's output, so the test
# that started the server would be held long after it exited, and marked
# TIMEOUT (ticket 27). The MESA-EGL warnings in such a test's stderr were
# explorer.exe's. This costs about 0.15 s per test with the server up.
wine cmd /c exit </dev/null >/dev/null 2>&1 || true

# Wine's desktop is a process too, explorer.exe: the first window starts it
# when none is up, and Wine closes it about a second after the last
# process on it goes. Started by a CLI test's child, it joined the
# harness's kill-on-close job and died when that test ended, under other
# tests' windows, which then hung in their next window call until meson
# killed them (ticket 35). Started by a test, it got the test's stderr,
# meson's pipe (Wine hands every process its parent's stderr), and held
# that test until the desktop closed. So around a test whose children open
# windows (BIGSCREEN_WINE_DESKTOP=1, the CLI tests), a holder from here,
# in no job and with nothing on stdio, keeps a desktop up: notepad, which
# opens a window and waits. While any such test runs one is up, so it is
# only ever started by a holder.
if [ "${BIGSCREEN_WINE_DESKTOP:-}" = 1 ]; then
    desktop_up() {
        local pid
        for pid in $(pgrep -f 'explorer\.exe /desktop' 2>/dev/null); do
            grep -qzx "WINEPREFIX=$WINEPREFIX" "/proc/$pid/environ" 2>/dev/null && return 0
        done
        return 1
    }
    wine notepad </dev/null >/dev/null 2>&1 &
    holder=$!
    for _ in $(seq 100); do # 10 s at most
        desktop_up && break
        sleep 0.1
    done
    rc=0
    wine "$@" || rc=$?
    kill "$holder" 2>/dev/null || true
    wait "$holder" 2>/dev/null || true
    exit "$rc"
fi
exec wine "$@"
