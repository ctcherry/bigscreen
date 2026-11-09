<img src="assets/icon.svg" width="64" height="64" alt="">

# bigscreen

Created in [T3 Code](https://t3.codes).

Household admin: [installing on linuxbox](docs/install.md).

## Building and testing

```sh
mise exec -- meson setup build        # first time; downloads tomlc17
ninja -C build
mise exec -- meson test -C build      # all tests; --suite core, cli or ui for one
```

Warnings are errors in the default (dev) build. For a sanitizer run:
`mise exec -- meson setup build-asan -Db_sanitize=address,undefined`.

## Where things go

- `src/core/` — the headless core: all product behaviour, no SDL, GL or libmpv (ADR 0008).
  - `ports.h` — the six ports. To extend one, append a member, then update its real adapter in `src/platform/` and its fake in `tests/core/fakes.c`.
  - `input_mapper.c` — the Input Mapper: the default key tables, `[keys]` rules and validation (`bs_input_check_keys`, also run by the startup checks), bigscreen's own repeat and the long-press on select. `bs_core_on_key` feeds it raw keys; its deadlines are folded into `bs_core_next_deadline_ms`. Names compare ignoring case, spaces, `_` and `-`, with X11 aliases (`KP_Enter`). `bs_input_set_key_name_known` is the hook the binary backs with SDL's name table and tests fake.
  - `tunables.h` — every code-only constant. Config keys live in `config.c` (with a commented line in `config_template.c`).
  - `core.h` — the seam: `bs_core_on_action`, `bs_core_model`, `bs_core_next_deadline_ms`/`bs_core_tick`. `action.h` lists the 22 Actions; `screen_model.h` is the plain-data Screen Model the renderer and tests read.
  - `catalog_sync.c` — Catalog Sync: the core starts the fetch through the HTTP port's asynchronous `start`, and parses and commits the answer (`bs_core_on_http_response`) in one transaction over `catalog.db` + `state.db`. Radarr is one `/movie` call; Sonarr is `/series`, then `/episode` for each Series whose statistics changed, parsed as each answer arrives and committed together once all are in. The schedules are in `core.c` (ticket 17): per source, a full sweep at startup when the last one (`last_full_sweep_<source>` in `catalog.db`'s `store_info`) is older than `full_sweep_interval`, else a light sync; a quick check (`history/since`) every `quick_check_interval` that escalates to a light sync when it finds an import, deletion or rename; a full sweep (every Series' Episodes) every `full_sweep_interval`; Refresh catalog in the Home Menu; a failure is retried at the next scheduled check. With nothing ever synced, `screens/library_wait.c` ("Getting your library…", and its failed variant with Try again / Quit, retrying every 30 s) stands in for Home until Movies and the Series list are in. `artwork.c` — what image handles mean, and which art the core asks the Artwork port for (and forgets) after each sync. `search_index.c` — the Search Index (normalised main, alternate and original titles; prefix matching and ranking), used by `screens/search.c`. `library.c` — Library Rules, pure queries (including the Watch State read, a Series' Episodes with their Missing/unaired status, and Next Up, `bs_next_up_index`); screens get their data only from here.
  - `screens/` — one file per screen, `bs_screen_<name>`, registered with one `BS_SCREEN(<name>)` line in `screens/screen_list.h`. A screen whose ops set `overlay` (the Menu, Exit confirm) is drawn over the screen beneath, dimmed; that screen keeps building `sections`/`info`, and the overlay's own sections, focus and title go to the model's `overlay` part. Back pops one level when the top screen doesn't use it.
  - `menu.c` — the Menu's contents as a table of rows (label, subject kinds, predicate, handler). Later tickets append rows; the Menu Action opens `screens/menu.c` for the focused item, or the page's own Title.
  - `sources/` — the Catalog Source clients: `client.c` (the shared GET helper and its failure sentences), with `sonarr.c`/`radarr.c` as thin adapters that own each API version, and record parsers (`radarr_movie.c`, `sonarr_series.c`, sharing `record_json.c`). Callers never build Sonarr/Radarr URLs themselves.
  - `path_map.c` — Path Mapping, a pure function used by every caller that turns a Catalog Source path into a Media Share path.
  - `playback.c` — the Playback Controller over the Player port: Play (Path Mapping, a probe through the fs port, a paused load, unpause on the first frame), Resume Point saves and the watched mark; `screens/playback.c` is its screen. `watch_rules.c` — the pure Watch State rules it applies (2 min / 5% minimum, threshold, resume 5 s back). `playback_switch.c` — the display mode switch and hold (switch through the Display port when the frame rate doesn't match, hold for the config's re-lock delay from `applied()`, then `display-fps-override` and unpause; restore at the end), with the pure rate rules in `display_rules.c`. The controller's files share `playback_internal.h`.
  - `store/` — SQLite. Schema changes are new entries at the end of `catalog_migrations.c` or `state_migrations.c`, with the next version number. Never edit one that has shipped. `state.db` is attached to the catalog connection as `state`, so table names must be unique across both. `catalog.c`/`state.c` hold the writes (`state.c` also the manual marks, through `bs_core_mark_watched`).
