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
exec wine "$@"
