# Dev Flatpak bundle

Everything is built on the dev box. linuxbox (Bazzite) never compiles anything: it downloads a `.flatpak` bundle from a temporary HTTP server on the dev box and installs it `--user`. This is ticket 26; the admin-facing guide is `docs/install.md`. The manifest installs `io.github.ctcherry.bigscreen.desktop` (Multimedia; `StartupWMClass` is the Flatpak id, which is also SDL's window app id) and the icons from `packaging/icons/hicolor/` (PNGs 16–512 px, scalable and symbolic, all named by the app id; regenerate with `packaging/icons/update-icons.sh`).

Files here:

- `io.github.ctcherry.bigscreen.yml` — the manifest (runtime `org.freedesktop.Platform//26.08`). It builds utf8proc, libmpv and FFmpeg (trimmed from Flathub's `io.mpv.Mpv`), and bigscreen from the tracked files of the working tree. yyjson and tomlc17 come from the repo's Meson wraps.
- `bigscreen-flatpak.sh` — the Flatpak's command. It points `XDG_STATE_HOME` at the host's `~/.local/state`, then runs `/app/bin/bigscreen` (see "Where files live").
- `build-bundle.sh` — builds `out/bigscreen.flatpak`, `out/BUILD.txt` and `out/SHA256SUMS`.
- `serve.sh` — serves `out/`'s `bigscreen.flatpak`, `BUILD.txt` and `SHA256SUMS` on port 8787 of every interface in the foreground, and the Windows zips with their `BUILD.txt` and `SHA256SUMS` (`packaging/windows/out/`, if built) under `/windows/`. It copies only those files into a staging folder it removes on exit, so nothing else in the folders can be reached and a directory is 404. It checks each folder's `SHA256SUMS` and refuses to start if a folder holds a `.toml`, `.log`, `.db` or `.json` file or a dotfile. `--bind ADDR` and `--port N` change where it listens; `--stage NAME=DIR` (repeatable) serves a test build's folder under `/NAME/`.

## On the dev box

One-time setup (already done on the dev box):

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
# flatpak-builder installs org.freedesktop.Sdk/Platform//26.08 --user by itself if missing.
```

Build, then serve:

```sh
packaging/flatpak/build-bundle.sh             # add --install to also install it here
packaging/flatpak/serve.sh                    # Ctrl-C to stop; or background it and kill it
```

ufw is active on the dev box. If linuxbox's download times out, open the port for the LAN while serving: `sudo ufw allow from <lan-subnet> to any port 8787 proto tcp`. Afterwards, `sudo ufw delete allow from <lan-subnet> to any port 8787 proto tcp`.

The build state (downloads, the per-module cache, ccache, the OSTree repo) lives in `~/.cache/bigscreen-flatpak` (`BIGSCREEN_FLATPAK_STATE` overrides). The first build compiles FFmpeg, libplacebo and mpv. Later builds reuse them and only rebuild bigscreen, which takes about 30 s. The bundle captures the tracked files of the working tree as they are, uncommitted changes included: the script copies the files `git ls-files` names (and `.bigscreen-commit`) into a staging folder under the build state and builds that, so no untracked file reaches the build. `BUILD.txt` records the commit, with `+dirty` when there were uncommitted changes, and the check. Before building, the script runs `tools/check.sh --debug-only` (the debug build and suite, in its own scratch folder) and refuses to build if it fails; `BIGSCREEN_BUNDLE_SKIP_CHECK=1` overrides that in an emergency, and `BUILD.txt` then says the check was skipped. To start from scratch, `rm -rf ~/.cache/bigscreen-flatpak`.

To try the bundle on the dev box:

```sh
flatpak install --user -y --reinstall packaging/flatpak/out/bigscreen.flatpak
flatpak run io.github.ctcherry.bigscreen --check
flatpak run --env=BIGSCREEN_SCREENSHOT=$HOME/.cache/bigscreen/shot.png io.github.ctcherry.bigscreen
```

(Pass dev variables with `--env=NAME=value`, for example `BIGSCREEN_SCREENSHOT`, `BIGSCREEN_WINDOWED` and `BIGSCREEN_ACTIONS`. The sandbox has its own `/tmp`, so write the screenshot somewhere it can reach, such as `~/.cache/bigscreen`.)

## On linuxbox

`<dev-box>` below is the dev box's LAN address. The server runs only while someone on the dev box has `serve.sh` running.

```sh
mkdir -p ~/Downloads/bigscreen && cd ~/Downloads/bigscreen
curl -f -O http://<dev-box>:8787/bigscreen.flatpak \
        -O http://<dev-box>:8787/BUILD.txt \
        -O http://<dev-box>:8787/SHA256SUMS
sha256sum -c SHA256SUMS                       # both lines must say OK
cat BUILD.txt                                 # which commit this is

# First install and every update (the bundle has no remote to update from):
flatpak install --user -y --reinstall bigscreen.flatpak

flatpak run io.github.ctcherry.bigscreen --check          # startup checks, exits
flatpak run io.github.ctcherry.bigscreen paths            # path-mapping helper
flatpak run io.github.ctcherry.bigscreen display-modes    # outputs, modes and any display-mode marker; changes nothing
flatpak run io.github.ctcherry.bigscreen                  # the full-screen app
```

The runtime (`org.freedesktop.Platform//26.08`, with `GL.default` and `VAAPI.Intel`) is already installed system-wide on linuxbox, and a `--user` app uses it. If it were missing, the install would offer to fetch it from Flathub (the bundle names Flathub as its runtime repo).

For a shorter command: `alias bigscreen='flatpak run io.github.ctcherry.bigscreen'`.

Other useful commands:

```sh
flatpak info --user io.github.ctcherry.bigscreen                        # installed version and commit
flatpak run --command=sh io.github.ctcherry.bigscreen                   # a shell in the sandbox
flatpak run --env=BIGSCREEN_WINDOWED=1 io.github.ctcherry.bigscreen     # windowed
flatpak uninstall --user -y io.github.ctcherry.bigscreen                # remove (files in ~/.config etc. stay)
```

## Where files live

The sandbox grants exactly `xdg-config/bigscreen`, `xdg-cache/bigscreen`, `xdg-data/bigscreen` and `~/.local/state/bigscreen` (all `:create`). Flatpak has no `xdg-state` keyword, so the log dir is named by path. The Flatpak uses the same files as a native build (ADR 0006):

| What | Host path |
| --- | --- |
| config | `~/.config/bigscreen/config.toml` |
| catalog cache, artwork | `~/.cache/bigscreen/` |
| `state.db` (watch state) | `~/.local/share/bigscreen/` |
| `bigscreen.log` | `~/.local/state/bigscreen/` |

How that works (checked with flatpak 1.18.4 on the dev box): inside the sandbox Flatpak sets `XDG_CONFIG_HOME`, `XDG_CACHE_HOME` and `XDG_DATA_HOME` to `~/.var/app/io.github.ctcherry.bigscreen/{config,cache,data}`. For each `xdg-*/bigscreen` grant it also bind-mounts the host directory at `~/.var/app/io.github.ctcherry.bigscreen/<config|cache|data>/bigscreen`. `--check` and `paths` map those back and print the host names (`~/.config/bigscreen/config.toml`), since `FLATPAK_ID` is set. Flatpak sets `XDG_STATE_HOME` the same way but doesn't mirror the state grant, and a manifest can't override that variable. So `bigscreen-flatpak.sh` points `XDG_STATE_HOME` at `~/.local/state`, and `--check` shows `~/.local/state/bigscreen` for the log.

Limits that follow from the sandbox:

- `api_key_file` must be inside `~/.config/bigscreen/`, because the sandbox can't see other host paths.
- The Media Share must be under `/var/mnt` (read-only). Write `[[path_map]]` `to` paths as `/var/mnt/…`: Bazzite's `/mnt` symlink isn't checked inside the sandbox. For a share mounted somewhere else: `flatpak override --user --filesystem=/srv/media:ro io.github.ctcherry.bigscreen`. `--check` names any path it can't see.
- A `--config <path>` outside `~/.config/bigscreen/` isn't visible either.
