/*
 * Closing the audio device before a display mode change (ticket 52c).
 *
 * With PipeWire the HDMI ALSA PCM keeps running for 5 s after the last
 * stream stops (WirePlumber suspends an idle sink only then), so a mode
 * set right after Stop retrains the HDMI link with the PCM open. Over the
 * pulse protocol a client can suspend a sink at once:
 * pa_context_suspend_sink_by_index(i, 1) makes pipewire-pulse send the same
 * SPA Suspend command WirePlumber does, which closes the PCM in a few ms,
 * from inside the Flatpak with only --socket=pulseaudio. On pipewire-pulse
 * the suspend isn't sticky: the next stream reopens the PCM as usual.
 *
 * bs_audio_sink_release first waits (at most 250 ms) until no sink is
 * RUNNING, so a stream that is still draining (mpv's, a few ms after its
 * AO closed) can finish, then suspends every IDLE sink and waits (at most
 * 100 ms) for each to read SUSPENDED. A sink that another application keeps
 * RUNNING is left alone (suspending it would give that application a
 * dropout and reopen the PCM at once anyway). Only on pipewire-pulse
 * (the server name contains "PipeWire"): on real PulseAudio a suspend is
 * sticky, and that is left to the caller's timer.
 *
 * Linux with libpulse: audio_sink_pulse.c, one libpulse context on a
 * pa_threaded_mainloop, connected on bs_audio_sink_create. Elsewhere
 * (Windows, where WASAPI's shared mode has no equivalent, or a Linux build
 * without libpulse): audio_sink_none.c, where create returns NULL.
 */
#ifndef BS_UI_AUDIO_SINK_H
#define BS_UI_AUDIO_SINK_H

#include <stdbool.h>

typedef struct bs_audio_sink bs_audio_sink;

/* A release's outcome, for the caller's log. */
typedef struct bs_audio_sink_result {
    bool closed;     /* every sink we could close is SUSPENDED */
    double ms;       /* from bs_audio_sink_release to the answer */
    char note[200];  /* what was done: "suspended 1 sink (alsa_output...)", "not PipeWire (PulseAudio 17.0)" */
} bs_audio_sink_result;

/* Whether this build can close a sink at all (false in audio_sink_none.c). */
bool bs_audio_sink_available(void);
/* `done` is called once per release, with the result valid only during
 * the call, on the sink's own thread (or inside bs_audio_sink_release when
 * it can answer at once, e.g. with no sound server): it only hands the
 * result to the caller's thread. NULL where there is no way to close a
 * sink (see above). */
bs_audio_sink *bs_audio_sink_create(void (*done)(void *ctx, const bs_audio_sink_result *result), void *ctx);
/* Disconnects and joins the thread; a release in flight is dropped. */
void bs_audio_sink_destroy(bs_audio_sink *s);
/* Starts a release; returns at once. One at a time: a release asked while
 * one runs starts again once it has answered (two answers in all). */
void bs_audio_sink_release(bs_audio_sink *s);

#endif
