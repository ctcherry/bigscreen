/* The art store (ticket 37b): the seam's keys and names, the files backend
 * (today's behaviour, byte for byte), encoding to memory, and both one-file
 * backends (SQLite and the pack): dual writes, a miss read from the file
 * and imported, the bulk import, concurrent readers and writers, and a
 * corrupt store falling back to the files. The pack's own: the tail past
 * an older idx (or no idx), a torn tail, a bad CRC, and compaction. */
#include <errno.h>
#include <png.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <sqlite3.h>

#include "../test.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "osfile_test_os.h"
#include "platform/art_codec.h"
#include "platform/art_io.h"
#include "platform/art_store.h"
#include "platform/art_store_backend.h"

/* ---- Helpers -------------------------------------------------------------------- */

typedef struct dirs {
    char *root; /* the store's folder (the cache) */
    char *art;  /* root/art */
} dirs;

static dirs make_dirs(void)
{
    dirs d;
    d.root = osfile_test_temp_dir();
    d.art = bs_xasprintf("%s/art", d.root);
    return d;
}

static void drop_dirs(dirs *d)
{
    osfile_test_remove_dir(d->root);
    free(d->root);
    free(d->art);
}

static char *file_in(const char *dir, const char *name) { return bs_xasprintf("%s/%s", dir, name); }

static bool exists(const char *path)
{
    long long size = 0;
    return bs_osfile_size(path, &size) == 0;
}

/* A whole file's bytes (malloc'd), or NULL. */
static unsigned char *slurp(const char *path, size_t *len)
{
    FILE *f = bs_osfile_open_read(path);
    *len = 0;
    if (!f)
        return NULL;
    unsigned char *buf = NULL;
    size_t cap = 0;
    for (;;) {
        if (*len == cap)
            buf = bs_xrealloc(buf, cap = cap ? cap * 2 : 4096);
        size_t n = fread(buf + *len, 1, cap - *len, f);
        *len += n;
        if (!n)
            break;
    }
    fclose(f);
    return buf;
}

/* An image whose pixels depend on `seed`. */
static bs_image pattern(int w, int h, int channels, int seed)
{
    bs_image img = bs_image_new(w, h, channels);
    for (size_t i = 0; i < (size_t)w * h * channels; i++)
        img.px[i] = (uint8_t)((i * 7 + (size_t)seed * 31) & 0xff);
    return img;
}

/* A variant's bytes as the pipeline would make them. */
static unsigned char *encoded(bs_art_variant v, int seed, size_t *len)
{
    unsigned char *data = NULL;
    char *error = NULL;
    bs_image img = pattern(48, 32, v == BS_ART_LOGO ? 4 : 3, seed);
    bool ok = v == BS_ART_LOGO ? bs_image_encode_png(&img, &data, len, &error)
                               : bs_image_encode_jpeg(&img, 88, &data, len, &error);
    CHECK(ok);
    free(error);
    bs_image_free(&img);
    return data;
}

static bs_art_store *open_store(const dirs *d, bs_art_store_kind kind, bool thread)
{
    return bs_art_store_open(&(bs_art_store_options){
        .art_dir = d->art, .store_dir = d->root, .kind = kind, .no_import_thread = !thread});
}

static bool put(bs_art_store *s, const char *key, bs_art_variant v, int seed)
{
    size_t len = 0;
    unsigned char *data = encoded(v, seed, &len);
    char *error = NULL;
    bool ok = bs_art_store_put(s, key, v, data, len, 48, 32, &error);
    free(error);
    free(data);
    return ok;
}

/* The bytes in the store for key equal those `seed` makes. */
static bool holds(bs_art_store *s, bs_art_store_reader *r, const char *key, bs_art_variant v, int seed)
{
    size_t want_len = 0, len = 0;
    unsigned char *want = encoded(v, seed, &want_len), *got = NULL;
    int err = bs_art_store_get(s, r, key, v, &got, &len, NULL);
    bool same = err == 0 && len == want_len && memcmp(got, want, len) == 0;
    free(want);
    free(got);
    return same;
}

static size_t hits(bs_art_store *s)
{
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    return st.hits;
}

/* ---- Keys and names --------------------------------------------------------------- */

static void test_keys_are_the_file_names_stems(void)
{
    char key[BS_ART_KEY_MAX];
    bs_art_key("radarr:12:poster:3", key);
    CHECK_STR(key, "radarr_12_poster_3-5bcf2817420a461a");
    char *path = bs_art_key_path("/c/art", key, BS_ART_LANDSCAPE);
    CHECK_STR(path, "/c/art/radarr_12_poster_3-5bcf2817420a461a.card2.jpg");
    free(path);
    path = bs_art_key_path("/c/art", key, BS_ART_LOGO);
    CHECK_STR(path, "/c/art/radarr_12_poster_3-5bcf2817420a461a.logo.png");
    free(path);

    bs_art_variant v = BS_ART_CARD;
    char back[BS_ART_KEY_MAX];
    CHECK(bs_art_parse_name("radarr_12_poster_3-5bcf2817420a461a.backdrop.jpg", back, &v));
    CHECK_STR(back, key);
    CHECK_INT(v, BS_ART_BACKDROP);
    CHECK(bs_art_parse_name("x-00.card2.jpg", back, &v) && v == BS_ART_LANDSCAPE);
    CHECK(!bs_art_parse_name("x-00.card.jpg.tmp-12-3", back, &v)); /* a write in progress */
    CHECK(!bs_art_parse_name("art.v1.db", back, &v));
    CHECK(!bs_art_parse_name(".card.jpg", back, &v));
    CHECK(!bs_art_parse_name("noext", back, &v));
}

static void test_the_flag_names_the_backend(void)
{
    bs_art_store_kind k = BS_ART_STORE_SQLITE;
    CHECK(bs_art_store_parse(NULL, &k) && k == BS_ART_STORE_FILES);
    CHECK(bs_art_store_parse("", &k) && k == BS_ART_STORE_FILES);
    CHECK(bs_art_store_parse("sqlite", &k) && k == BS_ART_STORE_SQLITE);
    CHECK(bs_art_store_parse("pack", &k) && k == BS_ART_STORE_PACK);
    CHECK(!bs_art_store_parse("SQLite", &k) && k == BS_ART_STORE_FILES);
}

/* ---- Encoding: the same bytes as writing straight to a file did ------------------ */

static void jpeg_quiet(j_common_ptr c, int level) { (void)c, (void)level; }

