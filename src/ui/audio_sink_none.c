/* No way to close the audio device (see audio_sink.h): Windows, whose
 * WASAPI shared mode has no call to suspend an endpoint the audio engine
 * holds open, and a Linux build without libpulse. The Player's
 * release_audio stays NULL, and the core waits for its timer instead. */
#include "ui/audio_sink.h"

#include <stddef.h>

bool bs_audio_sink_available(void) { return false; }

bs_audio_sink *bs_audio_sink_create(void (*done)(void *ctx, const bs_audio_sink_result *result), void *ctx)
{
    (void)done, (void)ctx;
    return NULL;
}

void bs_audio_sink_destroy(bs_audio_sink *s) { (void)s; }

void bs_audio_sink_release(bs_audio_sink *s) { (void)s; }
