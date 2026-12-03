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
void bs_hdr_surface_set_pq(bs_hdr_surface *s, const bs_hdr_meta *meta) { (void)s, (void)meta; }
void bs_hdr_surface_set_sdr(bs_hdr_surface *s) { (void)s; }
int bs_hdr_surface_pump(bs_hdr_surface *s)
{
    (void)s;
    return -1;
}
