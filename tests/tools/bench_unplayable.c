/* Benchmark (D-stalls step 5): the first Unplayable lookup after a mark
 * write, at 3,000 Movies and 30,000 Episode files, with one orphan mark
 * (a mark that matches no current file) and with no marks. Thread CPU
 * time; run it from a release build (`meson test --benchmark`) and compare
 * with the parent commit in the same session, since the box is shared.
 *
 *   bench_unplayable [dir]   (default: a new folder under $TMPDIR)
 */
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include "core/library.h"
#include "core/store/catalog.h"
#include "gen.h"

/* Thread CPU time in ms (POSIX; this benchmark is not built for Windows). */
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

#define ROUNDS 41

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void set_mark(sqlite3 *db, const char *path, const char *key, const char *source_path)
{
    bs_unplayable_file file = {.episode = false, .key = key, .source_path = source_path, .path = path, .size = 1,
                               .date_added_ms = 2};
    char *error = NULL;
    if (!bs_catalog_set_unplayable(db, &file, "damaged", NULL, &error)) {
        fprintf(stderr, "%s\n", error);
        exit(9);
    }
}

static void clear_mark(sqlite3 *db, const char *path)
{
    bool cleared = false;
    char *error = NULL;
    if (!bs_catalog_clear_unplayable(db, path, &cleared, &error)) {
        fprintf(stderr, "%s\n", error);
        exit(9);
    }
}

/* `orphan`: the table holds one mark for a file that is gone; the write
 * sets it again. Otherwise the table is empty; the write sets and clears
 * a mark. Then the first lookup, timed. */
static void run(sqlite3 *db, bool orphan)
{
    double t[ROUNDS];
    bool any = false;
    for (int r = 0; r < ROUNDS; r++) {
        if (orphan) {
            set_mark(db, "/mnt/x/gone.mkv", "tmdb:17", "/data/movies/gone.mkv");
        } else {
            set_mark(db, "/mnt/x/gone.mkv", "tmdb:17", "/data/movies/gone.mkv");
            clear_mark(db, "/mnt/x/gone.mkv");
        }
        double t0 = now_ms();
        any |= bs_library_unplayable(db, BS_SUBJECT_MOVIE, "tmdb:17", NULL);
        t[r] = now_ms() - t0;
    }
    if (any) {
        fprintf(stderr, "an orphan mark counted\n");
        exit(9);
    }
    qsort(t, ROUNDS, sizeof t[0], cmp_double);
    printf("3,000 Movies, 30,000 Episode files, %s: first lookup after a write: median %.4f ms, best %.4f ms\n",
           orphan ? "one orphan mark" : "no marks", t[ROUNDS / 2], t[0]);
}

int main(int argc, char **argv)
{
    char tmpl[512];
    const char *dir = argc > 1 ? argv[1] : NULL;
    if (!dir) {
        const char *tmp = getenv("TMPDIR");
        snprintf(tmpl, sizeof tmpl, "%s/bench-unplayable-XXXXXX", tmp && *tmp ? tmp : "/tmp");
        dir = mkdtemp(tmpl);
        if (!dir) {
            perror("mkdtemp");
            return 9;
        }
    }
    sqlite3 *db = gen_open(dir);
    gen_fill(db, 3000, 750, 40, false); /* 3,000 Movies, 30,000 Episode files */
    run(db, false);
    run(db, true);
    sqlite3_close(db);
    if (argc <= 1) {
        char path[600];
        const char *names[] = {"catalog.db", "catalog.db-wal", "catalog.db-shm", "state.db", "state.db-wal",
                               "state.db-shm"};
        for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
            snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            remove(path);
        }
        rmdir(dir);
    }
    return 0;
}