- `src/display/` — the Display Mode Switcher's Wayland side as a standalone library over libwayland-client only (no SDL, no core headers), so the supervisor can link it: backend from the registry (`kde_output_management_v2`, else `zwlr_output_manager_v1`, else none), outputs and modes, mode requests with their `applied()`/`failed()`, and the marker (`marker.h`, ADR 0006). The protocol XML is vendored in `protocols/` and run through `wayland-scanner` by Meson.
- `src/platform/` — real port adapters. Heavy ones (libcurl, libmpv, Wayland, SDL) get their own static library so core tests never link them.
  - `net_curl.c` — the one network thread (libcurl multi), shared by `http_curl.c` (the HTTP port: synchronous `get` for CLI-only paths, asynchronous `start` for the app) and the Artwork Pipeline.
  - `display_port.c` — the Display port over `src/display/`: its own Wayland connection, a watcher thread that wakes the loop, the marker written before every switch and deleted after a restore, a leftover one restored at start-up and at exit.
  - `artwork.c` — the real Artwork port: workers that fetch originals through mediacover, decode them (`art_codec.c`: scaled JPEG, WebP, PNG), resize and bake the variants (`art_image.c`, pure and unit-tested), make title cards (`art_titlecard.c`), and write them to `$XDG_CACHE_HOME/bigscreen/art/` named after the handle (`bs_art_variant_path`).
