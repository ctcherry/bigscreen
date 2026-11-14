/* libFuzzer: Radarr's /movie reply (bs_radarr_parse_movies). */
#include "fuzz.h"

#include "core/sources/radarr_movie.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    /* The HTTP body is not NUL-terminated: hand over exactly its bytes. */
    char *json = malloc(size ? size : 1);
    if (!json)
        abort();
    if (size)
        memcpy(json, data, size);
    bs_movie_list list = {0};
    char *error = NULL;
    if (!bs_radarr_parse_movies(json, size, &list, &error) && !error)
        abort(); /* the contract: a failure always says why */
    for (size_t i = 0; i < list.count; i++)
        if (!list.items[i].key || !list.items[i].title || !list.items[i].raw_json)
            abort();
    bs_movie_list_clear(&list);
    free(error);
    free(json);
    return 0;
}
