/* Built in place of a test that needs the fake compositor when this
 * machine has no wayland-server (tests/meson.build): skipped. */
#include <stdio.h>

int main(void)
{
    fprintf(stderr, "skipped: no wayland-server here, so no fake compositor to test against\n");
    return 77;
}
