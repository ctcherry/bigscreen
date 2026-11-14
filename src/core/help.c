#include "core/help.h"

#include <stdlib.h>
#include <string.h>

#include "core/build_info.h"
#include "core/tunables.h"
#include "core/util.h"

/* ---- Key names ----------------------------------------------------------------- */

static const struct {
    const char *sdl;
    const char *label;
} labels[] = {
    {"Up", "\xe2\x86\x91"},    /* ↑ */
    {"Down", "\xe2\x86\x93"},  /* ↓ */
    {"Left", "\xe2\x86\x90"},  /* ← */
    {"Right", "\xe2\x86\x92"}, /* → */
    {"Return", "Enter"},
    {"Keypad Enter", "Enter"},
    {"Escape", "Esc"},
    {"PageUp", "Page Up"},
    {"PageDown", "Page Down"},
    {"Left Shift", "Shift"},
    {"Right Shift", "Shift"},
    {"Left Ctrl", "Ctrl"},
    {"Right Ctrl", "Ctrl"},
    {"Left Alt", "Alt"},
    {"Right Alt", "Alt"},
    {"Application", "Menu key"},
    {"MediaPlayPause", "Play/Pause"},
    {"MediaPlay", "Play"},
    {"MediaPause", "Pause"},
    {"MediaStop", "Stop"},
    {"MediaFastForward", "Fast Forward"},
    {"MediaRewind", "Rewind"},
    {"MediaTrackNext", "Next Track"},
    {"MediaTrackPrevious", "Prev Track"},
    /* remotes */
    {"AC Back", "Remote Back"},
    {"AC Exit", "Remote Exit"},
    {"AC Home", "Remote Home"},
    {"AC Search", "Remote Search"},
    {"Menu", "Remote Menu"},
    {"Select", "Remote OK"},
    {"Cancel", "Remote Cancel"},
    {"ChannelUp", "Channel +"},
    {"ChannelDown", "Channel \xe2\x88\x92"}, /* − */
    {"scancode:352", "Remote OK"},
    {"scancode:358", "Remote Info"},
};

/* Names match as the Input Mapper matches them: ignoring case, spaces,
 * underscores and hyphens ("page up" is "PageUp"). */
static bool same_key(const char *a, const char *b)
{
    for (;;) {
        while (*a == ' ' || *a == '_' || *a == '-')
            a++;
        while (*b == ' ' || *b == '_' || *b == '-')
            b++;
        if (!*a || !*b)
            return !*a && !*b;
        char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a - 'A' + 'a') : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb)
            return false;
        a++, b++;
    }
}

bool bs_help_key_is_remote(const char *name)
{
    for (size_t i = 0; i < sizeof labels / sizeof labels[0]; i++)
        if (same_key(labels[i].sdl, name))
            return strncmp(labels[i].label, "Remote ", 7) == 0 || strncmp(labels[i].label, "Channel", 7) == 0;
    return strncmp(name, "scancode:", 9) == 0 || strncmp(name, "Channel", 7) == 0 ||
           strcmp(name, "Menu") == 0 || strcmp(name, "Select") == 0 || strcmp(name, "Cancel") == 0;
}

char *bs_help_key_label(const char *name)
{
    for (size_t i = 0; i < sizeof labels / sizeof labels[0]; i++)
        if (same_key(labels[i].sdl, name))
            return bs_xstrdup(labels[i].label);
    if (strncmp(name, "scancode:", 9) == 0)
        return bs_xasprintf("Remote key %s", name + 9);
    /* SDL's own name otherwise: "F1", "M", "/", "?", "Home", "Space". */
    return bs_xstrdup(name);
}

/* ---- Rows ---------------------------------------------------------------------- */

#define NONE BS_ACTION_COUNT
#define MAX_ACTIONS 4

typedef struct row_def {
    const char *label;
    bs_action actions[MAX_ACTIONS]; /* NONE-padded */
} row_def;

