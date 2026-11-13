/*
 * The real instance layer (src/platform/instance.c over
 * instance_os_win32.c) in a fake app, for test_cli_instance_win32: what a
 * plain launch does on Windows, with an SDL window of bigscreen's class in
 * place of the app. In order:
 *
 *   - bs_instance_acquire: a second launch raises the running one and
 *     exits 0, or waits for the mutex while nobody answers;
 *   - appends "started pid=<pid>" to $FAKE_APP_LOG;
 *   - FAKE_APP_EXIT=<n>: holds the mutex for FAKE_APP_HOLD_MS (default 0)
 *     with no window, appends "exiting" and exits n;
 *   - otherwise listens, waits FAKE_APP_WINDOW_DELAY_MS (default 0) with no
 *     window, registers the class with SDL_RegisterApp, opens a hidden SDL
 *     window, hands its HWND to the listener and appends "listening yes";
 *   - appends "raise token=<token>" for each request (the token is always
 *     "" on Windows);
 *   - on WM_ENDSESSION (wParam TRUE: the session is ending) appends
 *     "session ending", runs the closing order (the put-back step, stop
 *     listening, let go of the mutex) and appends "session end done",
 *     all before the message returns; it then runs on until closed;
 *   - on WM_CLOSE (cli_proc_close) the window goes, then the closing order
 *     runs: the put-back step (FAKE_APP_PUT_BACK_MS long, between "putting
 *     back" and "put back done"), stop listening, let go of the mutex; it
 *     appends "closing sent", sleeps FAKE_APP_CLOSE_THEN_SLEEP ms (a slow
 *     teardown), appends "exiting" and exits 3 (7 after a sleep).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "compat.h"
#include "platform/instance.h"
#include "platform/instance_win32.h"

static Uint32 wake_event;

static void note(const char *fmt, ...) BS_PRINTF(1, 2);
static void note(const char *fmt, ...)
{
    const char *path = getenv("FAKE_APP_LOG");
    FILE *f = path ? fopen(path, "ab") : NULL; /* "\n" lines, as on Linux */
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int env_int(const char *name, int fallback)
{
    const char *v = getenv(name);
    return v && v[0] ? atoi(v) : fallback;
}

/* The listener's wake, from inside the window's message handling. */
static void wake(void)
{
    SDL_Event e = {.type = wake_event};
    SDL_PushEvent(&e);
}

static void put_back(void *ctx)
{
    (void)ctx;
    note("putting back");
    Sleep((DWORD)env_int("FAKE_APP_PUT_BACK_MS", 0));
    note("put back done");
}

/* As app_os_win32.c's session_ending, with the fake put-back step. */
static void session_ending(void *ctx)
{
    (void)ctx;
    note("session ending");
    bs_instance_closing(put_back, NULL);
    note("session end done");
}

int main(void)
{
    SDL_SetMainReady();
    int rc = bs_instance_acquire();
    if (rc >= 0)
        return rc;
    note("started pid=%lu", (unsigned long)GetCurrentProcessId());
    const char *exit_with = getenv("FAKE_APP_EXIT");
    if (exit_with) {
        Sleep((DWORD)env_int("FAKE_APP_HOLD_MS", 0));
        note("exiting");
        return atoi(exit_with);
    }

    bool listening = bs_instance_listen_start();
    bs_instance_set_wake(wake);
    Sleep((DWORD)env_int("FAKE_APP_WINDOW_DELAY_MS", 0));
    char window_class[64];
    if (!bs_instance_win32_window_class(window_class, sizeof window_class) ||
        !SDL_RegisterApp(window_class, CS_BYTEALIGNCLIENT | CS_OWNDC, NULL) || !SDL_Init(SDL_INIT_VIDEO)) {
        note("no window: %s", SDL_GetError());
        return 98;
    }
    wake_event = SDL_RegisterEvents(1);
    SDL_Window *window = SDL_CreateWindow("fake bigscreen", 320, 180, SDL_WINDOW_HIDDEN);
    HWND hwnd = window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                                NULL)
                       : NULL;
    if (!hwnd) {
        note("no window: %s", SDL_GetError());
        return 98;
    }
    bs_instance_win32_on_session_end(session_ending, NULL);
    bs_instance_win32_set_window(hwnd);
    note("listening %s", listening ? "yes" : "no");

    for (bool quit = false; !quit;) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 200))
            quit = e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        char token[BS_INSTANCE_TOKEN_MAX];
        while (bs_instance_take(token))
            note("raise token=%s", token);
    }

    /* As the app: the window goes first, then the closing order. */
    SDL_DestroyWindow(window);
    bs_instance_closing(put_back, NULL);
    note("closing sent");
    int slow = env_int("FAKE_APP_CLOSE_THEN_SLEEP", 0);
    Sleep((DWORD)slow);
    SDL_Quit();
    SDL_UnregisterApp();
    note("exiting");
    return slow ? 7 : 3;
}
