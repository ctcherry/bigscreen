/* `--bench` on Windows; see bench.h. Not yet: bench.c reads /proc, so it
 * comes to Windows with the bench split (bench_os.h, ticket 20). Until
 * then app_os_win32.c refuses --bench before the window opens, and the
 * loop's hooks have nothing to call: bs_bench_create gives NULL. */
#include "ui/bench.h"

#include <stddef.h>

bs_bench *bs_bench_create(SDL_Window *window, bool owns_frames) { return NULL; }
bool bs_bench_finish(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h) { return true; }
void bs_bench_destroy(bs_bench *b) {}
bool bs_bench_poll(bs_bench *b, bs_core *core, double now_ms) { return true; }
double bs_bench_next_deadline_ms(const bs_bench *b) { return -1; }
void bs_bench_frame_begin(bs_bench *b) {}
void bs_bench_frame_end(bs_bench *b) {}
void bs_bench_swapped(bs_bench *b, double now_ms, const bs_screen_model *model) {}
void bs_bench_slept(bs_bench *b) {}
void bs_bench_wake(bs_bench *b, double t0_ms, double t1_ms) {}
void bs_bench_frame_callback(void *b, uint32_t time_ms) {}
void bs_bench_waited(bs_bench *b, double t0_ms, double t1_ms) {}