/* What writing a JPEG variant did before the seam: libjpeg straight into the file. */
static void reference_jpeg(const char *path, const bs_image *img, int quality)
{
    FILE *f = fopen(path, "wb");
    struct jpeg_compress_struct c;
    struct jpeg_error_mgr e;
    c.err = jpeg_std_error(&e);
    e.emit_message = jpeg_quiet;
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, f);
    c.image_width = (JDIMENSION)img->w;
    c.image_height = (JDIMENSION)img->h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    jpeg_start_compress(&c, TRUE);
    uint8_t *rgb = bs_xmalloc((size_t)img->w * 3);
    while (c.next_scanline < c.image_height) {
        const uint8_t *src = img->px + (size_t)c.next_scanline * img->w * img->channels;
        for (int x = 0; x < img->w; x++)
            memcpy(rgb + (size_t)x * 3, src + (size_t)x * img->channels, 3);
        JSAMPROW row = rgb;
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    free(rgb);
    fclose(f);
}

static void reference_png(const char *path, const bs_image *img)
{
    FILE *f = fopen(path, "wb");
    png_image png = {.version = PNG_IMAGE_VERSION,
                     .width = (png_uint_32)img->w,
                     .height = (png_uint_32)img->h,
                     .format = img->channels == 4 ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB};
    png_image_write_to_stdio(&png, f, 0, img->px, 0, NULL);
    png_image_free(&png);
    fclose(f);
}

static void test_encoding_to_memory_gives_the_bytes_the_file_had(void)
{
    dirs d = make_dirs();
    char *ref = file_in(d.root, "ref"), *mine = file_in(d.root, "mine");
    for (int c = 3; c <= 4; c++) {
        bs_image img = pattern(97, 61, c, c);
        size_t ref_len = 0, len = 0, file_len = 0;
        unsigned char *data = NULL, *ref_bytes, *file_bytes;
        char *error = NULL;

        reference_jpeg(ref, &img, 88);
        ref_bytes = slurp(ref, &ref_len);
        CHECK(bs_image_encode_jpeg(&img, 88, &data, &len, &error));
        CHECK(ref_bytes && len == ref_len && memcmp(data, ref_bytes, len) == 0);
        CHECK(bs_image_write_bytes(mine, data, len, &error));
        file_bytes = slurp(mine, &file_len);
        CHECK(file_bytes && file_len == ref_len && memcmp(file_bytes, ref_bytes, ref_len) == 0);
        int w = 0, h = 0;
        CHECK(bs_image_peek_size(data, len, &w, &h) && w == 97 && h == 61);
        free(data), free(ref_bytes), free(file_bytes);

        reference_png(ref, &img);
        ref_bytes = slurp(ref, &ref_len);
        CHECK(bs_image_encode_png(&img, &data, &len, &error));
        CHECK(ref_bytes && len == ref_len && memcmp(data, ref_bytes, len) == 0);
        CHECK(bs_image_write_bytes(mine, data, len, &error));
        file_bytes = slurp(mine, &file_len);
        CHECK(file_bytes && file_len == ref_len && memcmp(file_bytes, ref_bytes, ref_len) == 0);
        CHECK(bs_image_peek_size(data, len, &w, &h) && w == 97 && h == 61);
        CHECK(!bs_image_peek_size(data, 10, &w, &h));
        free(data), free(ref_bytes), free(file_bytes);
        free(error);
        bs_image_free(&img);
    }
    free(ref);
    free(mine);
    drop_dirs(&d);
}

/* ---- The files backend: today's behaviour -------------------------------------- */

static void fit_half(void *ctx, int w, int h, int *min_w, int *min_h)
{
    int *seen = ctx;
    seen[0] = w, seen[1] = h;
    *min_w = w / 2;
    *min_h = h / 2;
}

static void test_the_files_store_reads_what_the_loader_read(void)
{
    dirs d = make_dirs();
    bs_art_store *s = open_store(&d, BS_ART_STORE_FILES, true);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    char key[BS_ART_KEY_MAX];
    bs_art_key("sonarr:1:poster:1", key);
    bs_image img = pattern(160, 96, 3, 5);
    unsigned char *jpeg = NULL;
    size_t jpeg_len = 0;
    char *error = NULL;
    CHECK(bs_image_encode_jpeg(&img, 88, &jpeg, &jpeg_len, &error));
    CHECK(bs_art_store_put(s, key, BS_ART_CARD, jpeg, jpeg_len, img.w, img.h, &error));
    char *path = bs_art_key_path(d.art, key, BS_ART_CARD);
    size_t file_len = 0;
    unsigned char *file = slurp(path, &file_len);
    CHECK(file && file_len == jpeg_len && memcmp(file, jpeg, jpeg_len) == 0);

    /* The store's bytes, decoded, are the pixels the file's give. */
    int seen_a[2] = {0}, seen_b[2] = {0};
    uint64_t ns_a[BS_ART_IO_STAGES] = {0}, ns_b[BS_ART_IO_STAGES] = {0};
    bs_image_want want_a = {.fit = fit_half, .ctx = seen_a, .rgba = true, .ns = ns_a};
    bs_image_want want_b = {.fit = fit_half, .ctx = seen_b, .rgba = true, .ns = ns_b};
    bs_image a = {0}, b = {0};
    CHECK(bs_image_decode_as(file, file_len, &want_a, &a, &error));
    unsigned char *bytes = NULL;
    size_t len = 0;
    CHECK_INT(bs_art_store_get(s, NULL, key, BS_ART_CARD, &bytes, &len, ns_b), 0);
    CHECK(bs_image_decode_as(bytes, len, &want_b, &b, &error));
    CHECK(a.w == b.w && a.h == b.h && a.channels == b.channels && a.channels == 4);
    CHECK(a.w == 80 && seen_b[0] == 160 && seen_b[1] == 96);
    CHECK(a.px && b.px && memcmp(a.px, b.px, (size_t)a.w * a.h * a.channels) == 0);
    for (int st = BS_ART_IO_OPEN; st <= BS_ART_IO_DECODE; st++) /* each stage timed, as before */
        CHECK(ns_b[st] > 0 || st == BS_ART_IO_CLOSE);
    free(bytes);

    bool have[2] = {false, true};
    const bs_art_variant vs[2] = {BS_ART_CARD, BS_ART_BACKDROP};
    bs_art_store_have(s, key, vs, 2, have);
    CHECK(have[0] && !have[1]);
    CHECK_INT(bs_art_store_get(s, NULL, key, BS_ART_BACKDROP, &bytes, &len, NULL), ENOENT);
    CHECK(bytes == NULL);
    CHECK_INT(bs_art_store_remove(s, key, BS_ART_CARD), 0);
    CHECK(!exists(path));
    CHECK_INT(bs_art_store_remove(s, key, BS_ART_CARD), ENOENT);
    /* No store file is made. */
    char *db = file_in(d.root, "art.v1.db");
    CHECK(!exists(db));
    free(db);
    bs_image_free(&a), bs_image_free(&b), bs_image_free(&img);
    free(file), free(jpeg), free(path), free(error);
    bs_art_store_close(s);
    drop_dirs(&d);
}

