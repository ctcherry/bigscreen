/*
 * `bigscreen keys`: a plain full-screen window that shows each key press at
 * 10-foot size and on stdout, so a remote can be mapped: the SDL key name,
 * the kernel code, the Action it maps to now (under the config's [keys]),
 * and a line to paste into [keys]. No core, no config required, no lock. No
 * key quits it (Escape must show up): close the window or press Ctrl+C.
 */
#ifndef BS_UI_KEYS_VIEWER_H
#define BS_UI_KEYS_VIEWER_H

#include "core/input_mapper.h"

/* Runs until the window is closed. 0, or 1 with *error set to a sentence.
 * `mapper` is only asked what keys map to. Dev aids: BIGSCREEN_WINDOWED=1,
 * BIGSCREEN_SCREENSHOT=<file.png> with BIGSCREEN_KEYS_INJECT="Name:code,..."
 * (synthetic presses, then the picture and exit). */
int bs_keys_viewer_run(const bs_input_mapper *mapper, const char *font_dir, char **error);

#endif
