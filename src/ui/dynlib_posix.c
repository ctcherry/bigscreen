/* Run-time libraries on Linux: dlopen; see dynlib.h. */
#include "ui/dynlib.h"

#include <dlfcn.h>
#include <stdio.h>

const char bs_dynlib_mpv_name[] = "libmpv.so.2";

void *bs_dynlib_open(const char *name, char *why, size_t why_size)
{
    void *lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (!lib && why_size) {
        const char *e = dlerror();
        snprintf(why, why_size, "%s", e ? e : "dlopen failed");
    }
    return lib;
}

bs_dynlib_fn bs_dynlib_sym(void *lib, const char *name) { return (bs_dynlib_fn)dlsym(lib, name); }