/* ---- Both one-file stores ---------------------------------------------------------- */

/* The one-file store the shared tests run against (BOTH runs each twice). */
static bs_art_store_kind K = BS_ART_STORE_SQLITE;

static const char *store_name(void) { return K == BS_ART_STORE_SQLITE ? "art.v1.db" : "art.v1.pack"; }

/* A clock that moves one tick (100 ns, Windows' step) each time it is read,
 * and only then: a stage timed between two reads is at least a tick,
 * however fast it ran (ticket 32). */
static uint64_t ticks;
static uint64_t tick_clock(void) { return ticks += 100; }

static void test_writes_both_and_reads_the_store(void)
{
    dirs d = make_dirs();
    bs_art_store *s = open_store(&d, K, true);
    CHECK_INT(bs_art_store_kind_of(s), K);
    char *db = file_in(d.root, store_name());
    CHECK(exists(db));
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(st.open_ms >= 0 && st.index_ms >= 0);

    CHECK(put(s, "k-1", BS_ART_CARD, 1));
    CHECK(put(s, "k-1", BS_ART_LOGO, 2));
    char *path = bs_art_key_path(d.art, "k-1", BS_ART_CARD);
    CHECK(exists(path)); /* the files stay the source of truth */
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    CHECK(holds(s, r, "k-1", BS_ART_CARD, 1));
    CHECK(holds(s, r, "k-1", BS_ART_LOGO, 2));
    CHECK(holds(s, NULL, "k-1", BS_ART_LOGO, 2)); /* the writer's connection */
    CHECK_INT(hits(s), 3);

    /* Timed as the lookup (open) and the blob or range read (read). The
     * pack's lookup is shorter than a Windows clock tick, so the real clock
     * there often times it as 0 (still recorded): with a clock that ticks
     * per read, each stage shows whether it was timed. */
    uint64_t ns[BS_ART_IO_STAGES] = {0};
    unsigned char *bytes = NULL;
    size_t len = 0;
    bs_art_store_wait_import(s); /* no other thread reads the clock */
    bs_art_io_clock = tick_clock;
    CHECK_INT(bs_art_store_get(s, r, "k-1", BS_ART_CARD, &bytes, &len, ns), 0);
    bs_art_io_clock = NULL;
    CHECK(ns[BS_ART_IO_OPEN] > 0 && ns[BS_ART_IO_READ] > 0);
    free(bytes);

    bool have[3];
    const bs_art_variant vs[3] = {BS_ART_CARD, BS_ART_LOGO, BS_ART_BACKDROP};
    bs_art_store_have(s, "k-1", vs, 3, have);
    CHECK(have[0] && have[1] && !have[2]);
    /* From the store's index alone: with the file gone it is still there. */
    char *logo = bs_art_key_path(d.art, "k-1", BS_ART_LOGO);
    size_t logo_len = 0;
    unsigned char *logo_bytes = slurp(logo, &logo_len);
    bs_osfile_remove(logo);
    bs_art_store_have(s, "k-1", vs + 1, 1, have);
    CHECK(have[0]);
    bs_osfile_remove(logo);
    CHECK(bs_image_write_bytes(logo, logo_bytes, logo_len, &(char *){NULL}));
    free(logo_bytes);
    free(logo);

    /* Remove goes to both. */
    CHECK_INT(bs_art_store_remove(s, "k-1", BS_ART_CARD), 0);
    CHECK(!exists(path));
    CHECK_INT(bs_art_store_get(s, r, "k-1", BS_ART_CARD, &bytes, &len, NULL), ENOENT);
    bs_art_store_reader_close(r);
    bs_art_store_wait_import(s); /* closing mid-import leaves no done marker */
    bs_art_store_close(s);

    /* Reopened: the import is done (an empty art folder), and the row is there. */
    s = open_store(&d, K, false);
    bs_art_store_read_stats(s, &st);
    CHECK(st.import_done && st.import_ms < 0);
    CHECK(holds(s, NULL, "k-1", BS_ART_LOGO, 2));
    CHECK_INT(hits(s), 1);
    bs_art_store_close(s);
    free(path);
    free(db);
    drop_dirs(&d);
}

/* Art written by an older build (or with the flag off): read from the file,
 * then imported, then read from the store. A forget before the import keeps
 * it from coming back. */
static void test_a_miss_reads_the_file_and_imports_it(void)
{
    dirs d = make_dirs();
    bs_art_store *files = open_store(&d, BS_ART_STORE_FILES, false);
    CHECK(put(files, "old-1", BS_ART_CARD, 7));
    CHECK(put(files, "old-2", BS_ART_CARD, 8));
    bs_art_store_close(files);

    /* No thread: the bulk import is pending, run nothing yet. */
    bs_art_store *s = open_store(&d, K, false);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(!st.import_done);
    CHECK(holds(s, NULL, "old-1", BS_ART_CARD, 7));
    CHECK(holds(s, NULL, "old-2", BS_ART_CARD, 8));
    bs_art_store_read_stats(s, &st);
    CHECK(st.hits == 0 && st.misses == 2);
    CHECK_INT(bs_art_store_remove(s, "old-2", BS_ART_CARD), 0); /* forgotten while its import waits */
    bs_art_store_import_now(s);
    bs_art_store_read_stats(s, &st);
    CHECK_INT(st.imported, 1);
    CHECK(st.import_done && st.import_ms >= 0);
    CHECK(holds(s, NULL, "old-1", BS_ART_CARD, 7));
    CHECK_INT(hits(s), 1);
    unsigned char *bytes = NULL;
    size_t len = 0;
    CHECK_INT(bs_art_store_get(s, NULL, "old-2", BS_ART_CARD, &bytes, &len, NULL), ENOENT);
    bs_art_store_close(s);
    drop_dirs(&d);
}

