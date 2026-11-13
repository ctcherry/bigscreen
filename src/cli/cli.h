/*
 * The `bigscreen` command line. Subcommands and flags share one binary:
 *
 *   bigscreen [--config <path>]            launch
 *   bigscreen --check [--config <path>]    run both tiers of startup checks, exit 1 on failure
 *   bigscreen --check --files              open every listed file, print the unreadable ones
 *                                          grouped by reason; exit 1 if any
 *   bigscreen paths [--share-root <dir>]   suggest [[path_map]] rules; exit 1 if any root
 *                                          folder wasn't found or a source failed
 *   bigscreen keys [--config <path>]       show each key press and its Action in a window
 *   bigscreen display-modes                list the Displays and modes, and a leftover
 *                                          marker; exit 1 with no compositor to reach
 *   bigscreen --bench                      the scripted tour of the real window, against
 *                                          its bars; exit 1 if a bar fails
 *   bigscreen --sync-once                  sync the catalogs and fetch art, no window
 *   bigscreen --version, --help
 *
 * One handler function per command, dispatched from bs_cli_main (the usage
 * text in cli.c is the full list of options).
 *
 * Exit codes: 0 success, 1 a check or startup failed, 2 bad usage.
 */
#ifndef BS_CLI_H
#define BS_CLI_H

enum {
    BS_EXIT_OK = 0,
    BS_EXIT_FAILED = 1,
    BS_EXIT_USAGE = 2,
};

int bs_cli_main(int argc, char **argv);

#endif
