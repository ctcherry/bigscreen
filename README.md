<img src="assets/icon.svg" width="64" height="64" alt="">

# bigscreen

A 10-foot TV app for the films and series you already keep in [Sonarr](https://sonarr.tv) and [Radarr](https://radarr.video). It shows your library on the TV as rows and posters, remembers what the Household has watched and where you stopped, and plays the files straight from your Media Share (the network share or disk Sonarr and Radarr keep them on) through [libmpv](https://mpv.io), switching the TV to each film's frame rate. Drive it with a keyboard, a TV remote, a game controller or a mouse.

It is a browser and player only: Sonarr and Radarr stay in charge of your library. bigscreen reads them and never changes anything there.

![Home: the information area over the backdrop, with the Recently Added rows below](docs/images/home.png)

| | |
|---|---|
| ![A Movie page with Play and Mark watched](docs/images/movie-page.png) | ![A Series page with its Seasons and Episodes](docs/images/series-page.png) |
| ![The Movies grid with the letter strip](docs/images/movies-grid.png) | ![Search with the on-screen keyboard and results](docs/images/search.png) |

<sub>Screenshots of bigscreen's own frames, taken against the repository's test fixture: real film titles with made-up details and stand-in artwork, not real posters.</sub>

## Features

- **Home** with Continue Watching, Next Up, Recently Added Episodes and Recently Added Movies.
- **Movies and Series grids**, sorted A–Z, by date added, by year or by rating, with a letter strip to jump through a big library and an "Unwatched only" filter.
- **Search** with an on-screen keyboard (or type on a real one).
- **Title pages** with artwork, an overview and, for a series, its Seasons and Episodes.
- **Watch state and Resume Points**, kept on this machine. A film you stopped resumes a few seconds before where you left it.
- **Auto-play** of the next Episode, with a "Still watching?" question after a few Episodes with no input.
- **The Playback Overlay** for play and pause, seeking, chapters, and audio and subtitle tracks, with your preferred languages picked for you. Its Info button shows how the film is playing: the decoder, HDR or SDR output, the refresh rate, dropped frames, the audio output and the cache.
- **Refresh-rate switching:** the TV changes to the film's frame rate (23.976 Hz, 25 Hz, ...) for the film and back afterwards, holding the picture for a few seconds while the TV and an AV receiver re-lock.
- **HDR10 output (Linux, KDE Plasma):** an HDR film goes to the TV as HDR10 when Plasma's HDR is on, and with `hdr_switching = true` in the config bigscreen turns Plasma's HDR on for an HDR film and back off afterwards, with the frame-rate switch. The overlay's HDR item turns it off for a title you'd rather watch in SDR. Windows stays SDR.
- **Media Facts** before Play: a Movie's or an Episode's resolution, HDR, audio, tracks, size and bitrate, as Sonarr and Radarr measured the file. On the Series page a panel beside the Episode list follows focus.
- **Artwork** (posters, backdrops, clearlogos) fetched through Sonarr and Radarr and kept in a local cache.
- **Keys you can change** in the config, and an on-screen list of them (**?** or **F1**).

## Requirements

- **Sonarr and Radarr** (v3 or later), reachable over the network, and their API keys.
- **Your media files readable from this machine**, on a network share or a local disk.
- **Linux:** a Wayland desktop with Flatpak. Refresh-rate switching needs KDE Plasma (a wlroots compositor should work but is untested).
- **Windows:** Windows 10 22H2 or later, 64-bit.
- A GPU with OpenGL 3.3, and a TV or monitor. 1080p and 4K both work.

## Install

Download the latest build from [GitHub Releases](https://github.com/ctcherry/bigscreen/releases):

- **Linux:** `bigscreen-<version>.flatpak` (for example `bigscreen-0.6.0.flatpak`), then `flatpak install --user bigscreen-0.6.0.flatpak`.
- **Windows:** `bigscreen-<version>-windows-x86_64.zip`, unpacked as `%LOCALAPPDATA%\Programs\bigscreen`.

Each release also has `SHA256SUMS` to check the download against, and `BUILD-flatpak.txt` and `BUILD-windows.txt`, which name the commit each was built from.

[docs/install.md](docs/install.md) walks through both step by step, including checking the download and updating safely.

## First-run setup

Run `bigscreen --check` once (in the Flatpak: `flatpak run io.github.ctcherry.bigscreen --check`). It changes nothing, but the first time it writes a commented config template:

- Linux: `~/.config/bigscreen/config.toml`
- Windows: `%APPDATA%\bigscreen\config.toml`

Fill in your Sonarr and Radarr addresses and API keys (each shows its key in Settings > General):

```toml
[sonarr]
url = "http://nas:8989"
api_key = "paste-your-sonarr-api-key-here"

[radarr]
url = "http://nas:7878"
api_key = "paste-your-radarr-api-key-here"
```

Then run `bigscreen paths`. It works out where your Media Share appears on this machine and prints `[[path_map]]` rules to paste into the config, so that the paths Sonarr and Radarr report become paths bigscreen can open. Run `bigscreen --check` again until it says "Startup checks passed", then start bigscreen from the application menu or with `bigscreen`.

The template explains every other setting, all optional: preferred audio and subtitle languages, Auto-play, refresh-rate switching and how long to hold while the TV re-locks, the accent colour, fullscreen or a window, extra mpv options, and your own keys. To keep an API key out of the config, write `api_key_file = "sonarr.key"` instead of `api_key`; the file sits next to the config and holds just the key.

## Controls

Press **?** or **F1** at any time, during a film too, to see every key, including any you changed.

![The on-screen list of keys](docs/images/keys.png)

| To | Keyboard | Game controller (Xbox layout) |
|---|---|---|
| Move | arrow keys | d-pad or left stick |
| Select | Enter or Space | A |
| Go back | Esc or Backspace | B |
| Open the Menu (mark watched, audio and subtitles, ...) | M or the Menu key | Y or ☰ |
| Search | / | View (a quick press) |
| Show the keys | ? or F1 | View (hold for half a second) |
| Page up and down | Page Up, Page Down | LB, RB |
| Go to the first or last | Home, End | |
| Jump a letter in a grid, or a chapter in a film | | LT, RT |
| Switch between fullscreen and a window | F | |

**During a film:** Enter or Space plays and pauses. Left and Right seek 10 seconds (hold them to scrub). Page Up and Page Down seek 60 seconds, as does Left or Right with Shift held. M opens the audio and subtitle choices. Esc or Backspace asks "Stop watching?" before it stops.

**TV remotes** that send standard media keys work as they are (OK, Back, Home, Play/Pause, Stop, chapter skip, Channel Up and Down). Run `bigscreen keys` and press each button to see what it sends and what bigscreen does with it; the window prints a `[keys]` line to paste into the config if you want to change it. Any number of keyboards, remotes, controllers and mice work at once. A controller drives bigscreen only while its window has the focus.

**Steam Input:** with Steam running, a controller may show up twice (the pad itself and Steam's virtual pad), so every press counts double. SDL already skips Steam's virtual pad for apps Steam didn't start; if presses still double, turn Steam Input off for that controller in Steam's settings, or add bigscreen to Steam as a non-Steam game and start it from Steam. On Linux you can also tell SDL to ignore Steam's virtual pad: `flatpak override --user --env=SDL_GAMECONTROLLER_IGNORE_DEVICES=0x28de/0x11ff io.github.ctcherry.bigscreen`. Check too that Steam's Desktop Layout isn't turning the pad into mouse and keyboard input while bigscreen is in front.

## The TV and refresh-rate switching

When a film starts, bigscreen switches the TV to the film's frame rate, holds the picture for a few seconds while the TV (and an AV receiver, if you have one) re-locks, then plays. When the film stops, the desktop's mode comes back. To turn this off, set `refresh_rate_switching = false` under `[playback]`.

- If bigscreen is closed or crashes during a film, the old mode is put back. If even that can't happen (a power cut, say), the next start puts it back before its window opens.
- If the display disappears mid-film for more than two seconds (unplugged, or a TV or receiver that drops the connection when it is turned off), the film pauses, and bigscreen switches the TV again when you press Play. On Linux, some receivers keep the connection up in standby, so turning the TV off behind one doesn't pause anything.
- On Windows, turning the TV off or on behind a receiver makes Windows reset the refresh rate. bigscreen notices, pauses the film before it switches back, and leaves it paused with the Playback Overlay up until you press Play. So on Windows, turning the TV off pauses the film.
- If nobody can see the picture for more than five seconds (the window minimised or hidden, or the screen no longer showing frames), the film pauses too.
- Only one bigscreen runs at a time. Starting it again brings the running window to the front.

## Troubleshooting

- **`bigscreen --check`** checks the config, the connection to Sonarr and Radarr, and that the Media Share paths can be read, and says what to fix. It changes nothing.
- **`bigscreen --version`** names the build: version, commit, date and build type.
- **`bigscreen display-modes`** lists the screens and modes bigscreen can see, and any display mode it still has to put back. It changes nothing.
- **The log** has the details. Its first line names the build, and pauses, display changes and failures are all there:
  - Linux: `~/.local/state/bigscreen/bigscreen.log`
  - Windows: `%LOCALAPPDATA%\bigscreen\bigscreen.log`

[docs/install.md](docs/install.md) covers more: a Media Share outside `/var/mnt` on Linux, starting at login, a shortcut on Windows, capturing the screen on Windows, and muffled or misplaced surround sound on Intel HDMI audio.

## Known limits

- bigscreen plays what Sonarr and Radarr already have. It doesn't download, request, transcode or stream to other devices, and it has no user profiles: the Household shares one watch history.
- On Linux, refresh-rate switching is tested on KDE Plasma only. A wlroots compositor should work but is untested; gamescope can't switch at all, and on other desktops films play at the desktop's rate.
- On Linux, the Flatpak can read media only under `/var/mnt` until you grant it another folder (see [docs/install.md](docs/install.md)).
- On Windows, Xbox Game Bar keeps the controller's Guide button for itself. bigscreen doesn't use it.
- On KDE Plasma, some remotes' media keys never reach bigscreen, because Plasma takes them first. OK, Space and `/` do the same jobs.

## Licence

bigscreen is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE](LICENSE).

The Flatpak and the Windows zip include libmpv built with FFmpeg's GPL options, so those builds as a whole are under the GPL version 3. The bundled libraries' own licences ship with them: in the Flatpak under `/app/share/licenses/`, in the Windows zip in `THIRD-PARTY.txt` and `licenses/`. The Inter font is under the SIL Open Font License (`assets/fonts/OFL.txt`).

## Development

Building, testing, the Windows cross build, packaging and the code's layout are in [docs/development.md](docs/development.md), and the `BIGSCREEN_*` environment switches in [docs/environment.md](docs/environment.md). The design notes are in [docs/architecture/](docs/architecture/), the decisions in [docs/adr/](docs/adr/), and the words the code uses in [GLOSSARY.md](GLOSSARY.md).
