/*
 * The app's side of single instance (ticket 11): a thread that accepts on
 * the socket the Supervisor opened (cli/supervisor.h) and takes "raise"
 * requests from second launches:
 *
 *     raise\n
 *     token=<xdg-activation token>\n     (optional)
 *
 * Each is answered "ok\n". The latest request is kept for the loop, which
 * is woken (bs_ui_wake) and takes it with bs_raise_listener_take on its own
 * thread. Plain POSIX: no SDL, no core.
 */
#ifndef BS_PLATFORM_RAISE_LISTENER_H
#define BS_PLATFORM_RAISE_LISTENER_H

#include <stdbool.h>
#include <stddef.h>

#define BS_RAISE_TOKEN_MAX 256

typedef struct bs_raise_listener bs_raise_listener;

/* Takes ownership of listen_fd. NULL when listen_fd < 0. */
bs_raise_listener *bs_raise_listener_start(int listen_fd);
/* Stops the thread and closes the socket. NULL is fine. */
void bs_raise_listener_stop(bs_raise_listener *l);

/* Called (from the listener's thread) after each request; NULL to unhook. */
void bs_raise_listener_set_wake(bs_raise_listener *l, void (*wake)(void));

/* True once per request (requests that arrive together count as one). The
 * request's activation token, or "", goes to token. */
bool bs_raise_listener_take(bs_raise_listener *l, char token[BS_RAISE_TOKEN_MAX]);

#endif
