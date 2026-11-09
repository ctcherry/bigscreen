/*
 * The `bigscreen` command line. Subcommands and flags share one binary:
 *
 *   bigscreen [--config <path>]            launch
 *   bigscreen --check [--config <path>]    run both tiers of startup checks, exit 1 on failure
 *   bigscreen --check --files              open every listed file, print the unreadable ones
 *                                          grouped by reason; exit 1 if any
 *   bigscreen paths [--share-root <dir>]   suggest [[path_map]] rules; exit 1 if any root
 *                                          folder wasn't found or a source failed
 *
 * Later tickets add `--bench` here:
 * one handler function per command, dispatched from bs_cli_main.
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
