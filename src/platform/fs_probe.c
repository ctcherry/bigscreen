/* probe_start: one short-lived thread per probe; see fs_probe.h.
 *
 * A probe on a hung network share can block for minutes; it must not freeze
 * the window or each other, so each runs on its own detached thread, queues
 * its answer, and wakes the loop (bs_fs_probe_set_wake), which drains the
 * queue into the core (bs_fs_probe_drain). Threads are pthreads on every OS
 * (ADR 0012). */
#include "platform/fs_probe.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "platform/platform.h"

typedef struct probe_job {
    int (*probe)(void *self, const char *path);
    char *path;
    uint64_t id;
} probe_job;

typedef struct probe_answer {
    uint64_t id;
    int err;
} probe_answer;

static pthread_mutex_t probe_lock = PTHREAD_MUTEX_INITIALIZER;
static probe_answer *answers;
static size_t answer_count, answer_cap;
static void (*probe_wake)(void);

void bs_fs_probe_set_wake(void (*wake)(void))
{
    pthread_mutex_lock(&probe_lock);
    probe_wake = wake;
    pthread_mutex_unlock(&probe_lock);
}

static void answer(uint64_t id, int err)
{
    pthread_mutex_lock(&probe_lock);
    if (answer_count == answer_cap) {
        answer_cap = answer_cap ? answer_cap * 2 : 8;
        answers = bs_xrealloc(answers, answer_cap * sizeof *answers);
    }
    answers[answer_count++] = (probe_answer){id, err};
    void (*wake)(void) = probe_wake;
    pthread_mutex_unlock(&probe_lock);
    if (wake)
        wake();
}

static void *probe_thread(void *arg)
{
    probe_job *job = arg;
    answer(job->id, job->probe(NULL, job->path));
    free(job->path);
    free(job);
    return NULL;
}

void bs_fs_probe_start(int (*probe)(void *self, const char *path), const char *path, uint64_t id)
{
    probe_job *job = bs_xmalloc(sizeof *job);
    *job = (probe_job){.probe = probe, .path = bs_xstrdup(path), .id = id};
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, probe_thread, job);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        /* Can't start a thread: check the file here rather than answer with
         * the thread's error code as if it were the file's. This blocks
         * the caller only when the share hangs, as a port without
         * probe_start would. */
        BS_LOG_W("fs", "can't start a file check's thread (%s); checking on this thread", strerror(rc));
        answer(id, job->probe(NULL, job->path));
        free(job->path);
        free(job);
    }
}

void bs_fs_names_free(char ***names, size_t *count)
{
    for (size_t i = 0; i < *count; i++)
        free((*names)[i]);
    free(*names);
    *names = NULL;
    *count = 0;
}

size_t bs_fs_probe_drain(void (*deliver)(void *ctx, uint64_t id, int err), void *ctx)
{
    size_t n = 0;
    for (;;) {
        pthread_mutex_lock(&probe_lock);
        if (!answer_count) {
            pthread_mutex_unlock(&probe_lock);
            return n;
        }
        probe_answer a = answers[0];
        memmove(answers, answers + 1, --answer_count * sizeof *answers);
        pthread_mutex_unlock(&probe_lock);
        deliver(ctx, a.id, a.err);
        n++;
    }
}
