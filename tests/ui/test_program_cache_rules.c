/* Which saved GL programs gfx.c deletes (src/ui/program_cache_rules.c,
 * ticket 27): those of another driver or build, older names, and the
 * oldest beyond the cap. */
#include <stdlib.h>

#include "../test.h"
#include "ui/program_cache_rules.h"

#define SET 0x0123456789abcdefull
#define OLD 0xfedcba9876543210ull

static char names[64][40];

static const char *name(int i, uint64_t set, uint64_t key)
{
    bs_program_file_name(set, key, names[i], sizeof names[i]);
    return names[i];
}

static void test_the_name_holds_the_set_and_the_key(void)
{
    CHECK_STR(name(0, SET, 0x2a), "0123456789abcdef-000000000000002a.bin");
}

static void test_current_files_stay(void)
{
    bs_program_file files[] = {{name(0, SET, 1), 10}, {name(1, SET, 2), 20}};
    bool remove[2];
    CHECK_INT(bs_program_cache_stale(files, 2, SET, BS_PROGRAM_CACHE_CAP, remove), 0);
    CHECK(!remove[0] && !remove[1]);
}

/* A new driver, GPU or build: a new set, and the old set's files go. */
static void test_another_sets_files_go(void)
{
    bs_program_file files[] = {{name(0, OLD, 1), 30}, {name(1, SET, 1), 10}, {name(2, OLD, 2), 40}};
    bool remove[3];
    CHECK_INT(bs_program_cache_stale(files, 3, SET, BS_PROGRAM_CACHE_CAP, remove), 2);
    CHECK(remove[0] && !remove[1] && remove[2]);
}

/* The first program cache named files "<key>.bin" alone; anything .bin
 * that isn't this set's form goes. Other files (a replace's temp file)
 * are left alone. */
static void test_older_names_go_and_other_files_stay(void)
{
    bs_program_file files[] = {
        {"0123456789abcdef.bin", 1},
        {"0123456789abcdef-xyz.bin", 1},
        {"0123456789abcdef-000000000000002A.bin", 1}, /* upper case: not ours */
        {"0123456789abcdef-000000000000002a.bin.tmp-123-0", 1},
        {"notes.txt", 1},
    };
    bool remove[5];
    CHECK_INT(bs_program_cache_stale(files, 5, SET, BS_PROGRAM_CACHE_CAP, remove), 3);
    CHECK(remove[0] && remove[1] && remove[2]);
    CHECK(!remove[3] && !remove[4]);
}

/* Over the cap, the oldest of the current set go. */
static void test_the_oldest_beyond_the_cap_go(void)
{
    bs_program_file files[6];
    int64_t times[6] = {50, 10, 60, 30, 20, 40};
    for (int i = 0; i < 6; i++)
        files[i] = (bs_program_file){name(i, SET, (uint64_t)i), times[i]};
    bool remove[6];
    CHECK_INT(bs_program_cache_stale(files, 6, SET, 4, remove), 2);
    /* 10 and 20 are the oldest. */
    CHECK(remove[1] && remove[4]);
    CHECK(!remove[0] && !remove[2] && !remove[3] && !remove[5]);
}

/* Another set's files don't count against the cap. */
static void test_stale_files_do_not_count_against_the_cap(void)
{
    bs_program_file files[] = {{name(0, OLD, 1), 99}, {name(1, SET, 1), 1}, {name(2, SET, 2), 2}};
    bool remove[3];
    CHECK_INT(bs_program_cache_stale(files, 3, SET, 2, remove), 1);
    CHECK(remove[0] && !remove[1] && !remove[2]);
}

static void test_an_empty_folder_is_fine(void)
{
    bool remove[1];
    CHECK_INT(bs_program_cache_stale(NULL, 0, SET, BS_PROGRAM_CACHE_CAP, remove), 0);
}

/* The set's and a program key's hash: FNV-1a with a separator byte after
 * each string, so how the strings are split matters; NULL is "". The
 * values are fixed: a change would orphan every saved program. */
static void test_the_hash_is_fixed(void)
{
    const uint64_t B = 1469598103934665603ull;
    CHECK(bs_program_hash(B, "") == 0x44bd24d473ccebb4ull);
    CHECK(bs_program_hash(B, NULL) == 0x44bd24d473ccebb4ull);
    CHECK(bs_program_hash(B, "abc") == 0xbc583eba50b47d66ull);
    CHECK(bs_program_hash(bs_program_hash(B, "ab"), "c") == 0x8f445394c4cd6293ull);
    CHECK(bs_program_hash(bs_program_hash(B, "a"), "bc") == 0x33b43574e9506a95ull);
}

int main(void)
{
    RUN(test_the_name_holds_the_set_and_the_key);
    RUN(test_current_files_stay);
    RUN(test_another_sets_files_go);
    RUN(test_older_names_go_and_other_files_stay);
    RUN(test_the_oldest_beyond_the_cap_go);
    RUN(test_stale_files_do_not_count_against_the_cap);
    RUN(test_an_empty_folder_is_fine);
    RUN(test_the_hash_is_fixed);
    return test_report();
}
