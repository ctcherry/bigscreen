# Environment switches

Every `BIGSCREEN_*` variable the code reads (`grep -rhoE 'BIGSCREEN_[A-Z0-9_]+' src | sort -u`). One rule reads them all (`src/platform/switches.c`, the one table of them): unset or empty is the default, `0` is off and anything else is on ("on" means on unless set to `0`, "off" means off unless set to something else); an automatic one (`UPLOAD_THREAD`, `EXP_PREFETCH`) unset or empty lets the code choose; a number or text unset or empty is not set. Every start logs one line, `environment switches: ...`, with each `BIGSCREEN_` variable set (marked `(read as on)` when spelt other than `0` or `1`) and, after `not read by this build:`, any the table doesn't have, such as a removed or misspelt one. `tools/check-switches.sh` (a Meson test on Linux) checks that nothing in `src` calls `getenv` on a `BIGSCREEN_` name outside `switches.c`, that every name read is in the table, and that the table and this one name the same set. The `EXP_` ones are experiments or kill switches for default-on work; they may be renamed or dropped (ticket numbers are in `.scratch/`). Dev aids are for the dev box and tests, not for users. Only `DATA_DIR` and `EXP_AUDIO_AFTER_HOLD` are meant for a Household's own machine (see [install.md](install.md)); pass them to the Flatpak with `flatpak override --user --env=NAME=value io.github.ctcherry.bigscreen`.

| Name (`BIGSCREEN_` +) | Default | What it does | Ticket |
|---|---|---|---|
| `DATA_DIR` | next to the binary, then the installed data folder | a data root whose `fonts/` holds the shipped font (Flatpak and dev override) | user-facing |
| `OUTPUT` | Linux: the only enabled output, else the primary; Windows: the one the window is on, else the primary | names the Display to switch (dev) | spec, ADR 0006 |
| `WINDOWED` | off | a normal window whatever `[ui] fullscreen` says | dev aid |
| `WINDOW_SIZE` | off | `<w>x<h>`: a fixed-size window of that many framebuffer pixels (implies `WINDOWED`) | dev aid |
| `SCREENSHOT` | off | `<file.png>`: write a frame and exit | dev aid |
| `SCREENSHOT_DELAY_MS` | unset: the next settled frame | shoot the first frame this many ms after the `ACTIONS` (or after the first settled frame) | dev aid |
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
| `EXP_AUDIO_AFTER_HOLD` | off | before a mode change, close the HDMI audio device (PipeWire suspends idle outputs) or wait for it: 1 waits up to 6 s, a number above 1 is that wait in ms (at most 60000) | 52 |
| `EXP_PREFETCH` | on at or below 1.25x 1080p | direction-aware prefetch | 31 |
| `EXP_HDR_DESKTOP` | the desktop's own HDR state | HDR output: 1 treats the window's output as in HDR and 0 as SDR, whatever Plasma says (a nested KWin has no HDR output) | dev aid, hdr-output |
| `EXP_PROGRAM_CACHE`, `EXP_GLYPH_PREWARM`, `EXP_LATE_PADS`, `EXP_DISPLAY_BESIDE` | on | performance work; `=0` turns each off | 27, perf |
| `EXP_MPV_PRELOAD` | on | libmpv opened on its own thread once the first screen is up, not by the first Play on the loop thread; `=0` as before | 226 |
| `EXP_PREMIX_MIN` | 1.5 | premix area threshold (1 = as before) | perf |
| `EXP_TIMER_RES` | off | Windows 1 ms timer resolution back on | research 6 |