- `src/ui/` — the Platform Loop and Renderer (SDL3, GL 3.3 via epoxy, HarfBuzz/FreeType, Wayland), in their own static library. It reads only `bs_core_model()`.
  - `loop.c` — the ADR 0004 loop; `bs_ui_wake()` (in `ui.h`) is how worker threads wake it. `workers.c` — what the loop drains when woken (HTTP answers and Player events into the core, finished art into the renderer). `player_mpv.c` — the Player port over libmpv's render API; while the playback screen shows video the loop renders mpv's frame under the UI every vsync and reports each swap. `pacer.c` — the Wayland frame-callback pacing. `keys.c` — captures an SDL key event as a raw key (name, kernel code) for the core's Input Mapper. `keys_viewer.c` — the `bigscreen keys` window.
  - `renderer.c` — screen fade-in and dispatch; presentation tweens (`tween.c`) live here, behavioural timers stay in the core. `gfx.c` — the batch drawer (SDF rounded rects, focus ring, glyphs). `text.c` — shaping and the glyph atlas. `grid_layout.c` — pure layout math on the 1920×1080 canvas. `textures.c` — the art texture cache, keyed by image handle: loader threads decode the cached variants, uploads run at the start of each frame under a budget (2 ms while animating), painters get what they draw and prefetch what's near, and far-off textures are dropped.
  - `screens/` — one painter per core screen, `bs_painter_<name>`, picked up from `core/screens/screen_list.h` (a new core screen doesn't link until it has one). Overlay painters read `model->overlay`; the renderer dims what's beneath.
  - `backdrop.c` — the page backdrop's cross-fade (fanart, else the blurred poster), a pure state machine unit-tested in `tests/ui/`; `backdrop_draw.c` draws it. `info_area.c` — the clearlogo-or-title, details line and overview, for any page that shows a Title's information area.
- `src/cli/` — the `bigscreen` binary and its subcommands. A plain launch opens the window; `--check`, `paths`, `keys` (a window that shows each press: key name, kernel code, Action, a `[keys]` line to paste; takes no lock; media keys and the Search key may be grabbed by Plasma and never reach bigscreen there, so OK, Space and `/` cover them), `display-modes` (the outputs and modes the switcher sees, and any leftover marker; read-only) and `--sync-once` never start SDL.
  - `supervisor.c` — the Supervisor (ADR 0006), libc and `src/display/` only. A plain launch runs it from `main.c` before anything initialises SDL, GL or libmpv. It takes the single-instance lock (`$XDG_RUNTIME_DIR/bigscreen.lock`, or `$XDG_RUNTIME_DIR/app/$FLATPAK_ID/` in the Flatpak) and opens `bigscreen.sock` beside it, or hands a second launch's raise (and its `XDG_ACTIVATION_TOKEN`) to the running app and exits 0. Then it forks: the child is the app, the parent forwards SIGTERM/SIGINT/SIGHUP, waits, puts back a leftover display-mode marker, and exits with the child's status. The CLI commands never fork or lock. The app side is `platform/raise_listener.c` (accepts on the socket, wakes the loop) and `ui/raise.c` (xdg-activation with the token, then `SDL_RaiseWindow`).
- `docs/install.md` — the admin's guide: build, install, alias, autostart, overrides, cage/gamescope.
- `packaging/flatpak/` — the Flatpak (manifest, `.desktop` entry, icon, `build-bundle.sh`, `serve.sh`) and the exact commands linuxbox runs; see its `README.md`.
- `assets/fonts/` — Inter (OFL), installed to `<datadir>/bigscreen/fonts`; `BIGSCREEN_DATA_DIR` overrides where it is looked for.
- `tests/core/` — seam 1: the core in-process over the fakes, with real `catalog.db`/`state.db` on temp dirs (`harness.h`). One `test_<area>.c` per area, listed in `tests/meson.build`.
- `tests/cli/` — seam 2: the binary run as a subprocess against a temp `HOME` and `XDG_RUNTIME_DIR` (`cli_harness.h`), with a fake Sonarr/Radarr HTTP server (`fake_source.py`, started by `cli_source_start`). `test_cli_supervisor.c` runs the real Supervisor around a fake app (`fake_supervised_app.c`) in the background (`cli_spawn`).
- `tests/ui/` — the renderer's pure math (layout, tweens). Drawing is checked by screenshot instead (below).
- `tests/platform/` — the Artwork Pipeline's pure pixel work (resize, crop, blur, the baked backdrop), and the display library's marker and mode picking (`test_display.c`). The adapter itself is covered end to end by `test_cli_launch` (`--sync-once` fetching art from the fake source).
- `tests/fixtures/` — not a test suite: `serve_sources.py`, `radarr/movie.json` (52 Movies), `sonarr_fixture.py` (16 Series built at start-up with air dates around today: Missing, unaired and multi-episode Episodes, specials, Episodes without tvdbIds), and `radarr/art/` + `sonarr/art/` (generated, licence-clean stand-in images; `make_art.py` remakes them) for running the app natively with real-looking data.
- `tests/test.h` — the assert macros (ADR 0007).

## Running it locally

```sh
python3 tests/fixtures/serve_sources.py &          # a fake Sonarr + Radarr on :7878
build/src/cli/bigscreen --config fixture.toml --sync-once   # fill catalog.db headless
build/src/cli/bigscreen --config fixture.toml               # the window
```

(`fixture.toml`: `[sonarr]` and `[radarr]` with `url = "http://127.0.0.1:7878"` and any `api_key`.) The window syncs by itself at start-up (asynchronously) and fetches the art; `--sync-once` does the same headless (catalog and art) and exits. The fixture serves art at `/api/v3/mediacover/...`, varied by Movie id so every path shows (title cards, blurred-poster backdrops, a WebP, a failing download); `--slow-art <ms>` delays each image so the fade-in can be watched, and `--copies N` serves N copies of every Movie for big-library runs (`--copies 40` is 2,080 Movies). Dev-only environment variables: `BIGSCREEN_WINDOWED=1`; `BIGSCREEN_OUTPUT=HDMI-A-2` picks the output to switch (default: the only enabled one, else the primary); `BIGSCREEN_SCREENSHOT=out.png` writes the first settled frame and exits; `BIGSCREEN_ACTIONS=down,right,key:Down` sends Actions (or key presses) once the first frame settles, and the screenshot is then of the next settled frame, or of the first frame `BIGSCREEN_SCREENSHOT_DELAY_MS` after them. An Action name or `key:Name` is a tap (press and release); `hold:right`/`release:right` and `keydown:Right`/`keyup:Right` send one edge, and `wait:<ms>` sends the rest later (e.g. `select,select,wait:3000,hold:right,wait:1500` plays the first Movie and scrubs).

## On linuxbox

Builds reach linuxbox only as a Flatpak bundle: `packaging/flatpak/build-bundle.sh` builds it on the dev box and `packaging/flatpak/serve.sh` serves it on port 8787. [`packaging/flatpak/README.md`](packaging/flatpak/README.md) has the download, install, `--check` and launch commands, and explains where the Flatpak keeps its files.
