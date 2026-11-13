/* The Media Share's [[path_map]] folders off the loop thread; see shares_check.h.
 * Threads are pthreads on every OS (ADR 0012). */
#include "cli/shares_check.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/mono.h"

typedef struct job {
    bs_shares_check *owner;
    pthread_t thread;
    const bs_startup *startup; /* what the thread reads */
    bs_startup *retired;       /* loop thread only: the caller let go of it; freed once the thread ends */
    atomic_bool done;          /* the only field the two threads share while it runs */
    bs_check_report report;    /* written by the thread; read after the join */
    double t0, t1;
} job;

struct bs_shares_check {
    const bs_fs_port *fs;
    bs_shares_check_fn check;
    void (*wake)(void);
    job *running;              /* a thread out, or ended and not yet joined */
    const bs_startup *current; /* the startup whose report is wanted */
    const bs_startup *waiting; /* its check, waiting for `running` to end */
    bool owed;                 /* a report for `current` is still to come */
};

bs_shares_check *bs_shares_check_new(const bs_fs_port *fs, bs_shares_check_fn check, void (*wake)(void))
{
    bs_shares_check *s = bs_xmalloc(sizeof *s);
    *s = (bs_shares_check){.fs = fs, .check = check, .wake = wake};
    return s;
}

static void *job_main(void *arg)
{
    job *j = arg;
    j->t0 = bs_mono_ms();
    j->owner->check(j->startup, j->owner->fs, &j->report);
    j->t1 = bs_mono_ms();
    void (*wake)(void) = j->owner->wake;
    atomic_store(&j->done, true);
    if (wake)
        wake();
    return NULL;
}

/* A thread for `startup`; no report will come if it can't be started. */
static void spawn(bs_shares_check *s, const bs_startup *startup)
{
    job *j = bs_xmalloc(sizeof *j);
    *j = (job){.owner = s, .startup = startup};
    atomic_init(&j->done, false);
    int rc = pthread_create(&j->thread, NULL, job_main, j);
    if (rc != 0) {
        BS_LOG_W("startup", "couldn't start a thread to check the Media Share's folders (%s); skipping that check "
                            "(Play and the background checks still report a share that is down)",
                 strerror(rc));
        free(j);
        if (s->current == startup)
            s->owed = false;
        return;
    }
    s->running = j;
}

/* Joins `running` (which must have ended, unless the caller means to wait)
 * and settles it: the current startup's report goes to *out (true), any other
 * is dropped, a retired startup is freed. Then the check that waited starts. */
static bool collect(bs_shares_check *s, bs_check_report *out, double *took_ms)
{
    job *j = s->running;
    pthread_join(j->thread, NULL);
    s->running = NULL;
    bool mine = !j->retired && j->startup == s->current && s->owed;
    if (mine) {
        *out = j->report;
        if (took_ms)
            *took_ms = j->t1 - j->t0;
        s->owed = false;
    } else {
        bs_check_report_clear(&j->report);
    }
    bs_startup_free(j->retired);
    free(j);
    if (s->waiting) {
        const bs_startup *next = s->waiting;
        s->waiting = NULL;
        spawn(s, next);
    }
    return mine;
}

void bs_shares_check_start(bs_shares_check *s, const bs_startup *startup)
{
    s->current = startup;
    s->owed = true;
    s->waiting = NULL;
    if (s->running && atomic_load(&s->running->done)) {
        bs_check_report dropped = {0};
        collect(s, &dropped, NULL); /* an earlier startup's: not wanted now */
        bs_check_report_clear(&dropped);
    }
    if (s->running)
        s->waiting = startup; /* one thread at a time */
    else
        spawn(s, startup);
}

void bs_shares_check_retire(bs_shares_check *s, bs_startup *startup)
{
    if (s->current == startup) {
        s->current = NULL;
        s->owed = false;
    }
    if (s->waiting == startup)
        s->waiting = NULL;
    if (s->running && s->running->startup == startup) {
        s->running->retired = startup;
        if (atomic_load(&s->running->done)) {
            bs_check_report dropped = {0};
            collect(s, &dropped, NULL);
            bs_check_report_clear(&dropped);
        }
        return; /* freed when its thread ends */
    }
    bs_startup_free(startup);
}

bool bs_shares_check_take(bs_shares_check *s, bs_check_report *out, double *took_ms)
{
    if (!s->running || !atomic_load(&s->running->done))
        return false;
    return collect(s, out, took_ms);
}

bool bs_shares_check_pending(const bs_shares_check *s) { return s->owed; }

bool bs_shares_check_finish(bs_shares_check *s, bs_check_report *out, double *took_ms)
{
    s->waiting = NULL; /* at exit nothing new starts */
    bool got = false;
    if (s->running)
        got = collect(s, out, took_ms); /* may wait for a hung share */
    free(s);
    return got;
}
