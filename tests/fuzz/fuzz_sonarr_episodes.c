/* libFuzzer: one Series' /episode reply (bs_sonarr_parse_episodes), and
 * the file lookup over what it returns. */
#include "fuzz.h"

#include "core/sources/sonarr_series.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    char *json = malloc(size ? size : 1);
    if (!json)
        abort();
    if (size)
        memcpy(json, data, size);
    bs_episode_list list = {0};
    char *error = NULL;
    if (!bs_sonarr_parse_episodes(json, size, "tvdb:81189", &list, &error) && !error)
        abort();
    for (size_t i = 0; i < list.count; i++) {
        const bs_episode *e = &list.items[i];
        if (!e->key || strncmp(e->key, "tvdb:81189:", 11) != 0 || !e->raw_json)
            abort();
        const bs_episode_file *f = bs_episode_list_file(&list, e->file_id);
        if (f && f->sonarr_id != e->file_id)
            abort();
    }
    bs_episode_list_clear(&list);
    free(error);
    free(json);
    return 0;
}
