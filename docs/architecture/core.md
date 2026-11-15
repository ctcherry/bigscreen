# src/core/: the headless core

- `ports.h` — the six ports.
  To extend one, append a member, then update its real adapter in `src/platform/` and its fake in `tests/core/fakes.c`.
- `input_mapper.c` — the Input Mapper: the default key tables, `[keys]` rules and validation (`bs_input_check_keys`, also run by the startup checks), bigscreen's own repeat and the long-press on select (and on the pad's View, which holds search: a hold is `show_help`).
  A key's name is SDL's for its unshifted keycode (SDL 3.4 puts that in key events, so Shift+/ is "/"); `keys.c` also passes what the key gives with Shift or AltGr from the layout (`typed`, "?"), and a binding of that name wins, except where text is typed.
  `bs_core_on_key` feeds it raw keys; its deadlines are folded into `bs_core_next_deadline_ms`.
  Names compare ignoring case, spaces, `_` and `-`, with X11 aliases (`KP_Enter`).
  `bs_input_set_key_name_known` is the hook the binary backs with SDL's name table and tests fake.
- `pad_mapper.c` — the pad half of the Input Mapper: the fixed Xbox layout, the left stick's 50%/35% thresholds and dominant axis, the triggers, from raw pad events.
  `device_input.c` — `bs_core_on_pad`, `bs_core_on_mouse` and `bs_core_focus`: what pad intents and mouse clicks, wheel and hover do on the screen that is up (held buttons go through `bs_core_on_held_action` for the repeat).
  Screens that the mouse can focus implement `bs_screen_ops.on_focus`.
- `help.c` — the keys overlay's content (Windows ticket 36): rows of Actions with the keys bound now (`bs_input_mapper_keys_for`), named as a person reads them, grouped navigation, playback and the app.
  The core opens it on `show_help` (? or F1) over any screen without touching the stack, takes every input while it is open (a press it took keeps its release from the screen beneath), closes it on Back, `show_help`, a click or `BS_HELP_TIMEOUT_MS` on the Clock, and turns `wants_text` off while it shows; `ui/help_overlay.c` draws the model's `help` over everything.
- `tunables.h` — the code-only constants of the core: Library Rules, playback (including the hung-share waits, the early-end margin and the Resume Point save interval), the Display Mode Switcher, input, sync and the like.
  Presentation constants of the UI (drawing sizes, animation times) stay with their modules in `src/ui/`.
  Config keys live in `config.c` (with a commented line in `config_template.c`).
- `core.h` — the seam: `bs_core_on_action`, `bs_core_model`, `bs_core_next_deadline_ms`/`bs_core_tick`.
  `action.h` lists the 22 Actions; `screen_model.h` is the plain-data Screen Model the renderer and tests read.
