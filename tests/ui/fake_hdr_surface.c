/* The window's colour tag, faked; see fake_hdr_surface.h. */
#include "fake_hdr_surface.h"

#include <string.h>

#include "ui/hdr_surface.h"

fake_hdr_state fake_hdr;

static int the_surface;

bs_hdr_surface *bs_hdr_surface_create(SDL_Window *window)
{
    (void)window;
    fake_hdr.creates++;
    return fake_hdr.available ? (bs_hdr_surface *)&the_surface : NULL;
}

void bs_hdr_surface_destroy(bs_hdr_surface *s) { (void)s; }

void bs_hdr_surface_describe(bs_hdr_surface *s, const bs_hdr_meta *meta)
{
    if (!s || (fake_hdr.described && memcmp(&fake_hdr.last_meta, meta, sizeof *meta) == 0))
        return;
    fake_hdr.describes++;
    fake_hdr.described = true;
    fake_hdr.last_meta = *meta;
}

int bs_hdr_surface_ready(bs_hdr_surface *s)
{
    if (!s || !fake_hdr.described)
        return -1;
    return fake_hdr.refuse ? -1 : 1;
}

bool bs_hdr_surface_show_pq(bs_hdr_surface *s, bool pq)
{
    pq = pq && bs_hdr_surface_ready(s) == 1;
    if (s && pq != fake_hdr.shown)
        fake_hdr.tag_changes++;
    fake_hdr.shown = s && pq;
    return fake_hdr.shown;
}
