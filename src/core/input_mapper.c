#include "core/input_mapper.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"

/* ---- Key identities ------------------------------------------------------------ */

/* A key is its normalized name (lower case, without spaces, underscores and
 * hyphens) or a kernel code, written "#N". */
static char *normalize(const char *name)
{
    size_t n = strlen(name);
    char *out = bs_xcalloc(n + 1, 1);
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (c == ' ' || c == '_' || c == '-')
            continue;
        out[j++] = (char)tolower((unsigned char)c);
    }
    if (j == 0) /* "-" alone is the minus key */
        for (size_t i = 0; i < n && j < n; i++)
            out[j++] = name[i];
    return out;
}

/* X11-style and common names -> SDL's name. Keyed by the normalized form. */
static const struct {
    const char *norm;
    const char *sdl;
} aliases[] = {
    {"kpenter", "Keypad Enter"},
    {"enter", "Return"},
    {"backspace", "Backspace"},
    {"esc", "Escape"},
    {"prior", "PageUp"},
    {"next", "PageDown"},
    {"shiftl", "Left Shift"},
    {"shiftr", "Right Shift"},
    {"controll", "Left Ctrl"},
    {"controlr", "Right Ctrl"},
    {"altl", "Left Alt"},
    {"altr", "Right Alt"},
    {"slash", "/"},
    {"menu", "Menu"},
    {"del", "Delete"},
    {"ins", "Insert"},
    {"kpplus", "Keypad +"},
    {"kpminus", "Keypad -"},
    {"audioplay", "MediaPlayPause"},
    {"audiostop", "MediaStop"},
    {"audionext", "MediaTrackNext"},
    {"audioprev", "MediaTrackPrevious"},
    {"audioforward", "MediaFastForward"},
    {"audiorewind", "MediaRewind"},
};

/* The name to ask SDL about: the alias for it, else the name as written. */
static const char *canonical(const char *name)
{
    char *norm = normalize(name);
    const char *found = name;
    for (size_t i = 0; i < sizeof aliases / sizeof aliases[0]; i++)
        if (strcmp(aliases[i].norm, norm) == 0)
            found = aliases[i].sdl;
    free(norm);
    return found;
}

char *bs_keys_suggestion(const char *action, const char *name, int code, bool by_code)
{
    if (by_code || !name[0])
        return bs_xasprintf("%s = [\"scancode:%d\"]", action, code);
    char *quoted = bs_toml_basic_string(name);
    char *line = bs_xasprintf("%s = [%s]", action, quoted);
    free(quoted);
    return line;
}

/* "scancode:N" -> N (> 0), else -1. */
static int parse_scancode(const char *s)
{
    if (strncmp(s, "scancode:", 9) != 0)
        return -1;
    const char *p = s + 9;
    if (!*p)
        return -1;
    long v = 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9' || v > 100000)
            return -1;
        v = v * 10 + (*p - '0');
    }
    return v > 0 ? (int)v : -1;
}

/* The identity of a configured key string; NULL (with *why) when it must be
 * skipped. */
static char *identity(const char *key, bs_key_name_known_fn known, const char **why)
{
    if (strncmp(key, "scancode:", 9) == 0) {
        int code = parse_scancode(key);
        if (code < 0) {
            *why = "isn't a kernel code (write scancode:N with N a number)";
            return NULL;
        }
        return bs_xasprintf("#%d", code);
    }
    const char *name = canonical(key);
    if (!name[0] || (known && !known(name))) {
        *why = "isn't an SDL key name";
        return NULL;
    }
    return normalize(name);
}

/* ---- Defaults (wayfinder ticket 19, verbatim) ------------------------------------ */