static void test_the_first_launch_imports_the_art_folder(void)
{
    dirs d = make_dirs();
    bs_art_store *files = open_store(&d, BS_ART_STORE_FILES, false);
    char key[BS_ART_KEY_MAX];
    for (int i = 0; i < 70; i++) { /* more than one batch */
        snprintf(key, sizeof key, "t-%d", i);
        CHECK(put(files, key, (bs_art_variant)(i % BS_ART_VARIANT_COUNT), i));
    }
    bs_art_store_close(files);
    /* Not art: left alone. */
    char *stray = file_in(d.art, "t-1.card.jpg.tmp-1-1");
    FILE *f = fopen(stray, "wb");
    fputs("half", f);
    fclose(f);

    bs_art_store *s = open_store(&d, K, true);
    bs_art_store_wait_import(s);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK_INT(st.imported, 70);
    CHECK(st.import_done && st.import_ms >= 0);
    /* With the files gone, the store still has them all. */
    for (int i = 0; i < 70; i++) {
        snprintf(key, sizeof key, "t-%d", i);
        char *path = bs_art_key_path(d.art, key, (bs_art_variant)(i % BS_ART_VARIANT_COUNT));
        bs_osfile_remove(path);
        free(path);
    }
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    bool all = true;
    for (int i = 0; i < 70; i++) {
        snprintf(key, sizeof key, "t-%d", i);
        all = all && holds(s, r, key, (bs_art_variant)(i % BS_ART_VARIANT_COUNT), i);
    }
    CHECK(all);
    CHECK_INT(hits(s), 70);
    bs_art_store_reader_close(r);
    bs_art_store_close(s);

    s = open_store(&d, K, true); /* once only */
    bs_art_store_wait_import(s);
    bs_art_store_read_stats(s, &st);
    CHECK(st.import_done && st.imported == 0 && st.import_ms < 0);
    bs_art_store_close(s);
    free(stray);
    drop_dirs(&d);
}

/* Two loaders read while two workers write and delete, all four started
 * at once from a barrier over a store seeded with every key. Every read is
 * the right bytes or nothing, a read of a key no worker touches always
 * finds it, reads succeed while the workers are still writing (the workers
 * go on until each loader has seen CONC_MIN_OVERLAP of them, or give up
 * after CONC_ROUNDS * 20), and at the end the store and the files agree. */
#define CONC_KEYS 48   /* c-0 .. c-47: the workers write and delete these */
#define CONC_STABLE 16 /* c-48 .. c-63: seeded, then only read */
#define CONC_ROUNDS 300
#define CONC_MIN_OVERLAP 50

typedef struct conc_shared {
    bs_art_store *s;
    unsigned char *want[CONC_KEYS + CONC_STABLE];
    size_t want_len[CONC_KEYS + CONC_STABLE];
    atomic_int arrived;         /* the start barrier */
    atomic_int writers_running; /* workers not yet done */
    atomic_int readers_short;   /* loaders still under CONC_MIN_OVERLAP */
} conc_shared;

typedef struct conc {
    conc_shared *sh;
    int id;
    int bad;
    int overlapped; /* reads that found the bytes while a worker ran */
    int stable_missed;
} conc;

static void conc_start(conc_shared *sh)
{
    atomic_fetch_add(&sh->arrived, 1);
    while (atomic_load(&sh->arrived) < 4)
        sched_yield();
}

static void *conc_reader(void *arg)
{
    conc *c = arg;
    conc_shared *sh = c->sh;
    bs_art_store_reader *r = bs_art_store_reader_open(sh->s);
    conc_start(sh);
    bool counted = false;
    for (int i = 0; i < CONC_ROUNDS * 2 || atomic_load(&sh->writers_running) > 0; i++) {
        int k = (i * 13 + c->id * 7) % (CONC_KEYS + CONC_STABLE);
        char key[32];
        snprintf(key, sizeof key, "c-%d", k);
        bool writing = atomic_load(&sh->writers_running) > 0;
        unsigned char *bytes = NULL;
        size_t len = 0;
        int err = bs_art_store_get(sh->s, r, key, BS_ART_CARD, &bytes, &len, NULL);
        if (err == 0) {
            bool right = len == sh->want_len[k] && memcmp(bytes, sh->want[k], len) == 0;
            c->bad += !right;
            if (right && writing && ++c->overlapped == CONC_MIN_OVERLAP && !counted) {
                counted = true;
                atomic_fetch_sub(&sh->readers_short, 1);
            }
        } else if (err != ENOENT) {
            c->bad++;
        }
        if (err != 0 && k >= CONC_KEYS)
            c->stable_missed++;
        free(bytes);
    }
    if (!counted)
        atomic_fetch_sub(&sh->readers_short, 1); /* never: the check fails, but don't hold the workers */
    bs_art_store_reader_close(r);
    return NULL;
}

static void *conc_writer(void *arg)
{
    conc *c = arg;
    conc_shared *sh = c->sh;
    conc_start(sh);
    for (int i = 0; i < CONC_ROUNDS || (atomic_load(&sh->readers_short) > 0 && i < CONC_ROUNDS * 20); i++) {
        int k = (i * 5) % (CONC_KEYS / 2) * 2 + c->id; /* each worker its own handles, as the pipeline's */
        char key[32];
        snprintf(key, sizeof key, "c-%d", k);
        if (i % 7 == 6)
            bs_art_store_remove(sh->s, key, BS_ART_CARD);
        else
            c->bad += !put(sh->s, key, BS_ART_CARD, k);
        bool have = false;
        const bs_art_variant v = BS_ART_CARD;
        bs_art_store_have(sh->s, key, &v, 1, &have);
        if (i % 40 == 39)
            bs_art_store_idle(sh->s); /* the pack compacts (its threshold is lowered for the tests) */
    }
    atomic_fetch_sub(&sh->writers_running, 1);
    return NULL;
}

static void test_readers_and_writers_run_at_once(void)
{
    dirs d = make_dirs();
    bs_art_store *s = open_store(&d, K, true);
    conc_shared sh = {.s = s};
    atomic_init(&sh.arrived, 0);
    atomic_init(&sh.writers_running, 2);
    atomic_init(&sh.readers_short, 2);
    for (int k = 0; k < CONC_KEYS + CONC_STABLE; k++) {
        char key[32];
        snprintf(key, sizeof key, "c-%d", k);
        CHECK(put(s, key, BS_ART_CARD, k));
        sh.want[k] = encoded(BS_ART_CARD, k, &sh.want_len[k]);
    }
    conc c[4] = {{&sh, 0, 0, 0, 0}, {&sh, 1, 0, 0, 0}, {&sh, 0, 0, 0, 0}, {&sh, 1, 0, 0, 0}};
    pthread_t t[4];
    for (int i = 0; i < 4; i++)
        CHECK(pthread_create(&t[i], NULL, i < 2 ? conc_reader : conc_writer, &c[i]) == 0);
    for (int i = 0; i < 4; i++)
        pthread_join(t[i], NULL);
    for (int i = 0; i < 4; i++)
        CHECK_INT(c[i].bad, 0);
    for (int i = 0; i < 2; i++) {
        CHECK_INT(c[i].stable_missed, 0);
        CHECK(c[i].overlapped >= CONC_MIN_OVERLAP);
    }
    bs_art_store_wait_import(s);
    /* The store and the files agree at the end. */
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    int disagree = 0;
    for (int k = 0; k < CONC_KEYS + CONC_STABLE; k++) {
        char key[32];
        snprintf(key, sizeof key, "c-%d", k);
        char *path = bs_art_key_path(d.art, key, BS_ART_CARD);
        bool file = exists(path);
        free(path);
        bool there = holds(s, r, key, BS_ART_CARD, k);
        disagree += file != there;
        free(sh.want[k]);
    }
    CHECK_INT(disagree, 0);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(!st.fell_back && st.kind == K);
    bs_art_store_reader_close(r);
    bs_art_store_close(s);
    drop_dirs(&d);
}

