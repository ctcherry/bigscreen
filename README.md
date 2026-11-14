<img src="assets/icon.svg" width="64" height="64" alt="">

# bigscreen

Created in [T3 Code](https://t3.codes).

Household admin: [installing on linuxbox or a Windows PC](docs/install.md).

## Building and testing

```sh
mise exec -- meson setup build        # first time; downloads tomlc17
ninja -C build
mise exec -- meson test -C build      # all tests; --suite core, platform, cli, ui or tools for one
mise exec -- meson test -C build --setup e2e --suite e2e   # the headless smoke run (tests/e2e/; not in the default run)
```

Warnings are errors in the default (dev) build. For a sanitizer run:
`mise exec -- meson setup build-asan -Db_sanitize=address,undefined`.

Before a merge, run `tools/check.sh` (or `mise run check`; add `--windows` when the change can reach the Windows build): the debug and sanitizer builds and suites, a release (-O3) build compiled with warnings as errors, and the headless smoke test, each in its own folder under `~/.cache/bigscreen-check/`, with an empty HOME for the tests. It prints one line per configuration and exits non-zero on any failure.

### Windows (cross build on the dev box)

Windows x86-64 (UCRT) is cross-built with llvm-mingw, pinned in `mise.toml`, and its tests run under Wine (`/usr/bin/wine`). `bigscreen.exe` builds with the CLI complete: `--check`, `--check --files`, `paths`, `keys`, `display-modes` and `--sync-once`. A plain launch takes single instance (a second launch raises the first and exits 0), puts back a Display a killed run left switched, and opens the same fullscreen window as on Linux: WGL desktop GL 3.3 core through SDL3, swap interval 1 with a `DwmFlush` after each swap, libmpv's OpenGL render API with `hwdec=d3d11va-copy` (`src/cli/app_os_win32.c`). `--bench` runs too (below). `meson test -C build-win` runs the core tests, the Win32 platform tests, the UI math tests and the portable CLI tests under Wine. The CLI tests start the window on SDL's dummy driver, so it fails with "couldn't open its window"; by hand under Wine's `Graphics=null` prefix, Wine still gives the window a Mesa GL context, so the real window runs headless, and `BIGSCREEN_SCREENSHOT` (below) ends it with a frame. The exe carries a manifest, version info and `assets/icon.ico` (`src/cli/bigscreen.rc`), and the link writes `bigscreen.pdb` beside it. `bigscreen.exe` is a GUI-subsystem exe (no console from a shortcut; its logs go to the log file); beside it, `bigscreen.com` (`src/cli/launcher_win32.c`) is the console launcher that `bigscreen` typed in cmd or PowerShell finds first: it runs the exe with the same arguments, copies its stdout and stderr through, returns its exit code, and turns Ctrl+C or Ctrl+Break into WM_CLOSE to the app's window (or TerminateProcess with exit 130 when there is none). To run it by hand under Wine (through `bigscreen.com` to see its output), put SDL3.dll's folder on `WINEPATH` (`Z:$HOME/.cache/bigscreen-win/x86_64/bin`).

```sh
mise install                                           # once: llvm-mingw
mise exec -- packaging/windows/build-deps.sh           # once: SDL3, libepoxy, libmpv into ~/.cache/bigscreen-win/x86_64
mise exec -- meson setup build-win \
  --cross-file meson/cross/windows-x86_64.ini \
  --cross-file ~/.cache/bigscreen-win/x86_64/prefix.ini
mise exec -- meson compile -C build-win
mise exec -- meson test -C build-win --suite bigscreen   # under Wine, via meson/cross/wine-wrapper.sh; --suite bigscreen skips the subproject tests (zlib, utf8proc, ...)
```

`build-deps.sh` checks every download's sha256. libmpv is built from pinned sources by `packaging/windows/build-libmpv.sh` (`mise run libmpv`, which `build-deps.sh` runs), which takes mpv, FFmpeg, libass, libplacebo, uchardet and zimg from the Flatpak manifest's modules, FreeType, HarfBuzz and zlib from the wraps in `subprojects/`, and the rest from `packaging/windows/libmpv-pins.py`, and caches the result in `~/.cache/bigscreen-win/libmpv/<key>/` (the key hashes the pins, the toolchain and the scripts; the newest two are kept). A cache miss took 7½ minutes with 4 jobs on the dev box (sources already downloaded; they take about 170 MB in `~/.cache/bigscreen-win/src/`) and about 740 MB of disk while it builds (`~/.cache/bigscreen-win/work/libmpv-<key>/`, deleted afterwards); a hit takes under a tenth of a second. It doesn't link `vulkan-1.dll`. (Until 2026-11-13 the zip used shinchiro's prebuilt 7z; winbox found the source-built DLL the same on every check, so that download is gone.) `BUILD.txt`'s libmpv line names the build. The other libraries are WrapDB wraps in `subprojects/`, built statically (the first setup downloads them). The Wine prefix is `~/.cache/bigscreen-win/wineprefix`, made on first use with no display driver. `build-deps.sh` also needs `cmake`, `ninja` and `7z`.