static const row_def navigation[] = {
    {"Move", {BS_ACTION_UP, BS_ACTION_DOWN, BS_ACTION_LEFT, BS_ACTION_RIGHT}},
    {"Select", {BS_ACTION_SELECT, NONE, NONE, NONE}},
    {"Back", {BS_ACTION_BACK, NONE, NONE, NONE}},
    {"Menu", {BS_ACTION_MENU, NONE, NONE, NONE}},
    {"Search", {BS_ACTION_SEARCH, NONE, NONE, NONE}},
    {"Home", {BS_ACTION_HOME, NONE, NONE, NONE}},
    {"First / last", {BS_ACTION_FIRST, BS_ACTION_LAST, NONE, NONE}},
    {"Page up / down", {BS_ACTION_PAGE_UP, BS_ACTION_PAGE_DOWN, NONE, NONE}},
};

/* What the keys do during a film (playback.h, bs_playback_on_input). */
static const row_def playback[] = {
    {"Play / pause", {BS_ACTION_SELECT, BS_ACTION_PLAY_PAUSE, NONE, NONE}},
    {"Back / forward 10 s", {BS_ACTION_SEEK_BACK, BS_ACTION_SEEK_FORWARD, BS_ACTION_LEFT, BS_ACTION_RIGHT}},
    {"Back / forward 60 s", {BS_ACTION_PAGE_UP, BS_ACTION_PAGE_DOWN, BS_ACTION_REWIND, BS_ACTION_FAST_FORWARD}},
    {"Hold for 60 s steps", {BS_ACTION_FAST_MODIFIER, NONE, NONE, NONE}},
    {"Chapter back / next", {BS_ACTION_PREV_CHAPTER, BS_ACTION_NEXT_CHAPTER, NONE, NONE}},
    {"Audio and subtitles", {BS_ACTION_MENU, NONE, NONE, NONE}},
    {"Stop (asks first)", {BS_ACTION_BACK, BS_ACTION_STOP, NONE, NONE}}, /* ticket 68 */
};

static const row_def app[] = {
    {"Fullscreen or window", {BS_ACTION_TOGGLE_FULLSCREEN, NONE, NONE, NONE}},
    {"These shortcuts", {BS_ACTION_SHOW_HELP, NONE, NONE, NONE}},
};

#define MAX_BOUND 16

/* The labels of a row's keys: keyboard keys, or a remote's when it has no
 * keyboard key; each label once, in binding order. */
static void fill_row(const bs_input_mapper *mapper, const row_def *def, bs_model_help_row *row)
{
    row->label = bs_xstrdup(def->label);
    for (int pass = 0; pass < 2 && row->key_count == 0 && row->more == 0; pass++) {
        bool want_remote = pass == 1;
        char *seen[MAX_ACTIONS * MAX_BOUND];
        size_t seen_n = 0;
        for (int a = 0; a < MAX_ACTIONS && def->actions[a] != NONE; a++) {
            const char *names[MAX_BOUND];
            size_t total = bs_input_mapper_keys_for(mapper, def->actions[a], names, MAX_BOUND);
            size_t n = total < MAX_BOUND ? total : MAX_BOUND;
            if (total > n)
                row->more += total - n; /* bound beyond what is listed */
            for (size_t i = 0; i < n; i++) {
                if (bs_help_key_is_remote(names[i]) != want_remote)
                    continue;
                char *label = bs_help_key_label(names[i]);
                bool dup = false;
                for (size_t j = 0; j < seen_n && !dup; j++)
                    dup = strcmp(seen[j], label) == 0;
                if (dup) {
                    free(label);
                    continue;
                }
                seen[seen_n++] = label;
                if (row->key_count < BS_HELP_MAX_KEYS)
                    row->keys[row->key_count++] = bs_xstrdup(label);
                else
                    row->more++;
            }
        }
        for (size_t j = 0; j < seen_n; j++)
            free(seen[j]);
    }
}

static void fill_group(const bs_input_mapper *mapper, const char *title, const row_def *defs, size_t count,
                       bs_model_help_section *out)
{
    out->title = title;
    out->rows = bs_xcalloc(count, sizeof *out->rows);
    out->row_count = count;
    for (size_t i = 0; i < count; i++)
        fill_row(mapper, &defs[i], &out->rows[i]);
}

