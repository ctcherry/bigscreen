/* Raising the window on Linux (raise_os.h): xdg-activation with the
 * second launch's token, on a private queue of SDL's Wayland connection. */
#include "ui/raise_os.h"

#include <string.h>
#include <wayland-client.h>

#include "xdg-activation-v1-client-protocol.h"

typedef struct activation {
    struct xdg_activation_v1 *manager;
} activation;

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    activation *a = data;
    if (strcmp(interface, xdg_activation_v1_interface.name) == 0 && !a->manager)
        a->manager = wl_registry_bind(registry, name, &xdg_activation_v1_interface, 1);
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t name) {}

static const struct wl_registry_listener registry_listener = {registry_global, registry_remove};

/* xdg_activation_v1.activate(token, our surface), on a private queue of
 * SDL's connection. false when not on Wayland or there's no xdg-activation. */
static bool activate_with_token(SDL_Window *window, const char *token)
{
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    struct wl_display *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    struct wl_surface *surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (!display || !surface)
        return false;
    struct wl_event_queue *queue = wl_display_create_queue(display);
    struct wl_display *wrapped = wl_proxy_create_wrapper(display);
    wl_proxy_set_queue((struct wl_proxy *)wrapped, queue);
    struct wl_registry *registry = wl_display_get_registry(wrapped);
    activation a = {0};
    wl_registry_add_listener(registry, &registry_listener, &a);
    wl_display_roundtrip_queue(display, queue);
    bool ok = a.manager != NULL;
    if (ok) {
        xdg_activation_v1_activate(a.manager, token, surface);
        xdg_activation_v1_destroy(a.manager);
        wl_display_flush(display);
    }
    wl_registry_destroy(registry);
    wl_proxy_wrapper_destroy(wrapped);
    wl_event_queue_destroy(queue);
    return ok;
}

void bs_ui_raise_os_attach(SDL_Window *window) {} /* the listener is a socket thread */

const char *bs_ui_raise_os_activate(SDL_Window *window, const char *token)
{
    bool with_token = token[0] && activate_with_token(window, token);
    return with_token ? "with its xdg-activation token" : "it brought no activation token";
}
