#include "core/core.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/screens/screen.h"
#include "core/store/db.h"
#include "core/util.h"

struct bs_core {
    const bs_config *config;
    const bs_ports *ports;
    sqlite3 *catalog;
    sqlite3 *state;
};

static sqlite3 *open_store(const bs_core_init *init, const char *dir, const char *label, char *path,
                           const bs_migration *migrations, size_t count, bs_diags *diags)
{
    const bs_fs_port *fs = init->ports->fs;
    int err = fs->make_dirs(fs->self, dir, 0700);
    if (err) {
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't create its %s folder %s (%s). Check that folder's permissions.",
                     label, dir, strerror(err));
        free(path);
        return NULL;
    }
    char *error = NULL;
    sqlite3 *db = bs_db_open(path, migrations, count, &error);
    if (!db) {
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't open %s: %s.", path, error);
        free(error);
    }
    free(path);
    return db;
}

bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags)
{
    bs_core *core = bs_xcalloc(1, sizeof *core);
    core->config = init->config;
    core->ports = init->ports;
    core->catalog = open_store(init, init->dirs->cache, "cache", bs_dirs_catalog_db(init->dirs),
                               bs_catalog_migrations, bs_catalog_migration_count, diags);
    core->state = open_store(init, init->dirs->data, "data", bs_dirs_state_db(init->dirs), bs_state_migrations,
                             bs_state_migration_count, diags);
    if (!core->catalog || !core->state) {
        bs_core_close(core);
        return NULL;
    }
    BS_LOG_D("core", "opened with %d registered screens", (int)BS_SCREEN_KIND_COUNT);
    return core;
}

void bs_core_close(bs_core *core)
{
    if (!core)
        return;
    sqlite3_close(core->catalog);
    sqlite3_close(core->state);
    free(core);
}

void bs_core_on_player_event(bs_core *core, const bs_player_event *event)
{
    BS_LOG_D("core", "player event %d ignored: no Playback Controller yet", (int)event->kind);
}

void bs_core_on_display_result(bs_core *core, bool applied)
{
    BS_LOG_D("core", "display mode %s ignored: no Playback Controller yet", applied ? "applied" : "failed");
}

int64_t bs_core_next_deadline_ms(const bs_core *core) { return -1; }

void bs_core_tick(bs_core *core) {}
