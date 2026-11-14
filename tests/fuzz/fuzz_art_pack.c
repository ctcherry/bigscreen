/*
 * libFuzzer: the art store's pack reader (art_store_pack.c) on a damaged
 * art.v1.pack and art.v1.idx, through the backend's table as the art store
 * opens it at start.
 *
 * The input: one flags byte, a 16-bit little-endian pack length, the pack's
 * bytes, then the idx's bytes. Flags:
 *   1  write the idx (else there is none and the whole pack is scanned)
 *   2  fix the CRCs first: each record whose header fits gets its CRC
 *      recomputed, and the idx its trailing CRC, so the fuzzer gets past
 *      them to the fields behind
 *   4  compact at idle (every dead byte counts), then open again
 * Every record key found in the input is then looked up (have and get, on
 * the shared handle and a reader's), the store is closed (saving its idx)
 * and opened again from that idx.
 *
 * The files live in a folder made once per process under $TMPDIR (tools/
 * fuzz.sh points it at the fuzz build folder, not /tmp).
 */
#include "fuzz.h"

#include <dirent.h>
#include <stdio.h>
#include <unistd.h>

#include "platform/art_io.h"
#include "platform/art_store_backend.h"

static char *work_dir;

static void clear_dir(void)
{
    DIR *d = opendir(work_dir);
    if (!d)
        abort();
    struct dirent *e;
    char path[4096];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof path, "%s/%s", work_dir, e->d_name);
        unlink(path);
    }
    closedir(d);
}

static void write_file(const char *name, const uint8_t *data, size_t size)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", work_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f || (size && fwrite(data, 1, size, f) != size) || fclose(f) != 0)
        abort();
}

static uint32_t crc32_ieee(const uint8_t *p, size_t n)
{
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

#define REC_MAGIC 0x31524142u
#define REC_HDR 24

/* Calls fn on each record header in the pack (from byte 16, record after
 * record while the headers' lengths fit). */
static void each_record(uint8_t *pack, size_t len, void (*fn)(uint8_t *rec, size_t rec_len, void *ctx), void *ctx)
{
    size_t off = 16;
    while (off + REC_HDR <= len && rd32(pack + off) == REC_MAGIC) {
        size_t klen = (size_t)pack[off + 8] | (size_t)pack[off + 9] << 8;
        size_t n = REC_HDR + klen + rd32(pack + off + 20);
        if (n > len - off)
            break;
        fn(pack + off, n, ctx);
        off += n;
    }
}

static void fix_crc(uint8_t *rec, size_t n, void *ctx)
{
    (void)ctx;
    wr32(rec + 4, crc32_ieee(rec + 8, n - 8));
}

static void look_up(uint8_t *rec, size_t n, void *ctx)
{
    (void)n;
    bs_art_backend *b = ctx;
    size_t klen = (size_t)rec[8] | (size_t)rec[9] << 8;
    if (!klen || klen >= BS_ART_KEY_MAX)
        return;
    char key[BS_ART_KEY_MAX];
    memcpy(key, rec + REC_HDR, klen);
    key[klen] = '\0';
    if (!key[0])
        return;
    bool have[BS_ART_VARIANT_COUNT];
    b->ops->have(b, key, have);
    unsigned v = rec[10] % BS_ART_VARIANT_COUNT;
    unsigned char *data = NULL;
    size_t len = 0;
    uint64_t ns[BS_ART_IO_STAGES] = {0};
    if (b->ops->get(b, NULL, key, (bs_art_variant)v, &data, &len, ns) == BS_ART_OK && !data)
        abort();
    free(data);
    void *reader = b->ops->reader_open(b);
    if (b->ops->get(b, reader, key, (bs_art_variant)v, &data, &len, NULL) == BS_ART_OK && !data)
        abort();
    free(data);
    b->ops->reader_close(b, reader);
}

static bs_art_backend *open_store(void)
{
    bool broken = false;
    double open_ms, index_ms;
    bs_art_backend *b = bs_art_pack_ops.open(work_dir, &broken, &open_ms, &index_ms);
    if (b && broken)
        abort();
    return b;
}

static void exercise(bs_art_backend *b, uint8_t *pack, size_t pack_len)
{
    size_t entries = 0;
    long long bytes = 0;
    b->ops->usage(b, &entries, &bytes);
    (void)b->ops->import_done(b);
    each_record(pack, pack_len, look_up, b);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bs_fuzz_quiet();
    if (!work_dir) {
        const char *tmp = getenv("TMPDIR");
        char tmpl[4096];
        snprintf(tmpl, sizeof tmpl, "%s/bs-fuzz-pack-XXXXXX", tmp && *tmp ? tmp : "/tmp");
        if (!mkdtemp(tmpl))
            abort();
        work_dir = strdup(tmpl);
    }
    if (size < 3)
        return 0;
    unsigned flags = data[0];
    size_t pack_len = (size_t)data[1] | (size_t)data[2] << 8;
    size_t rest = size - 3;
    if (pack_len > rest)
        pack_len = rest;
    uint8_t *pack = (uint8_t *)bs_fuzz_text(data + 3, pack_len); /* a writable copy */
    size_t idx_len = rest - pack_len;
    uint8_t *idx = (uint8_t *)bs_fuzz_text(data + 3 + pack_len, idx_len);
    if (flags & 2) {
        each_record(pack, pack_len, fix_crc, NULL);
        if (idx_len >= 4)
            wr32(idx + idx_len - 4, crc32_ieee(idx, idx_len - 4));
    }
    clear_dir();
    if (pack_len)
        write_file("art.v1.pack", pack, pack_len);
    if (flags & 1)
        write_file("art.v1.idx", idx, idx_len);

    long long saved_dead = bs_art_pack_compact_dead;
    bs_art_backend *b = open_store();
    if (b) {
        exercise(b, pack, pack_len);
        if (flags & 4) {
            bs_art_pack_compact_dead = -1;
            b->ops->idle(b);
            bs_art_pack_compact_dead = saved_dead;
            exercise(b, pack, pack_len);
        }
        b->ops->close(b);
        /* Again, from the idx the close saved. */
        b = open_store();
        if (b) {
            exercise(b, pack, pack_len);
            b->ops->close(b);
        }
    }
    free(pack);
    free(idx);
    return 0;
}
