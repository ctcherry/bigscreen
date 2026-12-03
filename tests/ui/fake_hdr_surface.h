/* A stand-in for the window's colour tag (src/ui/hdr_surface.h), for the
 * Player adapter's tests: whether one can be made, and what it was asked. */
#ifndef BS_TESTS_FAKE_HDR_SURFACE_H
#define BS_TESTS_FAKE_HDR_SURFACE_H

#include <stdbool.h>

#include "ui/hdr_rules.h"

typedef struct fake_hdr_state {
    bool available; /* bs_hdr_surface_create succeeds */
    bool refuse;    /* the compositor refuses the description */
    int creates;
    int describes;  /* descriptions made (a new one each time the metadata changes) */
    bool described;
    bs_hdr_meta last_meta;
    bool shown;     /* tagged PQ now */
    int tag_changes;
} fake_hdr_state;

extern fake_hdr_state fake_hdr;

#endif
