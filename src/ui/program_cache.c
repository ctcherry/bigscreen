/* Linked GL programs kept across starts; see program_cache.h. */
#include "ui/program_cache.h"

#include <epoxy/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/platform.h"
#include "platform/switches.h"
#include "ui/program_cache_rules.h"
#include "ui/program_file.h"

static struct {
    char *dir; /* NULL = off */
    uint64_t driver;
    uint64_t set;         /* the driver and this build's sources */
    bool pruned;          /* bs_program_cache_prune_once has run */
    int loaded, compiled; /* this run */
    int saved, unsaved;   /*   of the compiled: kept for next time, or not */
    int refused;          /*   saved ones the driver wouldn't load (compiled again) */
} PC;

static char *program_path(const char *vsrc, const char *fsrc)
{
    uint64_t key = bs_program_hash(bs_program_hash(PC.driver, vsrc), fsrc);
    char name[48];
    bs_program_file_name(PC.set, key, name, sizeof name);
    return bs_xasprintf("%s/%s", PC.dir, name);
}

void bs_program_cache_open(const char *cache_dir, uint64_t (*sources)(uint64_t driver_hash))
{
    free(PC.dir);
    PC.dir = NULL;
    if (!cache_dir || !bs_switch_on("BIGSCREEN_EXP_PROGRAM_CACHE"))
        return;
    GLint formats = 0;
    if (epoxy_gl_version() >= 41 || epoxy_has_gl_extension("GL_ARB_get_program_binary"))
        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
    if (formats <= 0) {
        BS_LOG_D("ui", "the driver keeps no program binaries: compiling the UI programs each start");
        return;
    }
    char *dir = bs_path_join(bs_host_fs()->path_style, cache_dir, "gl");
    if (bs_host_fs()->make_dirs(NULL, dir, 0700) != 0) {
        free(dir);
        return;
    }
    PC.dir = dir;
    uint64_t h = 1469598103934665603ull;
    h = bs_program_hash(h, (const char *)glGetString(GL_VENDOR));
    h = bs_program_hash(h, (const char *)glGetString(GL_RENDERER));
    PC.driver = bs_program_hash(h, (const char *)glGetString(GL_VERSION));
    PC.set = sources(PC.driver);
    PC.pruned = false;
}

bool bs_program_cache_on(void) { return PC.dir != NULL; }

unsigned bs_program_cache_load(const char *vsrc, const char *fsrc)
{
    if (!PC.dir)
        return 0;
    char *path = program_path(vsrc, fsrc);
    uint32_t format = 0, len = 0;
    void *data = NULL;
    GLuint prog = 0;
    if (bs_program_file_read(path, &format, &data, &len)) {
        prog = glCreateProgram();
        glProgramBinary(prog, (GLenum)format, data, (GLsizei)len);
        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            BS_LOG_D("ui", "the driver refused a saved program; compiling it again");
            glDeleteProgram(prog);
            prog = 0;
            PC.refused++;
        }
    }
    free(data);
    free(path);
    PC.loaded += prog != 0;
    return prog;
}

/* Every program gfx.c's link() compiles comes here, whenever it is linked:
 * the batch drawer's, the base pass's (the prewarm's and any other layer
 * list, the playback hold's included) and the premix. */
void bs_program_cache_save(unsigned prog, const char *vsrc, const char *fsrc)
{
    if (!PC.dir)
        return;
    GLint len = 0;
    glGetProgramiv(prog, GL_PROGRAM_BINARY_LENGTH, &len);
    bool saved = false;
    if (len > 0 && (uint32_t)len <= BS_PROGRAM_FILE_MAX) {
        void *data = bs_xmalloc((size_t)len);
        GLsizei got = 0;
        GLenum format = 0;
        glGetProgramBinary(prog, len, &got, &format, data);
        if (got > 0) {
            char *path = program_path(vsrc, fsrc);
            saved = bs_program_file_write(path, (uint32_t)format, data, (uint32_t)got);
            free(path);
        }
        free(data);
    }
    if (saved)
        PC.saved++;
    else
        PC.unsaved++;
    if (!saved)
        BS_LOG_D("ui", "a program couldn't be saved (binary %d bytes): it is compiled again next start", (int)len);
}

void bs_program_cache_compiled(void) { PC.compiled++; }

int bs_program_cache_loaded(void) { return PC.loaded; }

/* Deletes saved programs of another driver or build, the oldest beyond the
 * cap (program_cache_rules.h), and a killed write's temp files. Once a
 * run, while idle. */
bool bs_program_cache_prune_once(void)
{
    if (!PC.dir || PC.pruned)
        return false;
    PC.pruned = true;
    size_t swept = 0; /* DC-16: as the folder's owner, a killed write's temp files */
    if (bs_osfile_sweep_temps(PC.dir, BS_OSFILE_TEMP_STALE_S, &swept) == 0 && swept)
        BS_LOG_I("ui", "UI programs: deleted %zu temp file%s a killed write left", swept, swept == 1 ? "" : "s");
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    if (bs_osfile_list_files(PC.dir, &list, &n) != 0 || n == 0)
        return true;
    bs_program_file *files = bs_xcalloc(n, sizeof *files);
    bool *remove = bs_xcalloc(n, sizeof *remove);
    for (size_t i = 0; i < n; i++)
        files[i] = (bs_program_file){.name = list[i].name, .mtime = list[i].mtime};
    size_t stale = bs_program_cache_stale(files, n, PC.set, BS_PROGRAM_CACHE_CAP, remove);
    size_t removed = 0;
    for (size_t i = 0; i < n; i++) {
        if (!remove[i])
            continue;
        char *path = bs_xasprintf("%s/%s", PC.dir, list[i].name);
        removed += bs_osfile_remove(path) == 0;
        free(path);
    }
    if (stale)
        BS_LOG_I("ui", "UI programs: deleted %zu of %zu saved ones (another driver or build, or over %d)", removed,
                 stale, BS_PROGRAM_CACHE_CAP);
    free(remove);
    free(files);
    bs_osfile_list_free(list, n);
    return true;
}

void bs_program_cache_close(void)
{
    if (PC.dir) {
        /* Compiled ones were first linked this run (with this driver and
         * build), or refused; each is saved, so the next start loads it. */
        char compiled[96] = "";
        if (PC.compiled)
            snprintf(compiled, sizeof compiled, " (%d saved for next time%s%s)", PC.saved,
                     PC.unsaved ? ", the rest couldn't be" : "",
                     PC.refused ? "; some replace saved ones the driver refused" : "");
        BS_LOG_I("ui", "UI programs: %d from saved binaries, %d compiled%s", PC.loaded, PC.compiled, compiled);
    }
    free(PC.dir);
    memset(&PC, 0, sizeof PC);
}
