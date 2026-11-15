/* Refresh-rate switches since boot; see refresh_count.h. Shared by every
 * OS: the boot id comes from refresh_count_<os>.c, the file from osfile. */
#include "platform/refresh_count.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"

static atomic_int since_boot = -1;

bool bs_refresh_count_parse(const char *text, const char *boot_id, unsigned *count)
{
    *count = 0;
    size_t n = strlen(boot_id);
    if (!n || strncmp(text, boot_id, n) != 0 || text[n] != ' ')
        return false;
    const char *p = text + n + 1;
    if (*p < '0' || *p > '9')
        return false;
    char *end;
    errno = 0;
    unsigned long v = strtoul(p, &end, 10);
    if (errno || v > INT_MAX || (*end != '\n' && *end != '\0') || (*end == '\n' && end[1] != '\0'))
        return false;
    *count = (unsigned)v;
    return true;
}

void bs_refresh_count_open(bs_refresh_count *c, const char *dir, const char *boot_id)
{
    *c = (bs_refresh_count){0};
    atomic_store(&since_boot, -1);
    if (!boot_id || !boot_id[0] || strlen(boot_id) >= sizeof c->boot_id || strchr(boot_id, ' ') ||
        strchr(boot_id, '\n'))
        return;
    snprintf(c->boot_id, sizeof c->boot_id, "%s", boot_id);
    c->path = bs_xasprintf("%s/%s", dir, BS_REFRESH_COUNT_FILE);
    FILE *f = bs_osfile_open_read(c->path);
    if (f) {
        char buf[160];
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        bool more = fgetc(f) != EOF;
        fclose(f);
        buf[n] = '\0';
        if (more || !bs_refresh_count_parse(buf, c->boot_id, &c->count))
            c->count = 0; /* too long, unreadable, or another boot's: this boot starts here */
    }
    atomic_store(&since_boot, (int)c->count);
}

unsigned bs_refresh_count_bump(bs_refresh_count *c)
{
    if (!c->path)
        return 0;
    if (c->count < INT_MAX)
        c->count++;
    atomic_store(&since_boot, (int)c->count);
    /* No sync: the file is only good for this boot anyway, and the loop
     * thread shouldn't wait on the disk at every switch. */
    bs_osfile_replace r;
    int err = bs_osfile_replace_begin(&r, c->path, 0644);
    if (!err) {
        errno = 0;
        if (fprintf(r.file, "%s %u\n", c->boot_id, c->count) < 0) {
            err = errno ? errno : EIO;
            bs_osfile_replace_abort(&r);
        } else {
            err = bs_osfile_replace_commit(&r, false);
        }
    }
    if (err && !c->warned) {
        c->warned = true;
        BS_LOG_W("display", "can't write the switch count %s: %s", c->path, strerror(err));
    }
    return c->count;
}

void bs_refresh_count_close(bs_refresh_count *c)
{
    if (c->path)
        atomic_store(&since_boot, -1);
    free(c->path);
    *c = (bs_refresh_count){0};
}

int bs_refresh_count_since_boot(void) { return atomic_load(&since_boot); }

void bs_refresh_count_suffix(unsigned count, char *out, size_t size)
{
    if (!size)
        return;
    out[0] = '\0';
    if (count)
        snprintf(out, size, " (switch %u since boot)", count);
}
