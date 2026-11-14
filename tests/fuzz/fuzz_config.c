/* libFuzzer: config.toml (bs_config_load, tomlc17 included) over an
 * in-memory fs port: the input is the file. Its length picks the variant,
 * so plain TOML files work as seeds: the path style (posix or windows) and
 * whether an api_key_file can be read. */
#include "fuzz.h"

#include <errno.h>

#include "core/config.h"

typedef struct mem_fs {
    const char *path;
    const uint8_t *data;
    size_t size;
    bool key_file;
} mem_fs;

static int mem_stat(void *self, const char *path, bs_fs_stat *out)
{
    mem_fs *m = self;
    *out = (bs_fs_stat){0};
    if (strcmp(path, m->path) == 0) {
        out->size = (int64_t)m->size;
        return 0;
    }
    if (!m->key_file)
        return ENOENT;
    out->size = 9;
    out->others_can_read = true;
    return 0;
}

static int mem_read(void *self, const char *path, char **data, size_t *len)
{
    mem_fs *m = self;
    if (strcmp(path, m->path) == 0) {
        *data = bs_fuzz_text(m->data, m->size);
        *len = m->size;
        return 0;
    }
    if (!m->key_file)
        return ENOENT;
    *data = bs_fuzz_text((const uint8_t *)"0123abcd\n", 9);
    *len = 9;
    return 0;
}

static void use(const char *s)
{
    if (s)
        free(bs_toml_basic_string(s));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    bool windows = size & 1;
    mem_fs m = {.path = windows ? "C:/Users/Fuzz/AppData/Roaming/bigscreen/config.toml"
                                : "/home/fuzz/.config/bigscreen/config.toml",
                .data = data,
                .size = size,
                .key_file = (size & 2) != 0};
    bs_fs_port fs = {.self = &m, .stat = mem_stat, .read_file = mem_read,
                     .path_style = windows ? BS_PATH_WINDOWS : BS_PATH_POSIX};
    bs_config_result *r = bs_config_load(&fs, windows ? "C:/Users/Fuzz" : "/home/fuzz", "HOST\\fuzz", m.path,
                                           false /* not the Flatpak */);
    for (size_t i = 0; i < r->diags.count; i++)
        if (strlen(r->diags.items[i].message) == 0 || !r->diags.items[i].key)
            abort();
    const bs_config *c = r->config;
    if (c) {
        use(c->sonarr.url), use(c->sonarr.api_key), use(c->radarr.url), use(c->radarr.api_key);
        for (size_t i = 0; i < c->path_map_count; i++)
            use(c->path_map[i].from), use(c->path_map[i].to);
        for (size_t i = 0; i < c->key_count; i++)
            for (size_t k = 0; k < c->keys[i].key_count; k++)
                use(c->keys[i].keys[k]);
        for (size_t i = 0; i < c->playback.audio_languages.count; i++)
            use(c->playback.audio_languages.items[i]);
        for (size_t i = 0; i < c->mpv_count; i++)
            use(c->mpv[i].name), use(c->mpv[i].value);
    }
    bs_config_result_free(r);
    return 0;
}
