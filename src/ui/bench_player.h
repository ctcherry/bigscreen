/*
 * `--bench`'s stand-in Player (ticket 41), so its `return` phase can play
 * and stop on a Movie page without libmpv and without a display switch:
 * the dev box must never switch modes, and the bench measures our side of
 * the way back from playback, not mpv's.
 *
 * bs_bench_player_install swaps the ports' Player for one that takes any
 * load, and wraps the Display port so the core neither reads the mode
 * nor asks for a switch or a put-back (playback starts at the display's
 * rate as it is). Nothing else changes. The script never presses Play
 * outside that phase. bs_bench_player_poll answers a load with the first
 * frame (BS_PLAYER_LOADED), and the core starts playing: the playback
 * screen draws every vsync as with a film. It sends no position, so
 * nothing counts as played and no Watch State is saved.
 */
#ifndef BS_UI_BENCH_PLAYER_H
#define BS_UI_BENCH_PLAYER_H

#include <stdbool.h>

#include "core/core.h"
#include "core/ports.h"

/* Before the core opens with `ports`. */
void bs_bench_player_install(bs_ports *ports);
/* Dev (BIGSCREEN_DEV_FAKE_PLAYER=1, ticket 39): the same stand-in in a
 * normal run, so the playback overlay and the track picker open without
 * libmpv, a file or a display switch. With the first frame it also sends
 * a made-up track list (English audio and subtitles, and other languages
 * behind "More languages…", enough to scroll the picker), and a load
 * wakes the loop, which polls it through the CLI's poll_core. It answers
 * the Info Panel's asks with made-up stats (a 4K HDR10 film). */
void bs_bench_player_install_dev(bs_ports *ports);
/* The loop's thread, with the core: delivers what a load is owed. */
void bs_bench_player_poll(bs_core *core);
/* Loads taken so far (for the report). */
unsigned bs_bench_player_loads(void);

#endif
