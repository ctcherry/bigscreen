/*
 * The `bigscreen` entry. A plain launch goes through the Supervisor first
 * (supervisor.h): it forks here, before anything initialises SDL, GL or
 * libmpv, and only the child carries on into bs_cli_main. The CLI
 * subcommands (--check, paths, display-modes, --sync-once, --help) never
 * fork or take the single-instance lock.
 */
#include "cli/cli.h"
#include "cli/supervisor.h"

int main(int argc, char **argv)
{
    if (bs_supervisor_is_launch(argc, argv)) {
        int rc = bs_supervisor_launch();
        if (rc >= 0)
            return rc; /* the parent, or a second launch */
    }
    return bs_cli_main(argc, argv);
}