/* ---- Corruption ------------------------------------------------------------------- */

static void write_junk(const char *path, long offset, size_t n)
{
    FILE *f = fopen(path, offset ? "r+b" : "wb");
    CHECK(f != NULL);
    if (!f)
        return;
    fseek(f, offset, SEEK_SET);
    for (size_t i = 0; i < n; i++)
        fputc((int)((i * 131 + 17) & 0xff), f);
    fclose(f);
}

static void test_a_file_that_isnt_a_store_falls_back_to_the_files(void)
{
    dirs d = make_dirs();
    bs_art_store *files = open_store(&d, BS_ART_STORE_FILES, false);
    CHECK(put(files, "f-1", BS_ART_CARD, 3));
    bs_art_store_close(files);
    char *db = file_in(d.root, store_name()), *bad = bs_xasprintf("%s.bad", db);
    write_junk(db, 0, 8192);

    bs_art_store *s = open_store(&d, K, true);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(st.fell_back && st.asked == K);
    CHECK(exists(bad) && !exists(db));
    CHECK(holds(s, NULL, "f-1", BS_ART_CARD, 3));
    CHECK(put(s, "f-2", BS_ART_CARD, 4));
    bs_art_store_close(s);

    /* The next launch starts a new store and imports again. */
    s = open_store(&d, K, true);
    bs_art_store_wait_import(s);
    bs_art_store_read_stats(s, &st);
    CHECK(!st.fell_back && st.kind == K && st.imported == 2);
    bs_art_store_close(s);
    free(db);
    free(bad);
    drop_dirs(&d);
}

/* The art table's root page, from a database nothing has open. */
static long long art_root_page(const char *db_path)
{
    sqlite3 *db = NULL;
    long long page = -1;
    if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "SELECT rootpage FROM sqlite_schema WHERE name = 'art'", -1, &st, NULL) ==
                SQLITE_OK &&
            sqlite3_step(st) == SQLITE_ROW)
            page = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return page;
}

static void test_corruption_found_while_running_falls_back_for_the_run(void)
{
    dirs d = make_dirs();
    bs_art_store *s = open_store(&d, BS_ART_STORE_SQLITE, false);
    CHECK(put(s, "m-1", BS_ART_CARD, 1));
    CHECK(put(s, "m-2", BS_ART_BACKDROP, 2));
    bs_art_store_import_now(s); /* the (empty) bulk import, so the marker is set */
    bs_art_store_close(s);      /* the last connection checkpoints the WAL */
    char *db = file_in(d.root, "art.v1.db"), *bad = file_in(d.root, "art.v1.db.bad");
    long long root = art_root_page(db);
    CHECK(root > 1);
    write_junk(db, (long)((root - 1) * 65536), 65536);

    s = open_store(&d, BS_ART_STORE_SQLITE, false);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_SQLITE); /* the open didn't read that page */
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    CHECK(holds(s, r, "m-1", BS_ART_CARD, 1)); /* found corrupt, then read from the file */
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    CHECK(exists(bad) && !exists(db));
    CHECK(holds(s, r, "m-2", BS_ART_BACKDROP, 2));
    CHECK(put(s, "m-3", BS_ART_LOGO, 3));
    CHECK(holds(s, NULL, "m-3", BS_ART_LOGO, 3));
    CHECK_INT(bs_art_store_remove(s, "m-3", BS_ART_LOGO), 0);
    bool have = false;
    const bs_art_variant v = BS_ART_CARD;
    bs_art_store_have(s, "m-1", &v, 1, &have);
    CHECK(have);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(st.fell_back && st.hits == 0);
    bs_art_store_reader_close(r); /* after the quarantine closed its connection */
    bs_art_store_close(s);
    free(db);
    free(bad);
    drop_dirs(&d);
}

/* ---- The pack ---------------------------------------------------------------------- */

static long long size_of(const char *path)
{
    long long n = -1;
    bs_osfile_size(path, &n);
    return n;
}

/* Deletes every art file, so only the store can answer. */
static void drop_art_files(const dirs *d)
{
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    if (bs_osfile_list_files(d->art, &list, &n) != 0)
        return;
    for (size_t i = 0; i < n; i++) {
        char *p = file_in(d->art, list[i].name);
        bs_osfile_remove(p);
        free(p);
    }
    bs_osfile_list_free(list, n);
}

static bs_art_store *open_pack(const dirs *d)
{
    bs_art_store *s = open_store(d, BS_ART_STORE_PACK, false);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_PACK);
    bs_art_store_import_now(s); /* the marker */
    return s;
}

static void put_cards(bs_art_store *s, const char *prefix, int from, int to)
{
    char key[32];
    for (int i = from; i < to; i++) {
        snprintf(key, sizeof key, "%s-%d", prefix, i);
        CHECK(put(s, key, BS_ART_CARD, i));
    }
}

/* How many of prefix-from..to the store holds (with `seed` i), and how
 * many it lacks (ENOENT); anything else counts in neither. */
static void count_cards(bs_art_store *s, const char *prefix, int from, int to, int *held, int *gone)
{
    *held = *gone = 0;
    char key[32];
    for (int i = from; i < to; i++) {
        snprintf(key, sizeof key, "%s-%d", prefix, i);
        unsigned char *bytes = NULL;
        size_t len = 0;
        int err = bs_art_store_get(s, NULL, key, BS_ART_CARD, &bytes, &len, NULL);
        free(bytes);
        if (err == ENOENT)
            (*gone)++;
        else if (!err && holds(s, NULL, key, BS_ART_CARD, i))
            (*held)++;
    }
}

static void restore(const char *path, const unsigned char *bytes, size_t len)
{
    bs_osfile_remove(path);
    CHECK(bs_image_write_bytes(path, bytes, len, &(char *){NULL}));
}

static void cut(const char *path, long long size)
{
    bs_osfile_fd *f = NULL;
    CHECK_INT(bs_osfile_fd_open(path, true, 0666, &f), 0);
    if (f)
        CHECK_INT(bs_osfile_fd_truncate(f, size), 0);
    bs_osfile_fd_close(f);
}

/* An idx that covers only the pack's start: the tail (new images, a
 * forget's tombstone, a 5 MB image bigger than the scan's buffer) is read
 * at open. Then no idx at all: the whole pack is read. */