static const struct {
    bs_action action;
    const char *key;
} defaults[] = {
    /* keyboard */
    {BS_ACTION_UP, "Up"},
    {BS_ACTION_DOWN, "Down"},
    {BS_ACTION_LEFT, "Left"},
    {BS_ACTION_RIGHT, "Right"},
    {BS_ACTION_SELECT, "Return"},
    {BS_ACTION_SELECT, "Keypad Enter"},
    {BS_ACTION_SELECT, "Space"},
    {BS_ACTION_BACK, "Escape"},
    {BS_ACTION_BACK, "Backspace"},
    {BS_ACTION_MENU, "M"},
    {BS_ACTION_MENU, "Application"},
    {BS_ACTION_SEARCH, "/"},
    {BS_ACTION_FIRST, "Home"},
    {BS_ACTION_LAST, "End"},
    {BS_ACTION_PAGE_UP, "PageUp"},
    {BS_ACTION_PAGE_DOWN, "PageDown"},
    {BS_ACTION_FAST_MODIFIER, "Left Shift"},
    {BS_ACTION_FAST_MODIFIER, "Right Shift"},
    {BS_ACTION_TOGGLE_FULLSCREEN, "F"}, /* Windows ticket 34; types in text mode */
    {BS_ACTION_SHOW_HELP, "?"},         /* Windows ticket 36: Shift+/ on US layouts (bs_raw_key.typed) */
    {BS_ACTION_SHOW_HELP, "F1"},
    /* remote */
    {BS_ACTION_BACK, "AC Back"},
    {BS_ACTION_BACK, "AC Exit"},
    {BS_ACTION_MENU, "Menu"},
    {BS_ACTION_MENU, "scancode:358"}, /* Info */
    {BS_ACTION_SELECT, "Select"},
    {BS_ACTION_SELECT, "scancode:352"}, /* OK */
    {BS_ACTION_HOME, "AC Home"},
    {BS_ACTION_SEARCH, "AC Search"},
    {BS_ACTION_PLAY_PAUSE, "MediaPlayPause"},
    {BS_ACTION_PLAY_PAUSE, "MediaPlay"},
    {BS_ACTION_PLAY_PAUSE, "MediaPause"},
    {BS_ACTION_STOP, "MediaStop"},
    {BS_ACTION_STOP, "Cancel"},
    {BS_ACTION_FAST_FORWARD, "MediaFastForward"},
    {BS_ACTION_REWIND, "MediaRewind"},
    {BS_ACTION_NEXT_CHAPTER, "MediaTrackNext"},
    {BS_ACTION_PREV_CHAPTER, "MediaTrackPrevious"},
    {BS_ACTION_PAGE_UP, "ChannelUp"},
    {BS_ACTION_PAGE_DOWN, "ChannelDown"},
};

/* ---- The key map ------------------------------------------------------------------ */

typedef struct entry {
    char *id;   /* identity */
    char *name; /* as SDL names it ("Return" for "enter"), or "scancode:N" */
    bs_action action;
} entry;

typedef struct keymap {
    entry *items;
    size_t count;
    size_t cap;
} keymap;

static void keymap_add(keymap *k, const char *id, const char *name, bs_action action)
{
    if (k->count == k->cap) {
        k->cap = k->cap ? k->cap * 2 : 64;
        k->items = bs_xrealloc(k->items, k->cap * sizeof *k->items);
    }
    k->items[k->count++] = (entry){bs_xstrdup(id), bs_xstrdup(name), action};
}

/* The name a configured key is shown by: SDL's for an alias. */
static const char *shown_name(const char *key)
{
    return strncmp(key, "scancode:", 9) == 0 ? key : canonical(key);
}

static void keymap_free(keymap *k)
{
    for (size_t i = 0; i < k->count; i++) {
        free(k->items[i].id);
        free(k->items[i].name);
    }
    free(k->items);
    *k = (keymap){0};
}

static const entry *keymap_find(const keymap *k, const char *id)
{
    for (size_t i = 0; i < k->count; i++)
        if (strcmp(k->items[i].id, id) == 0)
            return &k->items[i];
    return NULL;
}

static bool must_have_key(bs_action a)
{
    return a == BS_ACTION_SELECT || a == BS_ACTION_BACK || bs_action_is_direction(a);
}

static bs_key_name_known_fn known_hook;

void bs_input_set_key_name_known(bs_key_name_known_fn fn) { known_hook = fn; }
bs_key_name_known_fn bs_input_key_name_known(void) { return known_hook; }

