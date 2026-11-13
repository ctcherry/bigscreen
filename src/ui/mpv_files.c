/* Which mpv event belongs to which load; see mpv_files.h. */
#include "ui/mpv_files.h"

#include <string.h>

static bs_mpv_file *by_load(bs_mpv_files *f, uint64_t id)
{
    for (size_t i = 0; i < f->count; i++)
        if (f->items[i].load_id == id)
            return &f->items[i];
    return NULL;
}

static bs_mpv_file *by_entry(bs_mpv_files *f, int64_t entry)
{
    for (size_t i = 0; entry && i < f->count; i++)
        if (f->items[i].entry == entry)
            return &f->items[i];
    return NULL;
}

static void forget(bs_mpv_files *f, bs_mpv_file *it)
{
    size_t i = (size_t)(it - f->items);
    memmove(it, it + 1, (f->count - i - 1) * sizeof *it);
    f->count--;
}

static const bs_mpv_file *newest(const bs_mpv_files *f) { return f->count ? &f->items[f->count - 1] : NULL; }

void bs_mpv_files_loaded(bs_mpv_files *f, uint64_t load_id)
{
    for (size_t i = 0; i < f->count; i++)
        f->items[i].let_go = true;
    if (f->count == BS_MPV_FILES_MAX)
        forget(f, &f->items[0]); /* the oldest: its events then match no file and are dropped */
    f->items[f->count++] = (bs_mpv_file){.load_id = load_id};
}

uint64_t bs_mpv_files_stopped(bs_mpv_files *f)
{
    bs_mpv_file *it = f->count ? &f->items[f->count - 1] : NULL;
    if (!it || it->let_go)
        return 0;
    it->let_go = true;
    return it->load_id;
}

uint64_t bs_mpv_files_load_reply(bs_mpv_files *f, uint64_t load_id, bool ok, int64_t entry)
{
    bs_mpv_file *it = by_load(f, load_id);
    if (!it)
        return 0;
    if (ok) {
        it->entry = entry;
        it->replied = true;
        return 0;
    }
    uint64_t tell = it->let_go ? 0 : it->load_id;
    forget(f, it);
    return tell;
}

void bs_mpv_files_start(bs_mpv_files *f, int64_t entry)
{
    f->playing = entry;
    bs_mpv_file *it = by_entry(f, entry);
    for (size_t i = 0; !it && entry && i < f->count; i++)
        if (f->items[i].replied && !f->items[i].entry)
            (it = &f->items[i])->entry = entry; /* its reply had no entry: this start is its */
    if (it)
        it->started = true;
}

uint64_t bs_mpv_files_end(bs_mpv_files *f, int64_t entry, uint64_t *ended)
{
    if (f->playing == entry)
        f->playing = 0;
    bs_mpv_file *it = by_entry(f, entry);
    *ended = it ? it->load_id : 0;
    if (!it)
        return 0;
    uint64_t tell = it->let_go ? 0 : it->load_id;
    forget(f, it);
    return tell;
}

uint64_t bs_mpv_files_current(const bs_mpv_files *f)
{
    const bs_mpv_file *it = newest(f);
    return it && !it->let_go && it->started && it->entry && it->entry == f->playing ? it->load_id : 0;
}

uint64_t bs_mpv_files_first_frame(bs_mpv_files *f)
{
    if (!bs_mpv_files_current(f) || f->items[f->count - 1].restarted)
        return 0;
    f->items[f->count - 1].restarted = true;
    return f->items[f->count - 1].load_id;
}

bool bs_mpv_files_active(const bs_mpv_files *f) { return bs_mpv_files_owed(f) != 0; }

uint64_t bs_mpv_files_owed(const bs_mpv_files *f)
{
    const bs_mpv_file *it = newest(f);
    return it && !it->let_go ? it->load_id : 0;
}

void bs_mpv_files_reset(bs_mpv_files *f) { *f = (bs_mpv_files){0}; }
