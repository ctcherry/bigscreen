<img src="assets/icon.svg" width="64" height="64" alt="">

# bigscreen

Created in [T3 Code](https://t3.codes).

Household admin: [installing on linuxbox or a Windows PC](docs/install.md).

## Controllers and Steam Input

The pad layout is fixed (Xbox): d-pad and left stick move, A selects (on press), B goes back, Y and ☰ open the Menu, View opens Search (on release; held 500 ms it shows the keys overlay), X deletes in Search, LB/RB page (a screen of cards, the Season on a Series page, ±60 s and the fast scrub in playback), LT/RT jump a letter in the grids or a chapter in playback. Any number of pads, keyboards, remotes and mice work at once. A pad only drives bigscreen while its window has focus (SDL's default).

With Steam running, Steam Input may present a real pad twice: the pad itself and Steam's virtual pad, so every press counts double. SDL already skips Steam's virtual pad for apps Steam didn't launch; if doubling still shows, either list the device in `SDL_GAMECONTROLLER_IGNORE_DEVICES` (e.g. `flatpak override --user --env=SDL_GAMECONTROLLER_IGNORE_DEVICES=0x28de/0x11ff io.github.ctcherry.bigscreen`; SDL honours it), or turn Steam Input off for that controller, and check that Steam's Desktop Layout isn't also turning the pad into mouse and keyboard input while bigscreen is in front.

## Development

See [docs/development.md](docs/development.md) and [docs/environment.md](docs/environment.md).
