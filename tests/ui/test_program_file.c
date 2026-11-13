/* A saved GL program's file (src/ui/program_file.c, ticket 27): what
 * program_cache.c writes, and every file it must refuse to hand the driver.
 * Runs on every OS (under Wine for Windows), in a temp folder. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "osfile/osfile.h"
#include "../platform/osfile_test_os.h"
#include "ui/program_file.h"

static char *dir;

static char *path_in(const char *name)
{
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    snprintf(p, n, "%s/%s", dir, name);
    return p;
}

/* A file of the given header and `body` bytes of body. */
static void write_raw(const char *path, uint32_t magic, uint32_t format, uint32_t len, size_t body)
{
    FILE *f = bs_osfile_create_new(path, 0644);
    CHECK(f != NULL);
    if (!f)
        return;
    uint32_t head[3] = {magic, format, len};
    fwrite(head, sizeof head, 1, f);
    for (size_t i = 0; i < body; i++)
        fputc((int)(i & 0xff), f);
    fclose(f);
}

static bool reads(const char *path)
{
    uint32_t format = 0, len = 0;
    void *data = (void *)1;
    bool ok = bs_program_file_read(path, &format, &data, &len);
    CHECK(ok || data == NULL);
    free(data);
    return ok;
}

static void test_a_written_program_reads_back(void)
{
    char *path = path_in("a.bin");
    unsigned char bin[300];
    for (size_t i = 0; i < sizeof bin; i++)
        bin[i] = (unsigned char)(i * 7);
    CHECK(bs_program_file_write(path, 0x8e7e, bin, sizeof bin));
    uint32_t format = 0, len = 0;
    void *data = NULL;
    CHECK(bs_program_file_read(path, &format, &data, &len));
    CHECK_INT((int)format, 0x8e7e);
    CHECK_INT((int)len, (int)sizeof bin);
    CHECK(data && memcmp(data, bin, sizeof bin) == 0);
    free(data);
    /* written again over it: the new one */
    bin[0] = 99;
    CHECK(bs_program_file_write(path, 1, bin, 10));
    CHECK(bs_program_file_read(path, &format, &data, &len));
    CHECK_INT((int)len, 10);
    CHECK(data && ((unsigned char *)data)[0] == 99);
    free(data);
    free(path);
}

static void test_no_file(void)
{
    char *path = path_in("missing.bin");
    CHECK(!reads(path));
    free(path);
}

static void test_not_one_of_ours(void)
{
    char *path = path_in("magic.bin");
    write_raw(path, 0x12345678u, 1, 16, 16);
    CHECK(!reads(path));
    free(path);
}

static void test_empty_is_refused_both_ways(void)
{
    char *path = path_in("empty.bin");
    write_raw(path, 0x42505331u, 1, 0, 0);
    CHECK(!reads(path));
    char *other = path_in("empty-write.bin");
    CHECK(!bs_program_file_write(other, 1, "x", 0));
    CHECK(!reads(other)); /* nothing was written */
    free(other);
    free(path);
}

static void test_a_header_claiming_9_mb(void)
{
    char *path = path_in("huge.bin");
    write_raw(path, 0x42505331u, 1, 9u << 20, 64);
    CHECK(!reads(path));
    CHECK(!bs_program_file_write(path, 1, "x", BS_PROGRAM_FILE_MAX + 1));
    free(path);
}

static void test_a_body_cut_short(void)
{
    char *path = path_in("short.bin");
    write_raw(path, 0x42505331u, 1, 100, 99);
    CHECK(!reads(path));
    char *half = path_in("half-header.bin");
    FILE *f = bs_osfile_create_new(half, 0644);
    CHECK(f != NULL);
    if (f) {
        fwrite("BPS1abc", 1, 7, f);
        fclose(f);
    }
    CHECK(!reads(half));
    free(half);
    free(path);
}

int main(void)
{
    dir = osfile_test_temp_dir();
    if (!dir) {
        fprintf(stderr, "no temp folder\n");
        return 1;
    }
    RUN(test_a_written_program_reads_back);
    RUN(test_no_file);
    RUN(test_not_one_of_ours);
    RUN(test_empty_is_refused_both_ways);
    RUN(test_a_header_claiming_9_mb);
    RUN(test_a_body_cut_short);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