- `catalog_sync.c` — Catalog Sync: the core starts the fetch through the HTTP port's asynchronous `start`, and parses and commits the answer (`bs_core_on_http_response`) in one transaction over `catalog.db` + `state.db`.
  Radarr is one `/movie` call; Sonarr is `/series`, then `/episode` for each Series whose statistics changed, parsed as each answer arrives and committed together once all are in.
  The schedules are in `core.c` (ticket 17): per source, a full sweep at startup when the last one (`last_full_sweep_<source>` in `catalog.db`'s `store_info`) is older than `full_sweep_interval`, else a light sync; a quick check (`history/since`) every `quick_check_interval` that escalates to a light sync when it finds an import, deletion or rename; a full sweep (every Series' Episodes) every `full_sweep_interval`; Refresh catalog in the Home Menu; a failure is retried at the next scheduled check.
  With nothing ever synced, `screens/library_wait.c` ("Getting your library…", and its failed variant with Try again / Quit, retrying every 30 s) stands in for Home until Movies and the Series list are in.
  `artwork.c` — what image handles mean, and which art the core asks the Artwork port for (and forgets) after each sync.
  `search_index.c` — the Search Index (normalised main, alternate and original titles; prefix matching and ranking), used by `screens/search.c`.
  `library.c` — Library Rules, pure queries (including the Watch State read, a Series' Episodes with their Missing/unaired status, and Next Up, `bs_next_up_index`); screens get their data only from here.
- `screens/` — one file per screen, `bs_screen_<name>`, registered with one `BS_SCREEN(<name>)` line in `screens/screen_list.h`.
  A screen whose ops set `overlay` (the Menu, Exit confirm) is drawn over the screen beneath, dimmed; that screen keeps building `sections`/`info`, and the overlay's own sections, focus and title go to the model's `overlay` part.
  Back pops one level when the top screen doesn't use it.
- `menu.c` — the Menu's contents as a table of rows (label, subject kinds, predicate, handler).
  Later tickets append rows; the Menu Action opens `screens/menu.c` for the focused item, or the page's own Title.
- `sources/` — the Catalog Source clients: `client.c` (the shared GET helper and its failure sentences), with `sonarr.c`/`radarr.c` as thin adapters that own each API version, and record parsers (`radarr_movie.c`, `sonarr_series.c`, sharing `record_json.c`).
  Callers never build Sonarr/Radarr URLs themselves.
- `path_map.c` — Path Mapping, a pure function used by every caller that turns a Catalog Source path into a Media Share path.
- `playback.c` — the Playback Controller over the Player port: Play (Path Mapping, a probe through the fs port, a paused load, unpause on the first frame), Resume Point saves and the watched mark; `screens/playback.c` is its screen.
  Stopping asks first (ticket 68): Back with nothing open for it to close (the overlay, the track picker), or the stop key (MediaStop, Cancel), while playing or paused pauses and opens "Stop watching?" over the film, the Exit dialog's screen (`screens/exit_confirm.c` with `BS_CONFIRM_STOP`) with Keep watching focused and Stop beside it; OK on Keep watching, Back or Play closes it and plays on if it paused, Stop stops as before, and the display doesn't change until then.
  The Next Episode countdown holds while it is up.
  Back while starting or in the display-switch hold still stops at once, and the end of the file, Auto-play, a failure, 30 min paused and closing never ask.
  `watch_rules.c` — the pure Watch State rules it applies (2 min / 5% minimum, threshold, resume 5 s back).
  The 5 s rewind is intended (`BS_RESUME_REWIND_MS` in `tunables.h`, applied in `bs_watch_start_ms`): Resume starts 5 s before the Resume Point so the viewer catches the moment they left, and the `play` log line gives both (`from 595000 ms (Resume Point 600000 ms, 5 s back)`).
  `playback_switch.c` — the display mode switch and hold (switch through the Display port when the frame rate doesn't match, hold for the config's re-lock delay from `applied()`, then `display-fps-override` and unpause; restore at the end; a rate the Display has no mode at is followed by the next that also plays the content evenly, 50 Hz for 25 fps), with the pure rate rules in `display_rules.c`.
  Ticket 52's experiment, off by default: `BIGSCREEN_EXP_AUDIO_AFTER_HOLD=1` (the Player port's `audio_release_ms`, 6000; a number above 1 is the wait in ms) asks no mode change until that long after audio last played, since PipeWire keeps the HDMI PCM running 5 s after the last stream stops: the restore after Stop or the end of a film waits (closing doesn't), and a switch right after a film holds first. mpv loaded paused keeps the device closed through the hold, so Play needs nothing.
  Ticket 52c: with the Player port's optional `release_audio` every mode change first asks the Player to close the device and goes ahead on its `BS_PLAYER_AUDIO_RELEASED` answer, `audio_release_ms` staying as the cap and as the rule when the answer is "couldn't"; the libmpv adapter waits for mpv's `audio-out-params` to go empty (or mpv to pause), then `src/ui/audio_sink_pulse.c` (libpulse, optional in Meson, `audio_sink_none.c` without it and on Windows) waits up to 250 ms for no sink to be RUNNING and suspends every IDLE one (`pa_context_suspend_sink_by_index`, pipewire-pulse only), which closes the PCM about 40 ms after Stop.
  Each film's AO opening logs `audio out:` (driver, layout, the decoder's layout and, on Linux, each HDMI ELD's speakers from `/proc/asound`, `src/ui/hdmi_eld*.c`), and a changed ELD is logged again when audio starts.
  `playback_loss.c` — Display loss: the Display port reports the Display gone and back by name; after a 2 s grace (`BS_DISPLAY_LOSS_GRACE_MS`; removals during a switch or restore in flight or its Settle hold are ignored) playback pauses, the switch ends with the marker kept and the window counts as hidden (`display_gone` in the Screen Model); on return the backstop runs against the marker, and play switches again.
  A Display that comes back inside the grace at another mode, or whose mode changes under us while a film's switch is in force (ticket 241, after Settle if one is running, at most `BS_DISPLAY_MODE_RESWITCH_MAX` times per file, then mpv is told the rate), is switched again with a paused hold until the answer and Settle (a failed ask counts toward the limit).
  Ticket 260: a playing film is paused before the switch is asked (on Windows the switch blocks inside the request for a second or more), and after the hold it stays paused, with the Playback Overlay up, until Play; Play resumes it with nothing more asked of the Display. So after a switch again (on Windows, a TV power cycle behind an AVR) the film stays paused until Play. A first start's hold isn't paused and starts as usual; an ask that fails leaves the film paused with no hold.
  The controller's files share `playback_internal.h`.
- `store/` — SQLite.
  Schema changes are new entries at the end of `catalog_migrations.c` or `state_migrations.c`, with the next version number.
  Never edit one that has shipped.
  `state.db` is attached to the catalog connection as `state`, so table names must be unique across both.
  `catalog.c`/`state.c` hold the writes (`state.c` also the manual marks, through `bs_core_mark_watched`).
