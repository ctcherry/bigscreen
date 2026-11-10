/* Which Display the window is on, on Linux; see display_target.h. Nothing:
 * the Wayland backend picks its Display as before. */
#include "ui/display_target.h"

void bs_ui_display_target(SDL_Window *window, struct bs_display_adapter *display)
{
    (void)window;
    (void)display;
}
