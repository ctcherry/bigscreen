/*
 * The Wayland pacer on a given connection and surface (Linux only, ADR
 * 0012): what bs_pacer_create does on Wayland once it has SDL's display
 * and surface, without SDL or the swap interval. tests/ui/test_pacer_wayland.c
 * uses it on a socketpair with a fake compositor at the other end.
 */
#ifndef BS_UI_PACER_WAYLAND_H
#define BS_UI_PACER_WAYLAND_H

#include "ui/pacer.h"

struct wl_display;
struct wl_surface;

bs_pacer *bs_pacer_create_wayland(struct wl_display *display, struct wl_surface *surface);

#endif
