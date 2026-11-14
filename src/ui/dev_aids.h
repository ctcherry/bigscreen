/*
 * The window's dev aids' pure parts (loop.c drives them):
 * BIGSCREEN_SCREENSHOT writes a settled frame and ends the app;
 * BIGSCREEN_ACTIONS sends Actions or keys once the first frame settles,
 * on its own or before the screenshot. Pure, so tests/ui/ runs it on
 * every OS.
 */
#ifndef BS_UI_DEV_AIDS_H
#define BS_UI_DEV_AIDS_H

#include <stdbool.h>

/* Whether the loop runs the dev aids at all: a screenshot path or actions
 * (either may be NULL or empty). */
bool bs_dev_aids_wanted(const char *screenshot_path, const char *actions);

/* The next BIGSCREEN_ACTIONS token (split at commas and spaces, in place),
 * or NULL at the end; *next is where the one after starts. Not strtok_r:
 * mingw-w64's sets its place to NULL after the last token, and a list
 * resumed after a "wait:" would then start over. */
char *bs_dev_next_token(char **next);

/* "repeat" (a soak run, tests/e2e/soak.sh): the list starts over. buf is
 * the tokenised copy of script (as long as it), which gets script back;
 * *next is its first token again. */
#define BS_DEV_REPEAT "repeat"
void bs_dev_rewind(char *buf, const char *script, char **next);

/* "hide:<ms>" (the soak's not-presenting variant, tests/e2e/soak.sh): the
 * window is hidden and shown again that many ms later, so the output stops
 * presenting and starts again (the core's not-presenting rules, UL-3).
 * The ms (> 0), or -1 when tok isn't such a token. */
double bs_dev_hide_ms(const char *tok);

/* Whether the screenshot is due: with a delay (>= 0) once that many ms have
 * passed since the anchor (the moment the actions were sent, or with none
 * the first settled frame), on every screen; with no delay (< 0) as soon as
 * the frame is settled. */
bool bs_dev_shot_due(double delay_ms, double anchor_ms, double now_ms, bool settled);

/* After the shot (ticket 63): the app ends once a settled frame is on
 * screen, or BS_DEV_FINISH_MS after the shot at the latest. A shot taken
 * mid-motion (a delay) then doesn't leave the window frozen with the focus
 * ring between two rows while the app closes; the PNG keeps the frame it
 * asked for. */
#define BS_DEV_FINISH_MS 1000.0
bool bs_dev_end_due(double shot_ms, double now_ms, bool settled);

#endif
