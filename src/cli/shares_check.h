/*
 * The Media Share's [[path_map]] folders, checked off the loop thread, one
 * thread at a time (XC-2). A share that has idled, or a hung one, can take
 * seconds to minutes to answer; the window keeps answering meanwhile, at a
 * first launch and at every Try again.
 *
 * Loop-thread API: nothing here waits except bs_shares_check_finish. The
 * thread reads its startup's config (bs_startup_check_shares), so a startup
 * the caller is done with while its thread is out is kept here and freed
 * when that thread ends (bs_shares_check_retire). A check for a newer
 * startup waits for that thread instead of starting a second one beside it:
 * a second question to the same dead server would only queue behind the
 * first in the kernel.
 */
#ifndef BS_CLI_SHARES_CHECK_H
#define BS_CLI_SHARES_CHECK_H

#include <stdbool.h>

#include "core/ports.h"
#include "core/startup.h"

typedef struct bs_shares_check bs_shares_check;
/* What the thread runs: bs_startup_check_shares in the app, a stand-in in tests. */
typedef void (*bs_shares_check_fn)(const bs_startup *startup, const bs_fs_port *fs, bs_check_report *out);

/* `wake` (may be NULL) is called from the thread when its report is in. */
bs_shares_check *bs_shares_check_new(const bs_fs_port *fs, bs_shares_check_fn check, void (*wake)(void));
/* `startup` is the one to check from now on; it stays the caller's. Starts a
 * thread, or, if a thread is still out for an earlier startup, lets this one
 * wait its turn. If no thread can be started: logged, and no report comes. */
void bs_shares_check_start(bs_shares_check *s, const bs_startup *startup);
/* The caller is done with `startup` (Try again replaces it). Frees it now, or,
 * if the thread is still reading it, when that thread has ended; its report is
 * then dropped. Also drops a report for it that nobody took. */
void bs_shares_check_retire(bs_shares_check *s, bs_startup *startup);
/* True once per started startup: its report is moved into *out (the caller
 * clears it or hands it to bs_startup_add_shares) and *took_ms says how long
 * the share took. Also collects a retired thread that has ended and starts
 * the check that waited for it. */
bool bs_shares_check_take(bs_shares_check *s, bs_check_report *out, double *took_ms);
/* A report for the current startup is still to come. */
bool bs_shares_check_pending(const bs_shares_check *s);
/* At exit, after "closing": waits for the thread if one is out (this can
 * block on a hung share), frees everything it owns. True when the current
 * startup's report came: in *out. */
bool bs_shares_check_finish(bs_shares_check *s, bs_check_report *out, double *took_ms);

#endif
