# Installing bigscreen on linuxbox

This is for the Household admin. bigscreen runs on linuxbox (Bazzite, KDE Plasma on Wayland) as a Flatpak. linuxbox never compiles anything: you build a bundle on the dev box, linuxbox downloads it and installs it for your user only (`--user`, no sudo).

## 1. Build the bundle (dev box)

```sh
packaging/flatpak/build-bundle.sh      # makes packaging/flatpak/out/bigscreen.flatpak
packaging/flatpak/serve.sh             # serves it on port 8787 until you press Ctrl-C
```

The first build takes a while (it compiles FFmpeg and mpv). Later builds only rebuild bigscreen itself, about 30 seconds. The bundle is the working tree as it is, uncommitted changes included. `out/BUILD.txt` says which commit it is. See `packaging/flatpak/README.md` for firewall notes and `--install` (installs it on the dev box too).

## 2. Install or update (linuxbox)

```sh
mkdir -p ~/Downloads/bigscreen && cd ~/Downloads/bigscreen
curl -f -O http://192.0.2.10:8787/bigscreen.flatpak \
        -O http://192.0.2.10:8787/BUILD.txt \
        -O http://192.0.2.10:8787/SHA256SUMS
sha256sum -c SHA256SUMS                       # both lines must say OK
flatpak install --user -y --reinstall bigscreen.flatpak
```

The same two commands install the first time and every update. Your config, cache and watch state stay where they are. To remove bigscreen: `flatpak uninstall --user io.github.ctcherry.bigscreen`.

After installing, **bigscreen** appears in the KDE application menu under Multimedia (log out and in, or wait a moment, if it doesn't show up at once).

## 3. First setup

For a shorter command, add this to your shell profile:

```sh
alias bigscreen='flatpak run io.github.ctcherry.bigscreen'
```

Then:

```sh
bigscreen --check                          # edits nothing; the first run writes a config template
$EDITOR ~/.config/bigscreen/config.toml    # Sonarr and Radarr URLs and API keys
bigscreen paths --share-root /var/mnt      # finds the Media Share and prints [[path_map]] rules to paste into the config
bigscreen --check                          # until it says "Startup checks passed"
```

Where things live (the same names as a native build, so you can ignore the `~/.var/app/...` folders Flatpak makes):

| What | Path |
| --- | --- |
| config | `~/.config/bigscreen/config.toml` |
| catalog cache and artwork | `~/.cache/bigscreen/` |
| watch state (`state.db`) | `~/.local/share/bigscreen/` |
| log | `~/.local/state/bigscreen/bigscreen.log` |

Rules that come from the sandbox:

- `api_key_file`, if you use it, and any `--config <path>` must be inside `~/.config/bigscreen/`. The sandbox can't see other folders in your home.
- The Media Share must be under `/var/mnt` (read-only). Write `[[path_map]]` `to` paths as `/var/mnt/...`.

### A Media Share outside /var/mnt

Give bigscreen read-only access to that folder:

```sh
flatpak override --user --filesystem=/srv/media:ro io.github.ctcherry.bigscreen
```

`bigscreen --check` names any path it can't see. To undo: `flatpak override --user --reset io.github.ctcherry.bigscreen` (this removes every override you made for bigscreen).

## Other commands

```sh
bigscreen display-modes      # the outputs and modes bigscreen sees, and any leftover display-mode marker; changes nothing
bigscreen keys               # a window that shows each key press, the Action it maps to, and a [keys] line to paste
```

## Remotes and keys

Run `bigscreen keys` and press each button on the Household's remote. It shows the key name and what bigscreen does with it, plus a `[keys]` line you can paste into the config to remap it. Plasma may grab the media keys (Play/Pause, Stop, Next, Previous) and the Search key before bigscreen sees them. If those do nothing, OK/Space and `/` do the same jobs.

## Starting bigscreen at login (off by default)

Copy the menu entry into your autostart folder:

```sh
mkdir -p ~/.config/autostart
cp ~/.local/share/flatpak/exports/share/applications/io.github.ctcherry.bigscreen.desktop ~/.config/autostart/
```

To turn it off again: `rm ~/.config/autostart/io.github.ctcherry.bigscreen.desktop`. Nothing restarts bigscreen after a crash. Start it again from the menu; your Resume Point is saved about every 10 seconds.

## One instance, and the display

bigscreen runs under a small supervisor. Only one copy runs at a time: starting it again (from the menu, say) brings the running window to the front instead. Before switching the TV to a film's frame rate, bigscreen writes down the old display mode. If bigscreen is killed or crashes, the supervisor puts the old mode back, and if that can't happen, the next start does.

## Logs

`~/.local/state/bigscreen/bigscreen.log`. Check it first when something looks wrong.

## Trying a kiosk compositor (not tested in v1)

Neither of these has been tested; they are here for when you want to try.

- **cage:** `cage -- flatpak run io.github.ctcherry.bigscreen`. Display mode switching goes through wlr-output-management (untested).
- **gamescope:** `gamescope -- flatpak run io.github.ctcherry.bigscreen`. bigscreen runs, but there is no refresh rate switching, and under Xwayland hardware video decoding may be lost.
