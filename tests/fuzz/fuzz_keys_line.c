/* libFuzzer: the suggested [keys] line (bs_keys_suggestion, through
 * bs_toml_basic_string; ticket 178) read back by the config parser. The
 * input is a key's name, as SDL could give it: any UTF-8 text with no NUL
 * (anything else is skipped). The line, under [keys] in an otherwise good
 * config.toml, must load with no error and give back exactly that name. */
#include "fuzz.h"

#include <errno.h>
#include <stdio.h>

#include "core/config.h"
#include "core/input_mapper.h"

#define PATH "/home/fuzz/.config/bigscreen/config.toml"
#define SOURCES                                                                                                \
    "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"                   \
    "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"

typedef struct mem_fs {
    const char *text;
} mem_fs;

static int mem_stat(void *self, const char *path, bs_fs_stat *out)
{
    mem_fs *m = self;
    *out = (bs_fs_stat){0};
    if (strcmp(path, PATH) != 0)
        return ENOENT;
    out->size = (int64_t)strlen(m->text);
    return 0;
}

static int mem_read(void *self, const char *path, char **data, size_t *len)
{
    mem_fs *m = self;
    if (strcmp(path, PATH) != 0)
        return ENOENT;
    *len = strlen(m->text);
    *data = bs_fuzz_text((const uint8_t *)m->text, *len);
    return 0;
}

/* Well-formed UTF-8 (no overlongs, surrogates or code points past
 * U+10FFFF) with no NUL: what TOML can carry in a string. */
static bool utf8_text(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t c = s[i];
        size_t len;
        uint32_t cp;
        if (c == 0)
            return false;
        if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xe0) == 0xc0) {
            len = 2, cp = c & 0x1f;
        } else if ((c & 0xf0) == 0xe0) {
            len = 3, cp = c & 0x0f;
        } else if ((c & 0xf8) == 0xf0) {
            len = 4, cp = c & 0x07;
        } else {
            return false;
        }
        if (i + len > n)
            return false;
        for (size_t k = 1; k < len; k++) {
            if ((s[i + k] & 0xc0) != 0x80)
                return false;
            cp = cp << 6 | (s[i + k] & 0x3f);
        }
        static const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < least[len] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        i += len;
    }
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    if (size == 0 || size > 4096 || !utf8_text(data, size))
        return 0;
    char *name = bs_fuzz_text(data, size);
    char *line = bs_keys_suggestion("select", name, 0, false);
    size_t n = sizeof SOURCES + 8 + strlen(line) + 2;
    char *toml = malloc(n);
    if (!toml)
        abort();
    snprintf(toml, n, SOURCES "[keys]\n%s\n", line);
    mem_fs m = {.text = toml};
    bs_fs_port fs = {.self = &m, .stat = mem_stat, .read_file = mem_read, .path_style = BS_PATH_POSIX};
    bs_config_result *r = bs_config_load(&fs, "/home/fuzz", "fuzz", PATH, false);
    for (size_t i = 0; i < r->diags.count; i++)
        if (r->diags.items[i].severity == BS_ERROR)
            abort(); /* the suggested line doesn't load */
    const bs_config *c = r->config;
    if (!c || c->key_count != 1 || strcmp(c->keys[0].action, "select") != 0 || c->keys[0].key_count != 1 ||
        strcmp(c->keys[0].keys[0], name) != 0)
        abort(); /* it loads as some other key */
    bs_config_result_free(r);
    free(toml);
    free(line);
    free(name);
    return 0;
}
