<img src="assets/icon.svg" width="64" height="64" alt="">

# bigscreen

Created in [T3 Code](https://t3.codes).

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
  - `ports.h` — the five ports. To extend one, append a member, then update its real adapter in `src/platform/` and its fake in `tests/core/fakes.c`.
  - `tunables.h` — every code-only constant. Config keys live in `config.c` (with a commented line in `config_template.c`).
  - `core.h` — the seam: `bs_core_on_action`, `bs_core_model`, `bs_core_next_deadline_ms`/`bs_core_tick`. `action.h` lists the 22 Actions; `screen_model.h` is the plain-data Screen Model the renderer and tests read.
  - `catalog_sync.c` — Catalog Sync (fetch, then one transaction over `catalog.db` + `state.db`). `library.c` — Library Rules, pure queries; screens get their data only from here.
  - `screens/` — one file per screen, `bs_screen_<name>`, registered with one `BS_SCREEN(<name>)` line in `screens/screen_list.h`. The renderer and Menu entries are meant to follow the same pattern.
  - `sources/` — the Catalog Source clients: `client.c` (the shared GET helper and its failure sentences), with `sonarr.c`/`radarr.c` as thin adapters that own each API version, and record parsers such as `radarr_movie.c`. Callers never build Sonarr/Radarr URLs themselves.
  - `path_map.c` — Path Mapping, a pure function used by every caller that turns a Catalog Source path into a Media Share path.
  - `store/` — SQLite. Schema changes are new entries at the end of `catalog_migrations.c` or `state_migrations.c`, with the next version number. Never edit one that has shipped. `state.db` is attached to the catalog connection as `state`, so table names must be unique across both. `catalog.c`/`state.c` hold the writes.
- `src/platform/` — real port adapters. Heavy ones (libcurl, libmpv, Wayland, SDL) get their own static library so core tests never link them.
- `src/ui/` — the Platform Loop and Renderer (SDL3, GL 3.3 via epoxy, HarfBuzz/FreeType, Wayland), in their own static library. It reads only `bs_core_model()`.
  - `loop.c` — the ADR 0004 loop; `bs_ui_wake()` (in `ui.h`) is how worker threads wake it. `pacer.c` — the Wayland frame-callback pacing. `keys.c` — the minimal key → Action table until ticket 22.
  - `renderer.c` — screen fade-in and dispatch; presentation tweens (`tween.c`) live here, behavioural timers stay in the core. `gfx.c` — the batch drawer (SDF rounded rects, focus ring, glyphs). `text.c` — shaping and the glyph atlas. `grid_layout.c` — pure layout math on the 1920×1080 canvas.
  - `screens/` — one painter per core screen, `bs_painter_<name>`, picked up from `core/screens/screen_list.h` (a new core screen doesn't link until it has one).
- `src/cli/` — the `bigscreen` binary and its subcommands. A plain launch opens the window; `--check`, `paths` and `--sync-once` never start SDL.
- `assets/fonts/` — Inter (OFL), installed to `<datadir>/bigscreen/fonts`; `BIGSCREEN_DATA_DIR` overrides where it is looked for.
- `tests/core/` — seam 1: the core in-process over the fakes, with real `catalog.db`/`state.db` on temp dirs (`harness.h`). One `test_<area>.c` per area, listed in `tests/meson.build`.
- `tests/cli/` — seam 2: the binary run as a subprocess against a temp `HOME` (`cli_harness.h`), with a fake Sonarr/Radarr HTTP server (`fake_source.py`, started by `cli_source_start`).
- `tests/ui/` — the renderer's pure math (layout, tweens). Drawing is checked by screenshot instead (below).
- `tests/fixtures/` — not a test suite: `serve_sources.py` and `radarr/movie.json` (52 Movies) for running the app natively with real-looking data.
- `tests/test.h` — the assert macros (ADR 0007).

## Running it locally

```sh
python3 tests/fixtures/serve_sources.py &          # a fake Sonarr + Radarr on :7878
build/src/cli/bigscreen --config fixture.toml --sync-once   # fill catalog.db headless
build/src/cli/bigscreen --config fixture.toml               # the window
```

(`fixture.toml`: `[sonarr]` and `[radarr]` with `url = "http://127.0.0.1:7878"` and any `api_key`.) Until ticket 05 makes HTTP asynchronous, the window shows the local catalog and doesn't sync. Dev-only environment variables: `BIGSCREEN_WINDOWED=1`; `BIGSCREEN_SCREENSHOT=out.png` writes the first settled frame and exits; `BIGSCREEN_ACTIONS=down,right,key:Down` sends Actions (or key presses) once the first frame settles, and the screenshot is then of the next settled frame, or of the first frame `BIGSCREEN_SCREENSHOT_DELAY_MS` after them.
