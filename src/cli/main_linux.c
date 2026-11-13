/*
 * The `bigscreen` entry. A plain launch takes the single instance first
 * (platform/instance.h), then starts the watcher (watcher.h): it forks
 * here, before anything initialises SDL, GL or libmpv, and only the child
 * carries on into bs_cli_main. The CLI subcommands (--check, paths,
 * display-modes, --sync-once, --help) never fork or take the
 * single-instance lock.
 *
 * SIGPIPE is ignored first, for both processes (it survives the fork): with
 * stderr on a pipe whose reader has gone, a log line must fail, not end the
 * app before its closing save or the Supervisor before its restore.
 */
#include <signal.h>

#include "cli/cli.h"
#include "cli/watcher.h"
#include "platform/instance.h"

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    if (bs_instance_is_launch(argc, argv)) {
        int rc = bs_instance_acquire();
        if (rc >= 0)
            return rc; /* a second launch */
        rc = bs_watcher_start();
        if (rc >= 0)
            return rc; /* the watcher, once the app has exited */
    }
    return bs_cli_main(argc, argv);
}
