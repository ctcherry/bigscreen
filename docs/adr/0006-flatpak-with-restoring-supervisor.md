# Ship as a Flatpak, with a supervisor process that restores the display

bigscreen ships only as a Flatpak on `org.freedesktop.Platform` (26.08). The Flatpak builds its own libmpv and FFmpeg, as Flathub's `io.mpv.Mpv` does, and decodes through the VA-API Intel extension. We chose this over a self-contained folder built in a Fedora distrobox. On linuxbox the Flatpak route already gave zero-copy `vaapi` for H.264, HEVC Main10 and Dolby Vision P7, while hardware decode in a distrobox was never checked, and Bazzite discourages installing onto the host with rpm-ostree. The Flatpak is built on the dev machine and installed `--user` from a bundle by hand, not from Flathub.

Inside the sandbox, the `bigscreen` binary forks at startup, before SDL, GL or libmpv are loaded. The parent is a tiny supervisor that links only `libwayland-client`. When the app process exits for any reason, including a crash inside libmpv (which ADR 0005 accepted takes the app down), the supervisor puts the display back to the refresh rate it had before the last switch.

## Consequences

- The sandbox grants exactly: the Wayland socket plus fallback X11, `dri`, PulseAudio/PipeWire, network, `/var/mnt` read-only, `/dev/input` (for the evdev pad watcher, ADR 0004), and `xdg-config/bigscreen`, `xdg-cache/bigscreen` and `xdg-data/bigscreen`. Config and data therefore stay at their XDG paths instead of moving under `~/.var/app`. A Media Share mounted outside `/var/mnt` needs a `flatpak override`.
- Before every refresh-rate switch, the app writes the original mode to a marker in `~/.cache/bigscreen`. The supervisor restores the mode from that marker after any exit. The next start checks the marker too, as a backstop for when the supervisor itself was killed.
- The supervisor never restarts the app. It also holds the single-instance lock, so a second launch raises the running window and exits.
- Was unverified: whether KWin keeps a mode applied over `kde_output_management_v2` after the client disconnects. If KWin reverts it on its own, the restore does nothing and no harm is done.
  - **Answered on linuxbox (2026-11-11, KDE Plasma on Bazzite):** KWin *keeps* the mode. It still showed 23.98 Hz 6 s after the app was killed. So the supervisor's restore and the next-start backstop are what bring the display back, and both passed (0.37 s, and before the window opened).

## Amendment: where the sandboxed files live, and the launch wrapper

Checked while building the dev bundle (ticket 26, flatpak 1.18). Flatpak points `XDG_CONFIG_HOME`, `XDG_CACHE_HOME` and `XDG_DATA_HOME` at `~/.var/app/io.github.ctcherry.bigscreen/…`, but for each `xdg-config/bigscreen`, `xdg-cache/bigscreen` and `xdg-data/bigscreen` grant it also bind-mounts the host folder at the matching path there. So the app reads and writes the host's `~/.config/bigscreen`, `~/.cache/bigscreen` and `~/.local/share/bigscreen` as intended, even though `--check` prints `~/.var/app/…` names. Flatpak has no `xdg-state` keyword, and it overrides any `XDG_STATE_HOME` in the manifest. So the log grant is `~/.local/state/bigscreen:create`, and the Flatpak's command is a three-line wrapper (`bigscreen-flatpak`) that points `XDG_STATE_HOME` back at the host's `~/.local/state` before it execs `bigscreen`. One consequence: `api_key_file` and `--config` paths must be inside `~/.config/bigscreen` to be visible in the sandbox.

## Amendment: one binary, and where the lock lives

