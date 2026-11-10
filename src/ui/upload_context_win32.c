/* The upload thread's GL context on Windows; see upload_context_os.h.
 * None: art is uploaded on the loop thread under the frame budget. A WGL
 * context sharing SDL's could come later if winbox's frame times call
 * for it. */
#include "ui/upload_context_os.h"

#include <stddef.h>

#include "core/log.h"

bs_upload_context *bs_upload_context_create(void)
{
    BS_LOG_D("ui", "no upload thread on Windows: art is uploaded on the loop thread");
    return NULL;
}

bool bs_upload_context_make_current(bs_upload_context *u) { return false; }
void bs_upload_context_release(bs_upload_context *u) {}
void bs_upload_context_destroy(bs_upload_context *u) {}
