#!/bin/sh
# The Flatpak's command. Flatpak always points XDG_STATE_HOME at
# ~/.var/app/<id>/.local/state (finish-args can't override it), and unlike the
# xdg-config/cache/data grants, the ~/.local/state/bigscreen grant isn't
# mirrored there. Point it back at ~/.local/state so bigscreen.log lands in
# ~/.local/state/bigscreen, as with a native build (ADR 0006). Always that
# folder, even when the host sets XDG_STATE_HOME elsewhere: the manifest's
# grant is fixed to ~/.local/state/bigscreen, and no other state folder is
# reachable from the sandbox.
export XDG_STATE_HOME="$HOME/.local/state"
exec /app/bin/bigscreen "$@"
