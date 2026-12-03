/* The window's colour tag, faked; see fake_hdr_surface.h. */
#include "fake_hdr_surface.h"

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

void bs_hdr_surface_set_pq(bs_hdr_surface *s, const bs_hdr_meta *meta)
{
    if (!s)
        return;
    fake_hdr.pq_calls++;
    fake_hdr.tagged = true;
    fake_hdr.last_meta = *meta;
}

void bs_hdr_surface_set_sdr(bs_hdr_surface *s)
{
    if (!s)
        return;
    fake_hdr.sdr_calls++;
    fake_hdr.tagged = false;
}

int bs_hdr_surface_pump(bs_hdr_surface *s) { return s && fake_hdr.tagged ? 1 : -1; }