The zips for a Windows PC: `packaging/windows/build-zip.sh` (it runs itself under `mise exec`) sets up and compiles `build-win` as `debugoptimized` (`BIGSCREEN_WINDOWS_BUILD` overrides; it stops if that folder's `optimization` is `0` or `g`), runs `meson test` under Wine, installs into a staging folder, adds `SDL3.dll` and `libmpv-2.dll`, strips our binaries, and fails if any exe or DLL imports a DLL other than those two and Windows system/UCRT DLLs (`vulkan-1.dll` comes with the GPU driver). It writes `bigscreen-windows-x86_64.zip` (one flat `bigscreen/` folder: both exes, both DLLs, `fonts/`, `README.txt` from `packaging/windows/`, `BUILD.txt`, and `THIRD-PARTY.txt` with `licenses/` from `packaging/windows/third-party.py`), `bigscreen-windows-x86_64-tests.zip` (flat: the bigscreen tests, the product, `fixtures/` (all of `tests/fixtures` but the e2e Python; the build stops if a test exe has a path on the build box compiled in instead of taking it from its environment), `tests.json` from Meson's test list, `run-tests.ps1` for PowerShell 5.1, and `crash.exe <pid>` from `tests/tools/crash_win32.c`, which crashes a process for the hardware checklist and is never in the product zip), `BUILD.txt` and `SHA256SUMS` into `packaging/windows/out/` (`BIGSCREEN_WINDOWS_OUT` overrides), and keeps `pdb/<commit>/bigscreen.pdb` there. `packaging/flatpak/serve.sh` serves that folder under `/windows/` on :8787. The commit in `BUILD.txt` (here and in the Flatpak's) comes from `meson/build-commit.sh`, which every build also runs to stamp the binary: its first log line and `bigscreen --version` give the version, that commit, the build date and the Meson build type, and `build-zip.sh` stops if the exe's commit differs from `BUILD.txt`'s. Installing on the PC is in `docs/install.md`; on the PC, `powershell -ExecutionPolicy Bypass -File <folder>\run-tests.ps1` runs the suite (`-Filter 'test_cli_*'`, `-TimeoutScale 3`), one line per test, logs in `logs\`, exit 0 when all pass.

## Where things go

- `src/core/` — the headless core: all product behaviour, no SDL, GL or libmpv (ADR 0008). See [docs/architecture/core.md](docs/architecture/core.md).
- `src/display/` — the Display Mode Switcher's standalone library (no SDL, no core headers), so the supervisor can link it. See [docs/architecture/display.md](docs/architecture/display.md).
- `src/osfile/` — platform file I/O (`osfile.h`): open for read, open for append, create new, write-temp-then-atomically-replace, remove, sizes, a folder's files with their times (`bs_osfile_list_files`) and a sweep of a killed replace's temp files (`bs_osfile_sweep_temps`), every handle non-inheritable; `mono.h` is the one monotonic clock (`bs_mono_ns`) the Clock port, the loop, the Display and the Player read. See [docs/architecture/osfile.md](docs/architecture/osfile.md).
- `src/platform/` — real port adapters. See [docs/architecture/platform.md](docs/architecture/platform.md).
- `src/ui/` — the Platform Loop and Renderer (SDL3, GL 3.3 via epoxy, HarfBuzz/FreeType, Wayland), in their own static library. See [docs/architecture/ui.md](docs/architecture/ui.md).
- `bigscreen --bench` (ticket 24): `src/ui/bench.c`. See [docs/architecture/bench.md](docs/architecture/bench.md). Headless and dev-box bench runs use `tools/bench-fixture.sh`, the bench library (572 Movies, a 13-card Recently Added Movies row; ticket 250), not the 52-Movie default fixture.
- `src/cli/` — the `bigscreen` binary and its subcommands. See [docs/architecture/cli.md](docs/architecture/cli.md).
- `docs/install.md` — the admin's guide: build, install, alias, autostart, overrides, cage/gamescope, and the Windows zip.
- `packaging/flatpak/` — the Flatpak (manifest, `.desktop` entry, `build-bundle.sh`, `serve.sh`) and the exact commands linuxbox runs; see its `README.md`.
- `packaging/icons/` — `update-icons.sh` and the generated `hicolor/` icon tree (named by the app id).
- `packaging/windows/` — the Windows dependency prefix (`build-deps.sh`), the zips (`build-zip.sh`, the zip's `README.txt`, the test zip's `run-tests.ps1`); output in `out/` (git-ignored).
- `assets/fonts/` — Inter (OFL), installed to `<datadir>/bigscreen/fonts` (beside the exe, `fonts/`, on Windows); `BIGSCREEN_DATA_DIR` overrides where it is looked for. The app icon ("Couch View") is `assets/icon.svg` plus `icon-24.svg`, `icon-small.svg` and `icon-symbolic.svg`; `packaging/icons/update-icons.sh` regenerates `assets/icon.ico` (Windows exe) and `packaging/icons/hicolor/` (Flatpak) from them.
- `tests/core/` — seam 1: the core in-process over the fakes, with real `catalog.db`/`state.db` on temp dirs (`harness.h`). One `test_<area>.c` per area, listed in `tests/meson.build`.
- `tests/cli/` — seam 2: the binary run as a subprocess against a temp `HOME` and `XDG_RUNTIME_DIR` (`cli_harness.h`), with a fake Sonarr/Radarr HTTP server (`fake_source.c`, a thread in the test, started by `cli_source_start`). See [docs/architecture/tests.md](docs/architecture/tests.md#testscli).
- `tests/ui/` — the renderer's pure math (layout, tweens). Drawing is checked by screenshot instead (below).
- `tests/e2e/` — the headless smoke run (`smoke.sh`, Linux only, BT-5): the real binary in a headless `kwin_wayland --virtual` on its own D-Bus session, with its own `HOME`, XDG folders and `XDG_RUNTIME_DIR` in a temp folder (`DISPLAY`, `WAYLAND_DISPLAY` and `DBUS_SESSION_BUS_ADDRESS` unset first, so it never touches the desktop), against `tests/fixtures/serve_sources.py` on a free loopback port, with `BIGSCREEN_DEV_FAKE_PLAYER=1`. See [docs/architecture/tests.md](docs/architecture/tests.md#testse2e).
- `tests/platform/` — the Artwork Pipeline's pure pixel work (resize, crop, blur, the baked backdrop), the display library's marker (`test_display.c`), the shared Display restore policy over a fake backend (`test_display_adapter.c`), and the Win32 backend's pure rules and the shared mode pick (`test_display_mode_rules.c`, every OS), `test_mono_clock.c` (the Clock port and the loop read one clock, every OS). See [docs/architecture/tests.md](docs/architecture/tests.md#testsplatform).
- `tests/fixtures/` — not a test suite: `serve_sources.py`, `radarr/movie.json` (52 Movies), `sonarr_fixture.py` (16 Series built at start-up with air dates around today: Missing, unaired and multi-episode Episodes, specials, Episodes without tvdbIds), and `radarr/art/` + `sonarr/art/` (generated, licence-clean stand-in images; `make_art.py` remakes them) for running the app natively with real-looking data.
- `tests/test.h` — the assert macros (ADR 0007).

## Running it locally

```sh
python3 tests/fixtures/serve_sources.py &          # a fake Sonarr + Radarr on :7878
build/src/cli/bigscreen --config fixture.toml --sync-once   # fill catalog.db headless
build/src/cli/bigscreen --config fixture.toml               # the window
```

(`fixture.toml`: `[sonarr]` and `[radarr]` with `url = "http://127.0.0.1:7878"` and any `api_key`.) The window syncs by itself at start-up (asynchronously) and fetches the art; `--sync-once` does the same headless (catalog and art) and exits. The fixture serves art at `/api/v3/mediacover/...`, varied by Movie id so every path shows (title cards, blurred-poster backdrops, a WebP, a failing download); `--slow-art <ms>` delays each image so the fade-in can be watched, and `--copies N` serves N copies of every Movie for big-library runs (`--copies 40` is 2,080 Movies); `--recent N` gives the first N Movies with a file an Arrival in the last N hours, and `tools/bench-fixture.sh` serves the bench library with `--copies 11 --recent 13`. Dev-only environment variables: `BIGSCREEN_WINDOWED=1`; `BIGSCREEN_OUTPUT=HDMI-A-2` picks the output to switch (default: the only enabled one, else the primary); `BIGSCREEN_SCREENSHOT=out.png` writes the first settled frame and exits; `BIGSCREEN_ACTIONS=down,right,key:Down` sends Actions (or key presses) to the real window once the first frame settles. On its own it then leaves the app running; with `BIGSCREEN_SCREENSHOT` the screenshot is of the next settled frame after them, or of the first frame `BIGSCREEN_SCREENSHOT_DELAY_MS` after them, and the app exits. Without actions the delay counts from the first settled frame, so a screen that settles at once (the Error page, "Getting your library...") still waits. An Action name or `key:Name` is a tap (press and release); `hold:right`/`release:right` and `keydown:Right`/`keyup:Right` send one edge, and `wait:<ms>` sends the rest later (e.g. `select,select,wait:3000,hold:right,wait:1500` plays the first Movie and scrubs), and `repeat` starts the list over on the next frame, logging `round N done` (a soak run, `tests/e2e/soak.sh`). The pointer has `move:<x>:<y>`, `wheel:<notches>:<x>:<y>` and `click:<x>:<y>` (the left button; canvas units, 1920x1080 whatever the window's size; positive notches are up, fractions allowed), and `size:<w>x<h>` resizes a windowed run. After the screenshot the app still runs on until a settled frame is on screen (at most 1 s), so a shot taken mid-motion doesn't leave the window frozen there; the PNG is the frame asked for. To run it without a window on the desktop, start a headless nested KWin on its own D-Bus session, `dbus-run-session -- kwin_wayland --virtual --width 1920 --height 1080 --socket bs-dev --no-lockscreen 9>&- &` (save `$!` and, in a script, `trap 'kill $kwin_pid' EXIT` so the KWin and its D-Bus go when the script ends; if the script holds a lock on fd 9 or uses `flock`, the `9>&-` or `flock -o` keeps the daemons from inheriting it, else a leftover KWin holds the lock for good), and run bigscreen with `WAYLAND_DISPLAY=bs-dev SDL_VIDEO_DRIVER=wayland` (and `DISPLAY` unset); with `KWIN_SCREENSHOT_NO_PERMISSION_CHECKS=1` on the KWin, `spectacle -b -n -f -o shot.png` run with the same `WAYLAND_DISPLAY` and that session's `DBUS_SESSION_BUS_ADDRESS` captures what the compositor shows. `BIGSCREEN_DEV_FAKE_PLAYER=1` plays with `--bench`'s stand-in Player (`src/ui/bench_player.h`) instead of libmpv: no file is opened, the display is never switched, and with the first frame it sends a made-up track list (English audio and subtitles, ten more languages behind "More languages…"), so the Playback Overlay, its Audio and Subtitles buttons and the track picker open on the dev box (ticket 39). The core still checks the file first, so the Movie's path has to map (`[[path_map]]`) to a readable file; any placeholder does. No position is sent, so nothing is marked played. Dev only: never on a real setup.

Before cutting a build that touches `src/ui/player_mpv.c` or the display switch path (`src/core/playback_switch.c`, `src/platform/display_port.c`, the Display backends), run both mpv checks. `tools/check-mpv-dr.sh` (Linux) is the regression check for the direct-rendering deadlock fixed in 3bd465b: with `MPV_RENDER_PARAM_ADVANCED_CONTROL`, software decode on NVIDIA or AMD GL gets its frame buffers from our loop thread with no timeout, so any loop block froze mpv, and the stop at quit was abandoned. It builds `build/` (or takes `--bin`), plays a generated 2160p HEVC 10-bit clip from the fixture library in a headless nested KWin on the NVIDIA GPU through PRIME (else an AMD one; with neither it says "DR can't be exercised here" and exits 77), with `hwdec=no` and one CPU, holds the loop thread at the pre-play display switch (1.5 s, as Windows' synchronous mode change) and just before the closing stop (1 s) with an `LD_PRELOAD` shim (`tools/shim/loop_hold.c`), and quits during playback, 6 rounds; any "didn't finish stopping" or hang (threads dumped with eu-stack) exits 1. On the dev laptop's GTX 1650 8b0a133 abandons 6 of 6 and 3bd465b passes 6 of 6, about a minute each. `tools/check-mpv-wine.sh` plays the same clip to the first frame with the Windows cross build under Wine in a throwaway prefix and checks the quit's stop ends; Wine's Mesa GL never enables DR, so it is a smoke test of the Windows build, not the regression check. Both take the bench lock (`BIGSCREEN_BENCH_LOCK`), keep the clip in `$BIGSCREEN_DR_CACHE` (`--clean-cache` deletes it), and never read your config or media; `--help` lists the options.

## Environment switches

Every `BIGSCREEN_*` variable the code reads (`grep -rhoE 'BIGSCREEN_[A-Z0-9_]+' src | sort -u`). One rule reads them all (`src/platform/switches.c`, the one table of them): unset or empty is the default, `0` is off and anything else is on ("on" means on unless set to `0`, "off" means off unless set to something else); an automatic one (`UPLOAD_THREAD`, `EXP_PREFETCH`) unset or empty lets the code choose; a number or text unset or empty is not set. Every start logs one line, `environment switches: ...`, with each `BIGSCREEN_` variable set (marked `(read as on)` when spelt other than `0` or `1`) and, after `not read by this build:`, any the table doesn't have, such as a removed or misspelt one. `tools/check-switches.sh` (a Meson test on Linux) checks that nothing in `src` calls `getenv` on a `BIGSCREEN_` name outside `switches.c`, that every name read is in the table, and that the table and this one name the same set. The `EXP_` ones are experiments or kill switches for default-on work; they may be renamed or dropped (ticket numbers are in `.scratch/`). Dev aids are for the dev box and tests, not for users.

| Name (`BIGSCREEN_` +) | Default | What it does | Ticket |
|---|---|---|---|
| `DATA_DIR` | next to the binary, then the installed data folder | a data root whose `fonts/` holds the shipped font (Flatpak and dev override) | user-facing |
| `OUTPUT` | the output the window is on | names the Display to switch (dev) | spec, ADR 0006 |
| `WINDOWED` | off | a normal window whatever `[ui] fullscreen` says | dev aid |
| `WINDOW_SIZE` | off | `<w>x<h>`: a fixed-size window of that many framebuffer pixels (implies `WINDOWED`) | dev aid |
| `SCREENSHOT` | off | `<file.png>`: write a frame and exit | dev aid |
| `SCREENSHOT_DELAY_MS` | short | wait this long before the shot | dev aid |
| `ACTIONS` | off | `down,right,...`: Actions sent to the UI before the shot | dev aid |
| `KEYS_INJECT` | off | `Name:code,...`: synthetic key presses for the `keys` viewer | dev aid, 36 |
| `DEV_FAKE_PLAYER` | off | a stand-in Player with made-up tracks | dev aid, 39/41 |
| `DEBUG_EDGE_ZONES` | off | tints the edge-scroll zones | dev aid, 47 |
| `BENCH_JSON` | `./bigscreen-bench.json` | where `--bench` writes its JSON | bench, 24 |
| `BENCH_SHORT`, `BENCH_LAYERS`, `BENCH_TRACE`, `BENCH_DRIVER_BASELINE` | off | `--bench` knobs: quarter-length script, GPU time per layer, per-frame trace file, stored CPU baseline | bench, 24 |
| `BENCH_STANDBY_S`, `BENCH_STANDBY_GRACE_S`, `BENCH_DPMS` | off | `--bench` standby phase (seconds, grace, turn the display off during it; `BENCH_DPMS=1` alone skips standby, set `BENCH_STANDBY_S` too) | bench, 24 |
| `BENCH_CAPACITY` | off | the GPU-clock capacity diagnostic | bench, 60 |
| `UPLOAD_THREAD` | on Linux, off Windows | art uploads on their own thread rather than the loop's pump | 27 |
| `ART_FIT` | on | art fitted to its drawn size (kill switch) | 27 |
| `DWM_FLUSH` | on when composited (Windows) | `DwmFlush` after each swap | W13/W14 |
| `FRAMES_IN_FLIGHT`, `PRESENTATION` | 1 / off | Wayland pacing flags | 24 |
| `EXP_ART_STORE` | `files` | art as files, `sqlite` or `pack` | 37b |
| `EXP_AUDIO_AFTER_HOLD` | off | wait for the HDMI PCM to close before mode sets (6 s) | 52 |
| `EXP_PREFETCH` | on at or below 1.25x 1080p | direction-aware prefetch | 31 |
| `EXP_PROGRAM_CACHE`, `EXP_GLYPH_PREWARM`, `EXP_LATE_PADS`, `EXP_DISPLAY_BESIDE` | on | performance work; `=0` turns each off | 27, perf |
| `EXP_MPV_PRELOAD` | on | libmpv opened on its own thread once the first screen is up, not by the first Play on the loop thread; `=0` as before | 226 |
| `EXP_PREMIX_MIN` | 1.5 | premix area threshold (1 = as before) | perf |
| `EXP_TIMER_RES` | off | Windows 1 ms timer resolution back on | research 6 |

## Controllers and Steam Input

The pad layout is fixed (Xbox): d-pad and left stick move, A selects (on press), B goes back, Y and ☰ open the Menu, View opens Search (on release; held 500 ms it shows the keys overlay), X deletes in Search, LB/RB page (a screen of cards, the Season on a Series page, ±60 s and the fast scrub in playback), LT/RT jump a letter in the grids or a chapter in playback. Any number of pads, keyboards, remotes and mice work at once. A pad only drives bigscreen while its window has focus (SDL's default).

With Steam running, Steam Input may present a real pad twice: the pad itself and Steam's virtual pad, so every press counts double. SDL already skips Steam's virtual pad for apps Steam didn't launch; if doubling still shows, either list the device in `SDL_GAMECONTROLLER_IGNORE_DEVICES` (e.g. `flatpak override --user --env=SDL_GAMECONTROLLER_IGNORE_DEVICES=0x28de/0x11ff io.github.ctcherry.bigscreen`; SDL honours it), or turn Steam Input off for that controller, and check that Steam's Desktop Layout isn't also turning the pad into mouse and keyboard input while bigscreen is in front.

## On linuxbox

Builds reach linuxbox only as a Flatpak bundle: `packaging/flatpak/build-bundle.sh` builds it on the dev box and `packaging/flatpak/serve.sh` serves it on port 8787. [`packaging/flatpak/README.md`](packaging/flatpak/README.md) has the download, install, `--check` and launch commands, and explains where the Flatpak keeps its files.