Checked while building the supervisor (ticket 11). The supervisor is not a separate executable: `main()` of the one `bigscreen` binary runs it first, for a plain launch only, and forks before anything initialises SDL, GL or libmpv. The parent's code (`src/cli/supervisor.c`) calls only libc and the display library, which calls only libwayland-client. The binary's shared libraries are still mapped into the parent, and their ELF constructors run at exec. On the dev box the parent had one thread and no file descriptors beyond stdin, stdout and stderr, with 640 kB private dirty memory, so nothing is initialised before the fork. GL drivers are only loaded when the window makes its context, so the parent never loads them. A second executable would avoid the mapping, but it would need its own install path and a way to find the app binary, and it would gain nothing measurable.

The single-instance lock and socket are `$XDG_RUNTIME_DIR/bigscreen.{lock,sock}` natively. In the Flatpak they are `$XDG_RUNTIME_DIR/app/$FLATPAK_ID/`, the folder flatpak documents as shared between all instances of an app and the host. On flatpak 1.18 the sandbox's whole `$XDG_RUNTIME_DIR` is shared per app too (`/run/user/<uid>/.flatpak/<app-id>/xdg-run`), but that is not documented. The child inherits the lock and the listening socket, so a killed supervisor still leaves one raisable instance.

## Amendment: "closing" lets go of the lock before a hung exit (ticket 28)

Ticket 21 found that a read stuck on a hung `soft` CIFS mount keeps the process from exiting for up to ~180 s (libmpv can't be stopped during a blocked read, ADR 0005's amendment). The supervisor waited for that exit and held the single-instance lock all that time, so a relaunch could neither start nor raise anything.

Now, once the window is gone, the Resume Point is saved and the display is put back (`bs_display_adapter_settle`), the app stops its raise listener and calls `bs_supervisor_closing()`, before the slow teardown (artwork, core). libmpv is not in that teardown: its stop wait and `mpv_terminate_destroy` run earlier, as the window closes, and so come before `closing` (see the correction below). That closes the app's copies of the lock and socket fds and writes `closing` to a pipe the supervisor made before forking (CLOEXEC; EOF with no message means the child just exited or crashed). On `closing` the supervisor, still holding the lock, restores any leftover marker, unlinks the socket and closes its own lock fd; the lock is then truly free (an flock lives until every fd of the open file description is closed), and a second launch starts a fresh instance rather than raising the dying one. The supervisor keeps waiting for the old child and exits with its status; it never restarts the app.

After a release the supervisor skips its exit-time marker restore and socket unlink: by then a newer instance may own both, and restoring its marker would undo its display switch. The order (socket and marker first, lock last) keeps a new launch from racing the cleanup. A crash or kill without `closing` takes the old path unchanged (restore at child exit, then release), as does the next-start marker backstop. Early failures (no font, startup failed) send no `closing`; they exit promptly anyway.

The same rule covers the app's own Display adapter, on every OS (code review XC-1). Once `bs_display_adapter_settle` has run for closing, the adapter never reads, restores from or deletes the marker again: `bs_display_adapter_destroy` at the end of the teardown only disconnects. Before this, destroy settled a second time after the lock was let go, so a relaunch that had switched the Display could have its mode undone (Windows reads the Display live) or its marker deleted (Linux). The early exits that never reach closing still settle in destroy. A switch whose answer has not come by the settle keeps its marker (code review DC-1); the settle's restore tries it, and if that gets no answer either, the marker is left for the Supervisor or the next start.

## Correction (2026-11-13): libmpv's teardown comes before "closing" (code review UL-5)

The ticket-28 amendment above listed libmpv in the slow teardown after `closing`; it never was. The Player is detached at the end of the window's loop (`bs_ui_run` in `src/ui/loop.c`): the stop wait and `mpv_render_context_free`/`mpv_terminate_destroy` run there, with the GL context still current, before the CLI calls `bs_app_os_closing`. That wait is bounded: a stop that hasn't ended after about 2 s of watching mpv's events leaves that mpv behind (`src/ui/mpv_stop.h`, ADR 0005's amendment), so a hung Media Share delays `closing` by at most that much, not by the kernel's read timeout. The window is now hidden before that wait, so the Household doesn't watch a frozen film frame through it.