/* Builds the map; problems go to `report` (may be NULL). */
static void build(keymap *k, const bs_config *config, bs_key_name_known_fn known, bs_check_report *report)
{
    if (!known)
        known = known_hook;
    bool configured[BS_ACTION_COUNT] = {0};
    keymap mine = {0}; /* the configured keys, valid and unique */

    for (size_t i = 0; config && i < config->key_count; i++) {
        const bs_key_binding *b = &config->keys[i];
        bs_action action;
        if (!bs_action_from_name(b->action, &action)) {
            if (report)
                bs_check_report_add(report, BS_CHECK_WARN, "keys", "[keys] has no action called \"%s\", so that line is skipped.",
                                    b->action);
            continue;
        }
        configured[action] = true;
        for (size_t j = 0; j < b->key_count; j++) {
            const char *why = NULL;
            char *id = identity(b->keys[j], known, &why);
            if (!id) {
                if (report) {
                    char *key = bs_xasprintf("keys.%s", b->action);
                    bs_check_report_add(report, BS_CHECK_WARN, key, "[keys] %s: \"%s\" %s, so it is skipped.",
                                        b->action, b->keys[j], why);
                    free(key);
                }
                continue;
            }
            const entry *dup = keymap_find(&mine, id);
            if (dup && dup->action == action) {
                free(id);
                continue;
            }
            if (dup) {
                if (report) {
                    char *key = bs_xasprintf("keys.%s", b->action);
                    bs_check_report_add(report, BS_CHECK_FAIL, key,
                                        "[keys] binds \"%s\" to both %s and %s. Give it to one of them.", b->keys[j],
                                        bs_action_name(dup->action), b->action);
                    free(key);
                }
                free(id);
                continue;
            }
            keymap_add(&mine, id, shown_name(b->keys[j]), action);
            free(id);
        }
    }

    /* Configured keys first, then the defaults of the Actions that weren't
     * configured, minus any key that was given to another Action. */
    for (size_t i = 0; i < mine.count; i++)
        keymap_add(k, mine.items[i].id, mine.items[i].name, mine.items[i].action);
    for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; i++) {
        if (configured[defaults[i].action])
            continue;
        const char *why;
        char *id = identity(defaults[i].key, NULL, &why);
        if (!id)
            continue;
        if (!keymap_find(&mine, id))
            keymap_add(k, id, defaults[i].key, defaults[i].action);
        free(id);
    }
    keymap_free(&mine);

    if (report) {
        for (int a = 0; a < BS_ACTION_COUNT; a++) {
            if (!must_have_key((bs_action)a))
                continue;
            bool has = false;
            for (size_t i = 0; i < k->count; i++)
                has = has || k->items[i].action == (bs_action)a;
            if (!has) {
                char *key = bs_xasprintf("keys.%s", bs_action_name((bs_action)a));
                bs_check_report_add(report, BS_CHECK_FAIL, key,
                                    "[keys] leaves %s with no key, so bigscreen couldn't be used. Give %s at least one key.",
                                    bs_action_name((bs_action)a), bs_action_name((bs_action)a));
                free(key);
            }
        }
    }
}

void bs_input_check_keys(const bs_config *config, bs_key_name_known_fn known, bs_check_report *report)
{
    keymap k = {0};
    build(&k, config, known, report);
    keymap_free(&k);
}

/* ---- The mapper ------------------------------------------------------------------- */

#define MAX_SLOTS 24
#define REPEAT_CATCH_UP 4

typedef struct slot {
    bool used;
    char id[96];
    bs_action action;
    bool long_press;   /* waits for the release: select from a key, search from the pad's View */
    bs_action long_action; /* what a long press fires: menu, or show_help (View) */
    bool consumed;     /* the long-press fired */
    bool from_enter;   /* a select from the keyboard's Enter (Windows ticket 54) */
    int64_t pressed_ms;
    int64_t repeat_next_us; /* -1 = does not repeat */
    bool watched;           /* one REPEAT a tick at most, no catch-up (bs_input_mapper_on_held_watched) */
} slot;

struct bs_input_mapper {
    keymap map;
    bs_key_name_known_fn known;
    slot slots[MAX_SLOTS];
    /* What the last key down came to (bs_input_mapper_last_key). */
    const char *last_what;
    bool last_mapped;
    bs_action last_action;
};

bs_input_mapper *bs_input_mapper_new(const bs_config *config, bs_key_name_known_fn known, bs_check_report *problems)
{
    bs_input_mapper *m = bs_xcalloc(1, sizeof *m);
    bs_check_report scratch = {0};
    build(&m->map, config, known, &scratch);
    for (size_t i = 0; i < scratch.count; i++) {
        if (scratch.items[i].status == BS_CHECK_WARN) {
            BS_LOG_W("keys", "%s", scratch.items[i].message);
            if (problems)
                bs_check_report_add(problems, BS_CHECK_WARN, scratch.items[i].key, "%s", scratch.items[i].message);
        }
    }
    bs_check_report_clear(&scratch);
    return m;
}

void bs_input_mapper_free(bs_input_mapper *m)
{
    if (!m)
        return;
    keymap_free(&m->map);
    free(m);
}

