/*
 * HDR output's rules (.scratch/hdr-output, ticket 01): whether a file goes
 * out as HDR10 or SDR, and the HDR metadata the window's surface is tagged
 * with. Pure, so tests/ui/ can check them; the Player adapter
 * (player_mpv.c) applies them.
 *
 * HDR10 out needs all of: the setting not "off" ([playback] hdr, or the
 * title's own choice in the Playback Overlay), a platform that can tag the
 * surface PQ/BT.2020 with a 10-bit framebuffer (Wayland with
 * wp_color_manager_v1), the desktop in HDR on the window's output, a PQ or
 * HLG source, and no [mpv] target-trc/target-prim of the user's. Otherwise
 * SDR, as before: 2160p HDR clipped to SDR.
 */
#ifndef BS_UI_HDR_RULES_H
#define BS_UI_HDR_RULES_H

#include <stdbool.h>

typedef enum bs_hdr_out {
    BS_HDR_OUT_SDR,
    BS_HDR_OUT_HDR10,
} bs_hdr_out;

typedef struct bs_hdr_inputs {
    bool allowed;        /* the setting and the title's choice allow it */
    bool platform;       /* the surface can be tagged PQ/BT.2020, 10-bit */
    bool desktop_hdr;    /* the window's output is in HDR */
    const char *transfer; /* mpv's video-params/gamma ("pq", "hlg", "bt.1886", ...), NULL unknown */
    bool user_target;    /* [mpv] sets target-trc or target-prim */
} bs_hdr_inputs;

/* An HDR transfer: PQ or HLG. */
bool bs_hdr_source(const char *transfer);

/* The decision, and why not when SDR ("not an HDR source", "desktop SDR",
 * ...; a static string, "" for HDR10). */
bs_hdr_out bs_hdr_decide(const bs_hdr_inputs *in, const char **why);

/* The surface's HDR metadata, in wp_color_management_v1's units:
 * chromaticities × 1e6, min luminance × 1e4 cd/m², max luminance, MaxCLL
 * and MaxFALL in cd/m² (0 = not given). */
typedef struct bs_hdr_meta {
    int red_x, red_y, green_x, green_y, blue_x, blue_y, white_x, white_y;
    unsigned min_lum;   /* 0.0001 cd/m² */
    unsigned max_lum;   /* cd/m² */
    unsigned max_cll;   /* 0 = unknown */
    unsigned max_fall;  /* 0 = unknown */
    unsigned lum_assumed; /* 1: the mastering luminance is the default, mpv gave none that fits */
} bs_hdr_meta;

/* mpv's video-params values as read (NaN or <= 0 = absent): prim[8] the
 * mastering display's red, green, blue and white x/y (NULL: not known;
 * mpv 0.42 doesn't give them); min_luma, max_luma
 * in cd/m²; max_cll, max_fall. Absent or nonsense mastering data becomes
 * P3-D65 at 0.005-1000 cd/m², the common HDR10 mastering; MaxCLL/MaxFALL
 * stay 0 when absent. */
void bs_hdr_meta_from_mpv(const double prim[8], double min_luma, double max_luma, double max_cll, double max_fall,
                          bs_hdr_meta *out);

#endif
