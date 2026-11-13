#include "ui/keys_viewer.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/keys.h"
#include "ui/screenshot.h"
#include "ui/text.h"
#include "ui/window_os.h"

#define HISTORY 5

typedef struct press {
    char *name;
    int code;
    bool mapped;
    bs_action action;
} press;

typedef struct viewer {
    press shown[HISTORY]; /* newest first */
    int count;
} viewer;

/* The [keys] text for a press: by name when SDL names it, else by code. */
static char *keys_line(const press *p, bool by_code)
{
    const char *action = p->mapped ? bs_action_name(p->action) : "ACTION";
    if (by_code || !p->name[0])
        return bs_xasprintf("%s = [\"scancode:%d\"]", action, p->code);
    return bs_xasprintf("%s = [\"%s\"]", action, p->name);
}

static void add_press(viewer *v, const bs_input_mapper *mapper, const char *name, int code)
{
    free(v->shown[HISTORY - 1].name);
    memmove(&v->shown[1], &v->shown[0], (HISTORY - 1) * sizeof v->shown[0]);
    press *p = &v->shown[0];
    *p = (press){.name = bs_xstrdup(name), .code = code};
    p->mapped = bs_input_mapper_lookup(mapper, name, code, &p->action);
    if (v->count < HISTORY)
        v->count++;

    char *line = keys_line(p, false);
    printf("key \"%s\"  code %d  ->  %s    %s", name, code, p->mapped ? bs_action_name(p->action) : "(no action)", line);
    free(line);
    if (code > 0 && name[0]) {
        line = keys_line(p, true);
        printf("    or    %s", line);
        free(line);
    }
    putchar('\n');
    fflush(stdout);
}

static void draw(viewer *v, bs_text *text, int fb_w, int fb_h)
{
    bs_gfx_begin(fb_w, fb_h, bs_view_fit(fb_w, fb_h), BS_COLOR_BG);
    float x = 160;
    bs_text_draw(text, BS_FONT_MEDIUM, 40, x, 120, "bigscreen keys", BS_COLOR_TEXT_DIM);
    bs_text_draw(text, BS_FONT_REGULAR, 30, x, 170, "Press any key or remote button. Close the window to quit.",
                 BS_COLOR_TEXT_DIM);
    if (v->count == 0) {
        bs_text_draw(text, BS_FONT_SEMIBOLD, 96, x, 520, "Waiting for a key", BS_COLOR_TEXT);
    } else {
        const press *p = &v->shown[0];
        bs_text_draw(text, BS_FONT_SEMIBOLD, 120, x, 400, p->name[0] ? p->name : "(no name)", bs_accent());
        char *code = p->code > 0 ? bs_xasprintf("%s %d", bs_keys_code_kind(), p->code)
                                 : bs_xasprintf("%s unknown", bs_keys_code_kind());
        bs_text_draw(text, BS_FONT_MEDIUM, 56, x, 500, code, BS_COLOR_TEXT);
        free(code);
        char *act = p->mapped ? bs_xasprintf("Action: %s", bs_action_name(p->action)) : bs_xstrdup("Action: none");
        bs_text_draw(text, BS_FONT_MEDIUM, 56, x, 580, act, BS_COLOR_TEXT);
        free(act);
        char *line = keys_line(p, false);
        bs_text_draw(text, BS_FONT_REGULAR, 44, x, 690, "Paste into [keys]:", BS_COLOR_TEXT_DIM);
        bs_text_draw(text, BS_FONT_MEDIUM, 52, x, 760, line, BS_COLOR_TEXT);
        free(line);
        if (p->code > 0 && p->name[0]) {
            line = keys_line(p, true);
            bs_text_draw(text, BS_FONT_REGULAR, 40, x, 830, line, BS_COLOR_TEXT_DIM);
            free(line);
        }
        for (int i = 1; i < v->count; i++) {
            char *old = bs_xasprintf("%s   %d   %s", v->shown[i].name[0] ? v->shown[i].name : "(no name)",
                                     v->shown[i].code, v->shown[i].mapped ? bs_action_name(v->shown[i].action) : "-");
            bs_text_draw(text, BS_FONT_REGULAR, 30, x, 900 + 38.0f * (float)(i - 1), old, BS_COLOR_TEXT_DIM);
            free(old);
        }
    }
    bs_gfx_end();
}