/* The first entry, in the map's order (configured keys first, then the
 * defaults), whose identity is the key's name or its kernel code: a
 * "scancode:N" in [keys] beats a default bound by name to the same key
 * (CS-8). */
static bool lookup_id(const bs_input_mapper *m, const char *name, int kernel_code, bs_action *out)
{
    char *norm = name && name[0] ? normalize(name) : NULL;
    char code_id[24] = "";
    if (kernel_code > 0)
        snprintf(code_id, sizeof code_id, "#%d", kernel_code);
    bool found = false;
    for (size_t i = 0; i < m->map.count && !found; i++) {
        const entry *e = &m->map.items[i];
        if ((norm && strcmp(e->id, norm) == 0) || (code_id[0] && strcmp(e->id, code_id) == 0)) {
            *out = e->action;
            found = true;
        }
    }
    free(norm);
    return found;
}

bool bs_input_mapper_lookup(const bs_input_mapper *m, const char *name, int kernel_code, bs_action *out)
{
    return lookup_id(m, name, kernel_code, out);
}

size_t bs_input_mapper_keys_for(const bs_input_mapper *m, bs_action action, const char **out, size_t max)
{
    size_t n = 0;
    for (size_t i = 0; i < m->map.count; i++) {
        if (m->map.items[i].action != action)
            continue;
        if (n < max)
            out[n] = m->map.items[i].name;
        n++;
    }
    return n;
}

/* The Error page's way out, whatever [keys] says. */
static bool error_page_key(const char *name, bs_action *out)
{
    static const struct {
        const char *norm;
        bs_action action;
    } table[] = {
        {"return", BS_ACTION_SELECT}, {"keypadenter", BS_ACTION_SELECT}, {"escape", BS_ACTION_BACK},
        {"up", BS_ACTION_UP},         {"down", BS_ACTION_DOWN},          {"left", BS_ACTION_LEFT},
        {"right", BS_ACTION_RIGHT},
    };
    char *norm = normalize(name);
    bool found = false;
    for (size_t i = 0; i < sizeof table / sizeof table[0] && !found; i++) {
        if (strcmp(table[i].norm, norm) == 0) {
            *out = table[i].action;
            found = true;
        }
    }
    free(norm);
    return found;
}

/* Letters, digits and Space type in text mode. */
static bool types_text(const char *name)
{
    if (strcmp(name, "Space") == 0)
        return true;
    return name[0] && !name[1] && isalnum((unsigned char)name[0]);
}

/* One character (one UTF-8 sequence, not a control): a key that types it. */
static bool one_char(const char *s)
{
    unsigned char c = (unsigned char)s[0];
    if (c < 0x20 || c == 0x7f)
        return false;
    size_t len = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    for (size_t i = 1; i < len; i++)
        if (((unsigned char)s[i] & 0xc0) != 0x80)
            return false;
    return s[len] == '\0';
}

static bool repeats(bs_action a) { return bs_action_is_direction(a) || a == BS_ACTION_PAGE_UP || a == BS_ACTION_PAGE_DOWN; }

static slot *find_slot(bs_input_mapper *m, const char *id)
{
    for (int i = 0; i < MAX_SLOTS; i++)
        if (m->slots[i].used && strcmp(m->slots[i].id, id) == 0)
            return &m->slots[i];
    return NULL;
}

/* A key's slot by its id ("Escape|1"), else by its name alone: the
 * release SDL makes up when the window loses the keyboard
 * (SDL_ResetKeyboard) has no kernel code, and the real one never comes,
 * so matching the id alone kept the slot and swallowed the key's next
 * press (Windows ticket 56). */
static slot *find_key_slot(bs_input_mapper *m, const char *name, const char *id)
{
    slot *s = find_slot(m, id);
    size_t n = strlen(name);
    for (int i = 0; i < MAX_SLOTS && !s && n; i++)
        if (m->slots[i].used && strncmp(m->slots[i].id, name, n) == 0 && m->slots[i].id[n] == '|')
            s = &m->slots[i];
    return s;
}

static void emit_one(bs_input_emit_fn emit, void *user, bs_action action, bs_action_phase phase)
{
    emit(user, &(bs_action_event){.action = action, .phase = phase});
}

/* The keyboard's Enter, by SDL's name (a remote's OK is "Select" or
 * KEY_OK; one that sends KEY_ENTER is "Return" too: Search's rule). */
