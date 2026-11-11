/*
 * An RGB colour, as the config gives it and the Screen Model hands it on:
 * the UI's accent (Windows ticket 33, `[ui] accent`). Straight sRGB,
 * 0..1 per channel. The UI derives its shades from it (ui/accent.h).
 */
#ifndef BS_RGB_H
#define BS_RGB_H

typedef struct bs_rgb {
    float r, g, b;
} bs_rgb;

/* The default accent: the amber the UI has always drawn. */
#define BS_ACCENT_DEFAULT ((bs_rgb){1.0f, 0.74f, 0.36f})

/* The colour of 8-bit channels (0-255). #FFBD5C, the default's 8-bit
 * spelling, gives the default exactly, so writing it out changes nothing. */
static inline bs_rgb bs_rgb_from_bytes(int r, int g, int b)
{
    if (r == 0xFF && g == 0xBD && b == 0x5C)
        return BS_ACCENT_DEFAULT;
    return (bs_rgb){(float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f};
}

#endif