/* "a", "a or b", "a, b or c" */
static char *or_list(char **items, size_t n)
{
    char *s = bs_xstrdup("");
    for (size_t i = 0; i < n; i++) {
        char *next = bs_xasprintf("%s%s%s", s, i == 0 ? "" : i + 1 == n ? " or " : ", ", items[i]);
        free(s);
        s = next;
    }
    return s;
}

/* The show_help keys that don't type (F1), for Search's note. */
static char *non_typing_help_keys(const bs_input_mapper *mapper)
{
    const char *names[MAX_BOUND];
    size_t n = bs_input_mapper_keys_for(mapper, BS_ACTION_SHOW_HELP, names, MAX_BOUND);
    n = n < MAX_BOUND ? n : MAX_BOUND;
    char *shown[MAX_BOUND];
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        /* One character types in Search ("?"); a named key doesn't. */
        size_t len = strlen(names[i]);
        bool types = len == 1 || ((unsigned char)names[i][0] >= 0x80 && len <= 4);
        if (!types && !bs_help_key_is_remote(names[i]))
            shown[k++] = bs_help_key_label(names[i]);
    }
    char *s = k ? or_list(shown, k) : NULL;
    for (size_t i = 0; i < k; i++)
        free(shown[i]);
    return s;
}

/* A row by its label, so adding a row to a table above can't change which
 * one the footer names. */
static const bs_model_help_row *find_row(const bs_model_help_section *group, const char *label)
{
    for (size_t i = 0; i < group->row_count; i++)
        if (strcmp(group->rows[i].label, label) == 0)
            return &group->rows[i];
    return NULL;
}

void bs_help_build(const bs_input_mapper *mapper, bs_help_context context, bs_model_help *out)
{
    bs_model_help_free(out);
    out->active = true;
    out->title = bs_xstrdup("Keyboard shortcuts");
    out->version = bs_build_line(); /* the same line as --version and the first log line (ticket 164) */
    fill_group(mapper, "Navigation", navigation, sizeof navigation / sizeof navigation[0],
               &out->groups[BS_HELP_NAVIGATION]);
    fill_group(mapper, "Playback", playback, sizeof playback / sizeof playback[0], &out->groups[BS_HELP_PLAYBACK]);
    fill_group(mapper, "bigscreen", app, sizeof app / sizeof app[0], &out->groups[BS_HELP_APP]);
    out->groups[context == BS_HELP_IN_PLAYBACK ? BS_HELP_PLAYBACK : BS_HELP_NAVIGATION].current = true;

    if (context == BS_HELP_IN_TEXT) {
        char *keys = non_typing_help_keys(mapper);
        /* Enter to the results: Windows ticket 54. */
        const char *typing = "In Search, letters, digits and symbols type, and Enter goes to the results.";
        out->note = keys ? bs_xasprintf("%s %s opens this list.", typing, keys) : bs_xstrdup(typing);
        free(keys);
    } else if (context == BS_HELP_IN_ERROR_PAGE) {
        out->note = bs_xstrdup("On this page Enter, Esc and the arrows always work, whatever [keys] says.");
    }

    /* How it closes: the first Back key and the show_help keys. */
    char *closers[1 + BS_HELP_MAX_KEYS];
    size_t n = 0;
    const bs_model_help_row *back = find_row(&out->groups[BS_HELP_NAVIGATION], "Back");
    if (back && back->key_count)
        closers[n++] = back->keys[0];
    const bs_model_help_row *help = find_row(&out->groups[BS_HELP_APP], "These shortcuts");
    for (size_t i = 0; help && i < help->key_count; i++)
        closers[n++] = help->keys[i];
    char *list = n ? or_list(closers, n) : bs_xstrdup("Back");
    out->footer = bs_xasprintf("%s closes this. It also closes by itself after %d seconds.", list,
                               BS_HELP_TIMEOUT_MS / 1000);
    free(list);
}
