#!/bin/sh
# The Flatpak's command. Flatpak always points XDG_STATE_HOME at
# ~/.var/app/<id>/.local/state (finish-args can't override it), and unlike the
# xdg-config/cache/data grants, the ~/.local/state/bigscreen grant isn't
# mirrored there. Point it back at the host's state dir so bigscreen.log lands
# in ~/.local/state/bigscreen, as with a native build (ADR 0006).
export XDG_STATE_HOME="${HOST_XDG_STATE_HOME:-$HOME/.local/state}"
exec /app/bin/bigscreen "$@"
