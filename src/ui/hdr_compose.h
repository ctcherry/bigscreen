/*
 * HDR10 frames (.scratch/hdr-output, ticket 01): the video and the UI drawn
 * apart, then put together in PQ.
 *
 * In HDR10 mpv writes PQ/BT.2020 (target-trc=pq, target-prim=bt.2020), but
 * the UI is drawn in sRGB-ish values and its dims and fades darken what is
 * beneath by multiplying it; multiplying PQ code values would crush the
 * picture. So mpv renders into a 10-bit texture, the UI into an RGBA8 layer
 * cleared to transparent (gfx draws premultiplied "over", so the layer holds
 * exactly what would have been laid over the video), and one full-screen
 * pass puts the layer over the video as SDR would have: both in gamma 2.2
 * relative to the SDR reference white (203 cd/m², BT.2408), the UI's
 * BT.709 colours taken into BT.2020, then back to PQ. A pixel the UI left
 * untouched is the video's, unchanged.
 *
 * GL calls on the loop's thread with its context current. Textures are
 * made at the first HDR10 frame and freed by bs_hdr_compose_release.
 */
#ifndef BS_UI_HDR_COMPOSE_H
#define BS_UI_HDR_COMPOSE_H

#include <stdbool.h>

/* The SDR reference white, cd/m² (ITU-R BT.2408). */
#define BS_HDR_SDR_WHITE_NITS 203.0f

/* The framebuffer mpv renders this frame into (fb_w × fb_h, RGB10_A2), or 0
 * if it couldn't be made (then draw as SDR). */
unsigned bs_hdr_compose_video_target(int fb_w, int fb_h);
/* The UI's layer, bound and cleared to transparent; 0 if it couldn't be made. */
unsigned bs_hdr_compose_ui_target(int fb_w, int fb_h);
/* Puts the UI over the video into the default framebuffer, PQ encoded. */
void bs_hdr_compose_finish(int fb_w, int fb_h);
/* Frees the textures (out of HDR10). */
void bs_hdr_compose_release(void);

#endif
