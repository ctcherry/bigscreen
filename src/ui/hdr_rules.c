/* HDR output's rules; see hdr_rules.h. */
#include "ui/hdr_rules.h"

#include <math.h>
#include <string.h>

bool bs_hdr_source(const char *transfer)
{
    return transfer && (strcmp(transfer, "pq") == 0 || strcmp(transfer, "hlg") == 0);
}

bs_hdr_out bs_hdr_decide(const bs_hdr_inputs *in, const char **why)
{
    const char *no = NULL;
    if (!bs_hdr_source(in->transfer))
        no = "not an HDR source";
    else if (!in->allowed)
        no = "HDR off";
    else if (in->user_target)
        no = "[mpv] sets the target";
    else if (!in->platform)
        no = "no HDR surface here";
    else if (!in->desktop_hdr)
        no = "desktop SDR";
    if (why)
        *why = no ? no : "";
    return no ? BS_HDR_OUT_SDR : BS_HDR_OUT_HDR10;
}

static bool given(double v) { return isfinite(v) && v > 0; }

static int chroma(double v) { return (int)lround(v * 1e6); }

void bs_hdr_meta_from_mpv(const double prim[8], double min_luma, double max_luma, double max_cll, double max_fall,
                          bs_hdr_meta *out)
{
    /* P3-D65, as most HDR10 masters. */
    static const double p3[8] = {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290};
    bool prim_ok = prim != NULL;
    for (int i = 0; prim_ok && i < 8; i++)
        prim_ok = given(prim[i]) && prim[i] < 1.0;
    const double *p = prim_ok ? prim : p3;
    out->red_x = chroma(p[0]), out->red_y = chroma(p[1]);
    out->green_x = chroma(p[2]), out->green_y = chroma(p[3]);
    out->blue_x = chroma(p[4]), out->blue_y = chroma(p[5]);
    out->white_x = chroma(p[6]), out->white_y = chroma(p[7]);
    /* Mastering luminance: a peak from 100 to 10000 cd/m², a black below
     * it. mpv reports 1000/0.005-style values; anything else is the
     * default. */
    bool lum_ok = given(max_luma) && max_luma >= 100 && max_luma <= 10000;
    double max_l = lum_ok ? max_luma : 1000.0;
    double min_l = isfinite(min_luma) && min_luma >= 0 && min_luma < max_l && lum_ok ? min_luma : 0.005;
    out->max_lum = (unsigned)lround(max_l);
    out->lum_assumed = !lum_ok;
    out->min_lum = (unsigned)lround(min_l * 1e4);
    /* The protocol wants MaxCLL/MaxFALL within the mastering range and
     * MaxFALL <= MaxCLL; leave out what doesn't fit. */
    out->max_cll = given(max_cll) && max_cll <= 10000 ? (unsigned)lround(max_cll) : 0;
    out->max_fall = given(max_fall) && max_fall <= 10000 ? (unsigned)lround(max_fall) : 0;
    if (out->max_cll && out->max_fall > out->max_cll)
        out->max_fall = 0;
}