static bool is_enter(const char *name)
{
    return strcmp(name, "Return") == 0 || strcmp(name, "Keypad Enter") == 0;
}

const char *bs_input_text_edit(const bs_raw_key *key, const bs_input_context *ctx)
{
    if (!ctx->text_mode || !key->down || !key->name)
        return NULL;
    return strcmp(key->name, "Backspace") == 0 ? "\b" : NULL;
}

/* `long_action` BS_ACTION_COUNT: fires at once (or repeats); else waits
 * for the release, and fires `long_action` instead if held to the mark. */
static void slot_down(bs_input_mapper *m, const char *id, bs_action action, bs_action long_action, int64_t now_ms,
                      bs_input_emit_fn emit, void *user)
{
    if (find_slot(m, id))
        return;
    slot *s = NULL;
    for (int i = 0; i < MAX_SLOTS && !s; i++)
        if (!m->slots[i].used)
            s = &m->slots[i];
    if (!s)
        return; /* a keyboard with 24 keys down at once is not a keyboard */
    *s = (slot){.used = true, .action = action, .pressed_ms = now_ms, .repeat_next_us = -1};
    snprintf(s->id, sizeof s->id, "%s", id);
    if (long_action != BS_ACTION_COUNT) {
        s->long_press = true;
        s->long_action = long_action;
        return;
    }
    if (repeats(action))
        s->repeat_next_us = (now_ms + BS_REPEAT_DELAY_MS) * 1000;
    emit_one(emit, user, action, BS_ACTION_PRESS);
}

static void slot_up(slot *s, bs_input_emit_fn emit, void *user)
{
    if (!s)
        return;
    slot done = *s;
    s->used = false;
    if (done.long_press) {
        if (!done.consumed) {
            emit(user, &(bs_action_event){.action = done.action, .phase = BS_ACTION_PRESS, .from_enter = done.from_enter});
            emit(user, &(bs_action_event){.action = done.action, .phase = BS_ACTION_RELEASE, .from_enter = done.from_enter});
        }
        return;
    }
    emit_one(emit, user, done.action, BS_ACTION_RELEASE);
}

void bs_input_mapper_on_key(bs_input_mapper *m, const bs_raw_key *key, int64_t now_ms, const bs_input_context *ctx,
                            bs_input_emit_fn emit, void *user)
{
    const char *name = key->name ? key->name : "";
    char id[96];
    snprintf(id, sizeof id, "%s|%d", name, key->kernel_code);
    if (!key->down) {
        slot *s = find_key_slot(m, name, id);
        if (s && strcmp(s->id, id) != 0)
            BS_LOG_D("keys", "%s released without its key code (the window lost the keyboard)", name);
        slot_up(s, emit, user);
        return;
    }
    m->last_mapped = false;
    /* The mapper's own repeat drives held keys; a text edit is the
     * caller's to type (bs_input_text_edit). */
    if (key->repeat || bs_input_text_edit(key, ctx)) {
        m->last_what = key->repeat ? "an OS repeat, ignored" : "a text edit";
        return;
    }
    /* Down again with no release between: the release was lost. It is
     * let go of (without its long-press firing) and this is a new press,
     * never swallowed (Windows ticket 56). */
    slot *stale = find_key_slot(m, name, id);
    if (stale) {
        BS_LOG_D("keys", "%s pressed again without a release: taking it as a new press", name);
        stale->consumed = true;
        slot_up(stale, emit, user);
    }
    m->last_what = "not bound";
    bs_action action;
    bool mapped = false;
    if (ctx->error_page && error_page_key(name, &action)) {
        mapped = true;
    } else if (ctx->text_mode && types_text(name)) {
        m->last_what = "typed";
        return;
    } else {
        /* A symbol bound by itself ("?") wins over its key's plain name
         * ("/"), except where text is typed: there it is a character. */
        const char *typed = key->typed;
        /* Where text is typed, a key that makes one character emits no
         * Action at all: the text event carries it (Shift+/ is "?", not
         * Search's "/"; CS-3). */
        if (ctx->text_mode && typed && one_char(typed)) {
            m->last_what = "typed";
            return;
        }
        if (typed && typed[0])
            mapped = lookup_id(m, typed, 0, &action);
        if (!mapped)
            mapped = lookup_id(m, name, key->kernel_code, &action);
        /* show_help on a key that types (a remapped "h") types instead;
         * F1 still opens it (ticket 36, as F for fullscreen in ticket 34). */
        if (mapped && ctx->text_mode && action == BS_ACTION_SHOW_HELP && one_char(name)) {
            m->last_what = "typed";
            return;
        }
    }
    if (!mapped)
        return;
    bool long_press = !ctx->error_page && action == BS_ACTION_SELECT;
    m->last_mapped = true;
    m->last_action = action;
    m->last_what = long_press ? "waits for its release (long-press)" : "pressed";
    slot_down(m, id, action, long_press ? BS_ACTION_MENU : BS_ACTION_COUNT, now_ms, emit, user);
    slot *s = long_press ? find_slot(m, id) : NULL;
    if (s)
        s->from_enter = is_enter(name);
}

