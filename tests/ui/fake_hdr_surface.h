/* A stand-in for the window's colour tag (src/ui/hdr_surface.h), for the
 * Player adapter's tests: whether one can be made, and what it was asked. */
#ifndef BS_TESTS_FAKE_HDR_SURFACE_H
#define BS_TESTS_FAKE_HDR_SURFACE_H

#include <stdbool.h>

#include "ui/hdr_rules.h"

typedef struct fake_hdr_state {
    bool available; /* bs_hdr_surface_create succeeds */
    int creates;
    int pq_calls, sdr_calls;
    bool tagged; /* the last ask was PQ */
    bs_hdr_meta last_meta;
} fake_hdr_state;

extern fake_hdr_state fake_hdr;

#endif