static void test_pack_reads_the_tail_past_an_older_index(void)
{
    dirs d = make_dirs();
    char *idx = file_in(d.root, "art.v1.idx");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "a", 0, 4);
    bs_art_store_close(s);
    size_t old_len = 0;
    unsigned char *old = slurp(idx, &old_len);
    CHECK(old != NULL);

    s = open_pack(&d);
    put_cards(s, "a", 4, 6);
    CHECK_INT(bs_art_store_remove(s, "a-0", BS_ART_CARD), 0);
    size_t big_len = 5u << 20;
    unsigned char *big = bs_xmalloc(big_len);
    for (size_t i = 0; i < big_len; i++)
        big[i] = (unsigned char)(i * 2654435761u >> 13);
    CHECK(bs_art_store_put(s, "big", BS_ART_BACKDROP, big, big_len, 1, 1, &(char *){NULL}));
    bs_art_store_close(s);
    restore(idx, old, old_len);
    drop_art_files(&d);

    for (int round = 0; round < 2; round++) {
        s = open_store(&d, BS_ART_STORE_PACK, false);
        bs_art_store_stats st;
        bs_art_store_read_stats(s, &st);
        CHECK(st.import_done && st.index_ms >= 0);
        int held, gone;
        count_cards(s, "a", 0, 6, &held, &gone);
        CHECK(held == 5 && gone == 1);
        unsigned char *got = NULL;
        size_t got_len = 0;
        CHECK_INT(bs_art_store_get(s, NULL, "big", BS_ART_BACKDROP, &got, &got_len, NULL), 0);
        CHECK(got_len == big_len && got && memcmp(got, big, big_len) == 0);
        free(got);
        bs_art_store_read_stats(s, &st);
        CHECK(st.misses == 0 || st.misses == 1); /* a-0's miss only */
        bs_art_store_close(s);
        bs_osfile_remove(idx); /* round 2: no idx */
    }
    free(big);
    free(old);
    free(idx);
    drop_dirs(&d);
}

/* A record torn at the pack's end (a crash between append and flush): cut
 * away at open, the records before it served, and the pack goes on. */
static void test_pack_cuts_a_torn_tail(void)
{
    dirs d = make_dirs();
    char *idx = file_in(d.root, "art.v1.idx"), *pack = file_in(d.root, "art.v1.pack");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "t", 0, 2);
    bs_art_store_close(s);
    size_t old_len = 0;
    unsigned char *old = slurp(idx, &old_len);
    long long good = size_of(pack);

    s = open_pack(&d);
    put_cards(s, "t", 2, 3);
    bs_art_store_close(s);
    restore(idx, old, old_len);
    cut(pack, size_of(pack) - 7);
    drop_art_files(&d);

    s = open_store(&d, BS_ART_STORE_PACK, false);
    CHECK_INT(size_of(pack), good);
    int held, gone;
    count_cards(s, "t", 0, 3, &held, &gone);
    CHECK(held == 2 && gone == 1);
    put_cards(s, "t", 3, 4);
    bs_art_store_close(s);

    /* Torn under an idx that covered it: the idx no longer fits, so the
     * whole pack is read. */
    cut(pack, size_of(pack) - 3);
    drop_art_files(&d);
    s = open_store(&d, BS_ART_STORE_PACK, false);
    CHECK_INT(size_of(pack), good);
    count_cards(s, "t", 0, 4, &held, &gone);
    CHECK(held == 2 && gone == 2);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(!st.fell_back && st.kind == BS_ART_STORE_PACK);
    bs_art_store_close(s);
    free(old);
    free(idx);
    free(pack);
    drop_dirs(&d);
}

/* A record whose bytes don't match its CRC ends the scan: it and what
 * follows are cut away. */
static void test_pack_cuts_a_record_with_a_bad_crc(void)
{
    dirs d = make_dirs();
    char *idx = file_in(d.root, "art.v1.idx"), *pack = file_in(d.root, "art.v1.pack");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "b", 0, 2);
    bs_art_store_close(s);
    long long good = size_of(pack);
    bs_osfile_remove(idx);

    s = open_pack(&d);
    put_cards(s, "b", 2, 4);
    bs_art_store_close(s);
    bs_osfile_remove(idx);
    write_junk(pack, (long)good + 40, 1); /* inside b-2's bytes */
    drop_art_files(&d);

    s = open_store(&d, BS_ART_STORE_PACK, false);
    CHECK_INT(size_of(pack), good);
    int held, gone;
    count_cards(s, "b", 0, 4, &held, &gone);
    CHECK(held == 2 && gone == 2);
    bs_art_store_close(s);
    free(idx);
    free(pack);
    drop_dirs(&d);
}

static uint32_t crc32_ieee(const unsigned char *p, size_t n)
{
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

/* Fuzz finding (tools/fuzz.sh art_pack, ticket 63): an idx entry whose
 * offset is near the top of a 64-bit number overflowed the bounds check
 * (off + header + key + bytes), which then passed, so the entry pointed far
 * past the pack. Now the idx counts as damaged and the pack is read. */
static void test_pack_rejects_an_index_entry_past_any_pack(void)
{
    dirs d = make_dirs();
    char *idx = file_in(d.root, "art.v1.idx");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "o", 0, 2);
    bs_art_store_close(s);
    size_t len = 0;
    unsigned char *bytes = slurp(idx, &len);
    CHECK(bytes != NULL && len > 48 + 24 + 4);
    if (bytes && len > 48 + 24 + 4) {
        /* The first entry's offset (idx header 48 bytes, the offset first
         * in each entry), then the idx's CRC again so only the offset is
         * wrong. */
        static const unsigned char huge[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};
        memcpy(bytes + 48, huge, sizeof huge);
        uint32_t crc = crc32_ieee(bytes, len - 4);
        for (int i = 0; i < 4; i++)
            bytes[len - 4 + i] = (unsigned char)(crc >> (8 * i));
        restore(idx, bytes, len);
    }
    drop_art_files(&d);
    s = open_store(&d, BS_ART_STORE_PACK, false);
    int held, gone;
    count_cards(s, "o", 0, 2, &held, &gone);
    CHECK_INT(held, 2);
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(!st.fell_back && st.kind == BS_ART_STORE_PACK);
    bs_art_store_close(s);
    free(bytes);
    free(idx);
    drop_dirs(&d);
}

/* Sets a JPEG's (SOF0) or PNG's (IHDR, its CRC taken again) size in place. */
static void claim_size(unsigned char *data, size_t len, unsigned w, unsigned h)
{
    if (len > 24 && memcmp(data, "\x89PNG", 4) == 0) {
        for (int i = 0; i < 4; i++) {
            data[16 + i] = (unsigned char)(w >> (24 - 8 * i));
            data[20 + i] = (unsigned char)(h >> (24 - 8 * i));
        }
        uint32_t crc = crc32_ieee(data + 12, 17);
        for (int i = 0; i < 4; i++)
            data[29 + i] = (unsigned char)(crc >> (24 - 8 * i));
        return;
    }
    for (size_t i = 2; i + 9 <= len; i++) {
        if (data[i] == 0xFF && data[i + 1] == 0xC0) {
            data[i + 5] = (unsigned char)(h >> 8), data[i + 6] = (unsigned char)h;
            data[i + 7] = (unsigned char)(w >> 8), data[i + 8] = (unsigned char)w;
            return;
        }
    }
    CHECK(!"no SOF0 or IHDR");
}