void bs_input_mapper_release_keys(bs_input_mapper *m, bs_input_emit_fn emit, void *user)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        slot *s = &m->slots[i];
        if (!s->used || strncmp(s->id, "held:", 5) == 0)
            continue;
        BS_LOG_D("keys", "%s let go of: the window lost the keyboard", s->id);
        s->consumed = true; /* a long-press slot emits nothing now */
        slot_up(s, emit, user);
    }
}

void bs_input_mapper_on_held(bs_input_mapper *m, const char *source, bs_action action, bool down, int64_t now_ms,
                             bs_input_emit_fn emit, void *user)
{
    char id[96];
    snprintf(id, sizeof id, "held:%s", source);
    if (!down) {
        slot_up(find_slot(m, id), emit, user);
        return;
    }
    /* The pad's View: a tap searches (on the release), a hold shows the
     * keys (ticket 36). */
    slot_down(m, id, action, action == BS_ACTION_SEARCH ? BS_ACTION_SHOW_HELP : BS_ACTION_COUNT, now_ms, emit, user);
}

void bs_input_mapper_on_held_watched(bs_input_mapper *m, const char *source, bs_action action, int64_t now_ms,
                                     bs_input_emit_fn emit, void *user)
{
    char id[96];
    snprintf(id, sizeof id, "held:%s", source);
    if (find_slot(m, id))
        return;
    slot_down(m, id, action, BS_ACTION_COUNT, now_ms, emit, user);
    slot *s = find_slot(m, id);
    if (s)
        s->watched = true;
}

void bs_input_mapper_tick(bs_input_mapper *m, int64_t now_ms, const bs_input_context *ctx, bs_input_emit_fn emit,
                          void *user)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        slot *s = &m->slots[i];
        if (!s->used)
            continue;
        if (s->long_press && !s->consumed && now_ms - s->pressed_ms >= BS_LONG_PRESS_MS) {
            s->consumed = true;
            emit_one(emit, user, s->long_action, BS_ACTION_PRESS);
            emit_one(emit, user, s->long_action, BS_ACTION_RELEASE);
            continue;
        }
        int steps = 0;
        int catch_up = s->watched ? 1 : REPEAT_CATCH_UP;
        while (s->used && s->repeat_next_us >= 0 && s->repeat_next_us <= now_ms * 1000) {
            if (steps++ == catch_up) { /* a long stall: don't flood, carry on from now */
                s->repeat_next_us = now_ms * 1000 + 1000000 / BS_REPEAT_RATE_HZ;
                break;
            }
            bool fast = ctx->fast_repeat && now_ms - s->pressed_ms >= BS_REPEAT_FAST_AFTER_MS;
            s->repeat_next_us += 1000000 / (fast ? BS_REPEAT_FAST_RATE_HZ : BS_REPEAT_RATE_HZ);
            emit_one(emit, user, s->action, BS_ACTION_REPEAT);
        }
    }
}

const char *bs_input_mapper_last_key(const bs_input_mapper *m, bs_action *action)
{
    if (m->last_mapped && action)
        *action = m->last_action;
    return m->last_what ? m->last_what : "nothing yet";
}

int64_t bs_input_mapper_next_deadline_ms(const bs_input_mapper *m)
{
    int64_t next = -1;
    for (int i = 0; i < MAX_SLOTS; i++) {
        const slot *s = &m->slots[i];
        if (!s->used)
            continue;
        int64_t due = -1;
        if (s->long_press && !s->consumed)
            due = s->pressed_ms + BS_LONG_PRESS_MS;
        else if (s->repeat_next_us >= 0)
            due = (s->repeat_next_us + 999) / 1000;
        if (due >= 0 && (next < 0 || due < next))
            next = due;
    }
    return next;
}
