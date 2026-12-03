# Vendored Wayland protocols

The Display Mode Switcher (`src/display/`) and the window's raise
(`src/ui/raise.c`, `xdg-activation-v1.xml`) and the bench's presentation
feedback (`src/ui/pacer_linux.c`, `presentation-time.xml`) and HDR output's surface
tagging (`src/ui/hdr_surface_wayland.c`, `color-management-v1.xml`) talk to the compositor through
these. They are copied unchanged so the build (and the Flatpak, whose SDK
has no plasma-wayland-protocols) never needs them installed; Meson runs
`wayland-scanner` over them (`src/display/meson.build`, `src/ui/meson.build`).
The three output protocols are also scanned as server headers for the tests'
fake compositor (`tests/platform/fake_compositor.c`, `tests/meson.build`).

| file | from | commit | licence |
|---|---|---|---|
| `kde-output-device-v2.xml` | [plasma-wayland-protocols](https://invent.kde.org/libraries/plasma-wayland-protocols) `src/protocols/` | `1db07441870d54157e937674b99380a7dcc0fb32` (2026-10-12) | MIT-CMU (`LICENSE.MIT-CMU.txt`) |
| `kde-output-management-v2.xml` | the same | the same | MIT-CMU (`LICENSE.MIT-CMU.txt`) |
| `xdg-activation-v1.xml` (used by `src/ui/raise.c`) | [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) `staging/xdg-activation/` | release 1.49 | the permission notice in the file itself |
| `presentation-time.xml` (used by `src/ui/pacer_linux.c`, for the bench) | [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) `stable/presentation-time/` | release 1.49 | the permission notice in the file itself |
| `color-management-v1.xml` (used by `src/ui/hdr_surface_wayland.c`, HDR output) | [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) `staging/color-management/` | release 1.49 | the permission notice in the file itself |
| `wlr-output-management-unstable-v1.xml` | [wlr-protocols](https://gitlab.freedesktop.org/wlroots/wlr-protocols) `unstable/` | `1106a4a1c57562ddd438c547da4c0d6dc150d624` (2026-10-16) | the permission notice in the file itself |

bigscreen binds every interface at the lower of the compositor's version and
the version in these files, so a newer KWin keeps working; to pick up a newer
protocol version, copy the new files over these and update the table.
