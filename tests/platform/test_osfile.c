/* Platform file I/O (src/osfile/): atomic replace over an existing file,
 * non-inheritable handles, create-new and append. The same tests run on
 * Linux and, under Wine and on the PC, on Windows. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "osfile/osfile.h"
#include "osfile_test_os.h"

static char *dir;

static char *path_in(const char *name)
{
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    snprintf(p, n, "%s/%s", dir, name);
    return p;
}

static void write_new(const char *path, const char *text)
{
    FILE *f = bs_osfile_create_new(path, 0644);
    CHECK(f != NULL);
    if (f) {
        fputs(text, f);
        CHECK(fclose(f) == 0);
    }
}

/* The whole file, or NULL. */
static char *read_all(const char *path)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return NULL;
    static char buf[4096];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static void replace_with(const char *path, const char *text, bool sync)
{
    bs_osfile_replace r;
    CHECK_INT(bs_osfile_replace_begin(&r, path, 0644), 0);
    if (r.file) {
        fputs(text, r.file);
        CHECK_INT(bs_osfile_replace_commit(&r, sync), 0);
    }
}

static void test_replace_puts_the_new_file_over_an_existing_one(void)
{
    char *path = path_in("marker");
    write_new(path, "old\n");
    replace_with(path, "new\n", true);
    CHECK_STR(read_all(path), "new\n");
    replace_with(path, "newer\n", false);
    CHECK_STR(read_all(path), "newer\n");
    CHECK_INT(osfile_test_count_entries(dir), 1); /* no temp file left */
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

static void test_replace_makes_a_file_that_was_not_there(void)
{
    char *path = path_in("fresh");
    replace_with(path, "x", false);
    CHECK_STR(read_all(path), "x");
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

/* A reader holding the old file open (the texture loader, say) keeps
 * reading the old contents. On POSIX the replace goes ahead; Windows may
 * refuse it, and then the old file stays whole and no temp is left. */
static void test_replace_while_the_old_file_is_open(void)
{
    char *path = path_in("busy");
    write_new(path, "old");
    FILE *reader = bs_osfile_open_read(path);
    CHECK(reader != NULL);
    bs_osfile_replace r;
    CHECK_INT(bs_osfile_replace_begin(&r, path, 0644), 0);
    if (r.file) {
        fputs("new", r.file);
        int err = bs_osfile_replace_commit(&r, false);
        if (err == 0 || osfile_test_replace_over_open_files()) {
            CHECK_INT(err, 0);
            CHECK_STR(read_all(path), "new");
        } else {
            CHECK_INT(err, EACCES);
            CHECK_STR(read_all(path), "old");
        }
    }
    if (reader) {
        char buf[8] = {0};
        CHECK_INT(fread(buf, 1, sizeof buf - 1, reader), 3);
        CHECK_STR(buf, "old");
        fclose(reader);
    }
    CHECK_INT(osfile_test_count_entries(dir), 1);
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

static void test_abort_leaves_the_old_file_and_no_temp(void)
{
    char *path = path_in("kept");
    write_new(path, "old");
    bs_osfile_replace r;
    CHECK_INT(bs_osfile_replace_begin(&r, path, 0644), 0);
    if (r.file) {
        fputs("half", r.file);
        bs_osfile_replace_abort(&r);
    }
    CHECK_STR(read_all(path), "old");
    CHECK_INT(osfile_test_count_entries(dir), 1);
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

static void test_create_new_refuses_an_existing_file(void)
{
    char *path = path_in("once");
    write_new(path, "first");
    errno = 0;
    FILE *f = bs_osfile_create_new(path, 0644);
    CHECK(f == NULL);
    CHECK_INT(errno, EEXIST);
    if (f)
        fclose(f);
    CHECK_STR(read_all(path), "first");
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

static void test_append_creates_then_adds_to_the_end(void)
{
    char *path = path_in("log");
    for (int i = 0; i < 2; i++) {
        FILE *f = bs_osfile_open_append(path, 0644);
        CHECK(f != NULL);
        if (f) {
            fprintf(f, "line %d\n", i);
            CHECK(fclose(f) == 0);
        }
    }
    CHECK_STR(read_all(path), "line 0\nline 1\n");
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

static void test_missing_files_are_enoent(void)
{
    char *path = path_in("missing");
    errno = 0;
    CHECK(bs_osfile_open_read(path) == NULL);
    CHECK_INT(errno, ENOENT);
    CHECK_INT(bs_osfile_remove(path), ENOENT);
    free(path);
}

static void test_every_handle_is_non_inheritable(void)
{
    char *path = path_in("handles");
    FILE *f = bs_osfile_create_new(path, 0644);
    CHECK(f != NULL);
    if (f) {
        CHECK(!osfile_test_inheritable(f));
        fclose(f);
    }
    f = bs_osfile_open_read(path);
    CHECK(f != NULL);
    if (f) {
        CHECK(!osfile_test_inheritable(f));
        fclose(f);
    }
    f = bs_osfile_open_append(path, 0644);
    CHECK(f != NULL);
    if (f) {
        CHECK(!osfile_test_inheritable(f));
        fclose(f);
    }
    bs_osfile_replace r;
    CHECK_INT(bs_osfile_replace_begin(&r, path, 0644), 0);
    if (r.file) {
        CHECK(!osfile_test_inheritable(r.file));
        bs_osfile_replace_abort(&r);
    }
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

/* UTF-8 names reach the disk as themselves (on Windows, through UTF-16). */
static void test_non_ascii_names_round_trip(void)
{
    char *path = path_in("S\xc3\xa9ries \xe2\x80\x94 \xe6\x97\xa5\xe6\x9c\xac");
    replace_with(path, "ok", false);
    CHECK_STR(read_all(path), "ok");
    CHECK_INT(osfile_test_count_entries(dir), 1);
    CHECK_INT(bs_osfile_remove(path), 0);
    free(path);
}

/* The artwork cache's size and file count (bs_osfile_size and
 * bs_osfile_dir_usage), and their errors. */
static void test_sizes_and_dir_usage(void)
{
    char *a = path_in("a.jpg"), *b = path_in("b.png"), *missing = path_in("missing");
    write_new(a, "abc");
    write_new(b, "hello");
    long long size = -1;
    CHECK_INT(bs_osfile_size(a, &size), 0);
    CHECK(size == 3);
    CHECK_INT(bs_osfile_size(missing, &size), ENOENT);
    CHECK_INT(bs_osfile_size(dir, &size), EISDIR);
    size_t files = 0;
    long long bytes = 0;
    CHECK_INT(bs_osfile_dir_usage(dir, &files, &bytes), 0);
    CHECK_INT((int)files, 2);
    CHECK(bytes == 8);
    CHECK_INT(bs_osfile_dir_usage(missing, &files, &bytes), ENOENT);
    CHECK_INT(bs_osfile_remove(a), 0);
    CHECK_INT(bs_osfile_remove(b), 0);
    free(a);
    free(b);
    free(missing);
}

/* DC-16: a write killed between create and rename leaves
 * `<file>.tmp-<pid>-<n>`. Such files don't count as the folder's usage, and
 * the folder's owner sweeps them at start once they are old enough that no
 * live write can own them; anything else stays. */
static void test_stale_temp_files_are_swept_and_not_counted(void)
{
    CHECK(bs_osfile_is_temp("art.jpg.tmp-123-4"));
    CHECK(bs_osfile_is_temp("display-mode.tmp-1-0"));
    CHECK(!bs_osfile_is_temp("art.jpg"));
    CHECK(!bs_osfile_is_temp("art.jpg.tmp-123"));
    CHECK(!bs_osfile_is_temp("art.jpg.tmp-123-"));
    CHECK(!bs_osfile_is_temp("art.jpg.tmp-12a-4"));
    CHECK(!bs_osfile_is_temp("art.tmp-1-2.jpg"));
    char *keep = path_in("a.jpg"), *old = path_in("a.jpg.tmp-123-4"), *fresh = path_in("b.jpg.tmp-456-0");
    char *odd = path_in("c.tmp-1-2.jpg");
    write_new(keep, "abc");
    write_new(old, "partial");
    write_new(fresh, "writing");
    write_new(odd, "xy");
    CHECK(osfile_test_make_old(old, 2 * 3600));
    CHECK(osfile_test_make_old(keep, 2 * 3600));
    CHECK(osfile_test_make_old(odd, 2 * 3600));
    size_t files = 0;
    long long bytes = 0;
    CHECK_INT(bs_osfile_dir_usage(dir, &files, &bytes), 0);
    CHECK_INT((int)files, 2);
    CHECK(bytes == 5);
    size_t removed = 0;
    CHECK_INT(bs_osfile_sweep_temps(dir, BS_OSFILE_TEMP_STALE_S, &removed), 0);
    CHECK_INT((int)removed, 1);
    CHECK_INT(osfile_test_count_entries(dir), 3);
    CHECK_INT(bs_osfile_size(old, &bytes), ENOENT);
    CHECK_INT(bs_osfile_size(fresh, &bytes), 0); /* a live write's, maybe */
    char *missing = path_in("missing");
    CHECK_INT(bs_osfile_sweep_temps(missing, BS_OSFILE_TEMP_STALE_S, &removed), ENOENT);
    CHECK_INT(bs_osfile_remove(keep), 0);
    CHECK_INT(bs_osfile_remove(fresh), 0);
    CHECK_INT(bs_osfile_remove(odd), 0);
    free(missing);
    free(keep);
    free(old);
    free(fresh);
    free(odd);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const bs_osfile_entry *)a)->name, ((const bs_osfile_entry *)b)->name);
}

/* The files in a folder with their times (the program cache's pruning):
 * no dot files; a missing folder is ENOENT. */
static void test_list_files(void)
{
    char *a = path_in("b.bin"), *b = path_in("a.bin"), *hidden = path_in(".tmp"), *missing = path_in("missing");
    write_new(a, "1");
    write_new(b, "22");
    write_new(hidden, "x");
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    CHECK_INT(bs_osfile_list_files(dir, &list, &n), 0);
    CHECK_INT((int)n, 2);
    if (n == 2) {
        qsort(list, n, sizeof *list, by_name);
        CHECK_STR(list[0].name, "a.bin");
        CHECK_STR(list[1].name, "b.bin");
        CHECK(list[0].mtime > 0 && list[1].mtime > 0);
    }
    bs_osfile_list_free(list, n);
    CHECK_INT(bs_osfile_list_files(missing, &list, &n), ENOENT);
    CHECK_INT((int)n, 0);
    CHECK_INT(bs_osfile_remove(a), 0);
    CHECK_INT(bs_osfile_remove(b), 0);
    CHECK_INT(bs_osfile_remove(hidden), 0);
    free(a);
    free(b);
    free(hidden);
    free(missing);
}

/* Positional I/O (the art store's pack): two handles on one file, reads
 * and writes at offsets, a short read at the end, truncate, and a delete
 * and a rename while a handle is open. */
static void test_positional_reads_and_writes(void)
{
    char *p = path_in("pack.bin"), *moved = path_in("pack.moved"), *missing = path_in("missing.bin");
    bs_osfile_fd *w = NULL, *r = NULL;
    CHECK_INT(bs_osfile_fd_open(missing, false, 0, &r), ENOENT);
    CHECK(r == NULL);
    CHECK_INT(bs_osfile_fd_open(p, true, 0666, &w), 0);
    if (!w)
        goto out;
    CHECK_INT(bs_osfile_pwrite(w, "hello", 5, 0), 0);
    CHECK_INT(bs_osfile_pwrite(w, "world", 5, 10), 0); /* a gap of zeros */
    CHECK_INT(bs_osfile_fd_sync(w), 0);
    long long size = 0;
    CHECK_INT(bs_osfile_fd_size(w, &size), 0);
    CHECK_INT((int)size, 15);
    CHECK_INT(bs_osfile_fd_open(p, false, 0, &r), 0);
    char buf[32] = {0};
    size_t got = 0;
    CHECK_INT(bs_osfile_pread(r, buf, 5, 10, &got), 0);
    CHECK(got == 5 && memcmp(buf, "world", 5) == 0);
    CHECK_INT(bs_osfile_pread(r, buf, 32, 3, &got), 0); /* short at the end */
    CHECK(got == 12 && memcmp(buf, "lo\0\0\0\0\0world", 12) == 0);
    CHECK_INT(bs_osfile_pread(r, buf, 4, 40, &got), 0);
    CHECK_INT((int)got, 0);
    /* An append through the writer is seen by the reader. */
    CHECK_INT(bs_osfile_pwrite(w, "!", 1, 15), 0);
    CHECK_INT(bs_osfile_pread(r, buf, 1, 15, &got), 0);
    CHECK(got == 1 && buf[0] == '!');
    CHECK_INT(bs_osfile_fd_truncate(w, 4), 0);
    CHECK_INT(bs_osfile_fd_size(r, &size), 0);
    CHECK_INT((int)size, 4);
    CHECK_INT(bs_osfile_pread(r, buf, 8, 0, &got), 0);
    CHECK(got == 4 && memcmp(buf, "hell", 4) == 0);
    /* Renamed and deleted while a reader still has it open (the handles
     * share delete). */
    bs_osfile_fd_close(w);
    w = NULL;
    CHECK_INT(bs_osfile_rename(p, moved), 0);
    CHECK_INT(bs_osfile_pread(r, buf, 4, 0, &got), 0);
    CHECK(got == 4 && memcmp(buf, "hell", 4) == 0);
    CHECK_INT(bs_osfile_remove(moved), 0);
    bs_osfile_fd_close(r);
    r = NULL;
out:
    bs_osfile_fd_close(r);
    bs_osfile_fd_close(w);
    free(p);
    free(moved);
    free(missing);
}

int main(void)
{
    dir = osfile_test_temp_dir();
    RUN(test_replace_puts_the_new_file_over_an_existing_one);
    RUN(test_replace_makes_a_file_that_was_not_there);
    RUN(test_replace_while_the_old_file_is_open);
    RUN(test_abort_leaves_the_old_file_and_no_temp);
    RUN(test_create_new_refuses_an_existing_file);
    RUN(test_append_creates_then_adds_to_the_end);
    RUN(test_missing_files_are_enoent);
    RUN(test_every_handle_is_non_inheritable);
    RUN(test_non_ascii_names_round_trip);
    RUN(test_sizes_and_dir_usage);
    RUN(test_list_files);
    RUN(test_stale_temp_files_are_swept_and_not_counted);
    RUN(test_positional_reads_and_writes);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