/* Fuzz finding (tools/fuzz.sh image_header, ticket 63): a few hundred bytes
 * whose header claims 17730x22352 made the decoder allocate gigabytes (the
 * image, and libjpeg's whole-image buffers for a progressive JPEG) before
 * finding the data cut short; a truncated baseline JPEG even decoded, as
 * grey. A header over 64 megapixels (8192x8192) is refused now. */
static void test_an_image_whose_header_claims_a_huge_size_is_refused(void)
{
    for (int v = 0; v < 2; v++) {
        size_t len = 0;
        unsigned char *data = encoded(v ? BS_ART_LOGO : BS_ART_CARD, 1, &len);
        if (!data)
            continue;
        claim_size(data, len, 9000, 9000); /* 81 megapixels */
        bs_image img = {0};
        char *error = NULL;
        CHECK(!bs_image_decode(data, len, 0, 0, &img, &error));
        CHECK(error && strstr(error, "too large"));
        CHECK(!img.px);
        bs_image_free(&img);
        free(error);
        /* At the limit it still decodes as before (the grey, or a PNG's
         * error for its missing rows). */
        claim_size(data, len, 8192, 8192);
        error = NULL;
        bool ok = bs_image_decode(data, len, 0, 0, &img, &error);
        CHECK(v ? !ok : ok);
        CHECK(!error || !strstr(error, "too large"));
        bs_image_free(&img);
        free(error);
        free(data);
    }
    /* The fuzzer's input (partly minimised): a progressive JPEG claiming
     * 17730x22352, decoded as the texture loader asks. */
    static const unsigned char fuzzed[] = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x00, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x03, 0x11, 0x00,
        0x02, 0x11, 0x01, 0x03, 0x11, 0x00, 0xff, 0xff, 0xff, 0xff, 0xf7, 0x00, 0xdb, 0x63, 0x00, 0x43,
        0x01, 0x03, 0x03, 0x04, 0x03, 0x04, 0x08, 0x04, 0x04, 0x08, 0x10, 0x0b, 0x09, 0x0b, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x71, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0xff, 0xc2, 0x00,
        0x11, 0x08, 0x57, 0x45, 0x42, 0x50, 0x03, 0x01, 0x11, 0x00, 0x02, 0x11, 0x11, 0x03, 0x13, 0xb2,
        0x9b, 0xff, 0xc4, 0x00, 0x15, 0x10, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x15, 0xff, 0xda, 0x00, 0x11, 0x01, 0x01, 0x00, 0x00, 0xf0,
        0xf1, 0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x01, 0x3f, 0x10, 0xb4, 0x32, 0x26, 0x8f, 0xff,
        0xd9,
    };
    bs_image img = {0};
    char *error = NULL;
    bs_image_want want = {.rgba = true};
    CHECK(!bs_image_decode_as(fuzzed, sizeof fuzzed, &want, &img, &error));
    CHECK(error && strstr(error, "too large"));
    bs_image_free(&img);
    free(error);
}

/* Forgets leave dead bytes; idle copies the live records into the next
 * generation, a loader's handle follows, and the next launch takes the
 * newest generation and deletes the rest. */
static void test_pack_compacts_into_a_new_generation(void)
{
    dirs d = make_dirs();
    char *gen0 = file_in(d.root, "art.v1.pack"), *gen1 = file_in(d.root, "art.v1.1.pack");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "c", 0, 20);
    char key[32];
    for (int i = 0; i < 15; i++) {
        snprintf(key, sizeof key, "c-%d", i);
        CHECK_INT(bs_art_store_remove(s, key, BS_ART_CARD), 0);
    }
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    CHECK(holds(s, r, "c-15", BS_ART_CARD, 15));
    long long before = size_of(gen0);
    bs_art_store_idle(s);
    CHECK(exists(gen1) && !exists(gen0));
    CHECK(size_of(gen1) < before / 2);
    bool all = true;
    for (int i = 15; i < 20; i++) {
        snprintf(key, sizeof key, "c-%d", i);
        all = all && holds(s, r, key, BS_ART_CARD, i) && holds(s, NULL, key, BS_ART_CARD, i);
    }
    CHECK(all);
    put_cards(s, "c", 20, 21);
    CHECK(holds(s, r, "c-20", BS_ART_CARD, 20));
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(!st.fell_back && st.misses == 0);
    bs_art_store_reader_close(r);
    bs_art_store_close(s);

    /* Left over from a compaction cut short: an older pack and a temp file. */
    write_junk(gen0, 0, 64);
    char *tmp = file_in(d.root, "art.v1.2.pack.tmp");
    write_junk(tmp, 0, 64);
    drop_art_files(&d);
    s = open_store(&d, BS_ART_STORE_PACK, false);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_PACK);
    CHECK(!exists(gen0) && !exists(tmp) && exists(gen1));
    int held, gone;
    count_cards(s, "c", 0, 21, &held, &gone);
    CHECK(held == 6 && gone == 15);
    bs_art_store_read_stats(s, &st);
    CHECK(st.import_done);
    bs_art_store_close(s);
    free(tmp);
    free(gen0);
    free(gen1);
    drop_dirs(&d);
}

/* The pack cut short behind the store's back while it runs: the short
 * read is corruption, the pack goes to .bad and the files serve. */
static void test_pack_cut_while_running_falls_back_for_the_run(void)
{
    dirs d = make_dirs();
    char *pack = file_in(d.root, "art.v1.pack"), *bad = file_in(d.root, "art.v1.pack.bad");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "m", 0, 2);
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    cut(pack, 16);
    CHECK(holds(s, r, "m-1", BS_ART_CARD, 1)); /* found short, then read from the file */
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    CHECK(exists(bad) && !exists(pack));
    CHECK(holds(s, r, "m-0", BS_ART_CARD, 0));
    CHECK(put(s, "m-2", BS_ART_LOGO, 2));
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(st.fell_back && st.hits == 0);
    bs_art_store_reader_close(r);
    bs_art_store_close(s);
    free(pack);
    free(bad);
    drop_dirs(&d);
}

/* Codex PX-8: misses queue copies of the bytes they read; the store then
 * breaks before the import runs. The import takes the copies off the queue
 * and must free them although the store is gone (the ASan build's leak
 * check fails otherwise). */