/* BIGSCREEN_KEYS_INJECT: "AC Back:158,Return:28" as synthetic presses. */
static void inject(const char *list)
{
    char *copy = bs_xstrdup(list);
    char *save = NULL;
    for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char *colon = strrchr(tok, ':');
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.down = true;
        if (colon) {
            *colon = '\0';
            e.key.raw = (Uint32)atoi(colon + 1);
        }
        e.key.key = SDL_GetKeyFromName(tok);
        SDL_PushEvent(&e);
    }
    free(copy);
}

int bs_keys_viewer_run(const bs_input_mapper *mapper, const char *font_dir, char **error)
{
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.ctcherry.bigscreen");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        *error = bs_xasprintf("bigscreen couldn't open its window (%s). Start it from a desktop session.",
                              SDL_GetError());
        return 1;
    }
    int rc = 1;
    SDL_Window *window = NULL;
    SDL_GLContext ctx = NULL;
    bs_text *text = NULL;
    bool gfx = false;
    viewer v = {0};

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    const char *windowed_env = getenv("BIGSCREEN_WINDOWED");
    bool windowed = windowed_env && windowed_env[0] && strcmp(windowed_env, "0") != 0;
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    int w = 1920, h = 1080;
    if (windowed) {
        flags |= SDL_WINDOW_RESIZABLE;
    } else {
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &bounds)) {
            w = bounds.w;
            h = bounds.h;
        }
        flags |= SDL_WINDOW_FULLSCREEN;
    }
    window = SDL_CreateWindow("bigscreen keys", w, h, flags);
    if (!window) {
        *error = bs_xasprintf("bigscreen couldn't open its window (%s).", SDL_GetError());
        goto out;
    }
    bs_window_os_set_icons(window);
    ctx = SDL_GL_CreateContext(window);
    if (!ctx) {
        *error = bs_xasprintf("bigscreen needs OpenGL 3.3, and the driver refused it (%s).", SDL_GetError());
        goto out;
    }
    SDL_GL_SetSwapInterval(1);
    if (!(gfx = bs_gfx_init(error)))
        goto out;
    text = bs_text_create(font_dir, error);
    if (!text)
        goto out;

    printf("bigscreen keys: press keys on the keyboard or remote. Ctrl+C or closing the window quits.\n");
    printf("code: the %s; \"scancode:N\" in [keys] means that number.\n", bs_keys_code_kind());
    fflush(stdout);
    const char *shot = getenv("BIGSCREEN_SCREENSHOT");
    if (shot && !shot[0])
        shot = NULL;
    const char *inj = getenv("BIGSCREEN_KEYS_INJECT");
    if (inj && inj[0])
        inject(inj);
    int shot_frames = 0;

    bool quit = false;
    bool dirty = true;
    while (!quit) {
        SDL_Event e;
        if (!SDL_WaitEvent(&e))
            break;
        do {
            if (e.type == SDL_EVENT_QUIT) {
                quit = true;
            } else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                bs_raw_key k = bs_keys_raw(&e.key);
                /* A shifted symbol that is bound ("?", ticket 36) shows by
                 * that name, as the Input Mapper matches it. */
                bs_action ignored;
                bool typed = k.typed && bs_input_mapper_lookup(mapper, k.typed, 0, &ignored);
                add_press(&v, mapper, typed ? k.typed : k.name, typed ? 0 : k.kernel_code);
                dirty = true;
            } else if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                dirty = true;
            }
        } while (!quit && SDL_PollEvent(&e));
        if (dirty && !quit) {
            int fb_w, fb_h;
            SDL_GetWindowSizeInPixels(window, &fb_w, &fb_h);
            draw(&v, text, fb_w, fb_h);
            if (shot && (inj ? v.count > 0 : ++shot_frames >= 3)) {
                bs_screenshot_write(shot, fb_w, fb_h);
                quit = true;
            }
            SDL_GL_SwapWindow(window);
            dirty = false;
        }
    }
    rc = 0;

out:
    for (int i = 0; i < HISTORY; i++)
        free(v.shown[i].name);
    bs_text_destroy(text);
    if (gfx)
        bs_gfx_shutdown();
    if (ctx)
        SDL_GL_DestroyContext(ctx);
    if (window)
        SDL_DestroyWindow(window);
    SDL_Quit();
    return rc;
}
