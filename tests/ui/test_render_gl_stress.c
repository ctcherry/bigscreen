/*
 * A randomised stress of the real textures.c (UR-7; the review's
 * stress_t.c): scrolling, jumps, framebuffer changes, playback cover,
 * pumps between frames, and destroy with loads and uploads in flight, on
 * both upload paths (the loop thread, and the upload thread on a shared
 * EGL context). It checks nothing itself: it is for the sanitizer builds
 * (-Db_sanitize=address,undefined, or thread), which fail it on a memory
 * error, a leak in our code or a data race. Offscreen like test_render_gl
 * (render_gl_support.c); exits 77 (skipped) without an EGL device.
 *
 * Then 200 caches made and destroyed with the upload thread (its start-up
 * and shutdown). Arguments: rounds per upload path (default 3), then a
 * seed (default 7).
 */
#include <epoxy/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "render_gl_support.h"
#include "ui/textures.h"

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static void round_of(int r)
{
    char h[32];
    bs_textures *tc = bs_textures_create("/nonexistent-art", NULL);
    int frames = 150 + rand() % 400, top = 0, fbw = 1920, fbh = 1080;
    bool covered = false;
    for (int f = 0; f < frames; f++) {
        if (rand() % 97 == 0) {
            int big = rand() % 3;
            fbw = big == 0 ? 1280 : big == 1 ? 1920 : 3840;
            fbh = fbw * 9 / 16;
        }
        if (rand() % 61 == 0) {
            covered = !covered;
            bs_textures_cover(tc, covered);
        }
        if (rand() % 5 == 0)
            top += (rand() % 5 - 1) * 7; /* scroll, mostly down */
        if (rand() % 53 == 0)
            top = rand() % 4000; /* a jump */
        if (top < 0)
            top = 0;
        bs_textures_set_framebuffer(tc, fbw, fbh);
        bs_textures_begin_frame(tc, now_ms(), rand() % 2 ? 1.0 : 3.0);
        if (!covered) {
            bool directed = bs_textures_directed(tc);
            for (int i = 0; i < 21; i++) {
                snprintf(h, sizeof h, "t%d", top + i);
                if (directed)
                    bs_textures_ask(tc, h, BS_ART_CARD);
            }
            for (int i = 0; i < 21; i++) {
                snprintf(h, sizeof h, "t%d", top + i);
                bs_textures_get_card(tc, h, BS_ART_CARD);
            }
            snprintf(h, sizeof h, "t%d", top);
            bs_textures_get(tc, h, BS_ART_BACKDROP);
            for (int i = 21; i < 49; i++) {
                snprintf(h, sizeof h, "t%d", top + i);
                bs_textures_prefetch(tc, h, BS_ART_CARD);
            }
            for (int i = 1; i <= 7 && top - i >= 0; i++) {
                snprintf(h, sizeof h, "t%d", top - i);
                bs_textures_prefetch(tc, h, BS_ART_CARD);
            }
            if (rand() % 40 == 0) {
                snprintf(h, sizeof h, "t%d", top + rand() % 21);
                bs_textures_art_ready(tc, h);
            }
        }
        bs_textures_end_frame(tc);
        glFlush();
        if (rand() % 4 == 0) /* idle a while: pumps */
            for (int k = 0; k < 3 && bs_textures_uploads_pending(tc); k++) {
                bs_textures_pump(tc, now_ms(), 3.0);
                usleep(1000);
            }
        usleep((useconds_t)(rand() % 3 * 1000));
    }
    bs_textures_destroy(tc); /* with loads and uploads in flight */
    fprintf(stderr, "round %d (%s uploads) done: %d frames\n", r, rgl_upload_contexts ? "thread" : "loop", frames);
}

/* The upload thread's start-up handshake and shutdown, 200 times: a cache
 * made, a few asks over two frames (loads and batches in flight), then
 * destroyed (D-textures 3c: the locks split between the cache, the upload
 * thread and the pool). */
static void churn(void)
{
    rgl_upload_contexts = true;
    char h[32];
    for (int i = 0; i < 200; i++) {
        bs_textures *tc = bs_textures_create("/nonexistent-art", NULL);
        for (int f = 0; f < 2; f++) {
            bs_textures_set_framebuffer(tc, 1920, 1080);
            bs_textures_begin_frame(tc, now_ms(), 3.0);
            for (int k = 0; k < 4; k++) {
                snprintf(h, sizeof h, "c%d", (i * 3 + k) % 50);
                bs_textures_get(tc, h, k == 0 ? BS_ART_BACKDROP : BS_ART_CARD);
            }
            bs_textures_end_frame(tc);
            glFlush();
        }
        if (i % 3 == 0)
            usleep(2000); /* now and then a batch completes before the destroy */
        bs_textures_destroy(tc);
    }
    rgl_upload_contexts = false;
    fprintf(stderr, "churn: 200 caches made and destroyed with the upload thread\n");
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 3;
    srand(argc > 2 ? (unsigned)atoi(argv[2]) : 7u);
    rgl_clean_env();
    const char *why = NULL;
    if (!rgl_open(&why)) {
        fprintf(stderr, "skipped: %s\n", why);
        return RGL_SKIP;
    }
    double t0 = now_ms();
    for (int r = 0; r < 2 * rounds; r++) {
        rgl_upload_contexts = r % 2 == 1; /* alternate: loop uploads, then the upload thread */
        round_of(r);
    }
    churn();
    rgl_close();
    fprintf(stderr, "%d rounds and the churn in %.1f s\n", 2 * rounds, (now_ms() - t0) / 1000);
    return 0;
}