static void test_copies_queued_before_a_break_are_freed(void)
{
    dirs d = make_dirs();
    char *pack = file_in(d.root, "art.v1.pack");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "m", 0, 1); /* in the store, so a read of it finds the cut */
    for (int i = 0; i < 3; i++) {
        char key[32];
        snprintf(key, sizeof key, "old-%d", i);
        size_t len = 0;
        unsigned char *data = encoded(BS_ART_CARD, 10 + i, &len);
        char *error = NULL;
        CHECK(bs_art_files_put(d.art, key, BS_ART_CARD, data, len, &error)); /* only the file */
        free(error);
        free(data);
        CHECK(holds(s, NULL, key, BS_ART_CARD, 10 + i)); /* a miss: its copy is queued */
    }
    cut(pack, 16);
    CHECK(holds(s, NULL, "m-0", BS_ART_CARD, 0)); /* found short: quarantined */
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    bs_art_store_import_now(s); /* takes the three copies; the store is gone */
    bs_art_store_stats st;
    bs_art_store_read_stats(s, &st);
    CHECK(st.fell_back && st.imported == 0);
    bs_art_store_close(s);
    free(pack);
    drop_dirs(&d);
}

/* Compaction lets go of the store's lock before the swap. A reader finding
 * the pack cut short quarantines the store in that window; compaction must
 * then drop the new generation without freeing its path twice (TOOLING A2). */
static bs_art_store *hook_store;
static bs_art_store_reader *hook_reader;
static const char *hook_pack;

static void quarantine_in_the_swap_window(void)
{
    bs_art_pack_compact_swap_hook = NULL;
    cut(hook_pack, 16);
    CHECK(holds(hook_store, hook_reader, "c-19", BS_ART_CARD, 19)); /* found short, then read from the file */
}

static void test_pack_closed_during_compaction_drops_the_new_generation(void)
{
    dirs d = make_dirs();
    char *gen0 = file_in(d.root, "art.v1.pack"), *gen1 = file_in(d.root, "art.v1.1.pack");
    bs_art_store *s = open_pack(&d);
    put_cards(s, "c", 0, 20);
    char key[32];
    for (int i = 0; i < 15; i++) {
        snprintf(key, sizeof key, "c-%d", i);
        CHECK_INT(bs_art_store_remove(s, key, BS_ART_CARD), 0);
    }
    bs_art_store_reader *r = bs_art_store_reader_open(s);
    hook_store = s;
    hook_reader = r;
    hook_pack = gen0;
    bs_art_pack_compact_swap_hook = quarantine_in_the_swap_window;
    bs_art_store_idle(s); /* compacts; the hook quarantines it in the window */
    CHECK(bs_art_pack_compact_swap_hook == NULL);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_FILES);
    CHECK(!exists(gen1)); /* the new generation was removed, not adopted */
    bs_art_store_reader_close(r);
    bs_art_store_close(s);
    free(gen0);
    free(gen1);
    drop_dirs(&d);
}

/* A file of a few bytes, written now. */
static void write_small(const char *path)
{
    char *error = NULL;
    CHECK(bs_image_write_bytes(path, (const unsigned char *)"bad", 3, &error));
    free(error);
}

static int64_t mtime_of(const char *dir, const char *name)
{
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    int64_t t = -1;
    if (bs_osfile_list_files(dir, &list, &n) == 0)
        for (size_t i = 0; i < n; i++)
            if (strcmp(list[i].name, name) == 0)
                t = list[i].mtime;
    bs_osfile_list_free(list, n);
    return t;
}

/* PL-13: each quarantine leaves a .bad as large as the art cache; a good
 * open deletes them but the newest. Other files are left alone. */
static void test_pack_keeps_only_the_newest_broken_pack(void)
{
    dirs d = make_dirs();
    const char *names[] = {"art.v1.3.pack.bad", "art.v1.pack.bad", "art.v1.12.pack.bad"}; /* oldest first */
    char *paths[3];
    for (int i = 0; i < 3; i++) {
        paths[i] = file_in(d.root, names[i]);
        /* Written again until its last write is later than the one before
         * (no sleep: the clock's step differs per file system). */
        do
            write_small(paths[i]);
        while (i > 0 && mtime_of(d.root, names[i]) <= mtime_of(d.root, names[i - 1]));
    }
    char *other = file_in(d.root, "art.v1.db.bad"), *note = file_in(d.root, "notes.pack.bad");
    write_small(other);
    write_small(note);
    bs_art_store *s = open_pack(&d);
    CHECK_INT(bs_art_store_kind_of(s), BS_ART_STORE_PACK);
    CHECK(!exists(paths[0]));
    CHECK(!exists(paths[1]));
    CHECK(exists(paths[2]));
    CHECK(exists(other)); /* SQLite's: one name, so only ever the newest */
    CHECK(exists(note));
    bs_art_store_close(s);
    for (int i = 0; i < 3; i++)
        free(paths[i]);
    free(other);
    free(note);
    drop_dirs(&d);
}

#define BOTH(fn)                                                                           \
    do {                                                                                   \
        K = BS_ART_STORE_SQLITE;                                                           \
        fprintf(stderr, "sqlite: ");                                                       \
        RUN(fn);                                                                           \
        K = BS_ART_STORE_PACK;                                                             \
        fprintf(stderr, "pack:   ");                                                       \
        RUN(fn);                                                                           \
    } while (0)

int main(void)
{
    bs_art_pack_compact_dead = 1; /* compact at 25% dead, however small */
    RUN(test_keys_are_the_file_names_stems);
    RUN(test_the_flag_names_the_backend);
    RUN(test_encoding_to_memory_gives_the_bytes_the_file_had);
    RUN(test_the_files_store_reads_what_the_loader_read);
    BOTH(test_writes_both_and_reads_the_store);
    BOTH(test_a_miss_reads_the_file_and_imports_it);
    BOTH(test_the_first_launch_imports_the_art_folder);
    BOTH(test_readers_and_writers_run_at_once);
    BOTH(test_a_file_that_isnt_a_store_falls_back_to_the_files);
    RUN(test_corruption_found_while_running_falls_back_for_the_run);
    RUN(test_pack_reads_the_tail_past_an_older_index);
    RUN(test_pack_cuts_a_torn_tail);
    RUN(test_pack_cuts_a_record_with_a_bad_crc);
    RUN(test_pack_rejects_an_index_entry_past_any_pack);
    RUN(test_an_image_whose_header_claims_a_huge_size_is_refused);
    RUN(test_pack_compacts_into_a_new_generation);
    RUN(test_pack_cut_while_running_falls_back_for_the_run);
    RUN(test_copies_queued_before_a_break_are_freed);
    RUN(test_pack_closed_during_compaction_drops_the_new_generation);
    RUN(test_pack_keeps_only_the_newest_broken_pack);
    return test_report();
}
