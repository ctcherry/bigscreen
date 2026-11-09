#include "core/sources/record_json.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"

const char *bs_json_str(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}

char *bs_json_dup_nonempty(yyjson_val *obj, const char *key)
{
    const char *s = bs_json_str(obj, key);
    return s && *s ? bs_xstrdup(s) : NULL;
}

int64_t bs_json_int(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return yyjson_is_num(v) ? (int64_t)yyjson_get_num(v) : 0;
}

bool bs_json_bool(yyjson_val *obj, const char *key) { return yyjson_get_bool(yyjson_obj_get(obj, key)); }

char *bs_json_string_array(yyjson_val *arr, const char *field)
{
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *out = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, out);
    size_t i, n;
    yyjson_val *el;
    yyjson_arr_foreach(arr, i, n, el)
    {
        const char *s = field ? bs_json_str(el, field) : (yyjson_is_str(el) ? yyjson_get_str(el) : NULL);
        if (s && *s)
            yyjson_mut_arr_add_strcpy(doc, out, s);
    }
    char *json = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    char *copy = bs_xstrdup(json ? json : "[]");
    free(json);
    return copy;
}

char *bs_json_write(yyjson_val *val)
{
    if (!val)
        return bs_xstrdup("{}");
    size_t len;
    char *raw = yyjson_val_write(val, 0, &len);
    char *copy = bs_xstrdup(raw ? raw : "{}");
    free(raw);
    return copy;
}

char *bs_json_image_token(const char *url)
{
    const char *q = url ? strchr(url, '?') : NULL;
    if (!q)
        return bs_xstrdup("");
    q++;
    static const char *const names[] = {"lastWrite=", "h="};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        for (const char *p = q; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
            size_t n = strlen(names[i]);
            if (strncmp(p, names[i], n) == 0)
                return bs_xstrndup(p + n, strcspn(p + n, "&"));
        }
    }
    return bs_xstrdup(q);
}

void bs_json_image_tokens(yyjson_val *images, char **poster, char **fanart, char **clearlogo)
{
    size_t i, n;
    yyjson_val *img;
    yyjson_arr_foreach(images, i, n, img)
    {
        const char *type = bs_json_str(img, "coverType");
        if (!type)
            continue;
        char **slot = strcmp(type, "poster") == 0                                     ? poster
                      : strcmp(type, "fanart") == 0                                   ? fanart
                      : strcmp(type, "clearlogo") == 0 || strcmp(type, "logo") == 0 ? clearlogo
                                                                                      : NULL;
        if (slot && !*slot)
            *slot = bs_json_image_token(bs_json_str(img, "url"));
    }
}
