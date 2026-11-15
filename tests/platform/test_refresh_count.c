/* The refresh-switch count since boot (src/platform/refresh_count.c,
 * ticket 261): keyed on the boot id, kept beside the display-mode marker,
 * replaced whole. The boot id is passed in, so this runs on every OS. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/log.h"
#include "osfile_test_os.h"
#include "platform/refresh_count.h"

static char *file_in(const char *dir)
{
    size_t n = strlen(dir) + sizeof "/" BS_REFRESH_COUNT_FILE;
    char *p = malloc(n);
    snprintf(p, n, "%s/%s", dir, BS_REFRESH_COUNT_FILE);
    return p;
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void read_text(const char *path, char *out, size_t size)
{
    out[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    size_t n = fread(out, 1, size - 1, f);
    out[n] = '\0';
    fclose(f);
}

static const char *BOOT = "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03";

static void test_the_text_is_read_for_this_boot_only(void)
{
    unsigned n = 99;
    CHECK(bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 52\n", BOOT, &n));
    CHECK_INT(n, 52);
    CHECK(bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 0", BOOT, &n));
    CHECK_INT(n, 0);
    /* Another boot's. */
    n = 99;
    CHECK(!bs_refresh_count_parse("aaaaaaaa-3b1d-4c55-9a7e-2d4b8c1f6e03 52\n", BOOT, &n));
    CHECK_INT(n, 0);
    /* A prefix of this boot's id isn't it. */
    CHECK(!bs_refresh_count_parse("0f9c5e2a 52\n", "0f9c5e2a-3b1d", &n));
    /* Corrupt. */
    CHECK(!bs_refresh_count_parse("", BOOT, &n));
    CHECK(!bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03\n", BOOT, &n));
    CHECK(!bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 -3\n", BOOT, &n));
    CHECK(!bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 5x\n", BOOT, &n));
    CHECK(!bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 5\n6\n", BOOT, &n));
    CHECK(!bs_refresh_count_parse("0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 99999999999999999999\n", BOOT, &n));
    CHECK(!bs_refresh_count_parse("x 1\n", "", &n));
}

static void test_a_missing_file_starts_at_zero_and_a_bump_writes_it(void)
{
    char *dir = osfile_test_temp_dir();
    char *path = file_in(dir);
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, BOOT);
    CHECK_INT(c.count, 0);
    CHECK_INT(bs_refresh_count_since_boot(), 0);
    CHECK_INT(osfile_test_count_entries(dir), 0); /* nothing written by opening */
    CHECK_INT(bs_refresh_count_bump(&c), 1);
    CHECK_INT(bs_refresh_count_since_boot(), 1);
    char text[128];
    read_text(path, text, sizeof text);
    CHECK_STR(text, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 1\n");
    bs_refresh_count_close(&c);
    CHECK_INT(bs_refresh_count_since_boot(), -1);
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_the_count_goes_on_from_the_file_in_the_same_boot(void)
{
    char *dir = osfile_test_temp_dir();
    char *path = file_in(dir);
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, BOOT);
    bs_refresh_count_bump(&c);
    bs_refresh_count_bump(&c);
    bs_refresh_count_close(&c);
    bs_refresh_count_open(&c, dir, BOOT);
    CHECK_INT(c.count, 2);
    CHECK_INT(bs_refresh_count_since_boot(), 2);
    CHECK_INT(bs_refresh_count_bump(&c), 3);
    bs_refresh_count_close(&c);
    char text[128];
    read_text(path, text, sizeof text);
    CHECK_STR(text, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 3\n");
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_another_boots_file_starts_again(void)
{
    char *dir = osfile_test_temp_dir();
    char *path = file_in(dir);
    write_text(path, "11111111-2222-3333-4444-555555555555 52\n");
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, BOOT);
    CHECK_INT(c.count, 0);
    CHECK_INT(bs_refresh_count_bump(&c), 1);
    bs_refresh_count_close(&c);
    char text[128];
    read_text(path, text, sizeof text);
    CHECK_STR(text, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 1\n");
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_a_corrupt_file_starts_at_zero(void)
{
    static const char *const corrupt[] = {"", "garbage", "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 lots\n",
                                          "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 7\njunk"};
    for (size_t i = 0; i < sizeof corrupt / sizeof corrupt[0]; i++) {
        char *dir = osfile_test_temp_dir();
        char *path = file_in(dir);
        write_text(path, corrupt[i]);
        bs_refresh_count c;
        bs_refresh_count_open(&c, dir, BOOT);
        CHECK_INT(c.count, 0);
        CHECK_INT(bs_refresh_count_bump(&c), 1);
        bs_refresh_count_close(&c);
        free(path);
        osfile_test_remove_dir(dir);
        free(dir);
    }
    /* Far too long to be one. */
    char *dir = osfile_test_temp_dir();
    char *path = file_in(dir);
    char big[600];
    snprintf(big, sizeof big, "%s 5\n", BOOT);
    memset(big + strlen(big), ' ', sizeof big - strlen(big) - 1);
    big[sizeof big - 1] = '\0';
    write_text(path, big);
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, BOOT);
    CHECK_INT(c.count, 0);
    bs_refresh_count_close(&c);
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
}

/* Replaced whole: a temp file moved over the old one, so a reader that had
 * the old file open still reads it (where the OS allows a replace over an
 * open file), and no temp file is left. */
static void test_the_write_replaces_the_file_through_a_temp_file(void)
{
    char *dir = osfile_test_temp_dir();
    char *path = file_in(dir);
    write_text(path, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 7\n");
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, BOOT);
    CHECK_INT(c.count, 7);
    if (osfile_test_replace_over_open_files()) {
        FILE *old = fopen(path, "rb");
        CHECK(old != NULL);
        CHECK_INT(bs_refresh_count_bump(&c), 8);
        char text[128] = "";
        if (old) {
            size_t n = fread(text, 1, sizeof text - 1, old);
            text[n] = '\0';
            fclose(old);
        }
        CHECK_STR(text, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 7\n"); /* not truncated and rewritten in place */
    } else {
        CHECK_INT(bs_refresh_count_bump(&c), 8);
    }
    char text[128];
    read_text(path, text, sizeof text);
    CHECK_STR(text, "0f9c5e2a-3b1d-4c55-9a7e-2d4b8c1f6e03 8\n");
    CHECK_INT(osfile_test_count_entries(dir), 1); /* no temp file left beside it */
    bs_refresh_count_close(&c);
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_with_no_boot_id_the_count_is_off(void)
{
    char *dir = osfile_test_temp_dir();
    bs_refresh_count c;
    bs_refresh_count_open(&c, dir, NULL);
    CHECK_INT(bs_refresh_count_bump(&c), 0);
    CHECK_INT(bs_refresh_count_since_boot(), -1);
    bs_refresh_count_close(&c);
    bs_refresh_count_open(&c, dir, "");
    CHECK_INT(bs_refresh_count_bump(&c), 0);
    bs_refresh_count_close(&c);
    CHECK_INT(osfile_test_count_entries(dir), 0);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_a_write_that_fails_still_counts(void)
{
    char *dir = osfile_test_temp_dir();
    char *gone = file_in(dir); /* a folder that isn't there */
    bs_refresh_count c;
    bs_refresh_count_open(&c, gone, BOOT);
    CHECK_INT(bs_refresh_count_bump(&c), 1);
    CHECK(c.warned);
    CHECK_INT(bs_refresh_count_bump(&c), 2);
    bs_refresh_count_close(&c);
    free(gone);
    osfile_test_remove_dir(dir);
    free(dir);
}

static void test_the_answer_lines_suffix(void)
{
    char s[48] = "x";
    bs_refresh_count_suffix(53, s, sizeof s);
    CHECK_STR(s, " (switch 53 since boot)");
    bs_refresh_count_suffix(0, s, sizeof s);
    CHECK_STR(s, "");
}

static void quiet(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    fprintf(stderr, "%s: %s: %s\n", bs_log_level_name(level), module, message);
}

int main(void)
{
    bs_log_set_sink(quiet, NULL);
    RUN(test_the_text_is_read_for_this_boot_only);
    RUN(test_a_missing_file_starts_at_zero_and_a_bump_writes_it);
    RUN(test_the_count_goes_on_from_the_file_in_the_same_boot);
    RUN(test_another_boots_file_starts_again);
    RUN(test_a_corrupt_file_starts_at_zero);
    RUN(test_the_write_replaces_the_file_through_a_temp_file);
    RUN(test_with_no_boot_id_the_count_is_off);
    RUN(test_a_write_that_fails_still_counts);
    RUN(test_the_answer_lines_suffix);
    return test_report();
}
