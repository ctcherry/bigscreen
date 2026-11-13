/*
 * The few OS calls test_osfile.c needs to look at what osfile did (ADR 0012
 * shape): osfile_test_os_posix.c and osfile_test_os_win32.c, picked by Meson.
 */
#ifndef BS_TEST_OSFILE_TEST_OS_H
#define BS_TEST_OSFILE_TEST_OS_H

#include <stdbool.h>
#include <stdio.h>

/* A new, empty temp folder, as a UTF-8 path with '/' separators (on
 * Windows with its drive: "C:/..."). malloc'd. */
char *osfile_test_temp_dir(void);
/* Deletes the folder and everything in it. */
void osfile_test_remove_dir(const char *dir);
/* How many entries the folder holds (no "." or ".."). */
int osfile_test_count_entries(const char *dir);
/* Whether a replace must succeed while a reader has the old file open:
 * true on POSIX; false on Windows, where MoveFileExW may refuse (see
 * osfile.h). */
bool osfile_test_replace_over_open_files(void);
/* Sets the file's modification time to `seconds` ago. */
bool osfile_test_make_old(const char *path, int seconds);
/* Whether a child process would inherit the stream's handle. */
bool osfile_test_inheritable(FILE *f);

#endif
