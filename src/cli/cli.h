/*
 * The `bigscreen` command line. Subcommands and flags share one binary:
 *
 *   bigscreen [--config <path>]            launch
 *   bigscreen --check [--config <path>]    run the startup checks, exit 1 on failure
 *
 * Later tickets add `--check --files`, `paths`, `keys` and `--bench` here:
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
