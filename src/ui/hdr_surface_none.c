/* No HDR surface tag on this OS (Windows); see hdr_surface.h. */
#include "ui/hdr_surface.h"

#include "core/log.h"

bs_hdr_surface *bs_hdr_surface_create(SDL_Window *window)
{
    (void)window;
    BS_LOG_I("hdr", "HDR output: not on this OS; HDR films are tone-mapped to SDR");
    return NULL;
}

void bs_hdr_surface_destroy(bs_hdr_surface *s) { (void)s; }
void bs_hdr_surface_describe(bs_hdr_surface *s, const bs_hdr_meta *meta) { (void)s, (void)meta; }

int bs_hdr_surface_ready(bs_hdr_surface *s)
{
    (void)s;
    return -1;
}

bool bs_hdr_surface_show_pq(bs_hdr_surface *s, bool pq)
{
    (void)s, (void)pq;
    return false;
}
