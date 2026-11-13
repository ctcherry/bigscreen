/*
 * A saved GL program's file (ticket 27; program_cache.c keeps them in
 * <cache>/gl): a 12-byte header of three uint32_t in host byte order (the
 * files are per machine) — PC_MAGIC "BPS1", the binary's format, its
 * length — then the binary. No GL, so tests/ui/ can check it.
 */
#ifndef BS_UI_PROGRAM_FILE_H
#define BS_UI_PROGRAM_FILE_H

#include <stdbool.h>
#include <stdint.h>

#define BS_PROGRAM_FILE_MAX (8u << 20)

/* A saved program's binary format and bytes (the caller frees *data). False if the file isn't there, isn't
 * one of ours, is empty, claims more than BS_PROGRAM_FILE_MAX, or is cut short. */
bool bs_program_file_read(const char *path, uint32_t *format, void **data, uint32_t *len);
/* Through the atomic replace (osfile.h). False if len is 0 or over the maximum, or it couldn't be written. */
bool bs_program_file_write(const char *path, uint32_t format, const void *data, uint32_t len);

#endif
