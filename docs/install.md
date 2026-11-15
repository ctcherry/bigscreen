# Installing bigscreen

This is for the Household admin. It covers linuxbox (Linux, a Flatpak) first; a Windows PC is under [Windows](#windows).

bigscreen runs on linuxbox (Bazzite, KDE Plasma on Wayland) as a Flatpak. linuxbox never compiles anything: you build a bundle on the dev box, linuxbox downloads it and installs it for your user only (`--user`, no sudo).

## 1. Build the bundle (dev box)

```sh
packaging/flatpak/build-bundle.sh      # makes packaging/flatpak/out/bigscreen.flatpak
packaging/flatpak/serve.sh             # serves it on port 8787 until you press Ctrl-C
```

The first build takes a while (it compiles FFmpeg and mpv). Later builds only rebuild bigscreen itself, about 30 seconds. The bundle is the tracked files of the working tree as they are, uncommitted changes included (untracked files are left out). The script first runs `tools/check.sh --debug-only` and builds nothing if it fails. `out/BUILD.txt` says which commit it is and whether the check passed. See `packaging/flatpak/README.md` for firewall notes and `--install` (installs it on the dev box too).

## 2. Install or update (linuxbox)

```sh
mkdir -p ~/Downloads/bigscreen && cd ~/Downloads/bigscreen
curl -f -O http://192.0.2.10:8787/bigscreen.flatpak \
        -O http://192.0.2.10:8787/BUILD.txt \
        -O http://192.0.2.10:8787/SHA256SUMS
sha256sum -c SHA256SUMS                       # both lines must say OK
flatpak install --user -y --reinstall bigscreen.flatpak
```

The same two commands install the first time and every update. Your config, cache and watch state stay where they are. `flatpak run io.github.ctcherry.bigscreen --version` names the commit, which should be the one in `BUILD.txt`. To remove bigscreen: `flatpak uninstall --user io.github.ctcherry.bigscreen`.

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

## Fullscreen or a window

bigscreen starts fullscreen: no title bar, covering the whole screen and the panel or taskbar. **F** switches to a normal window you can move and resize, and back again (it remembers where the window was until bigscreen closes). F types a letter while Search is open, so leave Search first. To start in a window every time, put this in the config:

```toml
[ui]
fullscreen = false
```

To use another key, add `toggle_fullscreen = ["F11"]` under `[keys]`. On Windows the fullscreen window also stays on top of other windows while it is in front, and steps back as soon as you Alt+Tab, press the Windows key or open something else, so it never hides them. KDE Plasma on Wayland doesn't let an app ask to stay on top. Fullscreen covers the panel all the same.

## The keys, on screen

Press **?** or **F1** anywhere in bigscreen, during a film too, to see what every key does, with the keys you set under `[keys]`. **Esc**, **?** or **F1** closes it, and it closes by itself after 30 seconds. On a gamepad, hold **View** (the button left of the Xbox button) for half a second; a quick press still opens Search. In Search, **?** types a question mark, so use **F1** there. To use other keys, add `show_help = ["F2"]` under `[keys]`.

## Starting bigscreen at login (off by default)

Copy the menu entry into your autostart folder:

```sh
mkdir -p ~/.config/autostart
cp ~/.local/share/flatpak/exports/share/applications/io.github.ctcherry.bigscreen.desktop ~/.config/autostart/
```

To turn it off again: `rm ~/.config/autostart/io.github.ctcherry.bigscreen.desktop`. Nothing restarts bigscreen after a crash. Start it again from the menu; your Resume Point is saved about every 10 seconds. Resume starts 5 seconds before it, on purpose, so you see the moment you left.

## One instance, and the display

bigscreen runs under a small supervisor. Only one copy runs at a time: starting it again (from the menu, say) brings the running window to the front instead. Before switching the TV to a film's frame rate, bigscreen writes down the old display mode. If bigscreen is killed or crashes, the supervisor puts the old mode back, and if that can't happen, the next start does.

A logout or a power cut during a film is one case the supervisor can't cover: the session (or the PC) goes with it. The desktop then stays at the film's rate until bigscreen next starts, which puts the old mode back before its window opens. To get it back sooner, start bigscreen and quit it.

## Logs

`~/.local/state/bigscreen/bigscreen.log`. Check it first when something looks wrong. Each launch (and `--check`) logs the build as its first line, for example `startup: bigscreen 0.1.0 (commit 9bbda32, built 2026-11-10, debugoptimized), config ...`; `bigscreen --version` prints the same. The last word is the build type: `debug` is an unoptimised developer build. The commit is the one in the bundle's `BUILD.txt` (`+dirty` means the build had uncommitted changes), so a stale install shows there.

## Voices muffled, or sound in the wrong speakers, after many refresh switches

On linuxbox (Intel HDMI audio into an AVR), after about 15 refresh-rate switches the surround channels came out shifted by one speaker: the centre (dialogue) played from the subwoofer, so voices sounded muffled in every film, and a stereo film played from front-right and rear-left. Restarting PipeWire, changing the card's profile and turning the AVR off and on didn't clear it. **Reboot the PC**; that did.

To check each speaker, quit bigscreen (or stop the film) and run this in a terminal on the host, not inside the Flatpak:

```sh
wpctl status                              # the HDMI/AVR sink should be the default (marked *)
speaker-test -D default -c 6 -t wav -l 1  # -c 8 for 7.1
```

A voice names each speaker in turn ("Front Left", "Front Right", "Front Center", ...). Each name must come from that speaker. If "Front Center" comes from the subwoofer or "Front Left" from the right, the channels have shifted. Before rebooting, save these for the bug report (ticket 52): `cat /proc/asound/card*/eld#*`, the HDMI card's channel map, and the `audio out:` lines from the log, which give the layout bigscreen sent and the speakers the AVR reports at each film's start. On Windows, the same check is in Sound settings: the AVR's output, More sound settings, Configure, Test.

The HDMI card's number differs between PCs (on linuxbox it is card 1, after a USB sound device), so find it by name: the HDA codec named HDMI.

```sh
HD=$(grep -l '^Codec:.*HDMI' /proc/asound/card*/codec#* | head -1)
N=${HD#/proc/asound/card}; N=${N%%/*}; D=${HD##*#}
echo "HDMI: card $N, codec $D"     # hda-verb's device is /dev/snd/hwC${N}D${D}
amixer -c $N contents | grep -A2 'Playback Channel Map'
```

If `grep -l '^Codec:.*HDMI' /proc/asound/card*/codec#*` lists two cards (an Intel and an NVIDIA HDMI, say), set `N` to the one whose `eld#*` files show `monitor_present 1`.

There is an experimental setting, off by default, that closes the audio device before every display mode change. PipeWire keeps the HDMI audio running for 5 s after the last stream stops; with the setting on, bigscreen asks PipeWire to suspend the idle sound outputs as soon as the film's sound has stopped (a few hundredths of a second after you stop it), and changes the mode once they are closed. A sound output that another app is playing to is left alone. On a system with PulseAudio rather than PipeWire, or when the sound server can't be reached, it waits about 6 s after the sound last played instead: after you stop a film the page then stays at the film's rate for up to 6 s before the TV blanks while the mode is put back, and a film that needs a switch right after another one holds for the same wait. To turn it on: `flatpak override --user --env=BIGSCREEN_EXP_AUDIO_AFTER_HOLD=1 io.github.ctcherry.bigscreen`. To turn it off: `flatpak override --user --unset-env=BIGSCREEN_EXP_AUDIO_AFTER_HOLD io.github.ctcherry.bigscreen`.

## Trying a kiosk compositor (not tested in v1)

Neither of these has been tested; they are here for when you want to try.

- **cage:** `cage -- flatpak run io.github.ctcherry.bigscreen`. Display mode switching goes through wlr-output-management (untested).
- **gamescope:** `gamescope -- flatpak run io.github.ctcherry.bigscreen`. bigscreen runs, but there is no refresh rate switching, and under Xwayland hardware video decoding may be lost.

## Windows

On Windows, bigscreen is a plain folder: no installer, no admin rights, nothing written outside your user folders. The dev box builds two zips and serves them; the PC downloads and unpacks the first one. (`bigscreen-windows-x86_64-tests.zip` is the developer's test suite; you don't need it.)

**Requirements:** Windows 10 22H2 or later, 64-bit, and a GPU driver with OpenGL 3.3 (current NVIDIA, AMD and Intel drivers). The bundled `libmpv-2.dll` is built from source without Vulkan, so the Vulkan loader is no longer needed. bigscreen doesn't ship that file. Without it, Windows refuses to start `bigscreen.exe` and names the missing file: install or update the GPU driver.

### 1. Build the zips (dev box)

```sh
packaging/windows/build-zip.sh     # makes packaging/windows/out/bigscreen-windows-x86_64.zip and the test zip
packaging/flatpak/serve.sh         # serves them under /windows/ on port 8787 (next to the Flatpak, if built)
```

`build-zip.sh` builds the working tree as it is (uncommitted changes included), runs the tests under Wine, and stops if anything fails. The zip is an optimised build with debug information (Meson's `debugoptimized`: `-O2 -g`; the shipped exe is stripped and the symbols are in the PDB below), and `build-zip.sh` refuses to package a build folder that is not optimised, including one named in `BIGSCREEN_WINDOWS_BUILD`. `out/BUILD.txt` says which commit it is, with the build type, the compiler and the SDL and libmpv versions (its libmpv line names the mpv and FFmpeg versions `libmpv-2.dll` was built from, from source: see [docs/development.md](development.md#windows-cross-build-on-the-dev-box)); `bigscreen --version` and the log's first line name the build type too. The zip's `THIRD-PARTY.txt` lists the libraries it includes, with their licences in `licenses/`. It keeps `out/pdb/<commit>/bigscreen.pdb` (the debug symbols) for each build; back those up if you want a crash on the PC to be readable later. The first run needs the dependency prefix: see "Windows (cross build on the dev box)" in [docs/development.md](development.md#windows-cross-build-on-the-dev-box).

### 2. Install or update (the PC, PowerShell)

`/windows/` always holds the current Windows build, the one that goes with the Flatpak at the server's root; `serve.sh` serves `packaging/windows/out` there. A build staged for testing is served under its own folder: on the dev box, `packaging/flatpak/serve.sh --stage windows-next13=<folder>` serves that folder's zips, `BUILD.txt` and `SHA256SUMS` under `/windows-next13/` (`--stage` can be given more than once). `serve.sh` serves only those files, checks each folder's `SHA256SUMS` first, and refuses to start if a folder holds a `.toml`, `.log`, `.db` or `.json` file or a dotfile. For a staged build, set `$dev` to its folder instead, and check the `BUILD.txt` in that folder: its `commit:` line must match the build you were told to install.

```powershell
$dev = 'http://192.0.2.10:8787/windows'
cd $env:TEMP
curl.exe -fO "$dev/bigscreen-windows-x86_64.zip" -fO "$dev/SHA256SUMS" -fO "$dev/BUILD.txt"
Select-String -Path BUILD.txt -Pattern '^commit:'   # the build you expect
```

Check that the `commit:` line names the build you expect. Then quit bigscreen, and in the same PowerShell window paste this whole block in one go. It checks the zip against `SHA256SUMS`, refuses while bigscreen is running, unpacks the zip into a new, empty `bigscreen-new` folder, renames the old `bigscreen` folder to `bigscreen-old`, moves the new one into its place, and only then deletes `bigscreen-old`. Nothing from the old build is left behind, and a step that fails leaves the old install whole:

```powershell
& {
    $ErrorActionPreference = 'Stop'
    $zip = Join-Path $PWD.ProviderPath 'bigscreen-windows-x86_64.zip'
    $programs = "$env:LOCALAPPDATA\Programs"
    $cur = "$programs\bigscreen"
    $new = "$programs\bigscreen-new"
    $old = "$programs\bigscreen-old"
    function Fail($msg) { Write-Host "NOT UPDATED: $msg" -ForegroundColor Red }
    function Drop($dir) { if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force } }

    # Check the zip, refuse while bigscreen runs, unpack into a fresh bigscreen-new.
    try {
        $want = ((Select-String -LiteralPath SHA256SUMS -Pattern ' bigscreen-windows-x86_64\.zip$').Line -split ' ')[0]
        $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip -ErrorAction Stop).Hash
        if ($got -ne $want) {
            Fail 'sha256 MISMATCH: this zip is not the one SHA256SUMS names. Nothing was changed; download both files again.'
            return
        }
        'sha256 OK'
        $running = Get-Process bigscreen -ErrorAction SilentlyContinue
        if ($running) {
            Fail "bigscreen is running (process id $($running.Id -join ', ')). Quit bigscreen first, then paste this block again. Nothing was changed."
            return
        }
        if (-not (Test-Path -LiteralPath $cur) -and (Test-Path -LiteralPath $old)) {
            Rename-Item -LiteralPath $old -NewName 'bigscreen'
            "Put back $cur from an update that stopped halfway."
        }
        Drop $new
        Drop $old
        Expand-Archive -LiteralPath $zip -DestinationPath $new -ErrorAction Stop
        if (-not (Test-Path -LiteralPath "$new\bigscreen\bigscreen.exe")) { throw 'The zip holds no bigscreen\bigscreen.exe.' }
    } catch {
        $why = $_.Exception.Message
        try { Drop $new } catch { }
        Fail "$why The old install is untouched."
        return
    }

    # Move the old folder aside in one rename: it fails as a whole while a file in it is open.
    $hadOld = Test-Path -LiteralPath $cur
    if ($hadOld) {
        try { Rename-Item -LiteralPath $cur -NewName 'bigscreen-old' }
        catch {
            $why = $_.Exception.Message
            try { Drop $new } catch { }
            Fail "could not move $cur aside: $why Something still has a file in it open. Quit bigscreen, close any Explorer, PowerShell or editor window open in that folder, then paste this block again. The old install is untouched."
            return
        }
    }

    # Move the new build in; if that fails, put the old folder back.
    try { Move-Item -LiteralPath "$new\bigscreen" -Destination $cur }
    catch {
        $why = $_.Exception.Message
        $back = ''
        if ($hadOld) {
            try { Rename-Item -LiteralPath $old -NewName 'bigscreen'; $back = 'The old install is back in place.' }
            catch { $back = "The old install is in $old; paste this block again and it puts it back first." }
        }
        try { Drop $new } catch { }
        Fail "could not move the new build into place ($cur): $why $back"
        return
    }

    # Only now delete the old build.
    try { Drop $new } catch { }
    if ($hadOld) {
        try { Drop $old }
        catch { Write-Warning "The new build is installed, but $old could not be deleted fully ($($_.Exception.Message)). The next update deletes it." }
    }
    (Select-String -LiteralPath "$cur\BUILD.txt" -Pattern '^commit:').Line
    & "$cur\bigscreen.com" --version
}
```

It prints `sha256 OK`, then the installed `BUILD.txt`'s `commit:` line and `bigscreen --version`; both must name the commit you expected. If it stops, it prints a red line starting `NOT UPDATED:`, leaves the old install as it was, and removes the `bigscreen-new` folder it made. What it says, and what to do:

- `NOT UPDATED: sha256 MISMATCH: this zip is not the one SHA256SUMS names. Nothing was changed; download both files again.` The download is damaged or the two files are from different builds: run the download lines again.
- `NOT UPDATED: bigscreen is running (process id 1234). Quit bigscreen first, then paste this block again. Nothing was changed.` Quit bigscreen (and any `bigscreen` command still running in another terminal) and paste the block again. It never closes bigscreen for you.
- `NOT UPDATED: could not move C:\Users\<you>\AppData\Local\Programs\bigscreen aside: The process cannot access the file because it is being used by another process. Something still has a file in it open. ...` Something other than bigscreen has a file or the folder itself open: an Explorer or PowerShell window in that folder, an editor, sometimes a virus scan. Close it and paste the block again. The middle sentence is Windows' own text, so it can differ (for example `Access to the path '...' is denied.`).

If the window was closed while the block ran, the old install may be sitting in `bigscreen-old` with no `bigscreen` folder; the next paste puts it back before anything else. Don't unpack over the old folder (`Expand-Archive -Force` into `%LOCALAPPDATA%\Programs`): on the winbox PC that silently left the old build's files in place, `BUILD.txt` included.

The zip holds one `bigscreen` folder, so this makes `%LOCALAPPDATA%\Programs\bigscreen\bigscreen.exe`. The same commands install the first time and every update: your config, watch state and cache live elsewhere and are kept. To remove bigscreen, delete that folder (and `%APPDATA%\bigscreen` and `%LOCALAPPDATA%\bigscreen` to remove your settings and data too).

Use `curl.exe`, not a browser or `Invoke-WebRequest`: a browser download marks the zip as coming from the internet, and Windows then shows SmartScreen and "unblock" prompts for the exe and DLLs inside.

### 3. First setup

So that `bigscreen` works in any PowerShell or cmd window, add the folder to your PATH once (open a new window afterwards):

```powershell
[Environment]::SetEnvironmentVariable('Path', [Environment]::GetEnvironmentVariable('Path', 'User') + ";$env:LOCALAPPDATA\Programs\bigscreen", 'User')
```

Typed in a console, `bigscreen` runs `bigscreen.com`, which shows bigscreen's output and returns its exit code. Then:

```powershell
bigscreen --check                              # edits nothing; the first run writes a config template
notepad "$env:APPDATA\bigscreen\config.toml"   # Sonarr and Radarr URLs and API keys
bigscreen paths                                # finds the Media Share and prints [[path_map]] rules to paste into the config
bigscreen --check                              # until it says "Startup checks passed"
```

Write `[[path_map]]` `to` paths as UNC paths (`\\server\share\...`); no drive needs to be mapped.

| What | Path |
| --- | --- |
| program | `%LOCALAPPDATA%\Programs\bigscreen\` |
| config | `%APPDATA%\bigscreen\config.toml` |
| watch state (`state.db`) and log (`bigscreen.log`) | `%LOCALAPPDATA%\bigscreen\` |
| catalog cache and artwork | `%LOCALAPPDATA%\bigscreen\cache\` |

### A shortcut

There is no Start-menu entry until you make one. In Explorer, open `%LOCALAPPDATA%\Programs\bigscreen`, right-click `bigscreen.exe` and choose **Pin to Start**, or **Send to > Desktop (create shortcut)**. A shortcut opens no console window; bigscreen's messages go to the log. To start it at login, put a shortcut in `shell:startup` (type that into Explorer's address bar).

### Game controllers: Game Bar and Steam Input

- **Xbox Game Bar** owns the Xbox (Guide) button: pressing it opens Game Bar over bigscreen. bigscreen doesn't use that button for anything, so this is harmless. To stop it, turn off "Open Xbox Game Bar using this button on a controller" in Settings > Gaming > Xbox Game Bar.
- **Steam Input:** if Steam is running, it can hide a pad, show it twice, or turn it into a keyboard and mouse, so bigscreen may see doubled or missing presses. Either turn Steam Input off for that kind of controller (Steam > Settings > Controller), or add bigscreen to Steam as a non-Steam game and start it from Steam with the gamepad template.

### Capturing bigscreen's screen (Windows)

bigscreen is a borderless fullscreen window with vsync, which Windows may present in its "independent flip" mode, straight to the display and past the desktop compositor. Tools that copy the desktop (GDI `CopyFromScreen`, which PrintScreen, Win+Shift+S and the Snipping Tool's older paths use) can then get a stale frame: black, a spinner, or the picture from before the last screen change. Windowed mode (`[ui] fullscreen = false`, or F) captures fine. Unverified on the winbox PC, the tools that should work are **Xbox Game Bar** (Win+G, or Win+Alt+PrtScn), and **OBS Studio** with a *Window Capture* source whose Capture Method is *Windows 10 (1903 and up)* (Windows.Graphics.Capture); OBS's *Game Capture* may also work. For an exact frame, run with `BIGSCREEN_SCREENSHOT=C:\path\shot.png` (a PNG of bigscreen's own framebuffer; `BIGSCREEN_SCREENSHOT_DELAY_MS=3000` waits that long first) from a terminal.

### Logs (Windows)

`%LOCALAPPDATA%\bigscreen\bigscreen.log`. Check it first when something looks wrong: `Get-Content -Tail 50 "$env:LOCALAPPDATA\bigscreen\bigscreen.log"`. Each launch (and `--check`) logs the build as its first line (`startup: bigscreen 0.1.0 (commit 9bbda32, built 2026-11-10, debugoptimized), config ...`), the same commit as the installed `BUILD.txt` and `bigscreen --version`.
