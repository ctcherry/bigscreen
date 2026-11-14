/* libFuzzer: the record parsers' field helpers (record_json.c) on any JSON
 * value, each object's members read every way the parsers read them, and
 * the image token on the raw text as a URL. */
#include "fuzz.h"

#include "core/sources/record_json.h"

static void read_member(yyjson_val *obj, const char *key)
{
    free(bs_json_dup_nonempty(obj, key));
    (void)bs_json_str(obj, key);
    int64_t n = 0;
    (void)bs_json_int_in(obj, key, -BS_JSON_ID_MAX, BS_JSON_ID_MAX, &n);
    (void)bs_json_int(obj, key, 0, BS_JSON_YEAR_MAX);
    (void)bs_json_bool(obj, key);
    yyjson_val *v = yyjson_obj_get(obj, key);
    free(bs_json_string_array(v, NULL));
    free(bs_json_string_array(v, "name"));
    free(bs_json_write(v));
    char *poster = NULL, *fanart = NULL, *logo = NULL;
    bs_json_image_tokens(v, &poster, &fanart, &logo);
    free(poster), free(fanart), free(logo);
}

static void walk(yyjson_val *val, int depth)
{
    if (depth > 4)
        return;
    if (yyjson_is_obj(val)) {
        size_t i, n;
        yyjson_val *k, *v;
        yyjson_obj_foreach(val, i, n, k, v)
        {
            read_member(val, yyjson_get_str(k));
            walk(v, depth + 1);
        }
    } else if (yyjson_is_arr(val)) {
        size_t i, n;
        yyjson_val *v;
        yyjson_arr_foreach(val, i, n, v) walk(v, depth + 1);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    char *text = bs_fuzz_text(data, size);
    free(bs_json_image_token(text));
    yyjson_doc *doc = yyjson_read(text, size, 0);
    if (doc) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        walk(root, 0);
        free(bs_json_write(root));
        yyjson_doc_free(doc);
    }
    free(text);
    return 0;
}
