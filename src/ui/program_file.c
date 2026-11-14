/* A saved GL program's file; see program_file.h. */
#include "ui/program_file.h"

#include <stdio.h>
#include <stdlib.h>

#include "core/util.h"
#include "osfile/osfile.h"

#define PC_MAGIC 0x42505331u /* "BPS1" */

bool bs_program_file_read(const char *path, uint32_t *format, void **data, uint32_t *len)
{
    *data = NULL;
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return false;
    uint32_t head[3] = {0};
    bool ok = false;
    if (fread(head, sizeof head, 1, f) == 1 && head[0] == PC_MAGIC && head[2] > 0 && head[2] <= BS_PROGRAM_FILE_MAX) {
        void *body = bs_xmalloc(head[2]);
        if (fread(body, 1, head[2], f) == head[2]) {
            *format = head[1];
            *len = head[2];
            *data = body;
            ok = true;
        } else {
            free(body);
        }
    }
    fclose(f);
    return ok;
}

bool bs_program_file_write(const char *path, uint32_t format, const void *data, uint32_t len)
{
    if (len == 0 || len > BS_PROGRAM_FILE_MAX)
        return false;
    bs_osfile_replace r;
    if (bs_osfile_replace_begin(&r, path, 0600) != 0)
        return false;
    uint32_t head[3] = {PC_MAGIC, format, len};
    if (fwrite(head, sizeof head, 1, r.file) != 1 || fwrite(data, 1, len, r.file) != len) {
        bs_osfile_replace_abort(&r);
        return false;
    }
    return bs_osfile_replace_commit(&r, false) == 0;
}
