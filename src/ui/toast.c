#include "ui/toast.h"

#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"

#define TOAST_W 900.0f
#define PAD_X 30.0f
#define PAD_Y 26.0f
#define DOT 14.0f
#define TEXT_GAP 20.0f
#define TEXT_SIZE 30.0f
#define LINE_H 40.0f

void bs_toast_draw(bs_text *text, const bs_screen_model *model)
{
    const char *sentence = model->notices.toast;
    if (!sentence)
        return;
    float text_x_off = PAD_X + DOT + TEXT_GAP;
    float text_w = TOAST_W - text_x_off - PAD_X;
    int lines = bs_text_width(text, BS_FONT_MEDIUM, TEXT_SIZE, sentence) > text_w ? 2 : 1;
    float h = 2 * PAD_Y + (float)lines * LINE_H - 6;
    bs_rect r = {BS_CONTENT_RIGHT - TOAST_W, BS_SAFE_Y + 10, TOAST_W, h}; /* right edge on the content's */
    /* Flat, no shadow: toasts show over the Player too, where gradients band
     * in 8-bit PQ (playback_overlay.c). */
    bs_gfx_rrect(r, 22, (bs_color){0.13f, 0.13f, 0.15f, 0.98f}, (bs_color){0.13f, 0.13f, 0.15f, 0.98f});
    bs_gfx_rrect((bs_rect){r.x + PAD_X, r.y + PAD_Y + 8, DOT, DOT}, DOT / 2, bs_accent(), bs_accent());
    bs_text_draw_wrapped(text, BS_FONT_MEDIUM, TEXT_SIZE, r.x + text_x_off, r.y + PAD_Y + 29, text_w, LINE_H, 2,
                         BS_ALIGN_LEFT, sentence, BS_COLOR_TEXT);
}
