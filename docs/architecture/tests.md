# The test suites

## tests/cli/

`cli_harness.c` and `fake_source.c` are shared; processes, temp dirs, sockets and threads go through `cli_harness_os.h` (`cli_harness_os_posix.c`, `cli_harness_os_win32.c`; ADR 0012).
On Windows each test gets its own `USERPROFILE`, `APPDATA` and `LOCALAPPDATA`, and `SDL_VIDEO_DRIVER=dummy`.
Expected paths go through `cli_display_path`, `cli_path_style` and the env's `shown_*` folders.
`test_cli_flatpak_linux.c` is Linux only; `test_cli_keys_win32.c` (Windows only) opens `keys` and closes it with WM_CLOSE; `test_cli_display_modes_win32.c` (Windows only) lists Wine's fake monitor and a leftover marker.
`test_cli_instance_win32.c` (Windows only) runs the real instance layer in a fake app with a hidden SDL window of bigscreen's class (`fake_instance_app.c`): raise, waits, no stale mutex after TerminateProcess, the closing order, one instance per data folder, and the CLI commands ignoring it.
`test_cli_lifecycle_win32.c` (Windows only) sends `WM_QUERYENDSESSION`/`WM_ENDSESSION` as Windows does at log off (`cli_harness_win32.h`), to the fake app and to the real bigscreen on Wine's null driver, closes it with `WM_CLOSE`, and crashes it with `crash.exe` (`$CRASH_BIN`): it must end at once (without the error-mode flags Wine's winedbg holds it), and the next start's backstop deletes the marker.
`test_cli_launcher_win32.c` (Windows only) runs commands through `bigscreen.com` (`$BIGSCREEN_COM`) and straight, and expects the same output, exit code and UTF-8 arguments.
The chmod/mode/`geteuid` cases are in `test_cli_permissions_posix.c` (not built on Windows).
`test_cli_supervisor.c` (Linux only) runs the real Supervisor around a fake app (`fake_supervised_app.c`) in the background (`cli_spawn`; signals by number through `cli_harness_posix.h`).
The default test suite needs no Python (the opt-in `e2e` suite does, for the fixture).

## tests/e2e/

Three `BIGSCREEN_ACTIONS` scripts, one Meson test each, each ending with `BIGSCREEN_SCREENSHOT`: `browse` (Home, both grids, a Movie page, a Series page, Search, the keys overlay, the Menu), `play-stop` (playback, the overlay, the track picker, "Stop watching?" answered with Back then Stop) and `pointer-window` (hover, click, wheel, a resize, fullscreen on and off).
Each asserts exit 0, a PNG of the expected size, no `error` line and no unknown action in the log, and no sanitizer output; pictures are not compared.
Everything it starts runs in process groups of its own that a trap kills, and it fails if any process carrying its marker survives.
Suite `e2e` is left out of a plain `meson test` (the `default` test setup excludes it); `meson test -C <builddir> --setup e2e --suite e2e` runs it (about 35 s a test on the dev box, twice that under ASan), and it skips (77) when `kwin_wayland`, `dbus-run-session`, `setsid` or `python3` is missing.
`BS_E2E_KEEP=<dir>` keeps a run's logs and shot. `tests/e2e/soak.sh <bigscreen> <source root> [seconds]` (not a Meson test; code review ticket 64) runs smoke.sh's scenario `soak`: one app, default 30 minutes, looping the Movies grid, a Movie page, play-and-stop, the Series grid and a Series page, and Search with typed text through the script's `repeat` token; it samples the app's RSS, open fds and threads every 5 s into a CSV (`BS_SOAK_CSV=<file>` keeps it), ends the app with SIGTERM so LeakSanitizer reports at exit, and fails on any sanitizer or `error` line or on a curve that grows after the warm-up (`tests/e2e/soak_curves.py`). Run it on the sanitizer build (LeakSanitizer, fds, threads; its RSS follows ASan's quarantine, so it is printed but not judged) and on a plain build (RSS). A fourth argument `soak-tv-off` (ticket 221) adds to each round the output stopping and starting to present (BIGSCREEN_ACTIONS `hide:<ms>`: on Home, and during a film for less and for more than the not-presenting grace, so it pauses) and Sonarr syncs that alternate between partial and whole (the fixture's `--flaky-episodes`, `quick_check_interval` at 1 minute). `BS_SOAK_FIXTURE_ARGS` passes more fixture arguments to either scenario (ticket 222), e.g. `"--copies 11 --recent 13 --flaky-episodes 103"` for the bench library with partial syncs; a `--flaky-episodes` there also sets the 1-minute quick check.

## tests/platform/

Windows only: `test_fs_win32.c`, `test_dacl_win32.c` (the DACL classifier behind `others_can_read`) and `test_host_win32.c` (the data root next to the exe, the folder lookup, the account name).
The adapter itself is covered end to end by `test_cli_launch` (`--sync-once` fetching art from the fake source).
