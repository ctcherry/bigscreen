/* libFuzzer: Sonarr's /series reply (bs_sonarr_parse_series). */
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
    bs_series_list list = {0};
    char *error = NULL;
    if (!bs_sonarr_parse_series(json, size, &list, &error) && !error)
        abort();
    for (size_t i = 0; i < list.count; i++)
        if (!list.items[i].key || !list.items[i].title || !list.items[i].raw_json)
            abort();
    bs_series_list_clear(&list);
    free(error);
    free(json);
    return 0;
}
