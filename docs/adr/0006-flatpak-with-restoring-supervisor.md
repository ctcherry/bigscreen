# Ship as a Flatpak, with a supervisor process that restores the display

bigscreen ships only as a Flatpak on `org.freedesktop.Platform` (26.08). The Flatpak builds its own libmpv and FFmpeg, as Flathub's `io.mpv.Mpv` does, and decodes through the VA-API Intel extension. We chose this over a self-contained folder built in a Fedora distrobox. On linuxbox the Flatpak route already gave zero-copy `vaapi` for H.264, HEVC Main10 and Dolby Vision P7, while hardware decode in a distrobox was never checked, and Bazzite discourages installing onto the host with rpm-ostree. The Flatpak is built on the dev machine and installed `--user` from a bundle by hand, not from Flathub.

Inside the sandbox, the `bigscreen` binary forks at startup, before SDL, GL or libmpv are loaded. The parent is a tiny supervisor that links only `libwayland-client`. When the app process exits for any reason, including a crash inside libmpv (which ADR 0005 accepted takes the app down), the supervisor puts the display back to the refresh rate it had before the last switch.

## Consequences

- The sandbox grants exactly: the Wayland socket plus fallback X11, `dri`, PulseAudio/PipeWire, network, `/var/mnt` read-only, `/dev/input` (for the evdev pad watcher, ADR 0004), and `xdg-config/bigscreen`, `xdg-cache/bigscreen` and `xdg-data/bigscreen`. Config and data therefore stay at their XDG paths instead of moving under `~/.var/app`. A Media Share mounted outside `/var/mnt` needs a `flatpak override`.
- Before every refresh-rate switch, the app writes the original mode to a marker in `~/.cache/bigscreen`. The supervisor restores the mode from that marker after any exit. The next start checks the marker too, as a backstop for when the supervisor itself was killed.
- The supervisor never restarts the app. It also holds the single-instance lock, so a second launch raises the running window and exits.
- Unverified: whether KWin keeps a mode applied over `kde_output_management_v2` after the client disconnects. If KWin reverts it on its own, the restore does nothing and no harm is done.

## Amendment: where the sandboxed files live, and the launch wrapper

Checked while building the dev bundle (ticket 26, flatpak 1.18). Flatpak points `XDG_CONFIG_HOME`, `XDG_CACHE_HOME` and `XDG_DATA_HOME` at `~/.var/app/io.github.ctcherry.bigscreen/…`, but for each `xdg-config/bigscreen`, `xdg-cache/bigscreen` and `xdg-data/bigscreen` grant it also bind-mounts the host folder at the matching path there. So the app reads and writes the host's `~/.config/bigscreen`, `~/.cache/bigscreen` and `~/.local/share/bigscreen` as intended, even though `--check` prints `~/.var/app/…` names. Flatpak has no `xdg-state` keyword, and it overrides any `XDG_STATE_HOME` in the manifest. So the log grant is `~/.local/state/bigscreen:create`, and the Flatpak's command is a three-line wrapper (`bigscreen-flatpak`) that points `XDG_STATE_HOME` back at the host's `~/.local/state` before it execs `bigscreen`. One consequence: `api_key_file` and `--config` paths must be inside `~/.config/bigscreen` to be visible in the sandbox.
