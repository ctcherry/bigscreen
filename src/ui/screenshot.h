/* Dev aid: the GL back buffer to a PNG (BIGSCREEN_SCREENSHOT). */
#ifndef BS_UI_SCREENSHOT_H
#define BS_UI_SCREENSHOT_H

#include <stdbool.h>

/* Reads the current read buffer (call after drawing, before the swap). */
bool bs_screenshot_write(const char *path, int w, int h);

#endif
