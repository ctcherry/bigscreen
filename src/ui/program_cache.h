/*
 * Linked GL programs kept across starts (ticket 27): a program is saved as
 * <cache>/gl/<set>-<key>.bin (program_file.h; the names and what is pruned
 * are program_cache_rules.h) and loaded with glProgramBinary next time,
 * which skips the driver's compiler. <set> hashes GL_VENDOR, GL_RENDERER,
 * GL_VERSION and this build's shader sources, <key> one program's two
 * sources, so a new driver, GPU or build makes new files and never loads
 * an old one. A binary the driver refuses is compiled again and saved
 * again. BIGSCREEN_EXP_PROGRAM_CACHE=0 turns it off.
 *
 * The loop thread only, with its GL context current.
 */
#ifndef BS_UI_PROGRAM_CACHE_H
#define BS_UI_PROGRAM_CACHE_H

#include <stdbool.h>
#include <stdint.h>

/* Where linked programs are kept (<cache_dir>/gl); NULL, BIGSCREEN_EXP_PROGRAM_CACHE=0 or a driver without
 * program binaries = nowhere. `sources` hashes the build's shader sources into the set, given the driver's
 * hash. GL context current. */
void bs_program_cache_open(const char *cache_dir, uint64_t (*sources)(uint64_t driver_hash));
bool bs_program_cache_on(void);
unsigned bs_program_cache_load(const char *vsrc, const char *fsrc); /* 0 = not saved, or the driver refused it */
void bs_program_cache_save(unsigned prog, const char *vsrc, const char *fsrc);
void bs_program_cache_compiled(void); /* a program was compiled this run (for the exit line) */
int bs_program_cache_loaded(void);    /* programs loaded from saved binaries so far */
bool bs_program_cache_prune_once(void); /* true the one time it runs */
void bs_program_cache_close(void);      /* the exit line; forgets the folder */

#endif
