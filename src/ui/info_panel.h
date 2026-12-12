/*
 * The Info Panel over the video (core/info_rules.h), drawn by the playback
 * painter from model->playback while info_panel is set: a dark, flat panel
 * at the top right, below the overlay's title, with a row for each stat,
 * the label dim and the value bright. Until the Player's first answer it
 * says "Reading…". It doesn't fade: it is a tool, and its rows change each
 * second anyway. Flat, as everything over the Player (a gradient bands in
 * 8-bit PQ, playback_overlay.c).
 */
#ifndef BS_UI_INFO_PANEL_H
#define BS_UI_INFO_PANEL_H

#include "ui/screens/painter.h"

void bs_info_panel_draw(const bs_model_playback *pb, bs_paint_ctx *ctx);

#endif
