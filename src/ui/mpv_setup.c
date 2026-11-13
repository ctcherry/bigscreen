/* A fresh mpv's setup, the pure part; see mpv_setup.h. */
#include "ui/mpv_setup.h"

#include <stdlib.h>
#include <string.h>

/* Out of memory ends the app, as bs_xmalloc does (this library doesn't link core). */
static void *must(void *ptr)
{
    if (!ptr)
        abort();
    return ptr;
}

void bs_mpv_names_set(bs_mpv_names *n, const bs_player_option *options, size_t count)
{
    bs_mpv_names_free(n);
    if (!count)
        return;
    n->names = must(malloc(count * sizeof *n->names));
    for (size_t i = 0; i < count; i++) {
        size_t len = strlen(options[i].name) + 1;
        n->names[i] = memcpy(must(malloc(len)), options[i].name, len);
    }
    n->count = count;
}

bool bs_mpv_names_has(const bs_mpv_names *n, const char *name)
{
    for (size_t i = 0; i < n->count; i++)
        if (strcmp(n->names[i], name) == 0)
            return true;
    return false;
}

void bs_mpv_names_free(bs_mpv_names *n)
{
    for (size_t i = 0; i < n->count; i++)
        free(n->names[i]);
    free(n->names);
    n->names = NULL;
    n->count = 0;
}

const char *bs_mpv_log_request(bool debug) { return debug ? "v" : "warn"; }

bool bs_mpv_shutdown_ends_file(bool awaiting_start, int64_t current_entry)
{
    return awaiting_start || current_entry != 0;
}