## Correction (2026-11-13): stop listening before the Display is put back (code review PL-11)

The ticket-28 amendment above has the app put the display back and then stop its raise listener. The put-back takes from 10 ms to about 3 s, and in that time the listener still answered "ok": a relaunch logged "asked it to come to the front" and exited 0 while the old app went on closing, so nothing appeared. The closing order (`bs_instance_closing`) is now: stop listening, put the display back, let go of the lock, tell the supervisor. A relaunch during the put-back gets no answer (the supervisor closed its copy of the socket at the fork, so the connect is refused), waits for the lock as for any closing app, and starts a fresh instance. Windows already behaved so, since the window that answers is gone by then; it follows the same order.

## Note (2026-11-13): the Supervisor finds its files by the core's folder rule (code review XC-11, PL-19)

The Supervisor's code kept its own copy of the XDG rule to find the log and the display-mode marker. It now calls the core's `bs_paths_from_env` (`src/core/paths.c`) over `getenv`, through `bs_instance_os_paths`. `paths.c` and the `util.c` helpers under it are pure ISO C over libc and are built as their own small library (`bigscreen_core_paths`), which is all of the core the Supervisor links. So its link line is still libc, the instance layer, `osfile`, the display library and `libwayland-client`. Its log lines are spelled by `osfile`'s `bs_osfile_log_write`, the same writer the app's log sink uses.

## Amendment: the supervisor is Linux-only (Windows port)

The forking supervisor is how Linux restores the display after a crash. Windows runs one process and relies on the OS reverting a `CDS_FULLSCREEN` mode, with the marker and next-start backstop kept; see ADR 0011. The single-instance logic and the marker rules become shared code over per-OS primitives, and the fork watcher becomes the Linux implementation of a platform-private watcher.

## Note (2026-11-12): names that have moved

Two names above are stale. The Supervisor's code is no longer `src/cli/supervisor.c`; it is the Linux watcher, `src/cli/watcher_linux.c` (`bs_watcher_start`, declared in `src/cli/watcher.h`), and its test is `tests/cli/test_cli_supervisor.c` with `fake_supervised_app.c`. `bs_supervisor_closing()` is now `bs_instance_closing()` in `src/platform/instance.c` (declared in `instance.h`; commit `323e517` moved it into the instance layer), which runs the watcher's hook (`send_closing` in `watcher_linux.c`, set with `bs_instance_set_release_hook`) once the lock is let go. The behaviour described is unchanged.

## Amendment: no answer, and a lost connection (code review, DC-6)

The adapter gives a request 12 s, which is after the core's 10 s hold has given up. With no answer by then it reads the Display's mode: at the mode asked for, the request counts as applied; otherwise as failed. No answer never deletes a marker. If the display library's own connection is lost, the adapter closes it and opens a new one, once per run, on the loop thread; a second loss ends refresh-rate switching until the next start. The Supervisor always opens its own connection, so its restore is not affected.

The restore paths now run in the test suite against a fake compositor (`tests/platform/fake_compositor.c`): the library, the backend's pump and watcher, the adapter over them, the Supervisor after a killed app, and the app's start-up backstop.

## Amendment: the marker also puts HDR back (HDR output's ticket 03, ADR 0014)

With `[playback] hdr_switching`, bigscreen turns the Display's HDR on for an HDR film, in the same KDE configuration as the refresh-rate switch. Before the first HDR change the marker records the output's HDR and wide colour gamut as `hdr=` and `wcg=` lines (on or off), keeping the mode an earlier rate switch recorded. Every restore, the app's or the Supervisor's or the next start's, puts back what is recorded, only what differs, in one configuration with the mode. A marker without those lines (from before, or from a switch of the rate alone) leaves HDR as it is, and older readers ignore the lines. The backstop counts the Display as "already back" only when the recorded HDR matches too.

