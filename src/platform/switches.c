/* The environment switches; see switches.h. */
#include "platform/switches.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "platform/environ_os.h"

#define B(name, on) {name, BS_SWITCH_BOOL, on}
#define A(name) {name, BS_SWITCH_AUTO, false}
#define N(name) {name, BS_SWITCH_NUMBER, false}
#define T(name) {name, BS_SWITCH_TEXT, false}

/* Every BIGSCREEN_* variable the code reads, sorted by name (docs/environment.md's
 * table says what each does). */
const bs_switch bs_switches[] = {
    T("BIGSCREEN_ACTIONS"),
    B("BIGSCREEN_ART_FIT", true),
    B("BIGSCREEN_BENCH_CAPACITY", false),
    B("BIGSCREEN_BENCH_DPMS", false),
    T("BIGSCREEN_BENCH_DRIVER_BASELINE"),
    T("BIGSCREEN_BENCH_JSON"),
    N("BIGSCREEN_BENCH_LAYERS"),
    B("BIGSCREEN_BENCH_SHORT", false),
    N("BIGSCREEN_BENCH_STANDBY_GRACE_S"),
    N("BIGSCREEN_BENCH_STANDBY_S"),
    T("BIGSCREEN_BENCH_TRACE"),
    T("BIGSCREEN_DATA_DIR"),
    B("BIGSCREEN_DEBUG_EDGE_ZONES", false),
    B("BIGSCREEN_DEV_FAKE_PLAYER", false),
    B("BIGSCREEN_DWM_FLUSH", true),
    T("BIGSCREEN_EXP_ART_STORE"),
    N("BIGSCREEN_EXP_AUDIO_AFTER_HOLD"),
    B("BIGSCREEN_EXP_DISPLAY_BESIDE", true),
    B("BIGSCREEN_EXP_GLYPH_PREWARM", true),
    A("BIGSCREEN_EXP_HDR_DESKTOP"),
    B("BIGSCREEN_EXP_LATE_PADS", true),
    B("BIGSCREEN_EXP_MPV_PRELOAD", true),
    A("BIGSCREEN_EXP_PREFETCH"),
    N("BIGSCREEN_EXP_PREMIX_MIN"),
    B("BIGSCREEN_EXP_PROGRAM_CACHE", true),
    N("BIGSCREEN_EXP_TIMER_RES"),
    N("BIGSCREEN_FRAMES_IN_FLIGHT"),
    T("BIGSCREEN_KEYS_INJECT"),
    T("BIGSCREEN_OUTPUT"),
    B("BIGSCREEN_PRESENTATION", false),
    T("BIGSCREEN_SCREENSHOT"),
    N("BIGSCREEN_SCREENSHOT_DELAY_MS"),
    A("BIGSCREEN_UPLOAD_THREAD"),
    B("BIGSCREEN_WINDOWED", false),
    T("BIGSCREEN_WINDOW_SIZE"),
};
const size_t bs_switch_count = sizeof bs_switches / sizeof bs_switches[0];

static int cmp_name(const void *key, const void *elem)
{
    return strcmp((const char *)key, ((const bs_switch *)elem)->name);
}

const bs_switch *bs_switch_find(const char *name)
{
    return name ? bsearch(name, bs_switches, bs_switch_count, sizeof bs_switches[0], cmp_name) : NULL;
}

bool bs_switch_value_on(const char *value, bool on_by_default)
{
    if (!value || !*value)
        return on_by_default;
    return strcmp(value, "0") != 0;
}

int bs_switch_value_auto(const char *value)
{
    if (!value || !*value)
        return -1;
    return strcmp(value, "0") != 0;
}

/* The table's entry, or NULL (logged, the first time a name isn't there). */
static const bs_switch *known(const char *name)
{
    static atomic_bool reported;
    const bs_switch *s = bs_switch_find(name);
    if (!s && !atomic_exchange(&reported, true))
        BS_LOG_E("startup", "%s is read but isn't in the switch table (src/platform/switches.c): read as unset", name);
    return s;
}

bool bs_switch_on(const char *name)
{
    const bs_switch *s = known(name);
    return s ? bs_switch_value_on(getenv(name), s->on_by_default) : false;
}

int bs_switch_auto(const char *name) { return known(name) ? bs_switch_value_auto(getenv(name)) : -1; }

const char *bs_switch_text(const char *name)
{
    if (!known(name))
        return NULL;
    const char *v = getenv(name);
    return v && *v ? v : NULL;
}

#define PREFIX "BIGSCREEN_"

/* buf[*len...] += text, kept terminated; *len counts what was wanted. */
static void add(char *buf, size_t size, size_t *len, const char *text)
{
    size_t n = strlen(text);
    if (*len < size) {
        size_t room = size - 1 - *len;
        memcpy(buf + *len, text, n < room ? n : room);
        buf[*len + (n < room ? n : room)] = '\0';
    }
    *len += n;
}

size_t bs_switches_describe(const char *const *env, size_t n, char *buf, size_t size)
{
    size_t len = 0;
    if (size)
        buf[0] = '\0';
    add(buf, size, &len, "environment switches: ");
    int set = 0, other = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < n; i++) {
            const char *e = env[i];
            if (strncmp(e, PREFIX, sizeof PREFIX - 1) != 0)
                continue;
            const char *eq = strchr(e, '=');
            size_t name_len = eq ? (size_t)(eq - e) : strlen(e);
            char name[128];
            if (name_len >= sizeof name)
                name_len = sizeof name - 1;
            memcpy(name, e, name_len);
            name[name_len] = '\0';
            const char *value = eq ? eq + 1 : "";
            const bs_switch *s = bs_switch_find(name);
            if (pass == 0 && s) {
                add(buf, size, &len, set++ ? ", " : "");
                add(buf, size, &len, e);
                bool boolish = s->kind == BS_SWITCH_BOOL || s->kind == BS_SWITCH_AUTO;
                if (!*value)
                    add(buf, size, &len, " (read as unset)");
                else if (boolish && strcmp(value, "0") != 0 && strcmp(value, "1") != 0)
                    add(buf, size, &len, " (read as on)");
            } else if (pass == 1 && !s) {
                if (!other++)
                    add(buf, size, &len, set ? "; not read by this build: " : "none set; not read by this build: ");
                else
                    add(buf, size, &len, ", ");
                add(buf, size, &len, e);
            }
        }
    }
    if (!set && !other)
        add(buf, size, &len, "none set");
    return len;
}

void bs_switches_log(void)
{
    static atomic_bool logged;
    if (atomic_exchange(&logged, true))
        return;
    size_t n = 0;
    char **env = bs_environ_list(&n);
    char line[2048];
    bs_switches_describe((const char *const *)env, n, line, sizeof line);
    BS_LOG_I("startup", "%s", line);
    bs_environ_free(env, n);
}
